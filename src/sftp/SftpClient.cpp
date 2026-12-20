#include "SftpClient.h"

#include <algorithm>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTimer>

#include "transports/ssh/SshConnectHelper.h"

namespace
{
QString joinPath(const QString &dir, const QString &name)
{
    return dir.endsWith(QLatin1Char('/')) ? dir + name : dir + QLatin1Char('/') + name;
}

// Bound on one blocking libssh2 call once connected: one chunk of a transfer,
// not a whole transfer.
constexpr long kOperationTimeoutMs = 60000;
// How long closing may wait on a connection that is probably already dead.
constexpr long kCloseTimeoutMs = 5000;
constexpr int kIdleCheckIntervalMs = 30000;
// How long an SFTP reply may take to start arriving. libssh2's default is 60 s,
// which a dead session would have to sit through on top of the check interval.
constexpr long kReplyTimeoutSeconds = 30;

// More than anyone means to drag; each is a line in what Windows is handed.
constexpr int kMaxTreeItems = 50000;

QString sftpErrorString(unsigned long code)
{
    switch (code) {
    case LIBSSH2_FX_OK:
        return QStringLiteral("OK");
    case LIBSSH2_FX_EOF:
        return QStringLiteral("end of file");
    case LIBSSH2_FX_NO_SUCH_FILE:
        return QStringLiteral("no such file");
    case LIBSSH2_FX_PERMISSION_DENIED:
        return QStringLiteral("permission denied");
    case LIBSSH2_FX_NO_SUCH_PATH:
        return QStringLiteral("no such path");
    case LIBSSH2_FX_FILE_ALREADY_EXISTS:
        return QStringLiteral("file already exists");
    case LIBSSH2_FX_DIR_NOT_EMPTY:
        return QStringLiteral("directory not empty");
    case LIBSSH2_FX_NOT_A_DIRECTORY:
        return QStringLiteral("not a directory");
    case LIBSSH2_FX_NO_SPACE_ON_FILESYSTEM:
        return QStringLiteral("no space left on device");
    default:
        return QStringLiteral("SFTP error %1").arg(code);
    }
}
} // namespace

SftpClient::SftpClient(SshConnectionSettings settings, QObject *hostKeyPromptTarget)
    : m_settings(std::move(settings))
    , m_hostKeyPromptTarget(hostKeyPromptTarget)
    , m_fileSource(std::make_shared<SftpClientFileSource>(this))
{
    // Needed for directoryListed(QString, QVector<SftpEntry>) to cross
    // the GUI/worker thread boundary via a queued connection.
    qRegisterMetaType<QVector<SftpEntry>>("QVector<SftpEntry>");

    connect(this, &SftpClient::operationFailed, this, &SftpClient::onOperationFailed);
}

SftpClient::~SftpClient()
{
    m_fileSource->clientGone();
    teardown();
}

void SftpClient::connectToHost()
{
    QString error;

    m_socket = SshConnectHelper::connectSocket(m_settings.host, m_settings.port, &error);
    if (m_socket == LIBSSH2_INVALID_SOCKET) {
        emit connectFailed(error, true);
        return;
    }

    m_session = libssh2_session_init();
    if (!m_session) {
        emit connectFailed(QStringLiteral("Could not allocate SSH session"), true);
        teardown();
        return;
    }

    if (!SshConnectHelper::handshakeAndVerifyHostKey(m_session, m_socket, m_settings.host, m_settings.port, m_hostKeyPromptTarget, &error)) {
        // A network failure is worth retrying; a rejected key isn't. The
        // handshake's own errors are the ones with a libssh2 error set.
        emit connectFailed(error, SshConnectHelper::isConnectionError(m_session));
        teardown();
        return;
    }

    if (!SshConnectHelper::authenticate(m_session, m_settings, &error, m_hostKeyPromptTarget)) {
        emit connectFailed(error, SshConnectHelper::isConnectionError(m_session));
        teardown();
        return;
    }

    // connectSocket() leaves a bounded 15s SO_RCVTIMEO/SO_SNDTIMEO on the
    // socket purely so the connect/handshake/auth sequence above can't
    // hang forever - this class never switches its session to
    // non-blocking (see the class comment), so every libssh2_sftp_write/
    // read() call for the rest of this connection is a genuinely
    // blocking send()/recv() on this same socket. Leaving that 15s bound
    // in place would spuriously fail any transfer with a single chunk
    // slower than that (a large file over a slow link, or just a normal
    // stall) - a real bug, not a theoretical one, and the actual cause
    // of a real "upload fails" report: the timeout aborts the transfer,
    // and since it's a socket/session-level error rather than an SFTP
    // protocol status, lastSftpError() (which only sees the latter) had
    // nothing real to report and showed a bogus "OK" instead.
    SshConnectHelper::clearSocketTimeouts(m_socket);

    m_sftp = libssh2_sftp_init(m_session);
    if (!m_sftp) {
        emit connectFailed(QStringLiteral("Could not start SFTP subsystem"), SshConnectHelper::isConnectionError(m_session));
        teardown();
        return;
    }

    // "." resolves to the connecting user's default/home directory on
    // essentially every real SFTP server; realpath() turns that into an
    // absolute path we can build child paths on top of.
    char realPathBuf[1024];
    const int len = libssh2_sftp_realpath(m_sftp, ".", realPathBuf, sizeof(realPathBuf));
    const QString homePath = len > 0 ? QString::fromUtf8(realPathBuf, len) : QStringLiteral("/");

    libssh2_session_set_timeout(m_session, kOperationTimeoutMs);
    libssh2_session_set_read_timeout(m_session, kReplyTimeoutSeconds);

    m_idleCheck = new QTimer(this);
    connect(m_idleCheck, &QTimer::timeout, this, &SftpClient::checkConnection);
    m_idleCheck->start(kIdleCheckIntervalMs);

    emit connected(homePath);
}

void SftpClient::checkConnection()
{
    if (!m_sftp)
        return;

    char path[1024];
    if (libssh2_sftp_realpath(m_sftp, ".", path, sizeof(path)) < 0)
        onOperationFailed();
}

void SftpClient::onOperationFailed()
{
    if (m_session && SshConnectHelper::isConnectionError(m_session)) {
        teardown();
        emit disconnected();
    }
}

void SftpClient::disconnectFromHost()
{
    teardown();
    emit disconnected();
}

QString SftpClient::lastSftpError() const
{
    if (!m_session)
        return QStringLiteral("not connected");

    // A negative return from an SFTP call means one of two different
    // things, and only one of libssh2's two "last error" APIs reflects
    // whichever actually happened: an explicit SFTP-protocol status from
    // the server (libssh2_sftp_last_error() - e.g. permission denied, no
    // such file), or a lower-level session/socket failure (libssh2_
    // session_last_error() - e.g. a socket timeout, connection reset).
    // Calling the SFTP-specific one unconditionally, as this used to,
    // left it reporting whatever the last *successful* SFTP status
    // happened to be (plain "OK") for any failure that wasn't actually
    // an SFTP-protocol rejection - a real, misleading bug, not just a
    // hypothetical one (see SftpClient::connectToHost()'s
    // clearSocketTimeouts() call for the specific case that surfaced
    // this).
    if (libssh2_session_last_errno(m_session) == LIBSSH2_ERROR_SFTP_PROTOCOL && m_sftp)
        return sftpErrorString(libssh2_sftp_last_error(m_sftp));

    char *errmsg = nullptr;
    libssh2_session_last_error(m_session, &errmsg, nullptr, 0);
    return errmsg ? QString::fromUtf8(errmsg) : QStringLiteral("unknown error");
}

void SftpClient::listDirectory(const QString &path)
{
    if (!m_sftp) {
        emit operationFailed(QStringLiteral("list"), path, QStringLiteral("Not connected"));
        return;
    }

    LIBSSH2_SFTP_HANDLE *handle = libssh2_sftp_opendir(m_sftp, path.toUtf8().constData());
    if (!handle) {
        emit operationFailed(QStringLiteral("list"), path, lastSftpError());
        return;
    }

    QVector<SftpEntry> entries;
    char nameBuf[512];
    LIBSSH2_SFTP_ATTRIBUTES attrs;

    int rc;
    while ((rc = libssh2_sftp_readdir(handle, nameBuf, sizeof(nameBuf), &attrs)) > 0) {
        const QString name = QString::fromUtf8(nameBuf, rc);
        if (name == QStringLiteral(".") || name == QStringLiteral(".."))
            continue;

        SftpEntry entry;
        entry.name = name;
        entry.isDirectory = (attrs.flags & LIBSSH2_SFTP_ATTR_PERMISSIONS) && LIBSSH2_SFTP_S_ISDIR(attrs.permissions);
        entry.size = (attrs.flags & LIBSSH2_SFTP_ATTR_SIZE) ? static_cast<qint64>(attrs.filesize) : 0;
        entry.permissions = (attrs.flags & LIBSSH2_SFTP_ATTR_PERMISSIONS) ? attrs.permissions : 0;
        entry.modifiedTime = (attrs.flags & LIBSSH2_SFTP_ATTR_ACMODTIME) ? static_cast<qint64>(attrs.mtime) : 0;
        entries.append(entry);
    }
    const bool connectionLost = rc < 0 && SshConnectHelper::isConnectionError(m_session);
    libssh2_sftp_closedir(handle);
    if (connectionLost) {
        emit operationFailed(QStringLiteral("list"), path, QStringLiteral("Connection lost"));
        return;
    }

    std::sort(entries.begin(), entries.end(), [](const SftpEntry &a, const SftpEntry &b) {
        if (a.isDirectory != b.isDirectory)
            return a.isDirectory;
        return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
    });

    emit directoryListed(path, entries);
}

bool SftpClient::cancelled(QString *errorMessage) const
{
    if (!m_cancel)
        return false;
    *errorMessage = QStringLiteral("Cancelled");
    return true;
}

bool SftpClient::downloadFileInternal(const QString &remotePath, const QString &localPath, QString *errorMessage)
{
    if (cancelled(errorMessage)) {
        emit transferFinished(remotePath, false);
        return false;
    }

    LIBSSH2_SFTP_HANDLE *handle = libssh2_sftp_open(m_sftp, remotePath.toUtf8().constData(), LIBSSH2_FXF_READ, 0);
    if (!handle) {
        *errorMessage = lastSftpError();
        emit transferFinished(remotePath, false);
        return false;
    }

    LIBSSH2_SFTP_ATTRIBUTES attrs;
    libssh2_sftp_fstat(handle, &attrs);
    const qint64 totalSize = (attrs.flags & LIBSSH2_SFTP_ATTR_SIZE) ? static_cast<qint64>(attrs.filesize) : -1;

    QFile localFile(localPath);
    if (!localFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        libssh2_sftp_close(handle);
        *errorMessage = QStringLiteral("Could not create local file: %1").arg(localPath);
        emit transferFinished(remotePath, false);
        return false;
    }

    emit transferStarted(remotePath, totalSize);

    char buffer[65536];
    qint64 done = 0;
    bool ok = true;
    ssize_t n;
    while ((n = libssh2_sftp_read(handle, buffer, sizeof(buffer))) > 0) {
        if (cancelled(errorMessage)) {
            ok = false;
            break;
        }
        if (localFile.write(buffer, n) != n) {
            *errorMessage = QStringLiteral("Could not write local file: %1").arg(localFile.errorString());
            ok = false;
            break;
        }
        done += n;
        emit transferProgress(remotePath, done, totalSize);
    }
    if (n < 0) {
        *errorMessage = lastSftpError();
        ok = false;
    }

    localFile.close();
    libssh2_sftp_close(handle);

    if (!ok)
        QFile::remove(localPath); // don't leave a truncated/partial file behind

    emit transferFinished(remotePath, ok);
    return ok;
}

void SftpClient::downloadFile(const QString &remotePath, const QString &localPath)
{
    if (!m_sftp) {
        emit transferFinished(remotePath, false);
        emit operationFailed(QStringLiteral("download"), remotePath, QStringLiteral("Not connected"));
        return;
    }

    QString error;
    if (!downloadFileInternal(remotePath, localPath, &error)) {
        emit operationFailed(QStringLiteral("download"), remotePath, error);
        return;
    }

    emit operationSucceeded(QStringLiteral("download"), remotePath);
}

bool SftpClient::uploadFileInternal(const QString &localPath, const QString &remotePath, QString *errorMessage)
{
    if (cancelled(errorMessage)) {
        emit transferFinished(remotePath, false);
        return false;
    }

    QFile localFile(localPath);
    if (!localFile.open(QIODevice::ReadOnly)) {
        *errorMessage = QStringLiteral("Could not open local file: %1").arg(localPath);
        emit transferFinished(remotePath, false);
        return false;
    }

    const qint64 totalSize = localFile.size();

    LIBSSH2_SFTP_HANDLE *handle = libssh2_sftp_open(m_sftp, remotePath.toUtf8().constData(),
                                                     LIBSSH2_FXF_WRITE | LIBSSH2_FXF_CREAT | LIBSSH2_FXF_TRUNC, 0644);
    if (!handle) {
        *errorMessage = lastSftpError();
        emit transferFinished(remotePath, false);
        return false;
    }

    emit transferStarted(remotePath, totalSize);

    char buffer[65536];
    qint64 done = 0;
    bool ok = true;
    while (!localFile.atEnd()) {
        if (cancelled(errorMessage)) {
            ok = false;
            break;
        }
        const qint64 n = localFile.read(buffer, sizeof(buffer));
        if (n < 0) {
            *errorMessage = QStringLiteral("Could not read local file: %1").arg(localFile.errorString());
            ok = false;
            break;
        }

        qint64 written = 0;
        while (written < n) {
            const ssize_t w = libssh2_sftp_write(handle, buffer + written, static_cast<size_t>(n - written));
            if (w < 0) {
                ok = false;
                break;
            }
            written += w;
        }
        if (!ok)
            break;

        done += n;
        emit transferProgress(remotePath, done, totalSize);
    }

    // Only ask libssh2 for the reason if nothing more specific was
    // already recorded above - the local QFile::read() failure case sets
    // its own message, and libssh2_sftp_last_error() would otherwise
    // report whatever the last *successful* SFTP call left behind (a
    // bogus "OK" - see the local-read branch above), not the real cause.
    if (!ok && errorMessage->isEmpty())
        *errorMessage = lastSftpError();

    libssh2_sftp_close(handle);

    if (!ok)
        libssh2_sftp_unlink(m_sftp, remotePath.toUtf8().constData()); // don't leave a partial file behind

    emit transferFinished(remotePath, ok);
    return ok;
}

void SftpClient::uploadFile(const QString &localPath, const QString &remotePath)
{
    if (!m_sftp) {
        emit transferFinished(remotePath, false);
        emit operationFailed(QStringLiteral("upload"), remotePath, QStringLiteral("Not connected"));
        return;
    }

    QString error;
    if (!uploadFileInternal(localPath, remotePath, &error)) {
        emit operationFailed(QStringLiteral("upload"), remotePath, error);
        return;
    }

    emit operationSucceeded(QStringLiteral("upload"), remotePath);
}

bool SftpClient::downloadDirectoryRecursive(const QString &remotePath, const QString &localPath, QString *errorMessage)
{
    if (!QDir().mkpath(localPath)) {
        *errorMessage = QStringLiteral("Could not create local directory: %1").arg(localPath);
        return false;
    }

    LIBSSH2_SFTP_HANDLE *handle = libssh2_sftp_opendir(m_sftp, remotePath.toUtf8().constData());
    if (!handle) {
        *errorMessage = lastSftpError();
        return false;
    }

    struct Child
    {
        QString name;
        bool isDirectory;
    };
    QVector<Child> children;
    char nameBuf[512];
    LIBSSH2_SFTP_ATTRIBUTES attrs;
    int rc;
    while ((rc = libssh2_sftp_readdir(handle, nameBuf, sizeof(nameBuf), &attrs)) > 0) {
        const QString name = QString::fromUtf8(nameBuf, rc);
        if (name == QStringLiteral(".") || name == QStringLiteral(".."))
            continue;
        const bool isDir = (attrs.flags & LIBSSH2_SFTP_ATTR_PERMISSIONS) && LIBSSH2_SFTP_S_ISDIR(attrs.permissions);
        children.append({name, isDir});
    }
    libssh2_sftp_closedir(handle);

    SftpLocalNames localNames;
    for (const Child &child : children) {
        const QString childRemote = joinPath(remotePath, child.name);
        const QString childLocal = localPath + QLatin1Char('/') + localNames.add(child.name);
        const bool ok = child.isDirectory ? downloadDirectoryRecursive(childRemote, childLocal, errorMessage)
                                           : downloadFileInternal(childRemote, childLocal, errorMessage);
        if (!ok)
            return false;
    }
    return true;
}

void SftpClient::downloadDirectory(const QString &remotePath, const QString &localPath)
{
    if (!m_sftp) {
        emit operationFailed(QStringLiteral("download"), remotePath, QStringLiteral("Not connected"));
        return;
    }

    QString error;
    if (!downloadDirectoryRecursive(remotePath, localPath, &error)) {
        emit operationFailed(QStringLiteral("download"), remotePath, error);
        return;
    }

    emit operationSucceeded(QStringLiteral("download"), remotePath);
}

bool SftpClient::uploadDirectoryRecursive(const QString &localPath, const QString &remotePath, QString *errorMessage)
{
    if (libssh2_sftp_mkdir(m_sftp, remotePath.toUtf8().constData(), 0755) != 0) {
        // Servers disagree on the exact error for "already exists" on
        // mkdir (SSH_FX_FAILURE vs SSH_FX_FILE_ALREADY_EXISTS) - stat it
        // instead of pattern-matching the error code, so re-uploading
        // into an existing tree works everywhere.
        LIBSSH2_SFTP_ATTRIBUTES attrs;
        const bool existsAsDir = libssh2_sftp_stat(m_sftp, remotePath.toUtf8().constData(), &attrs) == 0
            && (attrs.flags & LIBSSH2_SFTP_ATTR_PERMISSIONS) && LIBSSH2_SFTP_S_ISDIR(attrs.permissions);
        if (!existsAsDir) {
            *errorMessage = lastSftpError();
            return false;
        }
    }

    const QFileInfoList entries = QDir(localPath).entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QFileInfo &info : entries) {
        const QString childRemote = joinPath(remotePath, info.fileName());
        const bool ok = info.isDir() ? uploadDirectoryRecursive(info.absoluteFilePath(), childRemote, errorMessage)
                                      : uploadFileInternal(info.absoluteFilePath(), childRemote, errorMessage);
        if (!ok)
            return false;
    }
    return true;
}

void SftpClient::uploadDirectory(const QString &localPath, const QString &remotePath)
{
    if (!m_sftp) {
        emit operationFailed(QStringLiteral("upload"), remotePath, QStringLiteral("Not connected"));
        return;
    }

    QString error;
    if (!uploadDirectoryRecursive(localPath, remotePath, &error)) {
        emit operationFailed(QStringLiteral("upload"), remotePath, error);
        return;
    }

    emit operationSucceeded(QStringLiteral("upload"), remotePath);
}

void SftpClient::createFile(const QString &path)
{
    if (!m_sftp) {
        emit operationFailed(QStringLiteral("create"), path, QStringLiteral("Not connected"));
        return;
    }

    // EXCL: never truncate an existing file by accident.
    LIBSSH2_SFTP_HANDLE *handle = libssh2_sftp_open(m_sftp, path.toUtf8().constData(),
                                                     LIBSSH2_FXF_WRITE | LIBSSH2_FXF_CREAT | LIBSSH2_FXF_EXCL, 0644);
    if (!handle) {
        emit operationFailed(QStringLiteral("create"), path, lastSftpError());
        return;
    }
    libssh2_sftp_close(handle);

    emit operationSucceeded(QStringLiteral("create"), path);
}

void SftpClient::makeDirectory(const QString &path)
{
    if (!m_sftp) {
        emit operationFailed(QStringLiteral("mkdir"), path, QStringLiteral("Not connected"));
        return;
    }

    if (libssh2_sftp_mkdir(m_sftp, path.toUtf8().constData(), 0755) != 0) {
        emit operationFailed(QStringLiteral("mkdir"), path, lastSftpError());
        return;
    }

    emit operationSucceeded(QStringLiteral("mkdir"), path);
}

void SftpClient::removeFile(const QString &path)
{
    if (!m_sftp) {
        emit operationFailed(QStringLiteral("delete"), path, QStringLiteral("Not connected"));
        return;
    }

    if (libssh2_sftp_unlink(m_sftp, path.toUtf8().constData()) != 0) {
        emit operationFailed(QStringLiteral("delete"), path, lastSftpError());
        return;
    }

    emit operationSucceeded(QStringLiteral("delete"), path);
}

bool SftpClient::removeRecursively(const QString &path, QString *errorMessage)
{
    LIBSSH2_SFTP_HANDLE *handle = libssh2_sftp_opendir(m_sftp, path.toUtf8().constData());
    if (!handle) {
        *errorMessage = lastSftpError();
        return false;
    }

    struct Child
    {
        QString name;
        bool isDirectory;
    };
    QVector<Child> children;
    char nameBuf[512];
    LIBSSH2_SFTP_ATTRIBUTES attrs;
    int rc;
    while ((rc = libssh2_sftp_readdir(handle, nameBuf, sizeof(nameBuf), &attrs)) > 0) {
        const QString name = QString::fromUtf8(nameBuf, rc);
        if (name == QStringLiteral(".") || name == QStringLiteral(".."))
            continue;
        const bool isDir = (attrs.flags & LIBSSH2_SFTP_ATTR_PERMISSIONS) && LIBSSH2_SFTP_S_ISDIR(attrs.permissions);
        children.append({name, isDir});
    }
    libssh2_sftp_closedir(handle);

    for (const Child &child : children) {
        const QString childPath = joinPath(path, child.name);
        const bool ok = child.isDirectory ? removeRecursively(childPath, errorMessage)
                                           : (libssh2_sftp_unlink(m_sftp, childPath.toUtf8().constData()) == 0);
        if (!ok) {
            if (errorMessage->isEmpty())
                *errorMessage = lastSftpError();
            return false;
        }
    }

    if (libssh2_sftp_rmdir(m_sftp, path.toUtf8().constData()) != 0) {
        *errorMessage = lastSftpError();
        return false;
    }
    return true;
}

void SftpClient::removeDirectory(const QString &path)
{
    if (!m_sftp) {
        emit operationFailed(QStringLiteral("delete"), path, QStringLiteral("Not connected"));
        return;
    }

    // Fast path: an empty directory needs no listing round-trip at all.
    // Only fall back to walking it (and deleting every entry found) if
    // that fails - covers both "not empty" and "doesn't exist" the same
    // way removeRecursively's own opendir error would.
    if (libssh2_sftp_rmdir(m_sftp, path.toUtf8().constData()) == 0) {
        emit operationSucceeded(QStringLiteral("delete"), path);
        return;
    }

    QString error;
    if (!removeRecursively(path, &error)) {
        emit operationFailed(QStringLiteral("delete"), path, error);
        return;
    }

    emit operationSucceeded(QStringLiteral("delete"), path);
}

void SftpClient::renameEntry(const QString &oldPath, const QString &newPath)
{
    if (!m_sftp) {
        emit operationFailed(QStringLiteral("rename"), oldPath, QStringLiteral("Not connected"));
        return;
    }

    if (libssh2_sftp_rename(m_sftp, oldPath.toUtf8().constData(), newPath.toUtf8().constData()) != 0) {
        emit operationFailed(QStringLiteral("rename"), oldPath, lastSftpError());
        return;
    }

    emit operationSucceeded(QStringLiteral("rename"), oldPath);
}

void SftpClient::setPermissions(const QString &path, int mode)
{
    if (!m_sftp) {
        emit operationFailed(QStringLiteral("permissions"), path, QStringLiteral("Not connected"));
        return;
    }

    LIBSSH2_SFTP_ATTRIBUTES attrs = {};
    attrs.flags = LIBSSH2_SFTP_ATTR_PERMISSIONS;
    attrs.permissions = static_cast<unsigned long>(mode) & 07777;
    if (libssh2_sftp_setstat(m_sftp, path.toUtf8().constData(), &attrs) != 0) {
        emit operationFailed(QStringLiteral("permissions"), path, lastSftpError());
        return;
    }

    emit operationSucceeded(QStringLiteral("permissions"), path);
}

SftpTree SftpClient::collectTree(const QStringList &remotePaths, const std::atomic<bool> &abandoned)
{
    SftpTree tree;
    if (!m_sftp) {
        tree.error = QStringLiteral("not connected");
        return tree;
    }

    SftpLocalNames localNames;
    for (const QString &path : remotePaths) {
        if (abandoned) {
            tree.error = QStringLiteral("cancelled");
            return tree;
        }
        // What was picked by hand is taken even if it is a link, to a folder too.
        LIBSSH2_SFTP_ATTRIBUTES attrs = {};
        if (libssh2_sftp_stat(m_sftp, path.toUtf8().constData(), &attrs) != 0) {
            tree.error = QStringLiteral("%1: %2").arg(path, lastSftpError());
            onOperationFailed();
            return tree;
        }
        const bool typeKnown = attrs.flags & LIBSSH2_SFTP_ATTR_PERMISSIONS;
        const bool isDirectory = typeKnown && LIBSSH2_SFTP_S_ISDIR(attrs.permissions);
        if (typeKnown && !isDirectory && !LIBSSH2_SFTP_S_ISREG(attrs.permissions)) {
            ++tree.skipped;
            continue;
        }
        SftpTreeItem item;
        item.remotePath = path;
        item.relativePath = localNames.add(path.section(QLatin1Char('/'), -1));
        item.isDirectory = isDirectory;
        item.size = !isDirectory && (attrs.flags & LIBSSH2_SFTP_ATTR_SIZE) ? static_cast<qint64>(attrs.filesize) : 0;
        item.modifiedTime = (attrs.flags & LIBSSH2_SFTP_ATTR_ACMODTIME) ? static_cast<qint64>(attrs.mtime) : 0;
        tree.items.append(item);
        if (isDirectory && !collectFolder(path, item.relativePath, abandoned, &tree)) {
            onOperationFailed();
            return tree;
        }
    }

    tree.ok = !tree.items.isEmpty();
    if (!tree.ok)
        tree.error = QStringLiteral("nothing there that can be copied");
    return tree;
}

// False, with tree->error set, only for what ends the whole listing.
bool SftpClient::collectFolder(const QString &remotePath, const QString &relativePath, const std::atomic<bool> &abandoned, SftpTree *tree)
{
    struct Child
    {
        QString name;
        LIBSSH2_SFTP_ATTRIBUTES attrs;
    };
    QVector<Child> children;

    LIBSSH2_SFTP_HANDLE *handle = libssh2_sftp_opendir(m_sftp, remotePath.toUtf8().constData());
    int rc = -1;
    if (handle) {
        char nameBuf[1024];
        LIBSSH2_SFTP_ATTRIBUTES attrs;
        while ((rc = libssh2_sftp_readdir(handle, nameBuf, sizeof(nameBuf), &attrs)) > 0) {
            const QString name = QString::fromUtf8(nameBuf, rc);
            if (name != QStringLiteral(".") && name != QStringLiteral(".."))
                children.append({name, attrs});
        }
    }
    if (rc < 0) { // no permission to read it, usually
        if (SshConnectHelper::isConnectionError(m_session)) {
            tree->error = lastSftpError();
            return false;
        }
        ++tree->skipped;
    }
    if (handle)
        libssh2_sftp_closedir(handle);

    SftpLocalNames localNames;
    for (Child &child : children) {
        if (abandoned) {
            tree->error = QStringLiteral("cancelled");
            return false;
        }
        const QString path = joinPath(remotePath, child.name);
        LIBSSH2_SFTP_ATTRIBUTES &attrs = child.attrs;
        bool isLink = false;
        if ((attrs.flags & LIBSSH2_SFTP_ATTR_PERMISSIONS) && LIBSSH2_SFTP_S_ISLNK(attrs.permissions)) {
            isLink = true;
            attrs = {};
            if (libssh2_sftp_stat(m_sftp, path.toUtf8().constData(), &attrs) != 0) {
                if (SshConnectHelper::isConnectionError(m_session)) {
                    tree->error = lastSftpError();
                    return false;
                }
                ++tree->skipped; // a broken link
                continue;
            }
        }
        const bool typeKnown = attrs.flags & LIBSSH2_SFTP_ATTR_PERMISSIONS;
        const bool isDirectory = typeKnown && LIBSSH2_SFTP_S_ISDIR(attrs.permissions);
        // A link to a folder can lead back up here and never end; a pipe or a
        // device has no end either.
        if ((isDirectory && isLink) || (typeKnown && !isDirectory && !LIBSSH2_SFTP_S_ISREG(attrs.permissions))) {
            ++tree->skipped;
            continue;
        }
        if (tree->items.size() >= kMaxTreeItems) {
            tree->error = QStringLiteral("more than %1 files - use \"Download...\" instead").arg(kMaxTreeItems);
            return false;
        }
        SftpTreeItem item;
        item.remotePath = path;
        item.relativePath = relativePath + QLatin1Char('/') + localNames.add(child.name);
        item.isDirectory = isDirectory;
        item.size = !isDirectory && (attrs.flags & LIBSSH2_SFTP_ATTR_SIZE) ? static_cast<qint64>(attrs.filesize) : 0;
        item.modifiedTime = (attrs.flags & LIBSSH2_SFTP_ATTR_ACMODTIME) ? static_cast<qint64>(attrs.mtime) : 0;
        tree->items.append(item);
        if (isDirectory && !collectFolder(path, item.relativePath, abandoned, tree))
            return false;
    }
    return true;
}

SftpChunk SftpClient::readChunk(quint64 stream, const QString &remotePath, qint64 offset, int maxBytes)
{
    SftpChunk chunk;
    if (!m_sftp)
        return chunk;

    if (!m_openStreams.contains(stream)) {
        LIBSSH2_SFTP_HANDLE *handle = libssh2_sftp_open(m_sftp, remotePath.toUtf8().constData(), LIBSSH2_FXF_READ, 0);
        if (!handle) {
            onOperationFailed();
            return chunk;
        }
        m_openStreams.insert(stream, {handle, 0});
    }
    OpenStream &open = m_openStreams[stream];
    if (open.position != offset) {
        libssh2_sftp_seek64(open.handle, static_cast<libssh2_uint64_t>(offset));
        open.position = offset;
    }

    chunk.data.resize(maxBytes);
    qsizetype done = 0;
    while (done < maxBytes) {
        const ssize_t n = libssh2_sftp_read(open.handle, chunk.data.data() + done, static_cast<size_t>(maxBytes - done));
        if (n < 0) {
            onOperationFailed(); // can close everything: `open` is not to be used after this
            return {};
        }
        if (n == 0) {
            chunk.atEnd = true;
            break;
        }
        done += n;
        open.position += n;
    }
    chunk.data.resize(done);
    chunk.ok = true;
    return chunk;
}

void SftpClient::closeChunks(quint64 stream)
{
    if (const OpenStream open = m_openStreams.take(stream); open.handle)
        libssh2_sftp_close(open.handle);
}

void SftpClient::teardown()
{
    if (m_idleCheck) {
        m_idleCheck->stop();
        m_idleCheck->deleteLater(); // this can be running from its own timeout
        m_idleCheck = nullptr;
    }

    if (m_session)
        libssh2_session_set_timeout(m_session, kCloseTimeoutMs);
    if (m_sftp && !SshConnectHelper::isConnectionError(m_session)) {
        for (const OpenStream &open : std::as_const(m_openStreams))
            libssh2_sftp_close(open.handle);
    }
    m_openStreams.clear();
    if (m_sftp) {
        libssh2_sftp_shutdown(m_sftp);
        m_sftp = nullptr;
    }
    if (m_session) {
        libssh2_session_disconnect(m_session, "lvdterm SFTP session closing");
        libssh2_session_free(m_session);
        m_session = nullptr;
    }
    SshConnectHelper::closeSocket(m_socket);
    m_socket = LIBSSH2_INVALID_SOCKET;
}
