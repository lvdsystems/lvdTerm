// The command line, a saved connection's round trip through JSON, the
// serial line ending, and session logs (name pattern, rotation by size).
// Usage: test_core <workdir>
#include <QApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QJsonObject>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>

#include <cstdio>

#include "core/AppSettings.h"
#include "core/CommandLine.h"
#include "core/ConnectionProfile.h"
#include "sftp/SftpFileSource.h"
#include "terminal/TerminalView.h"
#include "transports/loopback/LoopbackTransport.h"
#include "transports/serial/SerialTransport.h"

static int failures = 0;
#define CHECK(cond)                                                                                                                         \
    do {                                                                                                                                    \
        if (!(cond)) {                                                                                                                      \
            ++failures;                                                                                                                     \
            std::printf("FAIL line %d: %s\n", __LINE__, #cond);                                                                             \
        }                                                                                                                                   \
    } while (0)

static void wait(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

int main(int argc, char **argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    QApplication app(argc, argv);
    const QString work = QString::fromLocal8Bit(argv[1]);
    QDir(work).removeRecursively();
    QDir().mkpath(work);
    QStandardPaths::setTestModeEnabled(true);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, work + QStringLiteral("/settings"));

    // ---- a remote file's name as a local one: never a path
    {
        auto local = [](const char *name) { return sftpLocalName(QString::fromUtf8(name)); };
        CHECK(local("report 1.txt") == QStringLiteral("report 1.txt") && local(".bashrc") == QStringLiteral(".bashrc"));
        for (const char *name : {"", ".", "..", "../x", "/etc/passwd", "a/b"}) {
            const QString safe = local(name);
            CHECK(!safe.isEmpty() && safe != QStringLiteral(".") && safe != QStringLiteral("..") && !safe.contains(QLatin1Char('/')));
        }
#ifdef _WIN32
        CHECK(local("..\\..\\evil.exe") == QStringLiteral(".._.._evil.exe"));
        CHECK(local("C:\\x") == QStringLiteral("C__x") && local("12:30?.log") == QStringLiteral("12_30_.log"));
        CHECK(local("end. .") == QStringLiteral("end") && local("...") == QStringLiteral("_"));
        CHECK(local("nul") == QStringLiteral("_nul") && local("COM1.txt") == QStringLiteral("_COM1.txt") && local("COM10") == QStringLiteral("COM10"));
        SftpLocalNames names;
        CHECK(names.add(QStringLiteral("README.txt")) == QStringLiteral("README.txt"));
        CHECK(names.add(QStringLiteral("readme.txt")) == QStringLiteral("readme (2).txt"));
        CHECK(names.add(QStringLiteral("ReadMe.txt")) == QStringLiteral("ReadMe (3).txt"));
#else
        CHECK(local("a:b?") == QStringLiteral("a:b?"));
#endif
    }

    // ---- command line
    {
        using Type = ConnectionProfile::Type;
        auto parse = [](const char *line) { return CommandLine::parse(QString::fromLatin1(line).split(QLatin1Char(' '), Qt::SkipEmptyParts)); };

        CHECK(parse("").isEmpty() && parse("").errors.isEmpty());
        CHECK(parse("--help").help && parse("-h").help && parse("--version").version);

        auto r = parse("ssh root@host.example.org");
        CHECK(r.errors.isEmpty() && r.connections.size() == 1);
        CHECK(r.connections[0].type == Type::Ssh && r.connections[0].ssh.host == QStringLiteral("host.example.org"));
        CHECK(r.connections[0].ssh.username == QStringLiteral("root") && r.connections[0].ssh.port == 22);
        CHECK(!r.connections[0].ssh.promptForUsername && r.connections[0].ssh.promptForPassword);
        CHECK(r.connections[0].name == QStringLiteral("root@host.example.org"));

        r = parse("ssh host:2222");
        CHECK(r.connections.size() == 1 && r.connections[0].ssh.port == 2222 && r.connections[0].ssh.promptForUsername);
        r = parse("ssh -p 2200 -l admin 10.0.0.1");
        CHECK(r.errors.isEmpty() && r.connections.size() == 1 && r.connections[0].ssh.port == 2200);
        CHECK(r.connections[0].ssh.username == QStringLiteral("admin") && r.connections[0].ssh.host == QStringLiteral("10.0.0.1"));
        r = parse("ssh://me:secret@[fe80::1]:2022/");
        CHECK(r.errors.isEmpty() && r.connections.size() == 1 && r.connections[0].ssh.host == QStringLiteral("fe80::1"));
        CHECK(r.connections[0].ssh.port == 2022 && r.connections[0].ssh.username == QStringLiteral("me"));
        CHECK(r.connections[0].ssh.password.isEmpty()); // never from the command line
        r = parse("ssh ::1");
        CHECK(r.connections.size() == 1 && r.connections[0].ssh.host == QStringLiteral("::1"));

        r = parse("telnet switch:2323 serial COM3 9600 vnc pc:1 rdp CORP\\me@win:3390");
        CHECK(r.errors.isEmpty() && r.connections.size() == 4);
        if (r.connections.size() == 4) {
            CHECK(r.connections[0].type == Type::Telnet && r.connections[0].telnetHost == QStringLiteral("switch") && r.connections[0].telnetPort == 2323);
            CHECK(r.connections[1].type == Type::Serial && r.connections[1].serial.portName == QStringLiteral("COM3") && r.connections[1].serial.baudRate == 9600);
            CHECK(r.connections[2].type == Type::Vnc && r.connections[2].vnc.host == QStringLiteral("pc") && r.connections[2].vnc.port == 5901);
            CHECK(r.connections[3].type == Type::Rdp && r.connections[3].rdp.host == QStringLiteral("win") && r.connections[3].rdp.port == 3390);
            CHECK(r.connections[3].rdp.domain == QStringLiteral("CORP") && r.connections[3].rdp.username == QStringLiteral("me"));
        }
        r = parse("serial /dev/ttyUSB0:57600 vnc pc:5902");
        CHECK(r.connections.size() == 2 && r.connections[0].serial.portName == QStringLiteral("/dev/ttyUSB0") && r.connections[0].serial.baudRate == 57600);
        CHECK(r.connections.size() == 2 && r.connections[1].vnc.port == 5902);

        r = CommandLine::parse({QStringLiteral("--profile"), QStringLiteral("My Server"), QStringLiteral("--profile=Prod/db"), QStringLiteral("-P"), QStringLiteral("x")});
        CHECK(r.errors.isEmpty() && r.profileNames == QStringList({QStringLiteral("My Server"), QStringLiteral("Prod/db"), QStringLiteral("x")}));

        CHECK(parse("ssh").errors.size() == 1 && parse("ssh").connections.isEmpty());
        CHECK(parse("ssh host:99999").errors.size() == 1);
        CHECK(parse("ssh -p abc host").errors.size() == 1 && parse("ssh -p abc host").connections.isEmpty());
        CHECK(parse("serial COM3 fast").errors.size() == 1);
        CHECK(parse("--profile").errors.size() == 1);
        CHECK(parse("bogus ssh host").errors.size() == 1 && parse("bogus ssh host").connections.size() == 1);
        CHECK(!CommandLine::helpText().isEmpty());

        // --profile NAME against the saved connections
        QVector<ConnectionProfile> saved(3);
        saved[0].name = QStringLiteral("db");
        saved[0].folder = QStringLiteral("Prod");
        saved[1].name = QStringLiteral("db");
        saved[1].folder = QStringLiteral("Test");
        saved[2].name = QStringLiteral("Router");
        bool ambiguous = true;
        CHECK(CommandLine::findProfile(saved, QStringLiteral("router"), &ambiguous) == &saved[2] && !ambiguous);
        CHECK(CommandLine::findProfile(saved, QStringLiteral("test/DB"), &ambiguous) == &saved[1] && !ambiguous);
        CHECK(CommandLine::findProfile(saved, QStringLiteral("Prod\\db"), &ambiguous) == &saved[0] && !ambiguous);
        CHECK(CommandLine::findProfile(saved, QStringLiteral("db"), &ambiguous) == &saved[0] && ambiguous);
        CHECK(CommandLine::findProfile(saved, QStringLiteral("nope"), &ambiguous) == nullptr);
    }

    // ---- the SFTP dock's download folder
    {
        AppSettings &settings = AppSettings::instance();
        const QString downloads = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
        settings.setLastDownloadDirectory(work);
        CHECK(settings.lastDownloadDirectory() == work);
        settings.setLastDownloadDirectory(work + QStringLiteral("/gone")); // deleted since, or an unplugged drive
        CHECK(settings.lastDownloadDirectory() == downloads);
    }

    // ---- serial line ending
    using LE = SerialPortSettings::LineEnding;
    CHECK(SerialTransport::outgoing("ls\r", LE::Cr) == "ls\r");
    CHECK(SerialTransport::outgoing("ls\r", LE::Lf) == "ls\n");
    CHECK(SerialTransport::outgoing("a\rb\r", LE::CrLf) == "a\r\nb\r\n");
    CHECK(SerialTransport::outgoing("abc", LE::CrLf) == "abc");

    // ---- profile round trip
    ConnectionProfile p;
    p.type = ConnectionProfile::Type::Serial;
    p.name = QStringLiteral("rack 3: console/A");
    p.serial.portName = QStringLiteral("COM7");
    p.serial.lineEnding = LE::CrLf;
    p.serial.localEcho = true;
    p.serial.dtr = false;
    p.serial.rts = true;
    p.logSessionToFile = true;
    p.logFilePath = work + QStringLiteral("/logs/%N_%H_%D_%T_100%%_%x.log");
    p.logMaxSizeMb = 7;
    const ConnectionProfile q = ConnectionProfile::fromJson(p.toJson());
    CHECK(q.serial.lineEnding == LE::CrLf && q.serial.localEcho && !q.serial.dtr && q.serial.rts);
    CHECK(q.logMaxSizeMb == 7 && q.logFilePath == p.logFilePath);
    QJsonObject old = p.toJson();
    QJsonObject oldSerial = old[QStringLiteral("serial")].toObject();
    for (const char *key : {"lineEnding", "localEcho", "dtr", "rts"})
        oldSerial.remove(QLatin1String(key));
    old[QStringLiteral("serial")] = oldSerial;
    old.remove(QStringLiteral("logMaxSizeMb"));
    const ConnectionProfile o = ConnectionProfile::fromJson(old); // a 1.1 file
    std::printf("serial json keys: %s\n", qPrintable(p.toJson()[QStringLiteral("serial")].toObject().keys().join(QLatin1Char(' '))));
    CHECK(o.serial.lineEnding == LE::Cr && !o.serial.localEcho && o.serial.dtr && o.serial.rts && o.logMaxSizeMb == 0);

    // ---- log name
    const QString expanded = TerminalView::expandLogPath(p.logFilePath, p);
    std::printf("log path: %s\n", qPrintable(expanded));
    const QString name = expanded.mid(work.size() + 6);
    CHECK(name.startsWith(QStringLiteral("rack 3_ console_A_COM7_20")));
    CHECK(name.endsWith(QStringLiteral("_100%_%x.log")));
    CHECK(TerminalView::expandLogPath(QStringLiteral("C:/x/plain.log"), p) == QStringLiteral("C:/x/plain.log"));
    CHECK(TerminalView::expandLogPath(QStringLiteral("a%"), p) == QStringLiteral("a%"));

    // ---- logging into a folder that is not there yet, with rotation
    auto factory = [] { return static_cast<Transport *>(new LoopbackTransport()); };
    TerminalView view(factory(), factory, std::nullopt, std::nullopt);
    view.setAttribute(Qt::WA_DontShowOnScreen);
    view.resize(600, 300);
    view.show();
    view.connectToHost();
    const QString path = work + QStringLiteral("/deep/er/rot.log");
    view.startLogging(path, false, 1000);
    CHECK(view.isLogging());
    const QByteArray chunk = QByteArray(398, 'x') + "\r\n"; // 400 bytes
    for (int i = 0; i < 20; ++i) {                        // 8000 bytes: 3 chunks a file
        view.sendBytes(chunk);
        wait(20);
    }
    view.stopLogging();
    qint64 total = 0;
    for (const QString &suffix : {QString(), QStringLiteral(".1"), QStringLiteral(".2"), QStringLiteral(".3"), QStringLiteral(".4"),
                                  QStringLiteral(".5"), QStringLiteral(".6")}) {
        const QFileInfo info(path + suffix);
        std::printf("  rot.log%s: %s %lld\n", qPrintable(suffix), info.exists() ? "exists" : "-", static_cast<long long>(info.size()));
        if (info.exists())
            total += info.size();
    }
    CHECK(QFileInfo(path + QStringLiteral(".5")).exists());
    CHECK(!QFileInfo(path + QStringLiteral(".6")).exists());
    CHECK(QFileInfo(path + QStringLiteral(".1")).size() == 1200);
    CHECK(QFileInfo(path).size() > 0 && QFileInfo(path).size() <= 1200);
    std::printf("kept %lld bytes of 8000\n", static_cast<long long>(total));

    // no limit: one file
    const QString single = work + QStringLiteral("/single.log");
    view.startLogging(single);
    for (int i = 0; i < 5; ++i) {
        view.sendBytes(chunk);
        wait(20);
    }
    view.stopLogging();
    CHECK(QFileInfo(single).size() == 2000 && !QFileInfo(single + QStringLiteral(".1")).exists());

    std::printf(failures ? "FAILED: %d\n" : "ALL OK\n", failures);
    return failures ? 1 : 0;
}
