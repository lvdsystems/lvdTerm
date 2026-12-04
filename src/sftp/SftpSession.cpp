#include "SftpSession.h"

#include <QMessageBox>
#include <QMetaObject>

#include "core/ThreadReaper.h"
#include "transports/ssh/SshConnectHelper.h"
#include "ui/PromptParent.h"

SftpSession::SftpSession(SshConnectionSettings settings, QObject *parent)
    : QObject(parent)
    , m_thread(new QThread)
    , m_client(new SftpClient(std::move(settings), this))
{
    m_client->moveToThread(m_thread);
    connect(m_thread, &QThread::finished, m_client, &QObject::deleteLater);

    connect(m_client, &SftpClient::connected, this, &SftpSession::connected);
    connect(m_client, &SftpClient::connectFailed, this, &SftpSession::connectFailed);
    connect(m_client, &SftpClient::disconnected, this, &SftpSession::disconnected);
    connect(m_client, &SftpClient::directoryListed, this, &SftpSession::directoryListed);
    connect(m_client, &SftpClient::operationFailed, this, &SftpSession::operationFailed);
    connect(m_client, &SftpClient::operationSucceeded, this, &SftpSession::operationSucceeded);
    connect(m_client, &SftpClient::transferStarted, this, &SftpSession::transferStarted);
    connect(m_client, &SftpClient::transferProgress, this, &SftpSession::transferProgress);
    connect(m_client, &SftpClient::transferFinished, this, &SftpSession::transferFinished);

    // One of these two ends every upload or download asked for.
    auto transferDone = [this](const QString &operation) {
        if ((operation == QStringLiteral("upload") || operation == QStringLiteral("download")) && m_pendingTransfers > 0)
            --m_pendingTransfers;
    };
    connect(m_client, &SftpClient::operationFailed, this, transferDone);
    connect(m_client, &SftpClient::operationSucceeded, this, transferDone);

    m_thread->start();
}

SftpSession::~SftpSession()
{
    QMetaObject::invokeMethod(m_client, "disconnectFromHost", Qt::QueuedConnection);
    m_thread->quit();
    ThreadReaper::detach(m_thread);
}

void SftpSession::connectToHost()
{
    QMetaObject::invokeMethod(m_client, "connectToHost", Qt::QueuedConnection);
}

void SftpSession::disconnectFromHost()
{
    QMetaObject::invokeMethod(m_client, "disconnectFromHost", Qt::QueuedConnection);
}

void SftpSession::checkConnection()
{
    QMetaObject::invokeMethod(m_client, "checkConnection", Qt::QueuedConnection);
}

void SftpSession::listDirectory(const QString &path)
{
    QMetaObject::invokeMethod(m_client, "listDirectory", Qt::QueuedConnection, Q_ARG(QString, path));
}

void SftpSession::downloadFile(const QString &remotePath, const QString &localPath)
{
    ++m_pendingTransfers;
    QMetaObject::invokeMethod(m_client, "downloadFile", Qt::QueuedConnection, Q_ARG(QString, remotePath), Q_ARG(QString, localPath));
}

void SftpSession::uploadFile(const QString &localPath, const QString &remotePath)
{
    ++m_pendingTransfers;
    QMetaObject::invokeMethod(m_client, "uploadFile", Qt::QueuedConnection, Q_ARG(QString, localPath), Q_ARG(QString, remotePath));
}

void SftpSession::downloadDirectory(const QString &remotePath, const QString &localPath)
{
    ++m_pendingTransfers;
    QMetaObject::invokeMethod(m_client, "downloadDirectory", Qt::QueuedConnection, Q_ARG(QString, remotePath), Q_ARG(QString, localPath));
}

void SftpSession::uploadDirectory(const QString &localPath, const QString &remotePath)
{
    ++m_pendingTransfers;
    QMetaObject::invokeMethod(m_client, "uploadDirectory", Qt::QueuedConnection, Q_ARG(QString, localPath), Q_ARG(QString, remotePath));
}

void SftpSession::createFile(const QString &path)
{
    QMetaObject::invokeMethod(m_client, "createFile", Qt::QueuedConnection, Q_ARG(QString, path));
}

void SftpSession::makeDirectory(const QString &path)
{
    QMetaObject::invokeMethod(m_client, "makeDirectory", Qt::QueuedConnection, Q_ARG(QString, path));
}

void SftpSession::removeFile(const QString &path)
{
    QMetaObject::invokeMethod(m_client, "removeFile", Qt::QueuedConnection, Q_ARG(QString, path));
}

void SftpSession::removeDirectory(const QString &path)
{
    QMetaObject::invokeMethod(m_client, "removeDirectory", Qt::QueuedConnection, Q_ARG(QString, path));
}

void SftpSession::renameEntry(const QString &oldPath, const QString &newPath)
{
    QMetaObject::invokeMethod(m_client, "renameEntry", Qt::QueuedConnection, Q_ARG(QString, oldPath), Q_ARG(QString, newPath));
}

void SftpSession::setPermissions(const QString &path, int mode)
{
    QMetaObject::invokeMethod(m_client, "setPermissions", Qt::QueuedConnection, Q_ARG(QString, path), Q_ARG(int, mode));
}

void SftpSession::cancelTransfers()
{
    // Directly: the worker is busy inside the transfer and would not get to
    // a queued call. The queued one runs after everything already waiting,
    // each of which finds the flag still set.
    m_client->requestCancel();
    QMetaObject::invokeMethod(m_client, "clearCancel", Qt::QueuedConnection);
}

SshKeyboardAnswers SftpSession::answerKeyboardInteractive(const QString &title, const QString &instruction, const QStringList &questions,
                                                          const QList<bool> &echo)
{
    return SshConnectHelper::askKeyboardInteractive(promptParent(), QStringLiteral("%1 (file transfer)").arg(title), instruction, questions, echo);
}

bool SftpSession::confirmHostKey(const QString &message)
{
    return QMessageBox::warning(promptParent(), QStringLiteral("SSH Host Key"), message, QMessageBox::Yes | QMessageBox::No, QMessageBox::No)
        == QMessageBox::Yes;
}
