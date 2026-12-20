#include "SftpDragOut.h"

#include <windows.h>

#include <ole2.h>
#include <shldisp.h>
#include <shlobj.h>

#include <chrono>
#include <mutex>
#include <thread>
#include <vector>

#include <QCoreApplication>
#include <QEventLoop>
#include <QImage>

namespace
{
using Report = std::function<void(const QString &)>;

constexpr int kChunkBytes = 256 * 1024;
constexpr int kTreeTimeoutMs = 60000;

CLIPFORMAT descriptorFormat()
{
    static const auto format = static_cast<CLIPFORMAT>(RegisterClipboardFormatW(CFSTR_FILEDESCRIPTORW));
    return format;
}
CLIPFORMAT contentsFormat()
{
    static const auto format = static_cast<CLIPFORMAT>(RegisterClipboardFormatW(CFSTR_FILECONTENTS));
    return format;
}
CLIPFORMAT preferredEffectFormat()
{
    static const auto format = static_cast<CLIPFORMAT>(RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT));
    return format;
}

FILETIME toFileTime(qint64 secondsSinceEpoch)
{
    const quint64 ticks = static_cast<quint64>(secondsSinceEpoch + 11644473600LL) * 10000000ULL;
    return {static_cast<DWORD>(ticks & 0xFFFFFFFF), static_cast<DWORD>(ticks >> 32)};
}

// One remote file, read front to back by whoever copies it. Lives in the
// process's multithreaded apartment (see openStream()): its functions run on
// COM's own threads, where waiting for the network bothers nobody.
class RemoteStream final : public IStream
{
public:
    RemoteStream(std::shared_ptr<SftpFileSource> source, const SftpTreeItem &item, std::shared_ptr<std::atomic<bool>> failed)
        : m_source(std::move(source))
        , m_item(item)
        , m_failed(std::move(failed))
        , m_stream(SftpFileSource::newStream())
    {
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **object) override
    {
        if (!object)
            return E_POINTER;
        *object = nullptr;
        if (iid != __uuidof(IUnknown) && iid != __uuidof(ISequentialStream) && iid != __uuidof(IStream))
            return E_NOINTERFACE;
        *object = static_cast<IStream *>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_references; }
    ULONG STDMETHODCALLTYPE Release() override
    {
        const ULONG left = --m_references;
        if (left == 0)
            delete this;
        return left;
    }

    HRESULT STDMETHODCALLTYPE Read(void *buffer, ULONG wanted, ULONG *read) override
    {
        if (read)
            *read = 0;
        if (!buffer)
            return STG_E_INVALIDPOINTER;
        const std::lock_guard<std::mutex> lock(m_mutex);
        ULONG done = 0;
        while (done < wanted) {
            const qint64 from = m_position - m_chunkOffset;
            if (from >= 0 && from < m_chunk.data.size()) {
                const auto count = static_cast<ULONG>(qMin<qint64>(wanted - done, m_chunk.data.size() - from));
                memcpy(static_cast<char *>(buffer) + done, m_chunk.data.constData() + from, count);
                done += count;
                m_position += count;
                continue;
            }
            if (m_chunk.ok && m_chunk.atEnd && m_position >= m_chunkOffset + m_chunk.data.size())
                break;
            if (!fetch())
                return STG_E_READFAULT;
        }
        if (read)
            *read = done;
        return done == wanted ? S_OK : S_FALSE;
    }

    HRESULT STDMETHODCALLTYPE Seek(LARGE_INTEGER move, DWORD origin, ULARGE_INTEGER *newPosition) override
    {
        const std::lock_guard<std::mutex> lock(m_mutex);
        const qint64 base = origin == STREAM_SEEK_CUR ? m_position : origin == STREAM_SEEK_END ? m_item.size : 0;
        if (origin > STREAM_SEEK_END || base + move.QuadPart < 0)
            return STG_E_INVALIDFUNCTION;
        m_position = base + move.QuadPart;
        if (newPosition)
            newPosition->QuadPart = static_cast<ULONGLONG>(m_position);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE CopyTo(IStream *to, ULARGE_INTEGER count, ULARGE_INTEGER *read, ULARGE_INTEGER *written) override
    {
        if (!to)
            return STG_E_INVALIDPOINTER;
        ULONGLONG in = 0, out = 0;
        HRESULT result = S_OK;
        QByteArray buffer(kChunkBytes, Qt::Uninitialized);
        while (in < count.QuadPart) {
            ULONG got = 0, put = 0;
            result = Read(buffer.data(), static_cast<ULONG>(qMin<ULONGLONG>(count.QuadPart - in, kChunkBytes)), &got);
            if (FAILED(result) || got == 0)
                break;
            in += got;
            result = to->Write(buffer.constData(), got, &put);
            out += put;
            if (FAILED(result))
                break;
        }
        if (read)
            read->QuadPart = in;
        if (written)
            written->QuadPart = out;
        return FAILED(result) ? result : S_OK;
    }

    HRESULT STDMETHODCALLTYPE Stat(STATSTG *stat, DWORD flags) override
    {
        if (!stat)
            return STG_E_INVALIDPOINTER;
        *stat = {};
        stat->type = STGTY_STREAM;
        stat->cbSize.QuadPart = static_cast<ULONGLONG>(m_item.size);
        stat->grfMode = STGM_READ;
        if (m_item.modifiedTime > 0)
            stat->mtime = toFileTime(m_item.modifiedTime);
        if (!(flags & STATFLAG_NONAME)) {
            const std::wstring name = m_item.relativePath.section(QLatin1Char('/'), -1).toStdWString();
            const size_t bytes = (name.size() + 1) * sizeof(wchar_t);
            stat->pwcsName = static_cast<LPOLESTR>(CoTaskMemAlloc(bytes));
            if (!stat->pwcsName)
                return E_OUTOFMEMORY;
            memcpy(stat->pwcsName, name.c_str(), bytes);
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Write(const void *, ULONG, ULONG *) override { return STG_E_ACCESSDENIED; }
    HRESULT STDMETHODCALLTYPE SetSize(ULARGE_INTEGER) override { return STG_E_ACCESSDENIED; }
    HRESULT STDMETHODCALLTYPE Commit(DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE Revert() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE LockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return STG_E_INVALIDFUNCTION; }
    HRESULT STDMETHODCALLTYPE UnlockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return STG_E_INVALIDFUNCTION; }
    HRESULT STDMETHODCALLTYPE Clone(IStream **) override { return E_NOTIMPL; }

private:
    ~RemoteStream() { m_source->close(m_stream); }

    // Gets the chunk at m_position, and asks for the one after it so that it
    // is on its way while this one is being written to disk.
    bool fetch()
    {
        try {
            std::future<SftpChunk> chunk;
            if (m_next.valid() && m_nextOffset == m_position)
                chunk = std::move(m_next);
            else
                chunk = m_source->read(m_stream, m_item.remotePath, m_position, kChunkBytes);
            m_chunk = chunk.get();
        } catch (const std::future_error &) {
            m_chunk = {}; // the session was closed
        }
        m_chunkOffset = m_position;
        if (!m_chunk.ok) {
            *m_failed = true;
            return false;
        }
        if (!m_chunk.atEnd) {
            m_nextOffset = m_chunkOffset + m_chunk.data.size();
            m_next = m_source->read(m_stream, m_item.remotePath, m_nextOffset, kChunkBytes);
        }
        return true;
    }

    std::atomic<ULONG> m_references{1};
    const std::shared_ptr<SftpFileSource> m_source;
    const SftpTreeItem m_item;
    const std::shared_ptr<std::atomic<bool>> m_failed;
    const quint64 m_stream;
    std::mutex m_mutex;
    qint64 m_position = 0;
    SftpChunk m_chunk;
    qint64 m_chunkOffset = 0;
    std::future<SftpChunk> m_next;
    qint64 m_nextOffset = -1;
};

// A stream that belongs to the multithreaded apartment, as seen from the GUI
// thread. Made here directly it would belong to the GUI thread instead, and
// every read by Explorer would have to wait for - and block - that thread.
// Handing this reference on to Explorer connects it to the real object.
// *failed is set if a read fails.
IStream *openStream(const std::shared_ptr<SftpFileSource> &source, const SftpTreeItem &item, const std::shared_ptr<std::atomic<bool>> &failed)
{
    // Keeps that apartment in being when no thread of ours is in it.
    static const HRESULT apartment = [] {
        CO_MTA_USAGE_COOKIE cookie;
        return CoIncrementMTAUsage(&cookie);
    }();
    if (FAILED(apartment))
        return nullptr;

    IStream *marshalled = nullptr;
    std::thread([&] {
        if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
            return;
        auto *stream = new RemoteStream(source, item, failed);
        if (FAILED(CoMarshalInterThreadInterfaceInStream(__uuidof(IStream), stream, &marshalled)))
            marshalled = nullptr;
        stream->Release();
        CoUninitialize();
    }).join();
    if (!marshalled)
        return nullptr;
    IStream *proxy = nullptr;
    if (FAILED(CoGetInterfaceAndReleaseStream(marshalled, __uuidof(IStream), reinterpret_cast<void **>(&proxy))))
        return nullptr;
    return proxy;
}

class DataObject final : public IDataObject, public IDataObjectAsyncCapability
{
public:
    DataObject(const std::shared_ptr<SftpFileSource> &source, const QStringList &remotePaths, const Report &report)
        : m_source(source)
        , m_report(report)
        , m_abandoned(std::make_shared<std::atomic<bool>>(false))
        , m_tree(source->tree(remotePaths, m_abandoned)) // right away: usually there before the drop
    {
        // Holds what others attach to a drag (the shell's drag image does).
        SHCreateDataObject(nullptr, 0, nullptr, nullptr, __uuidof(IDataObject), reinterpret_cast<void **>(&m_attached));
    }

    bool isValid() const { return m_attached != nullptr; }
    void setDragging(bool dragging) { m_dragging = dragging; }
    bool wasAsync() const { return m_wasAsync; }

    // ---- IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **object) override
    {
        if (!object)
            return E_POINTER;
        *object = nullptr;
        if (iid == __uuidof(IUnknown) || iid == __uuidof(IDataObject))
            *object = static_cast<IDataObject *>(this);
        else if (iid == __uuidof(IDataObjectAsyncCapability))
            *object = static_cast<IDataObjectAsyncCapability *>(this);
        else
            return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_references; }
    ULONG STDMETHODCALLTYPE Release() override
    {
        const ULONG left = --m_references;
        if (left == 0)
            delete this;
        return left;
    }

    // ---- IDataObject
    HRESULT STDMETHODCALLTYPE GetData(FORMATETC *format, STGMEDIUM *medium) override
    {
        if (!format || !medium)
            return E_INVALIDARG;
        if (format->cfFormat == preferredEffectFormat() && (format->tymed & TYMED_HGLOBAL)) {
            const DWORD effect = DROPEFFECT_COPY;
            return giveMemory(&effect, sizeof(effect), medium);
        }
        if (format->cfFormat == descriptorFormat())
            return (format->tymed & TYMED_HGLOBAL) ? giveDescriptor(medium) : DV_E_TYMED;
        if (format->cfFormat == contentsFormat())
            return (format->tymed & TYMED_ISTREAM) ? giveContents(format->lindex, medium) : DV_E_TYMED;
        return m_attached->GetData(format, medium);
    }
    HRESULT STDMETHODCALLTYPE GetDataHere(FORMATETC *, STGMEDIUM *) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE QueryGetData(FORMATETC *format) override
    {
        if (!format)
            return E_INVALIDARG;
        if (format->cfFormat == descriptorFormat() || format->cfFormat == preferredEffectFormat())
            return (format->tymed & TYMED_HGLOBAL) ? S_OK : DV_E_TYMED;
        if (format->cfFormat == contentsFormat())
            return (format->tymed & TYMED_ISTREAM) ? S_OK : DV_E_TYMED;
        return m_attached->QueryGetData(format);
    }
    HRESULT STDMETHODCALLTYPE GetCanonicalFormatEtc(FORMATETC *, FORMATETC *out) override
    {
        if (out)
            out->ptd = nullptr;
        return DATA_S_SAMEFORMATETC;
    }
    HRESULT STDMETHODCALLTYPE SetData(FORMATETC *format, STGMEDIUM *medium, BOOL release) override
    {
        return m_attached->SetData(format, medium, release);
    }
    HRESULT STDMETHODCALLTYPE EnumFormatEtc(DWORD direction, IEnumFORMATETC **result) override
    {
        if (!result)
            return E_POINTER;
        *result = nullptr;
        if (direction != DATADIR_GET)
            return E_NOTIMPL;
        std::vector<FORMATETC> formats = {
            {descriptorFormat(), nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL},
            {contentsFormat(), nullptr, DVASPECT_CONTENT, -1, TYMED_ISTREAM},
            {preferredEffectFormat(), nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL},
        };
        IEnumFORMATETC *attached = nullptr;
        if (SUCCEEDED(m_attached->EnumFormatEtc(DATADIR_GET, &attached)) && attached) {
            FORMATETC format;
            while (attached->Next(1, &format, nullptr) == S_OK)
                formats.push_back(format);
            attached->Release();
        }
        return SHCreateStdEnumFmtEtc(static_cast<UINT>(formats.size()), formats.data(), result);
    }
    HRESULT STDMETHODCALLTYPE DAdvise(FORMATETC *, DWORD, IAdviseSink *, DWORD *) override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE EnumDAdvise(IEnumSTATDATA **) override { return OLE_E_ADVISENOTSUPPORTED; }

    // ---- IDataObjectAsyncCapability: yes, copy in the background
    HRESULT STDMETHODCALLTYPE SetAsyncMode(BOOL) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE GetAsyncMode(BOOL *isAsync) override
    {
        if (!isAsync)
            return E_POINTER;
        *isAsync = TRUE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE StartOperation(IBindCtx *) override
    {
        m_copying = true;
        m_wasAsync = true;
        m_report(QStringLiteral("Windows is copying the files..."));
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE InOperation(BOOL *inOperation) override
    {
        if (!inOperation)
            return E_POINTER;
        *inOperation = m_copying;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE EndOperation(HRESULT result, IBindCtx *, DWORD effects) override
    {
        m_copying = false;
        reportEnd(SUCCEEDED(result) && effects != DROPEFFECT_NONE);
        return S_OK;
    }

    void reportEnd(bool copied)
    {
        const SftpTree *found = treeIfReady();
        if (!copied || m_readFailed->load()) {
            m_report(found && !found->ok ? QStringLiteral("Could not copy: %1").arg(found->error)
                                         : QStringLiteral("The copy was cancelled or did not finish"));
            return;
        }
        const int left = m_tooLong + (found ? found->skipped : 0);
        m_report(left == 0 ? QStringLiteral("Copied")
                           : QStringLiteral("Copied, but left out %1 (links to folders, special or unreadable items, names too long)").arg(left));
    }

private:
    ~DataObject()
    {
        *m_abandoned = true;
        if (m_attached)
            m_attached->Release();
    }

    static HRESULT giveMemory(const void *data, size_t size, STGMEDIUM *medium)
    {
        HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, size);
        if (!memory)
            return E_OUTOFMEMORY;
        void *to = GlobalLock(memory);
        memcpy(to, data, size);
        GlobalUnlock(memory);
        *medium = {};
        medium->tymed = TYMED_HGLOBAL;
        medium->hGlobal = memory;
        return S_OK;
    }

    const SftpTree *treeIfReady() const
    {
        if (m_tree.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return nullptr;
        try {
            return &m_tree.get();
        } catch (const std::future_error &) {
            return nullptr;
        }
    }

    // The files and folders, waiting for the server to list them if need be.
    bool waitForTree()
    {
        HANDLE never = nullptr;
        const ULONGLONG start = GetTickCount64();
        while (m_tree.wait_for(std::chrono::milliseconds(10)) != std::future_status::ready) {
            if (GetTickCount64() - start > kTreeTimeoutMs) {
                *m_abandoned = true;
                break;
            }
            if (m_dragging) {
                // Only COM's own messages: the mouse's belong to the drag loop.
                if (!never)
                    never = CreateEventW(nullptr, TRUE, FALSE, nullptr);
                DWORD index = 0;
                CoWaitForMultipleHandles(0, 10, 1, &never, &index);
            } else {
                QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
            }
        }
        if (never)
            CloseHandle(never);

        const SftpTree *found = treeIfReady();
        if (!found || !found->ok)
            return false;
        if (!m_itemsChosen) {
            m_itemsChosen = true;
            for (const SftpTreeItem &item : found->items) {
                if (item.relativePath.size() < MAX_PATH) // all a descriptor has room for
                    m_items.append(item);
                else
                    ++m_tooLong;
            }
        }
        return true;
    }

    HRESULT giveDescriptor(STGMEDIUM *medium)
    {
        if (!waitForTree())
            return E_FAIL;
        const auto count = static_cast<size_t>(m_items.size());
        std::vector<char> buffer(sizeof(FILEGROUPDESCRIPTORW) + count * sizeof(FILEDESCRIPTORW), 0);
        auto *group = reinterpret_cast<FILEGROUPDESCRIPTORW *>(buffer.data());
        group->cItems = static_cast<UINT>(count);
        for (size_t i = 0; i < count; ++i) {
            const SftpTreeItem &item = m_items.at(static_cast<qsizetype>(i));
            FILEDESCRIPTORW &file = group->fgd[i];
            file.dwFlags = static_cast<DWORD>(FD_ATTRIBUTES) | static_cast<DWORD>(FD_PROGRESSUI) | static_cast<DWORD>(FD_UNICODE);
            file.dwFileAttributes = item.isDirectory ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
            if (!item.isDirectory) {
                file.dwFlags |= static_cast<DWORD>(FD_FILESIZE);
                file.nFileSizeHigh = static_cast<DWORD>(static_cast<quint64>(item.size) >> 32);
                file.nFileSizeLow = static_cast<DWORD>(item.size & 0xFFFFFFFF);
            }
            if (item.modifiedTime > 0) {
                file.dwFlags |= static_cast<DWORD>(FD_WRITESTIME);
                file.ftLastWriteTime = toFileTime(item.modifiedTime);
            }
            QString name = item.relativePath;
            name.replace(QLatin1Char('/'), QLatin1Char('\\'));
            name.toWCharArray(file.cFileName); // fits, and the buffer is zeroed: see waitForTree()
        }
        return giveMemory(buffer.data(), buffer.size(), medium);
    }

    HRESULT giveContents(LONG index, STGMEDIUM *medium)
    {
        if (!waitForTree())
            return E_FAIL;
        if (index == -1 && m_items.size() == 1)
            index = 0;
        if (index < 0 || index >= m_items.size() || m_items.at(index).isDirectory)
            return DV_E_LINDEX;
        IStream *stream = openStream(m_source, m_items.at(index), m_readFailed);
        if (!stream)
            return E_FAIL;
        *medium = {};
        medium->tymed = TYMED_ISTREAM;
        medium->pstm = stream;
        return S_OK;
    }

    std::atomic<ULONG> m_references{1};
    const std::shared_ptr<SftpFileSource> m_source;
    const Report m_report;
    const std::shared_ptr<std::atomic<bool>> m_abandoned;
    const std::shared_ptr<std::atomic<bool>> m_readFailed = std::make_shared<std::atomic<bool>>(false);
    const std::shared_future<SftpTree> m_tree;
    QVector<SftpTreeItem> m_items; // what is offered: file number n is m_items[n]
    bool m_itemsChosen = false;
    int m_tooLong = 0;
    IDataObject *m_attached = nullptr;
    bool m_dragging = false;
    bool m_copying = false;
    bool m_wasAsync = false;
};

class DropSource final : public IDropSource
{
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **object) override
    {
        if (!object)
            return E_POINTER;
        *object = nullptr;
        if (iid != __uuidof(IUnknown) && iid != __uuidof(IDropSource))
            return E_NOINTERFACE;
        *object = static_cast<IDropSource *>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_references; }
    ULONG STDMETHODCALLTYPE Release() override
    {
        const ULONG left = --m_references;
        if (left == 0)
            delete this;
        return left;
    }
    HRESULT STDMETHODCALLTYPE QueryContinueDrag(BOOL escapePressed, DWORD keys) override
    {
        if (escapePressed || (keys & MK_RBUTTON))
            return DRAGDROP_S_CANCEL;
        return (keys & MK_LBUTTON) ? S_OK : DRAGDROP_S_DROP;
    }
    HRESULT STDMETHODCALLTYPE GiveFeedback(DWORD) override { return DRAGDROP_S_USEDEFAULTCURSORS; }

private:
    ~DropSource() = default;
    std::atomic<ULONG> m_references{1};
};

// The picture that follows the pointer, drawn by Windows over every window
// that takes part in drag and drop. Its top left corner is at the pointer.
void attachImage(IDataObject *data, const QPixmap &image)
{
    IDragSourceHelper *helper = nullptr;
    if (image.isNull()
        || FAILED(CoCreateInstance(CLSID_DragDropHelper, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IDragSourceHelper),
                                   reinterpret_cast<void **>(&helper))))
        return;
    SHDRAGIMAGE drag = {};
    drag.sizeDragImage = {image.width(), image.height()};
    drag.crColorKey = CLR_NONE;
    drag.hbmpDragImage = image.toImage().convertToFormat(QImage::Format_ARGB32_Premultiplied).toHBITMAP();
    if (drag.hbmpDragImage && FAILED(helper->InitializeFromBitmap(&drag, data)))
        DeleteObject(drag.hbmpDragImage); // otherwise it is the helper's now
    helper->Release();
}

DataObject *createObject(const std::shared_ptr<SftpFileSource> &source, const QStringList &remotePaths, const Report &report)
{
    auto *data = new DataObject(source, remotePaths, report);
    if (data->isValid())
        return data;
    data->Release();
    return nullptr;
}
} // namespace

IDataObject *SftpDragOut::createDataObject(const std::shared_ptr<SftpFileSource> &source, const QStringList &remotePaths, const Report &report)
{
    return createObject(source, remotePaths, report);
}

void SftpDragOut::exec(WId window, const std::shared_ptr<SftpFileSource> &source, const QStringList &remotePaths, const QPixmap &image,
                       const Report &report)
{
    DataObject *data = createObject(source, remotePaths, report);
    if (!data)
        return;
    attachImage(data, image);

    auto *dropSource = new DropSource;
    DWORD effect = DROPEFFECT_NONE;
    data->setDragging(true);
    const HRESULT result = DoDragDrop(data, dropSource, DROPEFFECT_COPY, &effect);
    data->setDragging(false);
    dropSource->Release();

    // The drag loop took the button's release; Qt still waits for it.
    PostMessageW(reinterpret_cast<HWND>(window), WM_LBUTTONUP, 0, MAKELPARAM(-1, -1));

    // A copy in the background reports by itself, see EndOperation().
    if (result == DRAGDROP_S_DROP && !data->wasAsync()) {
        if (effect == DROPEFFECT_NONE)
            report(QStringLiteral("Files can't be dropped there - use \"Download...\" instead"));
        else
            data->reportEnd(true);
    }
    data->Release();
}
