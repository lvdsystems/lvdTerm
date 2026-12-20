#pragma once

#include <atomic>
#include <future>
#include <memory>

#include <QByteArray>
#include <QMutex>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

class SftpClient;

// A file or folder found by SftpFileSource::tree().
struct SftpTreeItem
{
    QString remotePath;
    QString relativePath; // '/'-separated, every part a valid local name (see sftpLocalName())
    bool isDirectory = false;
    qint64 size = 0;
    qint64 modifiedTime = 0; // seconds since epoch, 0 = unknown
};

struct SftpTree
{
    bool ok = false;
    QString error;
    QVector<SftpTreeItem> items; // a folder always comes before what is in it
    int skipped = 0;             // sockets, devices, broken links, links to folders, folders that can't be read
};

struct SftpChunk
{
    bool ok = false;
    bool atEnd = false;
    QByteArray data;
};

// What a server calls a file, as a name this system can store - and never
// as a path: "/", and on Windows "\" and the like, become "_", so that a
// server can't have anything written outside the folder that was chosen.
QString sftpLocalName(const QString &remoteName);

// The same for everything that goes into one folder, all different: two
// names that only differ in what this system can't tell apart ("a:b" and
// "a?b", or "README" and "readme" on Windows) must not become one file.
class SftpLocalNames
{
public:
    QString add(const QString &remoteName);

private:
    QSet<QString> m_taken;
};

// Remote files as something to read pieces from, for whoever does the
// copying itself (Windows Explorer, see SftpDragOut). Every function may be
// called from any thread and returns at once. A future of a source that is
// gone is never left waiting: it throws std::future_error.
class SftpFileSource
{
public:
    virtual ~SftpFileSource() = default;

    // The given files, and folders with all they hold. Setting *abandoned
    // ends the listing early.
    virtual std::shared_future<SftpTree> tree(const QStringList &remotePaths, std::shared_ptr<std::atomic<bool>> abandoned) = 0;
    // `stream` is the caller's number for one reading of one file (see
    // newStream()): the file stays open between reads, until close().
    virtual std::future<SftpChunk> read(quint64 stream, const QString &remotePath, qint64 offset, int maxBytes) = 0;
    virtual void close(quint64 stream) = 0;

    static quint64 newStream();
};

// The one SftpSession::fileSource() hands out: runs everything on the
// session's SftpClient, between its other operations. It may outlive both.
class SftpClientFileSource : public SftpFileSource
{
public:
    explicit SftpClientFileSource(SftpClient *client) : m_client(client) {}

    std::shared_future<SftpTree> tree(const QStringList &remotePaths, std::shared_ptr<std::atomic<bool>> abandoned) override;
    std::future<SftpChunk> read(quint64 stream, const QString &remotePath, qint64 offset, int maxBytes) override;
    void close(quint64 stream) override;

    void clientGone(); // by ~SftpClient()

private:
    QMutex m_mutex;
    SftpClient *m_client;
};
