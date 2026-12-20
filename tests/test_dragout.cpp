// Dragging remote files out to Windows Explorer (SftpDragOut): the real
// drop target of a real folder copies files that a made-up remote host
// "has". Windows only.
//
// The shell shows its own progress and error windows while it copies, so
// the test runs itself again on a desktop of its own, which is never on
// screen.
#include <windows.h>

#include <ole2.h>
#include <shldisp.h>
#include <shlobj.h>
#include <shlwapi.h>

#include <cstdio>
#include <thread>

#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QMap>
#include <QMouseEvent>
#include <QPixmap>
#include <QProcess>
#include <QStandardPaths>
#include <QTest>
#include <QTimer>
#include <QWidget>

#include "ui/SftpDragOut.h"

namespace
{
constexpr qint64 kModified = 1700000000;

// A remote host in memory, about as slow as a real one.
class FakeSource : public SftpFileSource
{
public:
    QVector<SftpTreeItem> items;
    QMap<QString, QByteArray> contents; // by remote path
    QString brokenPath;                 // reading it fails after the first chunk
    int treeDelayMs = 0;
    bool treeFails = false;

    std::atomic<int> reads{0};
    std::atomic<int> readsFromGui{0};
    std::atomic<int> closed{0};
    std::shared_ptr<std::atomic<bool>> abandoned;
    const std::thread::id gui = std::this_thread::get_id();

    void addFile(const QString &path, const QByteArray &data)
    {
        items.append({QStringLiteral("/remote/") + path, path, false, data.size(), kModified});
        contents.insert(QStringLiteral("/remote/") + path, data);
    }
    void addFolder(const QString &path) { items.append({QStringLiteral("/remote/") + path, path, true, 0, kModified}); }

    std::shared_future<SftpTree> tree(const QStringList &, std::shared_ptr<std::atomic<bool>> flag) override
    {
        abandoned = flag;
        SftpTree tree;
        tree.ok = !treeFails;
        tree.items = items;
        if (treeFails)
            tree.error = QStringLiteral("permission denied");
        return std::async(std::launch::async, [tree, delay = treeDelayMs] {
                   Sleep(static_cast<DWORD>(delay));
                   return tree;
               }).share();
    }
    std::future<SftpChunk> read(quint64, const QString &path, qint64 offset, int maxBytes) override
    {
        ++reads;
        if (std::this_thread::get_id() == gui)
            ++readsFromGui;
        return std::async(std::launch::async, [this, path, offset, maxBytes] {
            Sleep(20);
            SftpChunk chunk;
            if (path == brokenPath && offset > 0)
                return chunk;
            const QByteArray all = contents.value(path);
            chunk.ok = true;
            chunk.data = all.mid(offset, maxBytes);
            chunk.atEnd = offset + chunk.data.size() >= all.size();
            return chunk;
        });
    }
    void close(quint64) override { ++closed; }
};

QByteArray pattern(int size)
{
    QByteArray data(size, Qt::Uninitialized);
    quint32 x = 12345;
    for (int i = 0; i < size; ++i) {
        x = x * 1664525u + 1013904223u;
        data[i] = static_cast<char>(x >> 24);
    }
    return data;
}

QByteArray contentOf(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("<cannot open>");
}

// Answers what the shell asks on this desktop (an error while copying) by
// closing it, like pressing Esc.
int closeDialogs()
{
    int count = 0;
    EnumDesktopWindows(
        GetThreadDesktop(GetCurrentThreadId()),
        [](HWND window, LPARAM counter) -> BOOL {
            wchar_t name[64] = {};
            GetClassNameW(window, name, 64);
            if (IsWindowVisible(window) && (QString::fromWCharArray(name) == QLatin1String("#32770") || QString::fromWCharArray(name) == QLatin1String("OperationStatusWindow"))) {
                PostMessageW(window, WM_CLOSE, 0, 0);
                ++*reinterpret_cast<int *>(counter);
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&count));
    return count;
}
} // namespace

// Starts a drag when the mouse is moved with the button down.
class DragWindow : public QWidget
{
public:
    std::function<void()> drag;
    std::atomic<bool> dragging{false};
    int releases = 0;

protected:
    void mousePressEvent(QMouseEvent *) override {}
    void mouseReleaseEvent(QMouseEvent *) override { ++releases; }
    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (!(event->buttons() & Qt::LeftButton) || !drag)
            return;
        const auto once = std::exchange(drag, nullptr);
        dragging = true;
        once();
        dragging = false;
    }
};

class TestDragOut : public QObject
{
    Q_OBJECT

public:
    explicit TestDragOut(const QString &work) : m_work(work) {}

private:
    QString m_work;
    QStringList m_reports;
    int m_worstGapMs = 0;
    DWORD m_effect = 0;

    QString emptyFolder(const QString &name)
    {
        QDir dir(m_work + QLatin1Char('/') + name);
        dir.removeRecursively();
        QDir().mkpath(dir.path());
        return dir.path();
    }

    // Hovers and drops on `folder` as Explorer sees it, then waits for a
    // final word. False if there was none.
    bool drop(const std::shared_ptr<FakeSource> &source, const QString &folder, bool answerDialogs = false)
    {
        m_reports.clear();
        IDataObject *data = SftpDragOut::createDataObject(source, {QStringLiteral("/remote")}, [this](const QString &text) { m_reports << text; });
        if (!data)
            return false;

        IShellItem *item = nullptr;
        IDropTarget *target = nullptr;
        SHCreateItemFromParsingName(reinterpret_cast<const wchar_t *>(QDir::toNativeSeparators(folder).utf16()), nullptr, IID_PPV_ARGS(&item));
        if (item)
            item->BindToHandler(nullptr, BHID_SFUIObject, IID_PPV_ARGS(&target));
        if (!target)
            return false;

        // The window must stay alive while Explorer copies.
        QElapsedTimer sinceTick;
        m_worstGapMs = 0;
        QTimer ticker;
        ticker.setInterval(10);
        connect(&ticker, &QTimer::timeout, this, [&] { m_worstGapMs = qMax(m_worstGapMs, static_cast<int>(sinceTick.restart())); });

        m_effect = DROPEFFECT_COPY;
        target->DragEnter(data, MK_LBUTTON, {10, 10}, &m_effect);
        const DWORD offered = m_effect;
        m_effect = DROPEFFECT_COPY;
        target->DragOver(MK_LBUTTON, {10, 10}, &m_effect);
        m_effect = DROPEFFECT_COPY;
        sinceTick.start();
        ticker.start();
        const HRESULT result = target->Drop(data, 0, {10, 10}, &m_effect);
        qInfo("offered effect %lu, drop 0x%08lx, effect %lu, %d ms", offered, static_cast<unsigned long>(result), m_effect,
              static_cast<int>(sinceTick.elapsed()));
        data->Release();
        target->Release();
        item->Release();

        auto finished = [this] { return !m_reports.isEmpty() && !m_reports.last().startsWith(QLatin1String("Windows is copying")); };
        QElapsedTimer waiting;
        waiting.start();
        while (!finished() && waiting.elapsed() < 30000) {
            QTest::qWait(20);
            if (answerDialogs)
                closeDialogs();
        }
        qInfo().noquote() << "reports:" << m_reports << "worst gap" << m_worstGapMs << "ms, reads" << source->reads.load();
        return finished();
    }

private slots:
    void copiesFilesAndFolders()
    {
        auto source = std::make_shared<FakeSource>();
        const QByteArray big = pattern(5 * 1024 * 1024 + 123);
        source->addFile(QStringLiteral("a.txt"), "hello\n");
        source->addFile(QStringLiteral("empty.bin"), {});
        source->addFile(QStringLiteral("big.bin"), big);
        source->addFile(QStringLiteral("chunk.bin"), pattern(256 * 1024));
        source->addFile(QString::fromUtf8("città è.txt"), "accents");
        source->addFolder(QStringLiteral("folder"));
        source->addFolder(QStringLiteral("folder/sub"));
        source->addFile(QStringLiteral("folder/sub/nested.txt"), "nested");
        source->addFolder(QStringLiteral("folder/nothing"));

        const QString to = emptyFolder(QStringLiteral("copy"));
        QVERIFY(drop(source, to));
        QCOMPARE(m_reports.last(), QStringLiteral("Copied"));
        QCOMPARE(contentOf(to + QStringLiteral("/a.txt")), QByteArray("hello\n"));
        QVERIFY(QFile::exists(to + QStringLiteral("/empty.bin")));
        QCOMPARE(contentOf(to + QStringLiteral("/empty.bin")), QByteArray());
        QVERIFY(contentOf(to + QStringLiteral("/big.bin")) == big);
        QVERIFY(contentOf(to + QStringLiteral("/chunk.bin")) == pattern(256 * 1024));
        QCOMPARE(contentOf(to + QString::fromUtf8("/città è.txt")), QByteArray("accents"));
        QCOMPARE(contentOf(to + QStringLiteral("/folder/sub/nested.txt")), QByteArray("nested"));
        QVERIFY(QFileInfo(to + QStringLiteral("/folder/nothing")).isDir());
        QCOMPARE(QFileInfo(to + QStringLiteral("/a.txt")).lastModified().toSecsSinceEpoch(), kModified);

        QCOMPARE(source->readsFromGui.load(), 0);
        QVERIFY2(m_worstGapMs < 500, qPrintable(QStringLiteral("the window froze for %1 ms").arg(m_worstGapMs)));
        QTRY_COMPARE(source->closed.load(), 6); // no remote file left open
        QTRY_VERIFY(source->abandoned->load()); // nothing holds the data any more
    }

    // Explorer is another program: there every call comes in from outside.
    void copiesToAnotherProcess()
    {
        auto source = std::make_shared<FakeSource>();
        const QByteArray big = pattern(20 * 1024 * 1024 + 7);
        source->addFolder(QStringLiteral("dir"));
        source->addFile(QStringLiteral("dir/big.bin"), big);
        source->addFile(QStringLiteral("b.txt"), "other");
        const QString to = emptyFolder(QStringLiteral("other"));

        m_reports.clear();
        IDataObject *data = SftpDragOut::createDataObject(source, {QStringLiteral("/remote")}, [this](const QString &text) { m_reports << text; });
        QVERIFY(data);
        IStream *memory = SHCreateMemStream(nullptr, 0);
        QCOMPARE(CoMarshalInterface(memory, IID_IDataObject, data, MSHCTX_LOCAL, nullptr, MSHLFLAGS_NORMAL), S_OK);
        QByteArray reference(4096, 0);
        ULONG size = 0;
        memory->Seek({}, STREAM_SEEK_SET, nullptr);
        memory->Read(reference.data(), 4096, &size);
        reference.truncate(size);
        memory->Release();
        data->Release();

        QElapsedTimer sinceTick;
        sinceTick.start();
        m_worstGapMs = 0;
        QTimer ticker;
        connect(&ticker, &QTimer::timeout, this, [&] { m_worstGapMs = qMax(m_worstGapMs, static_cast<int>(sinceTick.restart())); });
        ticker.start(10);
        QProcess other;
        other.start(QCoreApplication::applicationFilePath(), {QStringLiteral("--drop"), QString::fromLatin1(reference.toHex()), to});
        QTRY_VERIFY_WITH_TIMEOUT(other.state() == QProcess::NotRunning, 60000);
        qInfo().noquote() << "reports:" << m_reports << "worst gap" << m_worstGapMs << "ms";
        QCOMPARE(other.exitCode(), 0);
        QTRY_COMPARE(m_reports.isEmpty() ? QString() : m_reports.last(), QStringLiteral("Copied"));
        QVERIFY(contentOf(to + QStringLiteral("/dir/big.bin")) == big);
        QCOMPARE(contentOf(to + QStringLiteral("/b.txt")), QByteArray("other"));
        QCOMPARE(source->readsFromGui.load(), 0);
        QVERIFY(m_worstGapMs < 500);
        QTRY_VERIFY(source->abandoned->load());
    }

    // The drag loop itself, over nothing that takes files. There is no mouse
    // on this desktop: the loop's own window is told that the button went up.
    void dragLoopEnds()
    {
        auto source = std::make_shared<FakeSource>();
        source->addFile(QStringLiteral("a.txt"), "a");
        m_reports.clear();
        QPixmap image(120, 30);
        image.fill(QColor(0, 0, 255, 128));
        DragWindow window;
        window.drag = [&] {
            SftpDragOut::exec(window.winId(), source, {QStringLiteral("/remote/a.txt")}, image, [this](const QString &text) { m_reports << text; });
        };
        window.resize(200, 100);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));

        // Messages to this one window, no real mouse is moved.
        const HWND handle = reinterpret_cast<HWND>(window.winId());
        std::atomic<bool> over{false};
        std::thread release([&] { // not a timer: the drag loop need not run those
            while (!over && !window.dragging)
                Sleep(10);
            Sleep(500); // the loop is running by now
            // Just this: anything after what ends the loop would reach Qt, and
            // hide that this doesn't.
            PostMessageW(handle, WM_LBUTTONUP, 0, MAKELPARAM(60, 50));
        });
        PostMessageW(handle, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(50, 50));
        PostMessageW(handle, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(60, 50));
        for (int i = 0; i < 100 && m_reports.isEmpty(); ++i)
            QTest::qWait(50);
        QTest::qWait(200);
        over = true;
        release.join();
        qInfo().noquote() << "reports:" << m_reports;
        QCOMPARE(m_reports.size(), 1);
        QVERIFY(m_reports.first().contains(QStringLiteral("can't be dropped there")));
        // Windows kept the release for itself; Qt must have got one all the same.
        QCOMPARE(window.releases, 1);
        QCOMPARE(QGuiApplication::mouseButtons(), Qt::NoButton);
        QCOMPARE(source->reads.load(), 0);
        QVERIFY(source->abandoned->load());
    }

    void dropBeforeTheListIsThere()
    {
        auto source = std::make_shared<FakeSource>();
        source->treeDelayMs = 1500;
        source->addFile(QStringLiteral("late.txt"), "late");
        const QString to = emptyFolder(QStringLiteral("late"));
        QVERIFY(drop(source, to));
        QCOMPARE(contentOf(to + QStringLiteral("/late.txt")), QByteArray("late"));
    }

    void brokenConnection()
    {
        auto source = std::make_shared<FakeSource>();
        source->addFile(QStringLiteral("cut.bin"), pattern(2 * 1024 * 1024));
        source->brokenPath = QStringLiteral("/remote/cut.bin");
        const QString to = emptyFolder(QStringLiteral("broken"));
        QVERIFY(drop(source, to, true));
        QVERIFY(m_reports.last().contains(QStringLiteral("did not finish")));
        QVERIFY(!QFile::exists(to + QStringLiteral("/cut.bin"))); // no half file
    }

    void listingRefused()
    {
        auto source = std::make_shared<FakeSource>();
        source->treeFails = true;
        const QString to = emptyFolder(QStringLiteral("refused"));
        drop(source, to, true);
        QVERIFY(QDir(to).isEmpty());
        QVERIFY(m_reports.isEmpty() || m_reports.last().contains(QStringLiteral("permission denied")));
    }
};

// The other process of copiesToAnotherProcess(): takes the data as Explorer
// would and stays until it is copied.
static int dropHere(const QByteArray &reference, const QString &folder)
{
    IStream *memory = SHCreateMemStream(reinterpret_cast<const BYTE *>(reference.constData()), static_cast<UINT>(reference.size()));
    IDataObject *data = nullptr;
    IShellItem *item = nullptr;
    IDropTarget *target = nullptr;
    IDataObjectAsyncCapability *async = nullptr;
    if (FAILED(CoUnmarshalInterface(memory, IID_PPV_ARGS(&data))))
        return 2;
    memory->Release();
    SHCreateItemFromParsingName(reinterpret_cast<const wchar_t *>(QDir::toNativeSeparators(folder).utf16()), nullptr, IID_PPV_ARGS(&item));
    if (!item || FAILED(item->BindToHandler(nullptr, BHID_SFUIObject, IID_PPV_ARGS(&target))))
        return 3;
    if (FAILED(data->QueryInterface(IID_PPV_ARGS(&async))))
        return 4;
    DWORD effect = DROPEFFECT_COPY;
    target->DragEnter(data, MK_LBUTTON, {10, 10}, &effect);
    effect = DROPEFFECT_COPY;
    if (FAILED(target->Drop(data, 0, {10, 10}, &effect)) || effect != DROPEFFECT_COPY)
        return 5;
    BOOL busy = TRUE;
    for (int i = 0; i < 3000 && busy; ++i) {
        QTest::qWait(20);
        async->InOperation(&busy);
    }
    async->Release();
    target->Release();
    item->Release();
    data->Release();
    return busy ? 6 : 0;
}

// The same program, on a desktop nobody sees.
static int runHidden()
{
    const std::wstring name = L"lvdterm-test-" + std::to_wstring(GetCurrentProcessId());
    HDESK desktop = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!desktop) {
        fprintf(stderr, "no desktop of its own: error %lu\n", GetLastError());
        return 1;
    }
    std::wstring command = std::wstring(GetCommandLineW()) + L" --hidden";
    STARTUPINFOW startup = {};
    startup.cb = sizeof(startup);
    startup.lpDesktop = const_cast<wchar_t *>(name.c_str());
    PROCESS_INFORMATION process = {};
    DWORD code = 1;
    if (CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process)) {
        if (WaitForSingleObject(process.hProcess, 90000) == WAIT_TIMEOUT)
            TerminateProcess(process.hProcess, 1);
        GetExitCodeProcess(process.hProcess, &code);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }
    CloseDesktop(desktop);
    return static_cast<int>(code);
}

int main(int argc, char **argv)
{
    if (argc == 4 && QByteArray(argv[1]) == "--drop") {
        QApplication app(argc, argv);
        if (FAILED(OleInitialize(nullptr)))
            return 1;
        const int result = dropHere(QByteArray::fromHex(argv[2]), app.arguments().at(3));
        OleUninitialize();
        return result;
    }
    if (argc < 3 || QByteArray(argv[argc - 1]) != "--hidden") {
        const QString log = QString::fromLocal8Bit(argv[1]) + QStringLiteral("/log.txt");
        QFile::remove(log);
        const int result = runHidden();
        printf("%s\n", contentOf(log).constData());
        return QFile::exists(log) ? result : 1; // no log: it never ran
    }

    qputenv("QT_QPA_PLATFORM", "windows"); // real windows: nobody sees this desktop
    QApplication app(argc, argv);
    QStandardPaths::setTestModeEnabled(true);
    if (FAILED(OleInitialize(nullptr)))
        return 1;
    const QString work = QDir(QString::fromLocal8Bit(argv[1])).absolutePath();
    QDir().mkpath(work);
    int result = 0;
    {
        TestDragOut test(work);
        // To a file: a process on another desktop doesn't always get a usable
        // standard output. runHidden() prints it.
        result = QTest::qExec(&test, {app.arguments().first(), QStringLiteral("-o"), work + QStringLiteral("/log.txt,txt")});
    }
    OleUninitialize();
    return result;
}

#include "test_dragout.moc"
