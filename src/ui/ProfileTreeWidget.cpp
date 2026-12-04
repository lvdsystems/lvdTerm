#include "ProfileTreeWidget.h"

#include <QApplication>
#include <QHash>
#include <QHeaderView>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QStyle>

#include "core/AppSettings.h"
#include "core/ProfileStore.h"

namespace
{
constexpr int kKindRole = Qt::UserRole;
constexpr int kPayloadRole = Qt::UserRole + 1; // folder path, or connection id string
constexpr int kRankRole = Qt::UserRole + 2;    // sorts before the name: the Recent group first, its items by recency

// Sorted by rank, then by name without regard to case.
class Item : public QTreeWidgetItem
{
public:
    bool operator<(const QTreeWidgetItem &other) const override
    {
        const int rank = data(0, kRankRole).toInt();
        const int otherRank = other.data(0, kRankRole).toInt();
        if (rank != otherRank)
            return rank < otherRank;
        return QString::localeAwareCompare(text(0).toLower(), other.text(0).toLower()) < 0;
    }
};

QColor typeColor(ConnectionProfile::Type type)
{
    switch (type) {
    case ConnectionProfile::Type::Ssh:
        return QColor(0x2e, 0x9e, 0x5b);
    case ConnectionProfile::Type::Telnet:
        return QColor(0xc9, 0x8a, 0x1b);
    case ConnectionProfile::Type::Local:
        return QColor(0x6b, 0x77, 0x85);
    case ConnectionProfile::Type::Serial:
        return QColor(0x3b, 0x82, 0xc4);
    case ConnectionProfile::Type::Vnc:
        return QColor(0x8a, 0x5c, 0xc7);
    case ConnectionProfile::Type::Rdp:
        return QColor(0x2f, 0x6f, 0xd0);
    }
    return QColor(0x6b, 0x77, 0x85);
}

// Drawn here, at 1x and 2x, rather than taken from an icon theme (which
// differs by platform and has nothing for most of these).
QIcon drawTypeIcon(ConnectionProfile::Type type)
{
    QIcon icon;
    const QColor color = typeColor(type);
    for (const int size : {16, 32}) {
        QPixmap pixmap(size, size);
        pixmap.fill(Qt::transparent);
        QPainter p(&pixmap);
        p.setRenderHint(QPainter::Antialiasing);
        p.scale(size / 16.0, size / 16.0);
        p.setPen(Qt::NoPen);
        p.setBrush(color);

        switch (type) {
        case ConnectionProfile::Type::Ssh:
        case ConnectionProfile::Type::Telnet:
        case ConnectionProfile::Type::Local: {
            // a terminal window with a prompt
            p.drawRoundedRect(QRectF(1, 2, 14, 12), 2, 2);
            p.setPen(QPen(Qt::white, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.setBrush(Qt::NoBrush);
            p.drawPolyline(QPolygonF({QPointF(4, 5.5), QPointF(6.8, 8), QPointF(4, 10.5)}));
            p.drawLine(QPointF(8.5, 10.5), QPointF(12, 10.5));
            break;
        }
        case ConnectionProfile::Type::Serial: {
            // a D-sub plug with its pins
            p.drawPolygon(QPolygonF({QPointF(1, 4), QPointF(15, 4), QPointF(12.5, 12.5), QPointF(3.5, 12.5)}));
            p.setBrush(Qt::white);
            for (const qreal x : {4.4, 6.8, 9.2, 11.6})
                p.drawEllipse(QPointF(x, 6.6), 0.85, 0.85);
            for (const qreal x : {5.6, 8.0, 10.4})
                p.drawEllipse(QPointF(x, 9.8), 0.85, 0.85);
            break;
        }
        case ConnectionProfile::Type::Vnc:
        case ConnectionProfile::Type::Rdp: {
            // a screen on its stand
            p.drawRoundedRect(QRectF(1, 2, 14, 9.5), 1.5, 1.5);
            p.setBrush(QColor(255, 255, 255, 215));
            p.drawRect(QRectF(2.5, 3.5, 11, 6.5));
            p.setPen(QPen(color, 1.5, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(QPointF(8, 11.5), QPointF(8, 13.5));
            p.drawLine(QPointF(5, 14), QPointF(11, 14));
            break;
        }
        }
        p.end();
        icon.addPixmap(pixmap);
    }
    return icon;
}
} // namespace

ProfileTreeWidget::ProfileTreeWidget(ProfileStore *store, QWidget *parent) : QTreeWidget(parent), m_store(store)
{
    setHeaderHidden(true);
    setColumnCount(1);
    setUniformRowHeights(true);
    // The list's natural minimum (room for both scroll bars) would stop a
    // dock or a pane well before a thin strip.
    setMinimumSize(0, 36);

    connect(this, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem *item) {
        if (const auto profile = profileOf(item))
            emit profileActivated(*profile);
    });
    connect(this, &QTreeWidget::itemCollapsed, this, [this](QTreeWidgetItem *item) { rememberFolderState(item, true); });
    connect(this, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem *item) { rememberFolderState(item, false); });

    connect(m_store, &ProfileStore::changed, this, &ProfileTreeWidget::rebuild);
    // Another view of the same tree closed a folder, or a connection was opened.
    connect(&AppSettings::instance(), &AppSettings::connectionTreeStateChanged, this, [this] {
        // Not right now: this can arrive in the middle of one of this
        // tree's own signals (a connection being opened from it).
        if (!m_updating)
            QMetaObject::invokeMethod(this, &ProfileTreeWidget::rebuild, Qt::QueuedConnection);
    });
    rebuild();
}

void ProfileTreeWidget::setShowRecent(bool show)
{
    if (m_showRecent == show)
        return;
    m_showRecent = show;
    rebuild();
}

void ProfileTreeWidget::setShowSummary(bool show)
{
    if (m_showSummary == show)
        return;
    m_showSummary = show;
    setColumnCount(show ? 2 : 1);
    if (show) {
        // the name is never cut short; the summary takes what is left
        header()->setStretchLastSection(true);
        header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    }
    rebuild();
}

ProfileTreeWidget::Kind ProfileTreeWidget::kindOf(const QTreeWidgetItem *item) const
{
    return static_cast<Kind>(item->data(0, kKindRole).toInt());
}

QUuid ProfileTreeWidget::connectionIdOf(const QTreeWidgetItem *item) const
{
    return QUuid(item->data(0, kPayloadRole).toString());
}

QString ProfileTreeWidget::folderPathOf(const QTreeWidgetItem *item) const
{
    if (!item)
        return QString();
    if (kindOf(item) == FolderKind)
        return item->data(0, kPayloadRole).toString();
    // A connection item: new siblings belong in the same folder as it.
    const QTreeWidgetItem *parent = item->parent();
    return parent && kindOf(parent) == FolderKind ? parent->data(0, kPayloadRole).toString() : QString();
}

std::optional<ConnectionProfile> ProfileTreeWidget::profileOf(const QTreeWidgetItem *item) const
{
    if (!item || kindOf(item) != ConnectionKind)
        return std::nullopt;
    const QUuid id = connectionIdOf(item);
    for (const ConnectionProfile &p : m_store->profiles()) {
        if (p.id == id)
            return p;
    }
    return std::nullopt;
}

QIcon ProfileTreeWidget::typeIcon(ConnectionProfile::Type type)
{
    static QHash<int, QIcon> icons;
    auto it = icons.find(static_cast<int>(type));
    if (it == icons.end())
        it = icons.insert(static_cast<int>(type), drawTypeIcon(type));
    return it.value();
}

QString ProfileTreeWidget::typeName(ConnectionProfile::Type type)
{
    switch (type) {
    case ConnectionProfile::Type::Serial:
        return QStringLiteral("Serial");
    case ConnectionProfile::Type::Telnet:
        return QStringLiteral("Telnet");
    case ConnectionProfile::Type::Ssh:
        return QStringLiteral("SSH");
    case ConnectionProfile::Type::Local:
        return QStringLiteral("Local shell");
    case ConnectionProfile::Type::Vnc:
        return QStringLiteral("VNC");
    case ConnectionProfile::Type::Rdp:
        return QStringLiteral("RDP");
    }
    return QString();
}

QString ProfileTreeWidget::summary(const ConnectionProfile &profile)
{
    auto hostPort = [](const QString &host, int port, int defaultPort) {
        return port == defaultPort ? host : QStringLiteral("%1:%2").arg(host).arg(port);
    };
    auto withUser = [](const QString &user, const QString &rest) { return user.isEmpty() ? rest : user + QLatin1Char('@') + rest; };

    switch (profile.type) {
    case ConnectionProfile::Type::Serial:
        return QStringLiteral("%1 %2").arg(profile.serial.portName).arg(profile.serial.baudRate);
    case ConnectionProfile::Type::Telnet:
        return hostPort(profile.telnetHost, profile.telnetPort, 23) + (profile.rawMode ? QStringLiteral(" (raw)") : QString());
    case ConnectionProfile::Type::Ssh:
        return withUser(profile.ssh.username, hostPort(profile.ssh.host, profile.ssh.port, 22));
    case ConnectionProfile::Type::Local:
        return profile.localShell.isEmpty() ? QStringLiteral("default shell") : profile.localShell;
    case ConnectionProfile::Type::Vnc:
        return hostPort(profile.vnc.host, profile.vnc.port, 5900);
    case ConnectionProfile::Type::Rdp:
        return withUser(profile.rdp.username, hostPort(profile.rdp.host, profile.rdp.port, 3389));
    }
    return QString();
}

bool ProfileTreeWidget::matches(const ConnectionProfile &profile, const QStringList &words)
{
    if (words.isEmpty())
        return true;
    const QString haystack = profile.name + QLatin1Char('\n') + profile.folder + QLatin1Char('\n') + summary(profile) + QLatin1Char('\n')
                             + typeName(profile.type);
    for (const QString &word : words) {
        if (!haystack.contains(word, Qt::CaseInsensitive))
            return false;
    }
    return true;
}

QTreeWidgetItem *ProfileTreeWidget::ensureFolderItem(const QString &path, QHash<QString, QTreeWidgetItem *> &folderItems)
{
    if (path.isEmpty())
        return nullptr; // tree root

    if (auto it = folderItems.constFind(path); it != folderItems.constEnd())
        return it.value();

    const int lastSlash = path.lastIndexOf(QLatin1Char('/'));
    const QString parentPath = lastSlash >= 0 ? path.left(lastSlash) : QString();
    const QString name = lastSlash >= 0 ? path.mid(lastSlash + 1) : path;

    QTreeWidgetItem *parentItem = ensureFolderItem(parentPath, folderItems);
    auto *item = new Item();
    item->setText(0, name);
    item->setIcon(0, QApplication::style()->standardIcon(QStyle::SP_DirIcon));
    item->setData(0, kKindRole, FolderKind);
    item->setData(0, kPayloadRole, path);

    if (parentItem)
        parentItem->addChild(item);
    else
        addTopLevelItem(item);

    folderItems.insert(path, item);
    return item;
}

QTreeWidgetItem *ProfileTreeWidget::makeConnectionItem(const ConnectionProfile &profile) const
{
    auto *item = new Item();
    item->setText(0, profile.name.isEmpty() ? QStringLiteral("(unnamed)") : profile.name);
    item->setIcon(0, typeIcon(profile.type));
    item->setData(0, kKindRole, ConnectionKind);
    item->setData(0, kPayloadRole, profile.id.toString());
    const QString where = summary(profile);
    item->setToolTip(0, QStringLiteral("%1 - %2").arg(typeName(profile.type), where));
    if (m_showSummary) {
        item->setText(1, where);
        item->setForeground(1, palette().brush(QPalette::Disabled, QPalette::Text));
        item->setToolTip(1, item->toolTip(0));
    }
    return item;
}

void ProfileTreeWidget::rebuild()
{
    m_updating = true;

    // keep the selection where it was, if that connection is still there
    const QTreeWidgetItem *selected = currentItem();
    const QString selectedPayload = selected ? selected->data(0, kPayloadRole).toString() : QString();
    const bool selectedInRecent = selected && selected->parent() && kindOf(selected->parent()) == RecentGroupKind;

    clear();
    QHash<QString, QTreeWidgetItem *> folderItems;

    // Explicitly-created empty folders first (see ProfileStore::
    // emptyFolders()) - ensureFolderItem() dedups by path, so a folder
    // that's both explicitly created *and* has real connections in it
    // still only gets one tree node, whichever loop reaches it first.
    for (const QString &folder : m_store->emptyFolders())
        ensureFolderItem(folder, folderItems);

    for (const ConnectionProfile &p : m_store->profiles()) {
        QTreeWidgetItem *parentItem = ensureFolderItem(p.folder, folderItems);
        QTreeWidgetItem *item = makeConnectionItem(p);
        if (parentItem)
            parentItem->addChild(item);
        else
            addTopLevelItem(item);
    }

    if (m_showRecent) {
        QTreeWidgetItem *group = nullptr;
        int rank = 0;
        for (const QString &id : AppSettings::instance().recentConnections()) {
            for (const ConnectionProfile &p : m_store->profiles()) {
                if (p.id != QUuid(id))
                    continue;
                if (!group) {
                    group = new Item();
                    group->setText(0, QStringLiteral("Recent"));
                    group->setIcon(0, QApplication::style()->standardIcon(QStyle::SP_BrowserReload));
                    group->setData(0, kKindRole, RecentGroupKind);
                    group->setData(0, kRankRole, -1);
                    QFont font = group->font(0);
                    font.setItalic(true);
                    group->setFont(0, font);
                    addTopLevelItem(group);
                }
                QTreeWidgetItem *item = makeConnectionItem(p);
                item->setData(0, kRankRole, rank++);
                if (!p.folder.isEmpty())
                    item->setText(0, QStringLiteral("%1  (%2)").arg(item->text(0), p.folder));
                group->addChild(item);
                break;
            }
        }
    }

    sortItems(0, Qt::AscendingOrder);
    applyFilter();

    if (!selectedPayload.isEmpty() && m_filter.isEmpty()) {
        for (QTreeWidgetItemIterator it(this); *it; ++it) {
            const bool inRecent = (*it)->parent() && kindOf((*it)->parent()) == RecentGroupKind;
            if ((*it)->data(0, kPayloadRole).toString() == selectedPayload && inRecent == selectedInRecent) {
                setCurrentItem(*it);
                break;
            }
        }
    }
    m_updating = false;
}

void ProfileTreeWidget::setFilter(const QString &text)
{
    const QString trimmed = text.trimmed();
    if (trimmed == m_filter)
        return;
    m_filter = trimmed;
    m_updating = true;
    applyFilter();
    m_updating = false;
}

bool ProfileTreeWidget::applyFilterTo(QTreeWidgetItem *item, const QStringList &words)
{
    const Kind kind = kindOf(item);
    if (kind == ConnectionKind) {
        const auto profile = profileOf(item);
        const bool shown = profile && matches(*profile, words);
        item->setHidden(!shown);
        if (shown)
            ++m_shownConnections;
        return shown;
    }

    // While searching the Recent group would only repeat what the tree shows.
    if (kind == RecentGroupKind && !words.isEmpty()) {
        item->setHidden(true);
        return false;
    }

    bool anyShown = false;
    for (int i = 0; i < item->childCount(); ++i)
        anyShown = applyFilterTo(item->child(i), words) || anyShown;

    if (words.isEmpty()) {
        // everything, with each folder as the user left it
        item->setHidden(false);
        item->setExpanded(kind == RecentGroupKind
                              ? !AppSettings::instance().collapsedConnectionFolders().contains(QStringLiteral(":recent"))
                              : !AppSettings::instance().collapsedConnectionFolders().contains(item->data(0, kPayloadRole).toString()));
    } else {
        item->setHidden(!anyShown);
        item->setExpanded(anyShown);
    }
    return anyShown;
}

void ProfileTreeWidget::applyFilter()
{
    const QStringList words = m_filter.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    m_shownConnections = 0;
    for (int i = 0; i < topLevelItemCount(); ++i)
        applyFilterTo(topLevelItem(i), words);

    if (!words.isEmpty()) {
        const QList<QTreeWidgetItem *> shown = connectionsOnScreen();
        setCurrentItem(shown.isEmpty() ? nullptr : shown.first());
        if (!shown.isEmpty())
            scrollToItem(shown.first());
    }
    emit shownConnectionsChanged(m_shownConnections);
}

void ProfileTreeWidget::rememberFolderState(QTreeWidgetItem *item, bool collapsed)
{
    // Only what the user does, and not while a search has the folders open.
    if (m_updating || !m_filter.isEmpty())
        return;
    const Kind kind = kindOf(item);
    if (kind == ConnectionKind)
        return;
    m_updating = true; // our own change comes back as connectionTreeStateChanged
    AppSettings::instance().setConnectionFolderCollapsed(kind == RecentGroupKind ? QStringLiteral(":recent") : item->data(0, kPayloadRole).toString(),
                                                         collapsed);
    m_updating = false;
}

QList<QTreeWidgetItem *> ProfileTreeWidget::connectionsOnScreen() const
{
    QList<QTreeWidgetItem *> result;
    for (QTreeWidgetItemIterator it(const_cast<ProfileTreeWidget *>(this)); *it; ++it) {
        QTreeWidgetItem *item = *it;
        if (kindOf(item) != ConnectionKind || item->isHidden())
            continue;
        bool visible = true;
        for (QTreeWidgetItem *parent = item->parent(); parent && visible; parent = parent->parent())
            visible = parent->isExpanded() && !parent->isHidden();
        if (visible)
            result.append(item);
    }
    return result;
}

void ProfileTreeWidget::moveSelection(int delta)
{
    const QList<QTreeWidgetItem *> shown = connectionsOnScreen();
    if (shown.isEmpty())
        return;
    const int index = shown.indexOf(currentItem());
    const int target = index < 0 ? (delta > 0 ? 0 : static_cast<int>(shown.size()) - 1) : qBound(0, index + delta, static_cast<int>(shown.size()) - 1);
    setCurrentItem(shown.at(target));
    scrollToItem(shown.at(target));
}

bool ProfileTreeWidget::activateCurrent()
{
    QTreeWidgetItem *item = currentItem();
    if (!item || item->isHidden())
        return false;
    if (const auto profile = profileOf(item)) {
        emit profileActivated(*profile);
        return true;
    }
    item->setExpanded(!item->isExpanded()); // a folder: open or close it
    return false;
}
