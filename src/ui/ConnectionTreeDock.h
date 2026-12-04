#pragma once

#include <QDockWidget>

#include "core/ConnectionProfile.h"

class QLineEdit;
class QTreeWidgetItem;
class ProfileStore;
class ProfileTreeWidget;

// Dockable "Saved Connections" panel: a folder tree, nested arbitrarily
// deep via ConnectionProfile::folder's "/"-separated path (a folder node
// exists the moment any profile uses that path, or - for one created via
// "New Folder..." with nothing in it yet - via ProfileStore::
// emptyFolders(), see there) with add/edit/duplicate/delete, a filter box,
// import/export to a file, and double-click to connect. The tree itself is
// ProfileTreeWidget, shared with the split pane's picker. Does not own
// ProfileStore.
//
// Not implemented in this pass: drag-and-drop re-filing between folders.
// Move a connection to a different folder via Edit... for now.
class ConnectionTreeDock : public QDockWidget
{
    Q_OBJECT

public:
    explicit ConnectionTreeDock(ProfileStore *store, QWidget *parent = nullptr);

signals:
    void connectionActivated(const ConnectionProfile &profile);

private slots:
    void onContextMenuRequested(const QPoint &pos);
    void newConnection();
    void editItem(QTreeWidgetItem *item);
    void duplicateItem(QTreeWidgetItem *item);
    void deleteItem(QTreeWidgetItem *item);
    void renameFolderItem(QTreeWidgetItem *item);
    void newFolder(QTreeWidgetItem *item); // nests under `item` if it's a folder, else a sibling of it
    void deleteFolder(QTreeWidgetItem *item);
    void importConnections();
    void exportConnections();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    int countConnectionsUnder(const QString &folderPath) const; // includes subfolders - for the delete-folder confirmation

    ProfileStore *m_store = nullptr;
    ProfileTreeWidget *m_tree = nullptr;
    QLineEdit *m_filter = nullptr;
};
