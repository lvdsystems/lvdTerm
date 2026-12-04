#include "ConnectionTreeDock.h"

#include <QApplication>
#include <QCheckBox>
#include <QFileDialog>
#include <QIcon>
#include <QKeyEvent>
#include <QInputDialog>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>
#include <QShortcut>
#include <QStyle>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>

#include "ConnectionEditDialog.h"
#include "ProfileTreeWidget.h"
#include "core/ProfileStore.h"

namespace
{
// A filled accent circle with a white "+" - drawn here (rather than a
// theme icon, which varies by platform/icon theme and is missing on
// others) at 1x and 2x so it stays crisp on HiDPI screens.
QIcon makePlusIcon()
{
    QIcon icon;
    for (const int size : {16, 32}) {
        QPixmap pixmap(size, size);
        pixmap.fill(Qt::transparent);

        QPainter p(&pixmap);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(QApplication::palette().color(QPalette::Highlight));
        p.drawEllipse(QRectF(0.5, 0.5, size - 1.0, size - 1.0));

        p.setPen(QPen(Qt::white, size / 8.0, Qt::SolidLine, Qt::RoundCap));
        const qreal c = size / 2.0;
        const qreal arm = size * 0.22;
        p.drawLine(QPointF(c - arm, c), QPointF(c + arm, c));
        p.drawLine(QPointF(c, c - arm), QPointF(c, c + arm));
        p.end();

        icon.addPixmap(pixmap);
    }
    return icon;
}
} // namespace

ConnectionTreeDock::ConnectionTreeDock(ProfileStore *store, QWidget *parent)
    : QDockWidget(QStringLiteral("Saved Connections"), parent)
    , m_store(store)
    , m_tree(new ProfileTreeWidget(store, this))
    , m_filter(new QLineEdit(this))
{
    setObjectName(QStringLiteral("ConnectionTreeDock"));

    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_tree, &QTreeWidget::customContextMenuRequested, this, &ConnectionTreeDock::onContextMenuRequested);
    connect(m_tree, &ProfileTreeWidget::profileActivated, this, &ConnectionTreeDock::connectionActivated);

    // Delete key on the selected connection or folder - the same
    // deleteItem()/deleteFolder() the right-click menu uses, so it asks
    // first (and a folder's prompt says how many connections go with it).
    auto *deleteShortcut = new QShortcut(Qt::Key_Delete, m_tree);
    deleteShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(deleteShortcut, &QShortcut::activated, this, [this] {
        QTreeWidgetItem *item = m_tree->currentItem();
        if (!item)
            return;
        if (m_tree->kindOf(item) == ProfileTreeWidget::FolderKind)
            deleteFolder(item);
        else
            deleteItem(item);
    });

    auto *toolbar = new QToolBar(this);
    toolbar->setIconSize(QSize(16, 16));
    toolbar->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    QAction *newAction = toolbar->addAction(makePlusIcon(), QStringLiteral("New Connection..."));
    connect(newAction, &QAction::triggered, this, &ConnectionTreeDock::newConnection);

    // Import / export: rarely used, so behind one "More" button.
    auto *moreMenu = new QMenu(this);
    connect(moreMenu->addAction(QStringLiteral("New Folder...")), &QAction::triggered, this, [this] { newFolder(m_tree->currentItem()); });
    moreMenu->addSeparator();
    connect(moreMenu->addAction(QStringLiteral("Import Connections...")), &QAction::triggered, this, &ConnectionTreeDock::importConnections);
    connect(moreMenu->addAction(QStringLiteral("Export Connections...")), &QAction::triggered, this, &ConnectionTreeDock::exportConnections);
    auto *moreButton = new QToolButton(toolbar);
    moreButton->setText(QStringLiteral("More"));
    moreButton->setToolTip(QStringLiteral("New folder, import and export"));
    moreButton->setPopupMode(QToolButton::InstantPopup);
    moreButton->setMenu(moreMenu);
    toolbar->addWidget(moreButton);

    // Typing here narrows the tree to the connections that match every
    // word (name, folder, host, user or type). Down moves into the tree,
    // Enter opens the selected connection, Esc clears.
    m_filter->setPlaceholderText(QStringLiteral("Filter"));
    m_filter->setClearButtonEnabled(true);
    m_filter->setMinimumWidth(0);
    m_filter->installEventFilter(this);
    connect(m_filter, &QLineEdit::textChanged, m_tree, &ProfileTreeWidget::setFilter);

    auto *container = new QWidget(this);
    auto *layout = new QVBoxLayout(container);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(toolbar);
    layout->addWidget(m_filter);
    layout->addWidget(m_tree);
    setWidget(container);
}

bool ConnectionTreeDock::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_filter && event->type() == QEvent::KeyPress) {
        switch (static_cast<QKeyEvent *>(event)->key()) {
        case Qt::Key_Down:
            m_tree->moveSelection(1);
            return true;
        case Qt::Key_Up:
            m_tree->moveSelection(-1);
            return true;
        case Qt::Key_Return:
        case Qt::Key_Enter:
            m_tree->activateCurrent();
            return true;
        case Qt::Key_Escape:
            if (!m_filter->text().isEmpty()) {
                m_filter->clear();
                return true;
            }
            break;
        default:
            break;
        }
    }
    return QDockWidget::eventFilter(watched, event);
}

void ConnectionTreeDock::importConnections()
{
    const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("Import Connections"), QString(),
                                                      QStringLiteral("lvdterm connections (*.json);;All files (*)"));
    if (path.isEmpty())
        return;
    int skipped = 0;
    QString error;
    const int added = m_store->importFromFile(path, &skipped, &error);
    if (added < 0) {
        QMessageBox::warning(this, QStringLiteral("Import Connections"), QStringLiteral("Could not import \"%1\":\n%2").arg(path, error));
        return;
    }
    QString message = added == 1 ? QStringLiteral("1 connection imported.") : QStringLiteral("%1 connections imported.").arg(added);
    if (skipped > 0)
        message += QStringLiteral("\n%1 already here, left as they are.").arg(skipped);
    QMessageBox::information(this, QStringLiteral("Import Connections"), message);
}

void ConnectionTreeDock::exportConnections()
{
    if (m_store->profiles().isEmpty()) {
        QMessageBox::information(this, QStringLiteral("Export Connections"), QStringLiteral("There are no saved connections to export."));
        return;
    }

    QFileDialog dialog(this, QStringLiteral("Export Connections"), QStringLiteral("lvdterm-connections.json"),
                       QStringLiteral("lvdterm connections (*.json)"));
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setDefaultSuffix(QStringLiteral("json"));
    if (dialog.exec() != QDialog::Accepted || dialog.selectedFiles().isEmpty())
        return;
    const QString path = dialog.selectedFiles().constFirst();

    // Passwords stay out unless asked for, and asking says what it means.
    QMessageBox question(QMessageBox::Question, QStringLiteral("Export Connections"),
                         QStringLiteral("Export %1 connection(s) to \"%2\"?").arg(m_store->profiles().size()).arg(path),
                         QMessageBox::Ok | QMessageBox::Cancel, this);
    auto *withPasswords = new QCheckBox(QStringLiteral("Include saved passwords, as readable text"), &question);
    withPasswords->setToolTip(QStringLiteral("Anyone who can read the file can read the passwords. Without this, the passwords are left out\n"
                                             "and are asked for again where the file is imported."));
    question.setCheckBox(withPasswords);
    question.setDefaultButton(QMessageBox::Ok);
    if (question.exec() != QMessageBox::Ok)
        return;

    QString error;
    if (!m_store->exportToFile(path, withPasswords->isChecked(), &error))
        QMessageBox::warning(this, QStringLiteral("Export Connections"), QStringLiteral("Could not write \"%1\":\n%2").arg(path, error));
}

void ConnectionTreeDock::onContextMenuRequested(const QPoint &pos)
{
    QTreeWidgetItem *item = m_tree->itemAt(pos);

    QMenu menu(this);
    QAction *newAction = menu.addAction(QStringLiteral("New Connection..."));
    QAction *newFolderAction = menu.addAction(QStringLiteral("New Folder..."));
    QAction *renameAction = nullptr;
    QAction *deleteFolderAction = nullptr;
    QAction *editAction = nullptr;
    QAction *duplicateAction = nullptr;
    QAction *deleteAction = nullptr;

    if (item && m_tree->kindOf(item) == ProfileTreeWidget::FolderKind) {
        renameAction = menu.addAction(QStringLiteral("Rename Folder..."));
        menu.addSeparator();
        deleteFolderAction = menu.addAction(QStringLiteral("Delete Folder..."));
    } else if (item && m_tree->kindOf(item) == ProfileTreeWidget::ConnectionKind) {
        editAction = menu.addAction(QStringLiteral("Edit..."));
        duplicateAction = menu.addAction(QStringLiteral("Duplicate"));
        menu.addSeparator();
        deleteAction = menu.addAction(QStringLiteral("Delete"));
    }

    QAction *chosen = menu.exec(m_tree->viewport()->mapToGlobal(pos));
    if (!chosen)
        return;

    if (chosen == newAction) {
        ConnectionEditDialog dialog(this, m_tree->folderPathOf(item), m_store->allFolders());
        if (dialog.exec() == QDialog::Accepted)
            m_store->addProfile(dialog.profile());
    } else if (chosen == newFolderAction) {
        newFolder(item);
    } else if (chosen == renameAction) {
        renameFolderItem(item);
    } else if (chosen == deleteFolderAction) {
        deleteFolder(item);
    } else if (chosen == editAction) {
        editItem(item);
    } else if (chosen == duplicateAction) {
        duplicateItem(item);
    } else if (chosen == deleteAction) {
        deleteItem(item);
    }
}

void ConnectionTreeDock::newConnection()
{
    ConnectionEditDialog dialog(this, m_tree->folderPathOf(m_tree->currentItem()), m_store->allFolders());
    if (dialog.exec() == QDialog::Accepted)
        m_store->addProfile(dialog.profile());
}

void ConnectionTreeDock::editItem(QTreeWidgetItem *item)
{
    if (!item || m_tree->kindOf(item) != ProfileTreeWidget::ConnectionKind)
        return;

    for (const ConnectionProfile &p : m_store->profiles()) {
        if (p.id == m_tree->connectionIdOf(item)) {
            ConnectionEditDialog dialog(this, QString(), m_store->allFolders());
            dialog.setProfile(p);
            if (dialog.exec() == QDialog::Accepted)
                m_store->updateProfile(dialog.profile());
            return;
        }
    }
}

void ConnectionTreeDock::duplicateItem(QTreeWidgetItem *item)
{
    if (!item || m_tree->kindOf(item) != ProfileTreeWidget::ConnectionKind)
        return;

    for (const ConnectionProfile &p : m_store->profiles()) {
        if (p.id == m_tree->connectionIdOf(item)) {
            ConnectionProfile copy = p;
            copy.id = QUuid::createUuid();
            copy.name = QStringLiteral("%1 (copy)").arg(p.name);
            m_store->addProfile(copy);
            return;
        }
    }
}

void ConnectionTreeDock::deleteItem(QTreeWidgetItem *item)
{
    if (!item || m_tree->kindOf(item) != ProfileTreeWidget::ConnectionKind)
        return;

    const QUuid id = m_tree->connectionIdOf(item);
    const auto reply = QMessageBox::question(this, QStringLiteral("Delete Connection"),
                                              QStringLiteral("Delete \"%1\"?").arg(item->text(0)));
    if (reply == QMessageBox::Yes)
        m_store->removeProfile(id);
}

void ConnectionTreeDock::renameFolderItem(QTreeWidgetItem *item)
{
    if (!item || m_tree->kindOf(item) != ProfileTreeWidget::FolderKind)
        return;

    const QString oldPath = m_tree->folderPathOf(item);
    bool ok = false;
    const QString newName = QInputDialog::getText(this, QStringLiteral("Rename Folder"), QStringLiteral("Folder name:"),
                                                    QLineEdit::Normal, item->text(0), &ok);
    if (!ok || newName.isEmpty() || newName == item->text(0))
        return;

    const int lastSlash = oldPath.lastIndexOf(QLatin1Char('/'));
    const QString parentPath = lastSlash >= 0 ? oldPath.left(lastSlash) : QString();
    const QString newPath = parentPath.isEmpty() ? newName : parentPath + QLatin1Char('/') + newName;

    m_store->renameFolder(oldPath, newPath);
}

void ConnectionTreeDock::newFolder(QTreeWidgetItem *item)
{
    bool ok = false;
    const QString name =
        QInputDialog::getText(this, QStringLiteral("New Folder"), QStringLiteral("Folder name:"), QLineEdit::Normal, QString(), &ok);
    if (!ok || name.isEmpty())
        return;

    // Nests under `item` when it's a folder (or a folder's own current
    // folder when it's a connection) - same "where does a new thing
    // under this selection belong" logic m_tree->folderPathOf() already provides
    // for New Connection.
    const QString parentPath = m_tree->folderPathOf(item);
    const QString path = parentPath.isEmpty() ? name : parentPath + QLatin1Char('/') + name;
    m_store->addEmptyFolder(path);
}

int ConnectionTreeDock::countConnectionsUnder(const QString &folderPath) const
{
    int count = 0;
    for (const ConnectionProfile &p : m_store->profiles()) {
        if (p.folder == folderPath || p.folder.startsWith(folderPath + QLatin1Char('/')))
            ++count;
    }
    return count;
}

void ConnectionTreeDock::deleteFolder(QTreeWidgetItem *item)
{
    if (!item || m_tree->kindOf(item) != ProfileTreeWidget::FolderKind)
        return;

    const QString path = m_tree->folderPathOf(item);
    const int count = countConnectionsUnder(path);
    const QString message = count > 0
        ? QStringLiteral("Delete folder \"%1\" and all %2 connection(s) inside it (including subfolders)? This cannot be undone.")
              .arg(item->text(0))
              .arg(count)
        : QStringLiteral("Delete empty folder \"%1\"?").arg(item->text(0));

    const auto reply = QMessageBox::question(this, QStringLiteral("Delete Folder"), message, QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (reply == QMessageBox::Yes)
        m_store->removeFolder(path);
}
