#include "CommandLine.h"

#include <QUrl>

namespace CommandLine
{
namespace
{
struct Target
{
    QString user;
    QString host;
    int port = 0; // 0 = not given
    bool ok = false;
};

// [scheme://][user@]host[:port], host possibly an IPv6 address in brackets.
Target parseTarget(QString text, const QString &scheme)
{
    Target target;
    const QString prefix = scheme + QStringLiteral("://");
    if (text.startsWith(prefix, Qt::CaseInsensitive))
        text = text.mid(prefix.size());
    while (text.endsWith(QLatin1Char('/')))
        text.chop(1);

    const int at = text.lastIndexOf(QLatin1Char('@'));
    if (at >= 0) {
        target.user = text.left(at);
        text = text.mid(at + 1);
        // user:password@host - the password is not taken from here.
        const int colon = target.user.indexOf(QLatin1Char(':'));
        if (colon >= 0)
            target.user.truncate(colon);
    }

    QString port;
    if (text.startsWith(QLatin1Char('['))) {
        const int close = text.indexOf(QLatin1Char(']'));
        if (close < 0)
            return target;
        target.host = text.mid(1, close - 1);
        const QString rest = text.mid(close + 1);
        if (rest.startsWith(QLatin1Char(':')))
            port = rest.mid(1);
        else if (!rest.isEmpty())
            return target;
    } else if (text.count(QLatin1Char(':')) == 1) {
        const int colon = text.indexOf(QLatin1Char(':'));
        target.host = text.left(colon);
        port = text.mid(colon + 1);
    } else {
        target.host = text; // a name, an IPv4 address, or a bare IPv6 one
    }

    if (!port.isEmpty()) {
        bool isNumber = false;
        target.port = port.toInt(&isNumber);
        if (!isNumber || target.port < 1 || target.port > 65535)
            return target;
    }
    target.ok = !target.host.isEmpty() && !target.host.contains(QLatin1Char(' '));
    return target;
}

bool isCommand(const QString &word)
{
    static const QStringList commands = {QStringLiteral("ssh"), QStringLiteral("telnet"), QStringLiteral("serial"), QStringLiteral("vnc"),
                                         QStringLiteral("rdp")};
    return commands.contains(word.toLower());
}
} // namespace

Request parse(const QStringList &arguments)
{
    Request request;
    int i = 0;
    const int count = arguments.size();
    auto hasValue = [&] { return i + 1 < count; };

    while (i < count) {
        const QString argument = arguments.at(i);
        const QString word = argument.toLower();

        if (word == QLatin1String("-h") || word == QLatin1String("--help") || word == QLatin1String("-?") || word == QLatin1String("/?")) {
            request.help = true;
            ++i;
            continue;
        }
        if (word == QLatin1String("-v") || word == QLatin1String("--version")) {
            request.version = true;
            ++i;
            continue;
        }
        if (word.startsWith(QLatin1String("--profile="))) {
            request.profileNames << argument.mid(10);
            ++i;
            continue;
        }
        if (word == QLatin1String("--profile") || argument == QLatin1String("-P")) {
            if (!hasValue()) {
                request.errors << QStringLiteral("%1 needs the name of a saved connection").arg(argument);
                break;
            }
            request.profileNames << arguments.at(i + 1);
            i += 2;
            continue;
        }

        // ssh://user@host given alone, as a link handler would.
        QString command = word;
        QStringList words;
        const int schemeEnd = argument.indexOf(QLatin1String("://"));
        if (schemeEnd > 0 && isCommand(argument.left(schemeEnd))) {
            command = argument.left(schemeEnd).toLower();
            words << argument;
            ++i;
        } else if (isCommand(word)) {
            ++i;
        } else {
            request.errors << QStringLiteral("Not understood: %1").arg(argument);
            ++i;
            continue;
        }

        // The command's own words: up to the next command or option.
        int port = 0;
        QString user;
        bool bad = false;
        while (i < count) {
            const QString next = arguments.at(i);
            if ((next == QLatin1String("-p") || next == QLatin1String("--port")) && hasValue()) {
                bool isNumber = false;
                port = arguments.at(i + 1).toInt(&isNumber);
                if (!isNumber || port < 1 || port > 65535) {
                    request.errors << QStringLiteral("Not a port number: %1").arg(arguments.at(i + 1));
                    bad = true;
                }
                i += 2;
                continue;
            }
            if ((next == QLatin1String("-l") || next == QLatin1String("--user")) && hasValue()) {
                user = arguments.at(i + 1);
                i += 2;
                continue;
            }
            if (next.startsWith(QLatin1Char('-')) || isCommand(next))
                break;
            words << next;
            ++i;
        }
        if (bad)
            continue;
        if (words.isEmpty()) {
            request.errors << (command == QLatin1String("serial") ? QStringLiteral("serial needs a port, e.g. serial COM3 115200")
                                                                  : QStringLiteral("%1 needs a host, e.g. %1 host.example.org").arg(command));
            continue;
        }

        ConnectionProfile profile;
        if (command == QLatin1String("serial")) {
            // serial COM3 115200, or serial COM3:115200
            QString portName = words.at(0);
            QString baud = words.value(1);
            const int colon = portName.lastIndexOf(QLatin1Char(':'));
            if (baud.isEmpty() && colon > 0) {
                baud = portName.mid(colon + 1);
                portName.truncate(colon);
            }
            profile.type = ConnectionProfile::Type::Serial;
            profile.serial.portName = portName;
            if (!baud.isEmpty()) {
                bool isNumber = false;
                const int rate = baud.toInt(&isNumber);
                if (!isNumber || rate <= 0) {
                    request.errors << QStringLiteral("Not a baud rate: %1").arg(baud);
                    continue;
                }
                profile.serial.baudRate = rate;
            }
            if (words.size() > 2)
                request.errors << QStringLiteral("Not understood: %1").arg(words.mid(2).join(QLatin1Char(' ')));
            profile.name = portName;
            request.connections << profile;
            continue;
        }

        Target target = parseTarget(words.at(0), command);
        if (!target.ok) {
            request.errors << QStringLiteral("Not a host: %1").arg(words.at(0));
            continue;
        }
        if (words.size() > 1)
            request.errors << QStringLiteral("Not understood: %1").arg(words.mid(1).join(QLatin1Char(' ')));
        if (!user.isEmpty())
            target.user = user;
        if (port > 0)
            target.port = port;

        profile.name = target.user.isEmpty() ? target.host : QStringLiteral("%1@%2").arg(target.user, target.host);
        if (command == QLatin1String("ssh")) {
            profile.type = ConnectionProfile::Type::Ssh;
            profile.ssh.host = target.host;
            if (target.port > 0)
                profile.ssh.port = static_cast<quint16>(target.port);
            profile.ssh.username = target.user;
            profile.ssh.promptForUsername = target.user.isEmpty();
            profile.ssh.promptForPassword = true;
        } else if (command == QLatin1String("telnet")) {
            profile.type = ConnectionProfile::Type::Telnet;
            profile.telnetHost = target.host;
            if (target.port > 0)
                profile.telnetPort = static_cast<quint16>(target.port);
        } else if (command == QLatin1String("vnc")) {
            profile.type = ConnectionProfile::Type::Vnc;
            profile.vnc.host = target.host;
            // host:1 is display 1, as VNC viewers have it.
            if (target.port > 0)
                profile.vnc.port = static_cast<quint16>(target.port < 100 ? 5900 + target.port : target.port);
        } else {
            profile.type = ConnectionProfile::Type::Rdp;
            profile.rdp.host = target.host;
            if (target.port > 0)
                profile.rdp.port = static_cast<quint16>(target.port);
            // DOMAIN\user
            const int slash = target.user.indexOf(QLatin1Char('\\'));
            if (slash > 0) {
                profile.rdp.domain = target.user.left(slash);
                profile.rdp.username = target.user.mid(slash + 1);
            } else {
                profile.rdp.username = target.user;
            }
        }
        request.connections << profile;
    }
    return request;
}

QString helpText()
{
    return QStringLiteral("Usage: lvdterm [what to open] ...\n"
                          "\n"
                          "  --profile NAME            a saved connection, by its name or folder/name\n"
                          "  ssh [user@]host[:port]    an SSH session (also ssh://user@host:port, -p PORT, -l USER)\n"
                          "  telnet host[:port]        a Telnet session\n"
                          "  serial PORT [BAUD]        a serial port, e.g. serial COM3 115200\n"
                          "  vnc host[:display]        a VNC remote desktop (host:1 is display 1, host:5901 a port)\n"
                          "  rdp [user@]host[:port]    a Windows remote desktop\n"
                          "\n"
                          "  --help                    this text\n"
                          "  --version                 the version\n"
                          "\n"
                          "Several can be given: each opens in its own tab.\n"
                          "Passwords are asked for, never taken from the command line.\n");
}

const ConnectionProfile *findProfile(const QVector<ConnectionProfile> &profiles, const QString &name, bool *ambiguous)
{
    if (ambiguous)
        *ambiguous = false;
    QString wanted = name.trimmed();
    wanted.replace(QLatin1Char('\\'), QLatin1Char('/'));
    while (wanted.startsWith(QLatin1Char('/')))
        wanted.remove(0, 1);

    // The full path first: it says more than the name alone.
    const ConnectionProfile *found = nullptr;
    for (int pass = 0; pass < 2 && !found; ++pass) {
        for (const ConnectionProfile &profile : profiles) {
            const QString candidate = pass == 0 && !profile.folder.isEmpty() ? profile.folder + QLatin1Char('/') + profile.name : profile.name;
            if (candidate.compare(wanted, Qt::CaseInsensitive) != 0)
                continue;
            if (found) {
                if (ambiguous)
                    *ambiguous = true;
                break;
            }
            found = &profile;
        }
    }
    return found;
}
} // namespace CommandLine
