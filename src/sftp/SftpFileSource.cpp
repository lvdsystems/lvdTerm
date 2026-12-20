#include "SftpFileSource.h"

#include <QMetaObject>
#include <QMutexLocker>

#include "SftpClient.h"

QString sftpLocalName(const QString &remoteName)
{
    QString name = remoteName;
#ifdef _WIN32
    static const QString forbidden = QStringLiteral("<>:\"/\\|?*");
    for (QChar &c : name) {
        if (c.unicode() < 0x20 || forbidden.contains(c))
            c = QLatin1Char('_');
    }
    // Windows drops these silently, turning ".. " into ".."
    while (name.endsWith(QLatin1Char('.')) || name.endsWith(QLatin1Char(' ')))
        name.chop(1);
    static const QStringList devices = {QStringLiteral("CON"), QStringLiteral("PRN"), QStringLiteral("AUX"), QStringLiteral("NUL")};
    const QString base = name.section(QLatin1Char('.'), 0, 0).trimmed().toUpper();
    const bool numbered = base.size() == 4 && base.at(3).isDigit() && (base.startsWith(QLatin1String("COM")) || base.startsWith(QLatin1String("LPT")));
    if (devices.contains(base) || numbered)
        name.prepend(QLatin1Char('_'));
#else
    name.replace(QLatin1Char('/'), QLatin1Char('_'));
    name.remove(QChar(0));
    if (name == QLatin1String(".") || name == QLatin1String(".."))
        name.replace(QLatin1Char('.'), QLatin1Char('_'));
#endif
    return name.isEmpty() ? QStringLiteral("_") : name;
}

QString SftpLocalNames::add(const QString &remoteName)
{
    auto key = [](const QString &name) {
#ifdef _WIN32
        return name.toLower();
#else
        return name;
#endif
    };
    const QString wanted = sftpLocalName(remoteName);
    QString name = wanted;
    for (int n = 2; m_taken.contains(key(name)); ++n) {
        const qsizetype dot = wanted.lastIndexOf(QLatin1Char('.'));
        const qsizetype at = dot > 0 ? dot : wanted.size();
        name = wanted.left(at) + QStringLiteral(" (%1)").arg(n) + wanted.mid(at);
    }
    m_taken.insert(key(name));
    return name;
}

quint64 SftpFileSource::newStream()
{
    static std::atomic<quint64> last{0};
    return ++last;
}

// In both of these: when the client goes away with the call still queued, Qt
// destroys the call and with it the promise, which wakes whoever is waiting.

std::shared_future<SftpTree> SftpClientFileSource::tree(const QStringList &remotePaths, std::shared_ptr<std::atomic<bool>> abandoned)
{
    auto promise = std::make_shared<std::promise<SftpTree>>();
    std::shared_future<SftpTree> future = promise->get_future().share();
    QMutexLocker lock(&m_mutex);
    if (m_client) {
        QMetaObject::invokeMethod(
            m_client, [client = m_client, promise, remotePaths, abandoned] { promise->set_value(client->collectTree(remotePaths, *abandoned)); },
            Qt::QueuedConnection);
    }
    return future;
}

std::future<SftpChunk> SftpClientFileSource::read(quint64 stream, const QString &remotePath, qint64 offset, int maxBytes)
{
    auto promise = std::make_shared<std::promise<SftpChunk>>();
    std::future<SftpChunk> future = promise->get_future();
    QMutexLocker lock(&m_mutex);
    if (m_client) {
        QMetaObject::invokeMethod(
            m_client,
            [client = m_client, promise, stream, remotePath, offset, maxBytes] {
                promise->set_value(client->readChunk(stream, remotePath, offset, maxBytes));
            },
            Qt::QueuedConnection);
    }
    return future;
}

void SftpClientFileSource::close(quint64 stream)
{
    QMutexLocker lock(&m_mutex);
    if (m_client)
        QMetaObject::invokeMethod(m_client, [client = m_client, stream] { client->closeChunks(stream); }, Qt::QueuedConnection);
}

void SftpClientFileSource::clientGone()
{
    QMutexLocker lock(&m_mutex);
    m_client = nullptr;
}
