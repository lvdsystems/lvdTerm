#include "ConnectionProfile.h"

#include "Crypto.h"

namespace
{
QString typeToString(ConnectionProfile::Type type)
{
    switch (type) {
    case ConnectionProfile::Type::Serial:
        return QStringLiteral("serial");
    case ConnectionProfile::Type::Telnet:
        return QStringLiteral("telnet");
    case ConnectionProfile::Type::Ssh:
        return QStringLiteral("ssh");
    case ConnectionProfile::Type::Local:
        return QStringLiteral("local");
    case ConnectionProfile::Type::Vnc:
        return QStringLiteral("vnc");
    case ConnectionProfile::Type::Rdp:
        return QStringLiteral("rdp");
    }
    return QStringLiteral("serial");
}

ConnectionProfile::Type typeFromString(const QString &s)
{
    if (s == QStringLiteral("telnet"))
        return ConnectionProfile::Type::Telnet;
    if (s == QStringLiteral("ssh"))
        return ConnectionProfile::Type::Ssh;
    if (s == QStringLiteral("local"))
        return ConnectionProfile::Type::Local;
    if (s == QStringLiteral("vnc"))
        return ConnectionProfile::Type::Vnc;
    if (s == QStringLiteral("rdp"))
        return ConnectionProfile::Type::Rdp;
    return ConnectionProfile::Type::Serial;
}

QString viewerToString(ConnectionProfile::Viewer v)
{
    return v == ConnectionProfile::Viewer::Hex ? QStringLiteral("hex") : QStringLiteral("terminal");
}

ConnectionProfile::Viewer viewerFromString(const QString &s)
{
    return s == QStringLiteral("hex") ? ConnectionProfile::Viewer::Hex : ConnectionProfile::Viewer::Terminal;
}

QString authMethodToString(SshConnectionSettings::AuthMethod m)
{
    switch (m) {
    case SshConnectionSettings::AuthMethod::PublicKey:
        return QStringLiteral("publickey");
    case SshConnectionSettings::AuthMethod::Agent:
        return QStringLiteral("agent");
    case SshConnectionSettings::AuthMethod::Password:
        break;
    }
    return QStringLiteral("password");
}

SshConnectionSettings::AuthMethod authMethodFromString(const QString &s)
{
    if (s == QStringLiteral("agent"))
        return SshConnectionSettings::AuthMethod::Agent;
    return s == QStringLiteral("publickey") ? SshConnectionSettings::AuthMethod::PublicKey : SshConnectionSettings::AuthMethod::Password;
}

// Secrets are never written in the clear: DPAPI-encrypt, then base64 so
// the result is plain JSON text.
QString protectToBase64(const QString &plaintext)
{
    if (plaintext.isEmpty())
        return {};
    return QString::fromLatin1(Crypto::protect(plaintext.toUtf8()).toBase64());
}

QString unprotectFromBase64(const QString &base64)
{
    if (base64.isEmpty())
        return {};
    return QString::fromUtf8(Crypto::unprotect(QByteArray::fromBase64(base64.toLatin1())));
}
} // namespace

QJsonObject ConnectionProfile::toJson() const
{
    QJsonObject o;
    o[QStringLiteral("id")] = id.toString(QUuid::WithoutBraces);
    o[QStringLiteral("name")] = name;
    o[QStringLiteral("folder")] = folder;
    o[QStringLiteral("type")] = typeToString(type);
    o[QStringLiteral("autoReconnect")] = autoReconnect;
    o[QStringLiteral("keyboardProfile")] = keyboardProfile;
    o[QStringLiteral("logSessionToFile")] = logSessionToFile;
    o[QStringLiteral("logFilePath")] = logFilePath;
    o[QStringLiteral("logIncludeTimestamps")] = logIncludeTimestamps;
    if (logMaxSizeMb > 0)
        o[QStringLiteral("logMaxSizeMb")] = logMaxSizeMb;
    o[QStringLiteral("viewer")] = viewerToString(viewer);
    if (!colorScheme.isEmpty())
        o[QStringLiteral("colorScheme")] = colorScheme;
    if (fontSize > 0)
        o[QStringLiteral("fontSize")] = fontSize;

    switch (type) {
    case Type::Serial: {
        QJsonObject s;
        s[QStringLiteral("portName")] = serial.portName;
        s[QStringLiteral("baudRate")] = serial.baudRate;
        s[QStringLiteral("dataBits")] = static_cast<int>(serial.dataBits);
        s[QStringLiteral("parity")] = static_cast<int>(serial.parity);
        s[QStringLiteral("stopBits")] = static_cast<int>(serial.stopBits);
        s[QStringLiteral("flowControl")] = static_cast<int>(serial.flowControl);
        s[QStringLiteral("lineEnding")] = static_cast<int>(serial.lineEnding);
        s[QStringLiteral("localEcho")] = serial.localEcho;
        s[QStringLiteral("dtr")] = serial.dtr;
        s[QStringLiteral("rts")] = serial.rts;
        o[QStringLiteral("serial")] = s;
        break;
    }
    case Type::Telnet: {
        QJsonObject t;
        t[QStringLiteral("host")] = telnetHost;
        t[QStringLiteral("port")] = telnetPort;
        t[QStringLiteral("rawMode")] = rawMode;
        o[QStringLiteral("telnet")] = t;
        break;
    }
    case Type::Ssh: {
        QJsonObject s;
        s[QStringLiteral("host")] = ssh.host;
        s[QStringLiteral("port")] = ssh.port;
        s[QStringLiteral("username")] = ssh.username;
        s[QStringLiteral("promptForUsername")] = ssh.promptForUsername;
        s[QStringLiteral("authMethod")] = authMethodToString(ssh.authMethod);
        s[QStringLiteral("privateKeyPath")] = ssh.privateKeyPath;
        s[QStringLiteral("passwordProtected")] = protectToBase64(ssh.password);
        s[QStringLiteral("promptForPassword")] = ssh.promptForPassword;
        s[QStringLiteral("passphraseProtected")] = protectToBase64(ssh.passphrase);
        s[QStringLiteral("forwardX11")] = ssh.forwardX11;
        o[QStringLiteral("ssh")] = s;
        break;
    }
    case Type::Local: {
        QJsonObject l;
        l[QStringLiteral("shell")] = localShell;
        o[QStringLiteral("local")] = l;
        break;
    }
    case Type::Vnc: {
        QJsonObject v;
        v[QStringLiteral("host")] = vnc.host;
        v[QStringLiteral("port")] = vnc.port;
        v[QStringLiteral("passwordProtected")] = protectToBase64(vnc.password);
        o[QStringLiteral("vnc")] = v;
        break;
    }
    case Type::Rdp: {
        QJsonObject r;
        r[QStringLiteral("host")] = rdp.host;
        r[QStringLiteral("port")] = rdp.port;
        r[QStringLiteral("username")] = rdp.username;
        r[QStringLiteral("domain")] = rdp.domain;
        r[QStringLiteral("passwordProtected")] = protectToBase64(rdp.password);
        r[QStringLiteral("desktopWidth")] = rdp.desktopWidth;
        r[QStringLiteral("desktopHeight")] = rdp.desktopHeight;
        o[QStringLiteral("rdp")] = r;
        break;
    }
    }

    return o;
}

ConnectionProfile ConnectionProfile::fromJson(const QJsonObject &object)
{
    ConnectionProfile p;
    p.id = QUuid(object[QStringLiteral("id")].toString());
    if (p.id.isNull())
        p.id = QUuid::createUuid();
    p.name = object[QStringLiteral("name")].toString();
    p.folder = object[QStringLiteral("folder")].toString();
    p.type = typeFromString(object[QStringLiteral("type")].toString());
    p.autoReconnect = object[QStringLiteral("autoReconnect")].toBool(true);
    p.keyboardProfile = object[QStringLiteral("keyboardProfile")].toString();
    p.logSessionToFile = object[QStringLiteral("logSessionToFile")].toBool(false);
    p.logFilePath = object[QStringLiteral("logFilePath")].toString();
    p.logIncludeTimestamps = object[QStringLiteral("logIncludeTimestamps")].toBool(false);
    p.logMaxSizeMb = qMax(0, object[QStringLiteral("logMaxSizeMb")].toInt(0));
    p.viewer = viewerFromString(object[QStringLiteral("viewer")].toString());
    p.colorScheme = object[QStringLiteral("colorScheme")].toString();
    p.fontSize = object[QStringLiteral("fontSize")].toInt(0);

    switch (p.type) {
    case Type::Serial: {
        const QJsonObject s = object[QStringLiteral("serial")].toObject();
        p.serial.portName = s[QStringLiteral("portName")].toString();
        p.serial.baudRate = s[QStringLiteral("baudRate")].toInt(QSerialPort::Baud115200);
        p.serial.dataBits = static_cast<QSerialPort::DataBits>(s[QStringLiteral("dataBits")].toInt(QSerialPort::Data8));
        p.serial.parity = static_cast<QSerialPort::Parity>(s[QStringLiteral("parity")].toInt(QSerialPort::NoParity));
        p.serial.stopBits = static_cast<QSerialPort::StopBits>(s[QStringLiteral("stopBits")].toInt(QSerialPort::OneStop));
        p.serial.flowControl = static_cast<QSerialPort::FlowControl>(s[QStringLiteral("flowControl")].toInt(QSerialPort::NoFlowControl));
        p.serial.lineEnding = static_cast<SerialPortSettings::LineEnding>(qBound(0, s[QStringLiteral("lineEnding")].toInt(0), 2));
        p.serial.localEcho = s[QStringLiteral("localEcho")].toBool(false);
        p.serial.dtr = s[QStringLiteral("dtr")].toBool(true);
        p.serial.rts = s[QStringLiteral("rts")].toBool(true);
        break;
    }
    case Type::Telnet: {
        const QJsonObject t = object[QStringLiteral("telnet")].toObject();
        p.telnetHost = t[QStringLiteral("host")].toString();
        p.telnetPort = static_cast<quint16>(t[QStringLiteral("port")].toInt(23));
        p.rawMode = t[QStringLiteral("rawMode")].toBool(false);
        break;
    }
    case Type::Ssh: {
        const QJsonObject s = object[QStringLiteral("ssh")].toObject();
        p.ssh.host = s[QStringLiteral("host")].toString();
        p.ssh.port = static_cast<quint16>(s[QStringLiteral("port")].toInt(22));
        p.ssh.username = s[QStringLiteral("username")].toString();
        p.ssh.promptForUsername = s[QStringLiteral("promptForUsername")].toBool(false);
        p.ssh.authMethod = authMethodFromString(s[QStringLiteral("authMethod")].toString());
        p.ssh.privateKeyPath = s[QStringLiteral("privateKeyPath")].toString();
        p.ssh.password = unprotectFromBase64(s[QStringLiteral("passwordProtected")].toString());
        p.ssh.promptForPassword = s[QStringLiteral("promptForPassword")].toBool(false);
        p.ssh.passphrase = unprotectFromBase64(s[QStringLiteral("passphraseProtected")].toString());
        p.ssh.forwardX11 = s[QStringLiteral("forwardX11")].toBool(true);
        break;
    }
    case Type::Local:
        p.localShell = object[QStringLiteral("local")].toObject()[QStringLiteral("shell")].toString();
        break;
    case Type::Vnc: {
        const QJsonObject v = object[QStringLiteral("vnc")].toObject();
        p.vnc.host = v[QStringLiteral("host")].toString();
        p.vnc.port = static_cast<quint16>(v[QStringLiteral("port")].toInt(5900));
        p.vnc.password = unprotectFromBase64(v[QStringLiteral("passwordProtected")].toString());
        break;
    }
    case Type::Rdp: {
        const QJsonObject r = object[QStringLiteral("rdp")].toObject();
        p.rdp.host = r[QStringLiteral("host")].toString();
        p.rdp.port = static_cast<quint16>(r[QStringLiteral("port")].toInt(3389));
        p.rdp.username = r[QStringLiteral("username")].toString();
        p.rdp.domain = r[QStringLiteral("domain")].toString();
        p.rdp.password = unprotectFromBase64(r[QStringLiteral("passwordProtected")].toString());
        p.rdp.desktopWidth = r[QStringLiteral("desktopWidth")].toInt(1280);
        p.rdp.desktopHeight = r[QStringLiteral("desktopHeight")].toInt(800);
        break;
    }
    }

    return p;
}
