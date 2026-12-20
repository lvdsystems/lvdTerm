#pragma once

#include <libssh2.h>
#include <libssh2_sftp.h>

#include <atomic>
#include <memory>

#include <QHash>
#include <QMetaType>
#include <QObject>
#include <QPointer>
#include <QVector>

#include "SftpFileSource.h"
#include "transports/ssh/SshConnectionSettings.h"

class QTimer;

struct SftpEntry
{
    QString name;
    bool isDirectory = false;
    qint64 size = 0;
    unsigned long permissions = 0;
    qint64 modifiedTime = 0; // seconds since epoch, 0 if the server didn't report it
};
Q_DECLARE_METATYPE(SftpEntry)

// A second, independent SSH+SFTP session to the same host as an
// interactive SSH pane ("SFTP dock uses a second SSH session", since a
// libssh2 session/channel can't safely be shared between an interactive
// pty shell and file transfers). Runs entirely
// blocking on its own QThread: unlike SshWorker's terminal session,
// which must interleave reads and writes as they happen, every
// operation here is a self-contained request/response round-trip, so a
// worker thread that just blocks until each one finishes is simpler and
// just as effective - and queued slot invocations from the GUI thread
// naturally serialize into a one-at-a-time transfer queue for free
// (the thread's event loop dispatches the next queued call only once
// the current blocking slot returns).
//
// Connect/verify/auth logic is shared with SshWorker via
// SshConnectHelper - both sessions must agree on what "trusted" means.
//
// A session that dies (network gone, server restarted) reports disconnected():
// noticed when an operation fails on it, or by a periodic round trip while idle.
// Every blocking call is bounded, so a silently dead connection can't wedge this
// thread - and with it every operation queued behind - forever.
class SftpClient : public QObject
{
    Q_OBJECT

public:
    // hostKeyPromptTarget must live on the GUI thread and have a
    // Q_INVOKABLE "bool confirmHostKey(QString)" - see
    // SshConnectHelper::handshakeAndVerifyHostKey().
    SftpClient(SshConnectionSettings settings, QObject *hostKeyPromptTarget);
    ~SftpClient() override;

public slots:
    void connectToHost();
    void disconnectFromHost();

    void checkConnection(); // a round trip to the server; disconnected() if it is gone
    void listDirectory(const QString &path);
    void downloadFile(const QString &remotePath, const QString &localPath);
    void uploadFile(const QString &localPath, const QString &remotePath);
    // Recursive: mirrors the whole subtree, creating directories as
    // needed on the destination side. Emits transferStarted/Progress/
    // Finished per file as it goes, then one operationSucceeded/Failed
    // for the directory as a whole once every file is done.
    void downloadDirectory(const QString &remotePath, const QString &localPath);
    void uploadDirectory(const QString &localPath, const QString &remotePath);
    void makeDirectory(const QString &path);
    void createFile(const QString &path); // empty; fails if it already exists
    void removeFile(const QString &path);
    void removeDirectory(const QString &path); // recursive - see .cpp
    void renameEntry(const QString &oldPath, const QString &newPath);
    void setPermissions(const QString &path, int mode); // the 12 permission bits (chmod)

    // Ends "cancel": queued by SftpSession behind the transfers that were
    // waiting when Cancel was pressed, so that those are dropped too.
    void clearCancel() { m_cancel = false; }

public:
    // From any thread: the transfer under way stops at its next chunk
    // (what it had written so far is removed), and transfers started
    // before clearCancel() do not begin. Each reports "Cancelled".
    void requestCancel() { m_cancel = true; }

    // What others read this host's files through, from any thread.
    std::shared_ptr<SftpClientFileSource> fileSource() const { return m_fileSource; }

    // For SftpClientFileSource, on this object's own thread; see there.
    SftpTree collectTree(const QStringList &remotePaths, const std::atomic<bool> &abandoned);
    SftpChunk readChunk(quint64 stream, const QString &remotePath, qint64 offset, int maxBytes);
    void closeChunks(quint64 stream);

signals:
    void connected(const QString &homePath);
    // `retryable`: false when trying again by itself would not help or would do
    // harm - a rejected host key would ask again, wrong credentials would count
    // against the server's login limits.
    void connectFailed(const QString &message, bool retryable);
    void disconnected();

    void directoryListed(const QString &path, const QVector<SftpEntry> &entries);
    void operationFailed(const QString &operation, const QString &path, const QString &message);
    void operationSucceeded(const QString &operation, const QString &path);

    void transferStarted(const QString &path, qint64 totalBytes);
    void transferProgress(const QString &path, qint64 bytesDone, qint64 totalBytes);
    void transferFinished(const QString &path, bool ok);

private:
    void teardown();
    QString lastSftpError() const;
    void onOperationFailed(); // drops the session if the failure means it is dead

    // Shared by the single-file and recursive-directory entry points, so
    // a directory transfer doesn't emit a misleading operationSucceeded
    // for every file in the tree - only the caller (uploadFile/
    // downloadFile, or the *Recursive helpers below) decides when the
    // *requested* operation is done. Still emit transferStarted/Progress/
    // Finished per file either way, since that's what drives the
    // progress bar.
    bool uploadFileInternal(const QString &localPath, const QString &remotePath, QString *errorMessage);
    bool downloadFileInternal(const QString &remotePath, const QString &localPath, QString *errorMessage);
    bool uploadDirectoryRecursive(const QString &localPath, const QString &remotePath, QString *errorMessage);
    bool downloadDirectoryRecursive(const QString &remotePath, const QString &localPath, QString *errorMessage);
    bool removeRecursively(const QString &path, QString *errorMessage);
    bool collectFolder(const QString &remotePath, const QString &relativePath, const std::atomic<bool> &abandoned, SftpTree *tree);

    SshConnectionSettings m_settings;
    // QPointer, not a raw QObject*: SftpSession can now be destroyed
    // (see ~SftpSession()) while this client is still detached and
    // running on its own thread, mid-connect - this must safely go null
    // rather than dangle if that happens before the host-key prompt.
    QPointer<QObject> m_hostKeyPromptTarget;

    libssh2_socket_t m_socket = LIBSSH2_INVALID_SOCKET;
    LIBSSH2_SESSION *m_session = nullptr;
    LIBSSH2_SFTP *m_sftp = nullptr;
    QTimer *m_idleCheck = nullptr; // see checkConnection()
    std::atomic<bool> m_cancel{false}; // see requestCancel()
    bool cancelled(QString *errorMessage) const;

    struct OpenStream
    {
        LIBSSH2_SFTP_HANDLE *handle = nullptr;
        qint64 position = 0;
    };
    QHash<quint64, OpenStream> m_openStreams; // see readChunk()
    const std::shared_ptr<SftpClientFileSource> m_fileSource;
};
