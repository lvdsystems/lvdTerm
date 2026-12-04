#pragma once

#include <optional>

#include <QDockWidget>
#include <QHash>
#include <QPointer>
#include <QPersistentModelIndex>
#include <QVector>

#include "sftp/SftpModel.h"
#include "transports/ssh/SshConnectionSettings.h"

class QAction;
class QKeyEvent;
class QLabel;
class QProgressBar;
class QTimer;
class QToolButton;
class QPushButton;
class SftpSession;
class SftpBrowserView;
class PathBar;
class DropOverlay;
class SftpFileEditor;
class QDragEnterEvent;
class QDragLeaveEvent;
class QDragMoveEvent;
class QDropEvent;

// Dockable remote file browser for the currently active SSH pane (see
// MainWindow::updateSftpDockForActiveView()) - a second SFTP session to
// the same host (see SftpClient), lazily listing directories as they're
// entered. Explorer-style single-folder navigation (double-click a
// folder to enter it, an Up button to go back out) rather than a tree -
// see enterDirectory()/goUp(). Supports drag-in from Explorer (upload,
// files or whole folders - recursive) and drag-out to Explorer for a
// single small file (SftpBrowserView::startDrag() - materialized to a
// temp file synchronously before the OS drag starts, since Qt's drag API
// has no cross-platform way to hand Explorer bytes lazily on drop).
// Anything bigger - a folder, a large file, or a multi-selection - isn't
// dragged out at all; use "Download..." instead, which is fully
// non-blocking and streams straight to a chosen destination with no temp
// file. Toolbar covers up/upload/upload-folder/download/new folder/
// delete/rename/refresh; delete recurses into non-empty directories (see
// SftpClient::removeDirectory).
//
// Not implemented: remote-to-remote copy (SFTP has no native
// server-side copy; only cut+paste/rename, which is a same-filesystem
// move, is offered), and a persistent transfer history (only the
// current transfer's progress is shown).
class SftpDock : public QDockWidget
{
    Q_OBJECT

public:
    explicit SftpDock(QWidget *parent = nullptr);
    ~SftpDock() override;

    // Called by MainWindow when the active pane changes. std::nullopt
    // means the active pane isn't SSH-backed (or there is none) - the
    // whole dock (browser + toolbar) is grayed out in that case, since
    // there's nothing it could act on.
    void setActiveConnection(const std::optional<SshConnectionSettings> &settings);

    // Sessions of panes that are not the active one stay connected ("parked"),
    // so switching back to a pane does not log in to its host again. Called by
    // MainWindow after panes close: parked sessions of connections that no pane
    // uses any more are disconnected.
    void keepOnly(const QList<SshConnectionSettings> &inUse);

    // A terminal pane to this host just (re)connected. Follows it: a dock that
    // is down reconnects right away, one that looks up gets checked, since the
    // same network problem may well have killed it too.
    void connectionUp(const SshConnectionSettings &settings);

private slots:
    void onConnected(const QString &homePath);
    void onConnectFailed(const QString &message, bool retryable);
    void onSessionLost();
    void onDirectoryListed(const QString &path, const QVector<SftpEntry> &entries);
    void onOperationFailed(const QString &operation, const QString &path, const QString &message);
    void onOperationSucceeded(const QString &operation, const QString &path);
    void onTransferStarted(const QString &path, qint64 totalBytes);
    void onTransferProgress(const QString &path, qint64 bytesDone, qint64 totalBytes);
    void onTransferFinished(const QString &path, bool ok);
    void onUploadRequested(const QString &localPath, const QString &remotePath);
    void onItemDoubleClicked(const QModelIndex &index); // enters a folder, or opens a file in the editor
    void showItemContextMenu(const QPoint &pos); // right-click on a file/folder: Download/Rename/Delete

    void goUp();
    void copyPath(const QString &path); // to the clipboard, with a status-line confirmation
    void navigateToPath(const QString &path); // a breadcrumb segment was clicked
    void goBack(); // previous folder in this browsing session's history
    void goForward();
    void uploadFiles();
    void uploadFolder();
    void downloadSelected();
    void newFile();
    void newFolder();
    void deleteSelected();
    void renameSelected();
    void changePermissions();
    void refresh();

protected:
    void keyPressEvent(QKeyEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private:
    // Navigates the browser to show `dir`'s contents (dir must be a
    // directory index, or invalid for the connection's home directory),
    // requesting a listing first if it hasn't been loaded yet. Every
    // navigation - connecting, double-clicking a folder, Up - goes
    // through this one place.
    void enterDirectory(const QModelIndex &dir);
    void updatePathLabel();
    void setStatus(const QString &text);
    void teardownSession();
    void startSession();                  // a new login to m_settings
    void scheduleReconnect();
    void parkSession();                   // keeps a connected session for later, see setActiveConnection()
    void attachSession(SftpSession *session); // wires a session's signals to this dock
    static QString connectionKey(const SshConnectionSettings &settings);
    void openInEditor(const QModelIndex &file); // see SftpFileEditor
    bool dropsAccepted() const; // connected, with a folder to drop into
    void showDropOverlay(const QString &targetDir); // the "+ Drop to upload" veil, see DropOverlay
    void hideDropOverlay();

    SftpModel *m_model = nullptr;
    SftpBrowserView *m_view = nullptr;
    QWidget *m_toolbar = nullptr; // the labelled buttons, wrapping onto more rows when narrow - enabled/disabled as a unit
    QAction *m_upAction = nullptr;
    PathBar *m_pathBar = nullptr;
    DropOverlay *m_dropOverlay = nullptr;
    QHash<QString, QPointer<SftpFileEditor>> m_editors; // open editors by user@host:port:path
    QToolButton *m_copyPathButton = nullptr;
    // Narrow dock: the toolbar (and Copy) drop their labels rather than
    // stacking one labelled button per row - see updateToolbarCompact().
    void updateToolbarCompact();
    QVector<QToolButton *> m_toolButtons;
    int m_labelledToolbarWidth = 0;
    bool m_toolbarCompact = false;
    QLabel *m_statusLabel = nullptr;
    QProgressBar *m_progressBar = nullptr;
    QWidget *m_progressRow = nullptr;      // the bar and Cancel, shown while a transfer runs
    QToolButton *m_cancelButton = nullptr; // stops it and drops the transfers waiting behind it

    SftpSession *m_session = nullptr;
    std::optional<SshConnectionSettings> m_settings;

    // Connected sessions of connections that are not currently shown.
    struct Parked
    {
        SftpSession *session = nullptr;
        QString home;
    };
    QHash<QString, Parked> m_parked;

    // Reconnecting a session that failed or dropped, with growing delays - as long
    // as its connection stays the active one, unless retrying is pointless (see
    // SftpClient::connectFailed): then only a pane reconnecting or Refresh tries again.
    QTimer *m_reconnectTimer = nullptr;
    int m_reconnectDelayMs = 0;
    bool m_giveUpReconnecting = false;

    // Browser-style history of folders visited (see enterDirectory());
    // an invalid index is the connection's home/root listing.
    QVector<QPersistentModelIndex> m_backStack;
    QVector<QPersistentModelIndex> m_forwardStack;
    bool m_navigatingHistory = false;
};
