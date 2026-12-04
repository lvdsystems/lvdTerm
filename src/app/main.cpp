#include <libssh2.h>

#ifndef _WIN32
#include <csignal>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <QApplication>
#include <QByteArray>
#include <QDebug>
#include <QFontDatabase>
#include <QIcon>
#include <QMessageBox>
#include <QStyleFactory>
#include <QTimer>

#include <cstdio>
#ifdef _WIN32
#include <windows.h>
#endif

#include "MainWindow.h"
#include "Theme.h"
#include "Version.h"
#include "core/HangWatchdog.h"
#include "core/AppSettings.h"
#include "core/CommandLine.h"
#include "core/ThreadReaper.h"
#include "terminal/KeyboardProfiles.h"
#include "transports/ssh/SshConnectionSettings.h"

#ifndef _WIN32
namespace
{
bool isSocket(const QByteArray &path)
{
    struct stat info;
    return stat(path.constData(), &info) == 0 && S_ISSOCK(info.st_mode);
}

void ensureSessionBusAddress()
{
    const QByteArray current = qgetenv("DBUS_SESSION_BUS_ADDRESS");
    const QByteArray pathKey = "unix:path=";
    if (!current.isEmpty()) {
        if (!current.startsWith(pathKey))
            return;
        const QList<QByteArray> parts = current.split(',');
        const QByteArray path = parts.first().mid(pathKey.size());
        if (isSocket(path)) {
            QByteArrayList kept;
            for (const QByteArray &part : parts) {
                if (!part.startsWith("guid="))
                    kept << part;
            }
            if (kept.size() != parts.size())
                qputenv("DBUS_SESSION_BUS_ADDRESS", kept.join(','));
            return;
        }
    }

    QByteArray runtimeDir = qgetenv("XDG_RUNTIME_DIR");
    if (runtimeDir.isEmpty())
        runtimeDir = "/run/user/" + QByteArray::number(static_cast<qlonglong>(getuid()));

    const QByteArray socketPath = runtimeDir + "/bus";
    if (isSocket(socketPath))
        qputenv("DBUS_SESSION_BUS_ADDRESS", pathKey + socketPath);
}
} // namespace
#endif

namespace
{
// --help and --version: to the terminal where there is one. A Windows GUI
// program has no standard output unless it was redirected, so there the
// text goes in a message box instead.
void tell(const QString &text)
{
#ifdef _WIN32
    const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!out || out == INVALID_HANDLE_VALUE || GetFileType(out) == FILE_TYPE_UNKNOWN) {
        QMessageBox box(QMessageBox::Information, QStringLiteral("lvdterm"), text);
        box.setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont)); // the help is a table
        box.exec();
        return;
    }
#endif
    std::fputs(text.toLocal8Bit().constData(), stdout);
    std::fflush(stdout);
}
} // namespace

int main(int argc, char *argv[])
{
#ifndef _WIN32
    // A write to a socket whose peer reset the connection raises SIGPIPE
    // on Linux, which kills the process by default - no Windows analog,
    // and not just lvdterm's own send() calls: libssh2's internal socket
    // I/O goes through the same fd, so a dropped SSH connection mid-
    // transfer could otherwise take the whole app down with it.
    signal(SIGPIPE, SIG_IGN);
    ensureSessionBusAddress(); // before QApplication reads it - see above
#endif

    QApplication app(argc, argv);
    QApplication::setStyle(QStyleFactory::create(QStringLiteral("Fusion")));
    QApplication::setApplicationName(QStringLiteral("lvdterm"));
    QApplication::setOrganizationName(QStringLiteral("lvdterm"));
    QApplication::setApplicationVersion(QStringLiteral(LVDTERM_VERSION_STRING));
    QApplication::setWindowIcon(QIcon(QStringLiteral(":/icons/app_icon.png")));

    const CommandLine::Request request = CommandLine::parse(QCoreApplication::arguments().mid(1));
    if (request.help || request.version) {
        tell(request.help ? CommandLine::helpText() : QStringLiteral("lvdterm %1\n").arg(QStringLiteral(LVDTERM_VERSION_STRING)));
        return 0;
    }

    Theme::apply(AppSettings::instance().theme());
    KeyboardProfiles::registerAll(); // before any TerminalSession exists - see KeyboardProfiles.h

    // Needed for SshTransport::promptForPassword's SshCredentialPrompt
    // return value to cross the worker-thread -> GUI-thread blocking
    // queued call (see SshWorker::start()'s retry-on-rejected-password
    // loop) - before any SSH connection can possibly be started.
    qRegisterMetaType<SshCredentialPrompt>("SshCredentialPrompt");
    qRegisterMetaType<SshKeyboardAnswers>("SshKeyboardAnswers"); // likewise, for keyboard-interactive questions

    if (libssh2_init(0) != 0)
        qWarning("libssh2_init() failed; SSH connections will not work");

    HangWatchdog::start();

    MainWindow window;
    window.show();
    // Once the window is up, after the restored session's tabs.
    if (!request.isEmpty() || !request.errors.isEmpty())
        QTimer::singleShot(0, &window, [&window, request] { window.openFromCommandLine(request); });

    const int result = QApplication::exec();

    HangWatchdog::stop();

    // SshTransport/SftpSession hand still-shutting-down worker threads
    // off to ThreadReaper instead of blocking their own destructors (see
    // ThreadReaper.h) - closing every pane/dock above may have left a
    // few of those still running. libssh2_exit() isn't safe to call
    // concurrently with any in-flight libssh2 call, so this is the one
    // place that still waits, bounded, for stragglers before it runs.
    ThreadReaper::waitForAll(20000);

    libssh2_exit();
    return result;
}
