#pragma once

#include <libssh2.h>

#include <QString>

#include "SshConnectionSettings.h"

// The blocking connect/verify/auth sequence shared by SshWorker (the
// interactive terminal session) and SftpClient (the file-browser dock's
// second session to the same host). Keeping this in one place matters
// beyond not repeating code: both sessions must
// agree on what "trusted" means (the same known_hosts store, the same
// prompt) or a host accepted for one could still surprise-prompt for the
// other.
//
// Every function here is blocking and meant to be called from a
// dedicated worker thread, never the GUI thread.
class QWidget;

namespace SshConnectHelper
{

// Where lvdterm keeps its own known_hosts file, independent of any
// OpenSSH installation the user might have.
QString knownHostsPath();

// Resolves and connects a plain TCP socket to host:port. Returns
// LIBSSH2_INVALID_SOCKET on failure with *error set.
libssh2_socket_t connectSocket(const QString &host, quint16 port, QString *error);

// Performs the SSH handshake on an already-connected socket and checks
// the presented host key against knownHostsPath(). If the key is new or
// changed, invokes promptTarget's Q_INVOKABLE
// "bool confirmHostKey(QString)" via a *blocking* queued call, so
// promptTarget must live on the GUI thread while this runs on a worker
// thread. On acceptance of a new/changed key, updates the known_hosts
// file. Returns false on failure or if the user rejects the key, with
// *error set.
//
// Checking, asking and saving happen one connection at a time: a pane and its
// SFTP session connect to a new host at the same moment, and the second one
// finds the key already accepted (or just rejected) instead of asking again.
bool handshakeAndVerifyHostKey(LIBSSH2_SESSION *session, libssh2_socket_t socket, const QString &host, quint16 port, QObject *promptTarget,
                                QString *error);

// Tries password, public-key or agent auth per settings.authMethod, then -
// if the server is still not satisfied and offers it - keyboard-interactive:
// a lone hidden "Password:" question is answered with the password on hand,
// anything else (a verification code, several questions) is put to the user
// through promptTarget's Q_INVOKABLE
// "SshKeyboardAnswers answerKeyboardInteractive(QString, QString, QStringList, QList<bool>)"
// (title, instruction, questions, whether each answer may be shown), called
// with a *blocking* queued call like confirmHostKey(). With no promptTarget
// every question gets the password. Returns false on failure with *error
// set; *cancelled tells a prompt the user dismissed from a refusal.
//
// settings.username/password must already be resolved by this point -
// see SshCredentialDialog::resolve(), called once per connection attempt
// before either an SshTransport or SftpSession (let alone this function)
// ever exists.
bool authenticate(LIBSSH2_SESSION *session, const SshConnectionSettings &settings, QString *error, QObject *promptTarget = nullptr,
                  bool *cancelled = nullptr);

// The dialog behind answerKeyboardInteractive(), for the GUI thread.
SshKeyboardAnswers askKeyboardInteractive(QWidget *parent, const QString &title, const QString &instruction, const QStringList &questions,
                                          const QList<bool> &echo);

// connectSocket() leaves a bounded SO_RCVTIMEO/SO_SNDTIMEO on the socket
// so the handshake/auth calls above can't hang forever on a host that
// accepts the TCP connection but never actually speaks SSH (see its own
// comments) - call this once connect+handshake+auth have all actually
// succeeded, to lift that bound for the rest of the socket's life.
// Without this, a normal blocking SFTP transfer (SftpClient never
// switches its session to non-blocking, unlike the interactive terminal
// - see SshWorker::start()) would spuriously fail with a socket timeout
// on any single send()/recv() that takes longer than that bound, such as
// one large chunk over a slow link - a real bug this fixes, not just a
// theoretical one.
void clearSocketTimeouts(libssh2_socket_t socket);

// Closes a socket returned by connectSocket() (safe to call with
// LIBSSH2_INVALID_SOCKET - a no-op then). Winsock itself stays started for
// the life of the process, see connectSocket().
void closeSocket(libssh2_socket_t socket);

// True if libssh2's last error on this session means the connection itself is
// gone or stuck (as opposed to a request the server merely refused).
bool isConnectionError(LIBSSH2_SESSION *session);

} // namespace SshConnectHelper
