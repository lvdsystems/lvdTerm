#pragma once

#include <QThread>

#include "SshConnectionSettings.h"
#include "core/Transport.h"

class SshWorker;

// Transport backed by libssh2, running on its own QThread (see
// SshWorker - a libssh2 session cannot safely be driven from the GUI
// thread). This class itself lives on the GUI thread and is a thin,
// thread-safe proxy: every call it makes into SshWorker crosses threads
// via a queued connection.
class SshTransport : public Transport
{
    Q_OBJECT

public:
    explicit SshTransport(SshConnectionSettings settings, QObject *parent = nullptr);
    ~SshTransport() override;

    void connectToHost() override;
    void disconnectFromHost() override;
    void resize(int cols, int rows) override;

    // Called by SshWorker (on its own thread) via a *blocking* queued
    // invocation so it can wait for the answer before proceeding with
    // the handshake. Shows a modal dialog on the GUI thread, which is
    // safe here precisely because this runs on the GUI thread despite
    // being invoked from the worker thread.
    Q_INVOKABLE bool confirmHostKey(const QString &message);

    // Same blocking-queued-call contract as confirmHostKey() above -
    // called by SshWorker::start()'s retry loop when a password auth
    // attempt is rejected, so the user can try a different password
    // without having to close and reopen the pane. Not used for the
    // "ask each time" case (see SshCredentialDialog, resolved once
    // up front, before this transport even exists) - this is purely a
    // post-failure retry.
    Q_INVOKABLE SshCredentialPrompt promptForPassword(const QString &host, const QString &username);
    // The server's own questions (a verification code...) - see
    // SshConnectHelper::authenticate(). Same blocking-queued-call contract.
    Q_INVOKABLE SshKeyboardAnswers answerKeyboardInteractive(const QString &title, const QString &instruction, const QStringList &questions,
                                                             const QList<bool> &echo);

signals:
    // A password typed at the "wrong password" prompt worked (see SshWorker).
    void passwordAccepted(const QString &password);

public slots:
    void write(const QByteArray &data) override;

private:
    SshConnectionSettings m_settings;
    // Heap-allocated (not a value member) and never QObject-parented so
    // it can be handed off to ThreadReaper on teardown instead of
    // blocking this destructor until it finishes - see ~SshTransport().
    QThread *m_thread = nullptr;
    SshWorker *m_worker = nullptr;
};
