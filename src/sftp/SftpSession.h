#pragma once

#include <QThread>

#include "SftpClient.h"
#include "transports/ssh/SshConnectionSettings.h"

// GUI-thread-facing proxy in front of SftpClient, which runs on its own
// QThread - same shape as SshTransport/SshWorker (see those for why: a
// libssh2 session cannot be driven from the GUI thread). Every call
// below is marshalled into SftpClient via a queued connection; its
// signals are forwarded back out unchanged.
class SftpSession : public QObject
{
    Q_OBJECT

public:
    explicit SftpSession(SshConnectionSettings settings, QObject *parent = nullptr);
    ~SftpSession() override;

    void connectToHost();
    void disconnectFromHost();
    void checkConnection(); // disconnected() follows if the connection turns out to be gone
    void listDirectory(const QString &path);
    void downloadFile(const QString &remotePath, const QString &localPath);
    void uploadFile(const QString &localPath, const QString &remotePath);
    void downloadDirectory(const QString &remotePath, const QString &localPath);
    void uploadDirectory(const QString &localPath, const QString &remotePath);
    void makeDirectory(const QString &path);
    void createFile(const QString &path);
    void removeFile(const QString &path);
    void removeDirectory(const QString &path);
    void renameEntry(const QString &oldPath, const QString &newPath);
    void setPermissions(const QString &path, int mode);

    // Stops the transfer under way and drops the ones waiting behind it;
    // each reports operationFailed(..., "Cancelled").
    void cancelTransfers();
    // Uploads and downloads asked for and not yet finished: the one under
    // way and those waiting (a folder counts as one).
    int pendingTransfers() const { return m_pendingTransfers; }

    // For reading this host's files piece by piece, from any thread. Can be
    // kept: it just fails once the session is gone.
    std::shared_ptr<SftpFileSource> fileSource() const { return m_client->fileSource(); }

    // Called by SftpClient (on its worker thread) via a blocking queued
    // invocation - see SshConnectHelper::handshakeAndVerifyHostKey().
    Q_INVOKABLE bool confirmHostKey(const QString &message);
    // Likewise, for the server's keyboard-interactive questions - see
    // SshConnectHelper::authenticate().
    Q_INVOKABLE SshKeyboardAnswers answerKeyboardInteractive(const QString &title, const QString &instruction, const QStringList &questions,
                                                             const QList<bool> &echo);

signals:
    void connected(const QString &homePath);
    void connectFailed(const QString &message, bool retryable); // see SftpClient
    void disconnected();

    void directoryListed(const QString &path, const QVector<SftpEntry> &entries);
    void operationFailed(const QString &operation, const QString &path, const QString &message);
    void operationSucceeded(const QString &operation, const QString &path);

    void transferStarted(const QString &path, qint64 totalBytes);
    void transferProgress(const QString &path, qint64 bytesDone, qint64 totalBytes);
    void transferFinished(const QString &path, bool ok);

private:
    // Heap-allocated (not a value member) and never QObject-parented so
    // it can be handed off to ThreadReaper on teardown instead of
    // blocking this destructor until it finishes - see ~SftpSession().
    QThread *m_thread = nullptr;
    SftpClient *m_client = nullptr;
    int m_pendingTransfers = 0;
};
