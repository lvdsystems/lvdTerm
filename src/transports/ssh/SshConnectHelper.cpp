#include "SshConnectHelper.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <mutex>

#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QElapsedTimer>
#include <QHash>
#include <QMetaObject>
#include <QStandardPaths>

namespace
{
// Bound on any single blocking libssh2 call during connect/handshake/auth.
// (SO_RCVTIMEO doesn't do this: libssh2 switches the socket to non-blocking for
// the handshake and waits by itself, with no limit unless it is given this one.)
constexpr long kHandshakeTimeoutMs = 30000;

// How long "no" to a host key also answers the other connections to that host.
constexpr qint64 kRejectionMemoryMs = 10000;

// Serializes "check known_hosts, ask, save". Only ever taken on worker threads,
// so holding it across the prompt can't block the GUI thread that shows it.
std::mutex &hostKeyMutex()
{
    static std::mutex mutex;
    return mutex;
}

// Keys the user just rejected, by host:port:fingerprint. Guarded by hostKeyMutex().
QHash<QString, qint64> &recentRejections()
{
    static QHash<QString, qint64> rejections;
    return rejections;
}

qint64 monotonicMs()
{
    static QElapsedTimer timer = [] {
        QElapsedTimer t;
        t.start();
        return t;
    }();
    return timer.elapsed();
}

QString hostKeyTypeMask(int libssh2HostkeyType, int *outKnownhostKeyBit)
{
    switch (libssh2HostkeyType) {
    case LIBSSH2_HOSTKEY_TYPE_RSA:
        *outKnownhostKeyBit = LIBSSH2_KNOWNHOST_KEY_SSHRSA;
        return QStringLiteral("RSA");
    case LIBSSH2_HOSTKEY_TYPE_ECDSA_256:
        *outKnownhostKeyBit = LIBSSH2_KNOWNHOST_KEY_ECDSA_256;
        return QStringLiteral("ECDSA-256");
    case LIBSSH2_HOSTKEY_TYPE_ECDSA_384:
        *outKnownhostKeyBit = LIBSSH2_KNOWNHOST_KEY_ECDSA_384;
        return QStringLiteral("ECDSA-384");
    case LIBSSH2_HOSTKEY_TYPE_ECDSA_521:
        *outKnownhostKeyBit = LIBSSH2_KNOWNHOST_KEY_ECDSA_521;
        return QStringLiteral("ECDSA-521");
    case LIBSSH2_HOSTKEY_TYPE_ED25519:
        *outKnownhostKeyBit = LIBSSH2_KNOWNHOST_KEY_ED25519;
        return QStringLiteral("ED25519");
    default:
        *outKnownhostKeyBit = LIBSSH2_KNOWNHOST_KEY_UNKNOWN;
        return QStringLiteral("unknown");
    }
}

// What keyboardInteractiveCallback() works with, reached through the
// session's "abstract" pointer for the duration of one authenticate().
struct KeyboardInteractiveContext
{
    QString password;          // the one on hand, possibly empty
    QString host;
    QString user;
    QObject *promptTarget = nullptr;
    bool passwordGiven = false; // the password has answered a question already
    bool cancelled = false;     // the user dismissed a prompt
};

void keyboardInteractiveCallback(const char *name, int name_len, const char *instruction, int instruction_len, int num_prompts,
                                  const LIBSSH2_USERAUTH_KBDINT_PROMPT *prompts, LIBSSH2_USERAUTH_KBDINT_RESPONSE *responses, void **abstract)
{
    auto *context = static_cast<KeyboardInteractiveContext *>(*abstract);
    if (!context || num_prompts <= 0)
        return;

    QStringList questions;
    QList<bool> echo;
    for (int i = 0; i < num_prompts; ++i) {
        questions << QString::fromUtf8(reinterpret_cast<const char *>(prompts[i].text), static_cast<int>(prompts[i].length));
        echo << (prompts[i].echo != 0);
    }

    QStringList answers;
    // A lone hidden "Password:" is the server asking, its own way, for what
    // we already have - once. Asked again, the password was wrong (or it
    // is a second factor that merely looks like one): the user answers.
    const bool passwordQuestion = num_prompts == 1 && !echo.first() && questions.first().contains(QLatin1String("assword"), Qt::CaseInsensitive);
    if ((passwordQuestion && !context->passwordGiven && !context->password.isEmpty()) || !context->promptTarget) {
        for (int i = 0; i < num_prompts; ++i)
            answers << context->password;
        context->passwordGiven = true;
    } else if (!context->cancelled) {
        SshKeyboardAnswers result;
        const QString title = QStringLiteral("%1@%2").arg(context->user, context->host);
        QString text = QString::fromUtf8(instruction, instruction_len).trimmed();
        const QString heading = QString::fromUtf8(name, name_len).trimmed();
        if (!heading.isEmpty())
            text = text.isEmpty() ? heading : heading + QLatin1Char('\n') + text;
        const bool invoked = QMetaObject::invokeMethod(context->promptTarget, "answerKeyboardInteractive", Qt::BlockingQueuedConnection,
                                                       Q_RETURN_ARG(SshKeyboardAnswers, result), Q_ARG(QString, title), Q_ARG(QString, text),
                                                       Q_ARG(QStringList, questions), Q_ARG(QList<bool>, echo));
        if (!invoked) {
            // A target that can't ask: the old behaviour, the password for everything.
            for (int i = 0; i < num_prompts; ++i)
                answers << context->password;
        } else if (!result.accepted) {
            context->cancelled = true;
        } else {
            answers = result.answers;
        }
    }

    for (int i = 0; i < num_prompts; ++i) {
        const QByteArray answer = answers.value(i).toUtf8();
        responses[i].text = static_cast<char *>(malloc(static_cast<size_t>(qMax<qsizetype>(1, answer.size()))));
        if (responses[i].text) {
            memcpy(responses[i].text, answer.constData(), static_cast<size_t>(answer.size()));
            responses[i].length = static_cast<unsigned int>(answer.size());
        } else {
            responses[i].length = 0;
        }
    }
}

// Every identity the running agent holds, until one is accepted.
bool authenticateWithAgent(LIBSSH2_SESSION *session, const QByteArray &user, QString *problem)
{
    LIBSSH2_AGENT *agent = libssh2_agent_init(session);
    if (!agent) {
        *problem = QStringLiteral("could not set up the SSH agent client");
        return false;
    }
    bool ok = false;
    if (libssh2_agent_connect(agent) != 0) {
#ifdef _WIN32
        *problem = QStringLiteral("no SSH agent is running (the OpenSSH Authentication Agent service, or Pageant)");
#else
        *problem = QStringLiteral("no SSH agent is running (SSH_AUTH_SOCK is not set, or nothing answers on it)");
#endif
    } else {
        if (libssh2_agent_list_identities(agent) != 0) {
            *problem = QStringLiteral("the SSH agent did not list its keys");
        } else {
            int tried = 0;
            struct libssh2_agent_publickey *identity = nullptr;
            while (libssh2_agent_get_identity(agent, &identity, identity) == 0) {
                ++tried;
                if (libssh2_agent_userauth(agent, user.constData(), identity) == 0) {
                    ok = true;
                    break;
                }
                if (libssh2_userauth_authenticated(session)) {
                    ok = true;
                    break;
                }
            }
            if (!ok)
                *problem = tried == 0 ? QStringLiteral("the SSH agent holds no keys")
                                      : QStringLiteral("the server accepted none of the SSH agent's %1 key(s)").arg(tried);
        }
        libssh2_agent_disconnect(agent);
    }
    libssh2_agent_free(agent);
    return ok;
}
} // namespace

namespace SshConnectHelper
{

QString knownHostsPath()
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir().mkpath(dir);
    return dir + QStringLiteral("/known_hosts");
}

static libssh2_socket_t connectToAddress(const struct addrinfo *address, bool *timedOut); // per platform, below

// Resolves the host and connects to the first of its addresses that
// answers, IPv6 or IPv4, in the order the system gives them ("localhost"
// is ::1 before 127.0.0.1 on Windows; a server listening on only one of
// the two is still reached).
static libssh2_socket_t connectToFirstAddress(const QString &host, quint16 port, QString *error)
{
    struct addrinfo hints = {};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;

    struct addrinfo *result = nullptr;
    const QByteArray hostUtf8 = host.toUtf8();
    const QByteArray portUtf8 = QByteArray::number(port);
    if (getaddrinfo(hostUtf8.constData(), portUtf8.constData(), &hints, &result) != 0 || !result) {
        if (error)
            *error = QStringLiteral("Could not resolve host: %1").arg(host);
        return LIBSSH2_INVALID_SOCKET;
    }

    libssh2_socket_t sock = LIBSSH2_INVALID_SOCKET;
    bool anyTimedOut = false;
    int tried = 0;
    constexpr int kMaxAddresses = 4; // each may take the full connect timeout
    for (const struct addrinfo *address = result; address && tried < kMaxAddresses; address = address->ai_next) {
        if (address->ai_family != AF_INET && address->ai_family != AF_INET6)
            continue;
        ++tried;
        bool timedOut = false;
        sock = connectToAddress(address, &timedOut);
        if (sock != LIBSSH2_INVALID_SOCKET)
            break;
        anyTimedOut = anyTimedOut || timedOut;
    }
    freeaddrinfo(result);

    if (sock == LIBSSH2_INVALID_SOCKET && error) {
        *error = anyTimedOut ? QStringLiteral("Connection to %1:%2 timed out").arg(host).arg(port)
                             : QStringLiteral("Could not connect to %1:%2").arg(host).arg(port);
    }
    return sock;
}

#ifdef _WIN32

// One address of the host: a socket of its family, connected within a
// bounded time, or LIBSSH2_INVALID_SOCKET (*timedOut tells why).
static libssh2_socket_t connectToAddress(const struct addrinfo *address, bool *timedOut)
{
    *timedOut = false;
    const libssh2_socket_t sock = socket(address->ai_family, SOCK_STREAM, IPPROTO_TCP);
    if (sock == LIBSSH2_INVALID_SOCKET)
        return LIBSSH2_INVALID_SOCKET;

    // Non-blocking connect with an explicit, bounded timeout. A plain
    // blocking ::connect() here can take the OS's own (long, and not
    // configurable from here) TCP connect timeout to fail against an
    // unreachable/firewalled host - and for the entire duration, this
    // call (running on SshWorker's own thread) cannot process anything
    // else, including a queued "stop" request. Found via a real crash:
    // SshTransport::~SshTransport() gives its worker thread's stop
    // request/QThread::quit() up to 3s via m_thread.wait(3000), then
    // proceeds regardless - but Qt's own QThread destructor calls
    // qFatal() ("Destroyed while thread is still running") if the thread
    // is, in fact, still running, which is exactly what a stuck blocking
    // connect() (reproduced by clicking Reconnect - or just closing the
    // pane - while connecting to an unreachable host) caused. Bounding
    // this call is the actual fix, not just a workaround for the
    // destructor: it also means a genuinely unreachable host now fails
    // with a real, reasonably prompt error instead of an indefinite-
    // feeling hang.
    u_long nonBlocking = 1;
    ioctlsocket(sock, FIONBIO, &nonBlocking);

    // Qualified: a class using this helper is typically a QObject, whose
    // own connect() would otherwise shadow winsock's ::connect() here.
    const int rc = ::connect(sock, address->ai_addr, static_cast<int>(address->ai_addrlen));
    if (rc != 0 && WSAGetLastError() != WSAEWOULDBLOCK) {
        closesocket(sock);
        return LIBSSH2_INVALID_SOCKET;
    }

    if (rc != 0) {
        // WSAEWOULDBLOCK is the expected outcome for a non-blocking
        // socket - the connection is in progress. Wait for it to
        // complete or fail, bounded this time.
        fd_set writefds;
        FD_ZERO(&writefds);
        FD_SET(sock, &writefds);
        fd_set exceptfds;
        FD_ZERO(&exceptfds);
        FD_SET(sock, &exceptfds);
        timeval timeout{};
        timeout.tv_sec = 10;

        // The first argument is ignored on Windows (unlike POSIX
        // select(), which needs the highest fd + 1) - winsock only looks
        // at the fd_sets themselves.
        const int selectResult = select(0, nullptr, &writefds, &exceptfds, &timeout);
        if (selectResult <= 0 || FD_ISSET(sock, &exceptfds)) {
            *timedOut = selectResult == 0;
            closesocket(sock);
            return LIBSSH2_INVALID_SOCKET;
        }
    }

    // Back to blocking mode - libssh2's own handshake code (called next,
    // by the rest of SshWorker::start()) expects a blocking socket.
    u_long blocking = 0;
    ioctlsocket(sock, FIONBIO, &blocking);

    // Defense in depth beyond the connect-specific timeout above: libssh2
    // imposes no timeout of its own on blocking socket reads/writes, so a
    // host that accepts the TCP connection but then never actually
    // speaks SSH (a firewall/middlebox swallowing everything past the
    // handshake, or a non-SSH service on that port) could hang the
    // handshake/auth calls that follow exactly the same uninterruptible
    // way the plain connect() call did - see the comment above. SO_RCVTIMEO/
    // SO_SNDTIMEO bound every blocking socket call for the rest of this
    // socket's life at the OS level, without needing to touch libssh2's
    // own call sites individually.
    DWORD socketTimeoutMs = 15000;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&socketTimeoutMs), sizeof(socketTimeoutMs));
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char *>(&socketTimeoutMs), sizeof(socketTimeoutMs));

    return sock;
}

libssh2_socket_t connectSocket(const QString &host, quint16 port, QString *error)
{
    // Once per process and never undone. Winsock is reference counted, and when
    // the count reaches zero every socket in the process dies - including other
    // panes' live connections, which is what a per-connection WSACleanup() did.
    static const bool winsockStarted = [] {
        WSADATA wsaData;
        return WSAStartup(MAKEWORD(2, 2), &wsaData) == 0;
    }();
    if (!winsockStarted) {
        if (error)
            *error = QStringLiteral("WSAStartup failed");
        return LIBSSH2_INVALID_SOCKET;
    }

    return connectToFirstAddress(host, port, error);
}

void clearSocketTimeouts(libssh2_socket_t socket)
{
    DWORD noTimeout = 0;
    setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&noTimeout), sizeof(noTimeout));
    setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char *>(&noTimeout), sizeof(noTimeout));
}

void closeSocket(libssh2_socket_t socket)
{
    if (socket != LIBSSH2_INVALID_SOCKET)
        closesocket(socket);
}

#else // POSIX (Linux)

// One address of the host - see the Windows branch above for the full
// story of the bounded, non-blocking connect.
static libssh2_socket_t connectToAddress(const struct addrinfo *address, bool *timedOut)
{
    *timedOut = false;
    const libssh2_socket_t sock = socket(address->ai_family, SOCK_STREAM, IPPROTO_TCP);
    if (sock == LIBSSH2_INVALID_SOCKET)
        return LIBSSH2_INVALID_SOCKET;

    // O_NONBLOCK is read-modify-write on POSIX, not a single ioctl call.
    const int flags = fcntl(sock, F_GETFL, 0);
    fcntl(sock, F_SETFL, flags | O_NONBLOCK);

    const int rc = ::connect(sock, address->ai_addr, address->ai_addrlen);

    // EINPROGRESS, not EWOULDBLOCK: POSIX's non-blocking-connect-in-
    // progress errno differs from Windows's WSAEWOULDBLOCK.
    if (rc != 0 && errno != EINPROGRESS) {
        close(sock);
        return LIBSSH2_INVALID_SOCKET;
    }

    if (rc != 0) {
        fd_set writefds;
        FD_ZERO(&writefds);
        FD_SET(sock, &writefds);
        fd_set exceptfds;
        FD_ZERO(&exceptfds);
        FD_SET(sock, &exceptfds);
        timeval timeout{};
        timeout.tv_sec = 10;

        // Unlike winsock, POSIX select() actually uses its first
        // argument (highest fd + 1) - passing 0 here would silently
        // watch no descriptors at all.
        const int selectResult = select(sock + 1, nullptr, &writefds, &exceptfds, &timeout);
        // A refused connection also makes the socket "writable" here: the
        // outcome is in SO_ERROR.
        int socketError = 0;
        socklen_t length = sizeof(socketError);
        if (selectResult > 0)
            getsockopt(sock, SOL_SOCKET, SO_ERROR, &socketError, &length);
        if (selectResult <= 0 || FD_ISSET(sock, &exceptfds) || socketError != 0) {
            *timedOut = selectResult == 0;
            close(sock);
            return LIBSSH2_INVALID_SOCKET;
        }
    }

    // Back to blocking mode - libssh2's own handshake code expects it.
    fcntl(sock, F_SETFL, flags & ~O_NONBLOCK);

    // Defense in depth beyond the connect-specific timeout above - see
    // the Windows branch's comment. SO_RCVTIMEO/SO_SNDTIMEO take a
    // struct timeval on POSIX, not a flat milliseconds DWORD.
    timeval socketTimeout{};
    socketTimeout.tv_sec = 15;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &socketTimeout, sizeof(socketTimeout));
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &socketTimeout, sizeof(socketTimeout));

    return sock;
}

libssh2_socket_t connectSocket(const QString &host, quint16 port, QString *error)
{
    // No WSAStartup/WSACleanup equivalent needed - POSIX sockets have no
    // per-process init/refcounting step.
    return connectToFirstAddress(host, port, error);
}

void clearSocketTimeouts(libssh2_socket_t socket)
{
    timeval noTimeout{};
    setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, &noTimeout, sizeof(noTimeout));
    setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO, &noTimeout, sizeof(noTimeout));
}

void closeSocket(libssh2_socket_t socket)
{
    if (socket != LIBSSH2_INVALID_SOCKET)
        close(socket);
}

#endif

bool handshakeAndVerifyHostKey(LIBSSH2_SESSION *session, libssh2_socket_t socket, const QString &host, quint16 port, QObject *promptTarget,
                                QString *error)
{
    libssh2_session_set_timeout(session, kHandshakeTimeoutMs);

    if (libssh2_session_handshake(session, socket) != 0) {
        char *errmsg = nullptr;
        libssh2_session_last_error(session, &errmsg, nullptr, 0);
        if (error)
            *error = QStringLiteral("SSH handshake failed: %1").arg(QString::fromUtf8(errmsg ? errmsg : "unknown error"));
        return false;
    }

    size_t keyLen = 0;
    int keyType = 0;
    const char *keyBlob = libssh2_session_hostkey(session, &keyLen, &keyType);
    if (!keyBlob) {
        if (error)
            *error = QStringLiteral("Server did not present a host key");
        return false;
    }

    // From here to the end: one connection at a time, see the header.
    std::lock_guard<std::mutex> hostKeyLock(hostKeyMutex());

    LIBSSH2_KNOWNHOSTS *hosts = libssh2_knownhost_init(session);
    if (hosts)
        libssh2_knownhost_readfile(hosts, knownHostsPath().toUtf8().constData(), LIBSSH2_KNOWNHOST_FILE_OPENSSH);

    int knownhostKeyBit = LIBSSH2_KNOWNHOST_KEY_UNKNOWN;
    const QString keyTypeName = hostKeyTypeMask(keyType, &knownhostKeyBit);

    struct libssh2_knownhost *knownEntry = nullptr;
    const int checkResult = hosts
        ? libssh2_knownhost_checkp(hosts, host.toUtf8().constData(), port, keyBlob, keyLen,
                                   LIBSSH2_KNOWNHOST_TYPE_PLAIN | LIBSSH2_KNOWNHOST_KEYENC_RAW | knownhostKeyBit, &knownEntry)
        : LIBSSH2_KNOWNHOST_CHECK_FAILURE;

    if (checkResult != LIBSSH2_KNOWNHOST_CHECK_MATCH) {
        const char *fpRaw = libssh2_hostkey_hash(session, LIBSSH2_HOSTKEY_HASH_SHA256);
        QString fingerprint = fpRaw
            ? QStringLiteral("SHA256:%1").arg(QString::fromLatin1(QByteArray(fpRaw, 32).toBase64(QByteArray::OmitTrailingEquals)))
            : QStringLiteral("(unavailable)");

        QString message;
        if (checkResult == LIBSSH2_KNOWNHOST_CHECK_MISMATCH) {
            message = QStringLiteral(
                          "WARNING: the %1 host key for %2 does NOT match the one on record.\n"
                          "This could mean someone is intercepting the connection.\n\n"
                          "Fingerprint: %3\n\nConnect anyway and update the saved key?")
                          .arg(keyTypeName, host, fingerprint);
        } else {
            message = QStringLiteral(
                          "The authenticity of host %1 (%2 key) can't be established.\n\n"
                          "Fingerprint: %3\n\nTrust this host and continue?")
                          .arg(host, keyTypeName, fingerprint);
        }

        const QString rejectionKey = QStringLiteral("%1:%2:%3").arg(host).arg(port).arg(fingerprint);
        const auto rejected = recentRejections().constFind(rejectionKey);
        bool accepted = false;
        if (rejected == recentRejections().constEnd() || monotonicMs() - rejected.value() > kRejectionMemoryMs) {
            QMetaObject::invokeMethod(promptTarget, "confirmHostKey", Qt::BlockingQueuedConnection, Q_RETURN_ARG(bool, accepted),
                                       Q_ARG(QString, message));
            if (accepted)
                recentRejections().remove(rejectionKey);
            else
                recentRejections().insert(rejectionKey, monotonicMs());
        }

        if (!accepted) {
            if (hosts)
                libssh2_knownhost_free(hosts);
            if (error)
                *error = QStringLiteral("Host key not accepted");
            return false;
        }

        if (hosts) {
            if (knownEntry)
                libssh2_knownhost_del(hosts, knownEntry);
            libssh2_knownhost_addc(hosts, host.toUtf8().constData(), nullptr, keyBlob, keyLen, nullptr, 0,
                                    LIBSSH2_KNOWNHOST_TYPE_PLAIN | LIBSSH2_KNOWNHOST_KEYENC_RAW | knownhostKeyBit, nullptr);
            libssh2_knownhost_writefile(hosts, knownHostsPath().toUtf8().constData(), LIBSSH2_KNOWNHOST_FILE_OPENSSH);
        }
    }

    if (hosts)
        libssh2_knownhost_free(hosts);

    return true;
}

SshKeyboardAnswers askKeyboardInteractive(QWidget *parent, const QString &title, const QString &instruction, const QStringList &questions,
                                          const QList<bool> &echo)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(QStringLiteral("SSH Authentication - %1").arg(title));
    auto *form = new QFormLayout(&dialog);
    if (!instruction.isEmpty()) {
        auto *label = new QLabel(instruction, &dialog);
        label->setWordWrap(true);
        label->setTextFormat(Qt::PlainText); // it comes from the server
        form->addRow(label);
    }
    QList<QLineEdit *> edits;
    for (int i = 0; i < questions.size(); ++i) {
        auto *edit = new QLineEdit(&dialog);
        if (!echo.value(i, false))
            edit->setEchoMode(QLineEdit::Password);
        edit->setMinimumWidth(220);
        auto *label = new QLabel(questions.at(i).trimmed(), &dialog);
        label->setTextFormat(Qt::PlainText);
        form->addRow(label, edit);
        edits << edit;
    }
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    form->addRow(buttons);
    if (!edits.isEmpty())
        edits.first()->setFocus();

    SshKeyboardAnswers result;
    result.accepted = dialog.exec() == QDialog::Accepted;
    if (result.accepted) {
        for (const QLineEdit *edit : edits)
            result.answers << edit->text();
    }
    return result;
}

bool authenticate(LIBSSH2_SESSION *session, const SshConnectionSettings &settings, QString *error, QObject *promptTarget, bool *cancelled)
{
    if (cancelled)
        *cancelled = false;
    // settings.promptForUsername/promptForPassword are resolved into
    // concrete values earlier, before this is ever called - see
    // SshCredentialDialog::resolve() and its call sites - never here:
    // this runs once per session (an interactive SSH pane and its paired
    // SFTP-dock session are two *independent* connections to the same
    // host), so resolving "ask each time" this deep would mean asking
    // twice for the one thing the user typed once.
    const QByteArray user = settings.username.toUtf8();

    // What the server takes for this user (also how "none" is tried: a
    // server that wants nothing has us in already).
    const char *offered = libssh2_userauth_list(session, user.constData(), static_cast<unsigned int>(user.size()));
    const QByteArray methods = offered ? QByteArray(offered) : QByteArray();
    bool ok = libssh2_userauth_authenticated(session) != 0;

    QString agentProblem;
    if (ok) {
        // nothing to do
    } else if (settings.authMethod == SshConnectionSettings::AuthMethod::PublicKey) {
        ok = libssh2_userauth_publickey_fromfile(session, user.constData(), nullptr, settings.privateKeyPath.toUtf8().constData(),
                                                  settings.passphrase.toUtf8().constData())
            == 0;
    } else if (settings.authMethod == SshConnectionSettings::AuthMethod::Agent) {
        ok = authenticateWithAgent(session, user, &agentProblem);
    } else if (methods.isEmpty() || methods.contains("password")) {
        ok = libssh2_userauth_password(session, user.constData(), settings.password.toUtf8().constData()) == 0;
    }
    // A key or password that was taken but is not enough on its own (the
    // server wants a second step) counts as "not yet", not as a failure.
    ok = ok && libssh2_userauth_authenticated(session) != 0;

    // Keyboard-interactive: the server asks questions of its own - the
    // password under another name (servers with plain password auth
    // turned off), or a second factor such as a verification code.
    bool userCancelled = false;
    bool serverAsks = methods.contains("keyboard-interactive");
    if (!ok && !serverAsks && !methods.isEmpty()) {
        // A server that wants several steps lists only the next one: ask
        // again now that the first (a key, say) has been taken.
        const char *next = libssh2_userauth_list(session, user.constData(), static_cast<unsigned int>(user.size()));
        serverAsks = next && QByteArray(next).contains("keyboard-interactive");
    }
    if (!ok && (serverAsks || (methods.isEmpty() && !settings.password.isEmpty()))
        && (promptTarget || !settings.password.isEmpty())) {
        KeyboardInteractiveContext context;
        context.password = settings.password;
        context.host = settings.host;
        context.user = settings.username;
        context.promptTarget = promptTarget;
        void **abstract = libssh2_session_abstract(session);
        void *previous = *abstract;
        *abstract = &context;
        ok = libssh2_userauth_keyboard_interactive(session, user.constData(), &keyboardInteractiveCallback) == 0
            && libssh2_userauth_authenticated(session) != 0;
        *abstract = previous;
        userCancelled = context.cancelled;
    }

    if (!ok) {
        char *errmsg = nullptr;
        libssh2_session_last_error(session, &errmsg, nullptr, 0);
        if (cancelled)
            *cancelled = userCancelled;
        if (error) {
            if (userCancelled)
                *error = QStringLiteral("Cancelled");
            else if (!agentProblem.isEmpty())
                *error = QStringLiteral("Authentication failed: %1").arg(agentProblem);
            else
                *error = QStringLiteral("Authentication failed: %1").arg(QString::fromUtf8(errmsg ? errmsg : "unknown error"));
        }
    }

    return ok;
}

bool isConnectionError(LIBSSH2_SESSION *session)
{
    switch (libssh2_session_last_errno(session)) {
    case LIBSSH2_ERROR_SOCKET_NONE:
    case LIBSSH2_ERROR_SOCKET_SEND:
    case LIBSSH2_ERROR_SOCKET_RECV:
    case LIBSSH2_ERROR_SOCKET_DISCONNECT:
    case LIBSSH2_ERROR_SOCKET_TIMEOUT:
    case LIBSSH2_ERROR_BAD_SOCKET:
    case LIBSSH2_ERROR_TIMEOUT:
    case LIBSSH2_ERROR_CHANNEL_CLOSED:
    case LIBSSH2_ERROR_CHANNEL_EOF_SENT:
        return true;
    default:
        return false;
    }
}

} // namespace SshConnectHelper
