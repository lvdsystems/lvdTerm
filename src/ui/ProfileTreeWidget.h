#pragma once

#include <QTreeWidget>
#include <QUuid>

#include <optional>

#include "core/ConnectionProfile.h"

class ProfileStore;

// The saved connections as a folder tree, nested arbitrarily deep via
// ConnectionProfile::folder's "/"-separated path. Shared by the Saved
// Connections dock and by the picker a new split pane shows, so both list
// the same things the same way: an icon per connection type, the same
// order, the same folders open (which folders are closed is remembered in
// AppSettings), and the same filter.
//
// It only shows and finds connections. Adding, editing and deleting them is
// the dock's business (ConnectionTreeDock); this class rebuilds itself
// whenever the store changes.
class ProfileTreeWidget : public QTreeWidget
{
    Q_OBJECT

public:
    enum Kind
    {
        FolderKind,
        ConnectionKind,
        RecentGroupKind, // the "Recent" group on top, see setShowRecent()
    };

    explicit ProfileTreeWidget(ProfileStore *store, QWidget *parent = nullptr);

    // A "Recent" group on top with the connections opened last (off by default).
    void setShowRecent(bool show);
    // A second column with where each connection goes ("user@host", "COM3 115200").
    void setShowSummary(bool show);

    // Shows only the connections that match every word of `text` (in their
    // name, folder, host, user or type; case ignored), opens the folders
    // they are in and selects the first one. Empty: everything, with the
    // folders as the user left them.
    void setFilter(const QString &text);
    QString filter() const { return m_filter; }

    Kind kindOf(const QTreeWidgetItem *item) const;
    QUuid connectionIdOf(const QTreeWidgetItem *item) const;
    // The folder a new item created "at" `item` belongs in: the folder
    // itself, or the folder of a connection. "" = the root.
    QString folderPathOf(const QTreeWidgetItem *item) const;
    std::optional<ConnectionProfile> profileOf(const QTreeWidgetItem *item) const;

    // For a search box that keeps the keyboard focus: move the selection
    // through the connections on screen, and open the selected one.
    void moveSelection(int delta);
    bool activateCurrent(); // false if nothing that can be opened is selected
    int shownConnections() const { return m_shownConnections; }

    static QIcon typeIcon(ConnectionProfile::Type type);
    static QString typeName(ConnectionProfile::Type type);
    static QString summary(const ConnectionProfile &profile);
    static bool matches(const ConnectionProfile &profile, const QStringList &words);

public slots:
    void rebuild();

signals:
    void profileActivated(const ConnectionProfile &profile);
    void shownConnectionsChanged(int count);

private:
    QTreeWidgetItem *ensureFolderItem(const QString &path, QHash<QString, QTreeWidgetItem *> &folderItems);
    QTreeWidgetItem *makeConnectionItem(const ConnectionProfile &profile) const;
    void applyFilter();
    bool applyFilterTo(QTreeWidgetItem *item, const QStringList &words); // true if anything under it is shown
    void rememberFolderState(QTreeWidgetItem *item, bool collapsed);
    QList<QTreeWidgetItem *> connectionsOnScreen() const;

    ProfileStore *m_store = nullptr;
    QString m_filter;
    bool m_showRecent = false;
    bool m_showSummary = false;
    bool m_updating = false; // rebuilding / filtering: expand and collapse are not the user's
    int m_shownConnections = 0;
};
