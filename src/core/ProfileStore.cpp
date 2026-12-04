#include "ProfileStore.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QStandardPaths>

#include <algorithm>

ProfileStore::ProfileStore(QObject *parent) : QObject(parent)
{
    load();
}

QString ProfileStore::storagePath()
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir().mkpath(dir);
    return dir + QStringLiteral("/connections.json");
}

void ProfileStore::load()
{
    QFile file(storagePath());
    if (!file.open(QIODevice::ReadOnly))
        return;

    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    m_profiles.clear();
    m_emptyFolders.clear();

    if (doc.isArray()) {
        // Pre-empty-folders format: a bare array of profiles.
        for (const QJsonValue &v : doc.array()) {
            if (v.isObject())
                m_profiles.append(ConnectionProfile::fromJson(v.toObject()));
        }
    } else if (doc.isObject()) {
        const QJsonObject root = doc.object();
        for (const QJsonValue &v : root.value(QStringLiteral("profiles")).toArray()) {
            if (v.isObject())
                m_profiles.append(ConnectionProfile::fromJson(v.toObject()));
        }
        for (const QJsonValue &v : root.value(QStringLiteral("emptyFolders")).toArray()) {
            if (v.isString())
                m_emptyFolders.append(v.toString());
        }
    }
}

void ProfileStore::save()
{
    QJsonArray profilesArray;
    for (const ConnectionProfile &p : m_profiles)
        profilesArray.append(p.toJson());

    QJsonArray emptyFoldersArray;
    for (const QString &folder : m_emptyFolders)
        emptyFoldersArray.append(folder);

    QJsonObject root;
    root[QStringLiteral("profiles")] = profilesArray;
    root[QStringLiteral("emptyFolders")] = emptyFoldersArray;

    QFile file(storagePath());
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return;

    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
}

void ProfileStore::addProfile(const ConnectionProfile &profile)
{
    m_profiles.append(profile);
    save();
    emit changed();
}

void ProfileStore::updateProfile(const ConnectionProfile &profile)
{
    for (ConnectionProfile &p : m_profiles) {
        if (p.id == profile.id) {
            p = profile;
            save();
            emit changed();
            return;
        }
    }
}

void ProfileStore::removeProfile(const QUuid &id)
{
    const auto before = m_profiles.size();
    m_profiles.removeIf([&id](const ConnectionProfile &p) { return p.id == id; });
    if (m_profiles.size() != before) {
        save();
        emit changed();
    }
}

void ProfileStore::renameFolder(const QString &oldPath, const QString &newPath)
{
    if (oldPath == newPath)
        return;

    bool anyChanged = false;
    for (ConnectionProfile &p : m_profiles) {
        if (p.folder == oldPath) {
            p.folder = newPath;
            anyChanged = true;
        } else if (p.folder.startsWith(oldPath + QLatin1Char('/'))) {
            p.folder = newPath + p.folder.mid(oldPath.size());
            anyChanged = true;
        }
    }

    if (anyChanged) {
        save();
        emit changed();
    }
}

void ProfileStore::addEmptyFolder(const QString &path)
{
    if (path.isEmpty() || m_emptyFolders.contains(path))
        return;

    m_emptyFolders.append(path);
    save();
    emit changed();
}

void ProfileStore::removeFolder(const QString &path)
{
    if (path.isEmpty())
        return;

    const auto matches = [&path](const QString &folder) { return folder == path || folder.startsWith(path + QLatin1Char('/')); };

    const auto profileCountBefore = m_profiles.size();
    m_profiles.removeIf([&](const ConnectionProfile &p) { return matches(p.folder); });

    const auto emptyCountBefore = m_emptyFolders.size();
    m_emptyFolders.removeIf(matches);

    if (m_profiles.size() != profileCountBefore || m_emptyFolders.size() != emptyCountBefore) {
        save();
        emit changed();
    }
}

QStringList ProfileStore::allFolders() const
{
    QSet<QString> folders;
    auto addWithAncestors = [&folders](const QString &path) {
        QString prefix;
        for (const QString &part : path.split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
            prefix += prefix.isEmpty() ? part : QLatin1Char('/') + part;
            folders.insert(prefix);
        }
    };

    for (const ConnectionProfile &p : m_profiles)
        addWithAncestors(p.folder);
    for (const QString &folder : m_emptyFolders)
        addWithAncestors(folder);

    QStringList sorted(folders.begin(), folders.end());
    sorted.sort(Qt::CaseInsensitive);
    return sorted;
}

namespace
{
const char *const kSecretSections[] = {"ssh", "vnc", "rdp"};

// A profile as it goes into an export: without the secrets encrypted for
// this account and, if asked for, with them in plain text instead.
QJsonObject exportedJson(const ConnectionProfile &profile, bool includePasswords)
{
    QJsonObject object = profile.toJson();
    for (const char *section : kSecretSections) {
        const QString key = QString::fromLatin1(section);
        if (!object.contains(key))
            continue;
        QJsonObject sub = object.value(key).toObject();
        sub.remove(QStringLiteral("passwordProtected"));
        sub.remove(QStringLiteral("passphraseProtected"));
        object[key] = sub;
    }
    if (!includePasswords)
        return object;

    auto put = [&object](const char *section, const char *name, const QString &secret) {
        if (secret.isEmpty())
            return;
        QJsonObject sub = object.value(QLatin1String(section)).toObject();
        sub[QLatin1String(name)] = secret;
        object[QLatin1String(section)] = sub;
    };
    switch (profile.type) {
    case ConnectionProfile::Type::Ssh:
        put("ssh", "password", profile.ssh.password);
        put("ssh", "passphrase", profile.ssh.passphrase);
        break;
    case ConnectionProfile::Type::Vnc:
        put("vnc", "password", profile.vnc.password);
        break;
    case ConnectionProfile::Type::Rdp:
        put("rdp", "password", profile.rdp.password);
        break;
    default:
        break;
    }
    return object;
}

ConnectionProfile importedProfile(const QJsonObject &object)
{
    // fromJson() reads the secrets this account can decrypt (a
    // connections.json of this very account); plain ones win.
    ConnectionProfile profile = ConnectionProfile::fromJson(object);
    auto plain = [&object](const char *section, const char *name) {
        return object.value(QLatin1String(section)).toObject().value(QLatin1String(name)).toString();
    };
    if (const QString s = plain("ssh", "password"); !s.isEmpty())
        profile.ssh.password = s;
    if (const QString s = plain("ssh", "passphrase"); !s.isEmpty())
        profile.ssh.passphrase = s;
    if (const QString s = plain("vnc", "password"); !s.isEmpty())
        profile.vnc.password = s;
    if (const QString s = plain("rdp", "password"); !s.isEmpty())
        profile.rdp.password = s;
    return profile;
}
} // namespace

bool ProfileStore::exportToFile(const QString &path, bool includePasswords, QString *error) const
{
    QJsonArray profilesArray;
    for (const ConnectionProfile &p : m_profiles)
        profilesArray.append(exportedJson(p, includePasswords));
    QJsonArray emptyFoldersArray;
    for (const QString &folder : m_emptyFolders)
        emptyFoldersArray.append(folder);

    QJsonObject root;
    root[QStringLiteral("lvdtermConnections")] = 1; // format version
    root[QStringLiteral("profiles")] = profilesArray;
    root[QStringLiteral("emptyFolders")] = emptyFoldersArray;

    QFile file(path);
    const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) || file.write(bytes) != bytes.size()) {
        if (error)
            *error = file.errorString();
        return false;
    }
    return true;
}

int ProfileStore::importFromFile(const QString &path, int *skipped, QString *error)
{
    if (skipped)
        *skipped = 0;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = file.errorString();
        return -1;
    }
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
    QJsonArray profilesArray;
    QJsonArray foldersArray;
    if (doc.isArray()) {
        profilesArray = doc.array();
    } else if (doc.isObject() && doc.object().value(QStringLiteral("profiles")).isArray()) {
        profilesArray = doc.object().value(QStringLiteral("profiles")).toArray();
        foldersArray = doc.object().value(QStringLiteral("emptyFolders")).toArray();
    } else {
        if (error)
            *error = parseError.error != QJsonParseError::NoError ? parseError.errorString()
                                                                  : QStringLiteral("this is not a file of lvdterm connections");
        return -1;
    }

    int added = 0;
    bool anyChanged = false;
    for (const QJsonValue &v : profilesArray) {
        if (!v.isObject())
            continue;
        ConnectionProfile profile = importedProfile(v.toObject());
        // Already here, under whatever id (an earlier import of the same
        // file gave a new one to what had been edited here since)?
        QJsonObject settings = exportedJson(profile, false);
        settings.remove(QStringLiteral("id"));
        bool idTaken = false;
        bool alreadyHere = false;
        for (const ConnectionProfile &p : std::as_const(m_profiles)) {
            idTaken = idTaken || p.id == profile.id;
            QJsonObject other = exportedJson(p, false);
            other.remove(QStringLiteral("id"));
            if (other == settings) {
                alreadyHere = true;
                break;
            }
        }
        if (alreadyHere) {
            if (skipped)
                ++*skipped;
            continue;
        }
        if (idTaken)
            profile.id = QUuid::createUuid();
        m_profiles.append(profile);
        ++added;
        anyChanged = true;
    }
    for (const QJsonValue &v : foldersArray) {
        const QString folder = v.toString();
        if (!folder.isEmpty() && !m_emptyFolders.contains(folder)) {
            m_emptyFolders.append(folder);
            anyChanged = true;
        }
    }
    if (anyChanged) {
        save();
        emit changed();
    }
    return added;
}
