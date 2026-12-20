#include "SftpDock.h"

#include <algorithm>

#include <QAction>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QRegularExpressionValidator>
#include <QApplication>
#include <QDir>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QEventLoop>
#include <QFileDialog>
#include <QFileInfo>
#include <QClipboard>
#include <QGuiApplication>
#include <QHeaderView>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QStyle>
#include <QTableView>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include "core/AppSettings.h"
#include "ui/SftpFileEditor.h"
#include "sftp/SftpFileSource.h"
#include "sftp/SftpSession.h"
#ifdef Q_OS_WIN
#include "ui/SftpDragOut.h"
#endif

namespace
{
QString joinRemotePath(const QString &dir, const QString &name)
{
    return dir.endsWith(QLatin1Char('/')) ? dir + name : dir + QLatin1Char('/') + name;
}

// QStyle::SP_FileDialogToParent (the "correct" standard icon for this)
// rendered close enough to SP_ArrowUp (Upload's icon) under Fusion that
// the two were reported as hard to tell apart. Drawn by hand instead - a
// chevron over a floor/bar, the conventional "go up a level" glyph (distinct
// in *shape*, not just which way it points, from Upload's plain arrow).
QIcon makeUpLevelIcon()
{
    QPixmap pixmap(16, 16);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    QPen pen(QApplication::palette().color(QPalette::ButtonText));
    pen.setWidthF(1.8);
    pen.setCapStyle(Qt::RoundCap);
    pen.setJoinStyle(Qt::RoundJoin);
    painter.setPen(pen);
    painter.drawPolyline(QPolygonF{QPointF(3, 9), QPointF(8, 4), QPointF(13, 9)});
    painter.drawLine(QPointF(3, 13), QPointF(13, 13));
    return QIcon(pixmap);
}

// No standard icon for rename: a text field with a caret. Needed once the
// toolbar drops its labels in a narrow dock (see updateToolbarCompact()).
QIcon makeRenameIcon()
{
    QPixmap pixmap(16, 16);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    QPen pen(QApplication::palette().color(QPalette::ButtonText));
    pen.setWidthF(1.3);
    painter.setPen(pen);
    painter.drawRoundedRect(QRectF(1.5, 4.5, 13, 7), 1.5, 1.5);
    pen.setWidthF(1.6);
    painter.setPen(pen);
    painter.drawLine(QPointF(9, 2.5), QPointF(9, 13.5));
    painter.drawLine(QPointF(7.5, 2.5), QPointF(10.5, 2.5));
    painter.drawLine(QPointF(7.5, 13.5), QPointF(10.5, 13.5));
    return QIcon(pixmap);
}
} // namespace

// A single-folder, Explorer-style listing (not a tree - see SftpDock.h)
// that knows how to drag remote files out to Explorer (see startDrag())
// and accept files dragged in from Explorer (upload). Defined here rather than in
// its own header since nothing outside this file needs it; AUTOMOC still
// picks it up via the #include "SftpDock.moc" at the end of this file.
// Lays children out left to right and wraps onto further rows when the
// width runs out (Qt's own "Flow Layout" example, trimmed). A QToolBar
// instead hides whatever doesn't fit behind an overflow chevron - which,
// in a narrow dock, left only the first button or two visible.
class FlowLayout : public QLayout
{
public:
    explicit FlowLayout(QWidget *parent, int spacing = 2) : QLayout(parent), m_spacing(spacing) {}
    ~FlowLayout() override { qDeleteAll(m_items); }

    void addItem(QLayoutItem *item) override { m_items.append(item); }
    int count() const override { return static_cast<int>(m_items.size()); }
    QLayoutItem *itemAt(int index) const override { return m_items.value(index, nullptr); }
    QLayoutItem *takeAt(int index) override { return index >= 0 && index < m_items.size() ? m_items.takeAt(index) : nullptr; }

    Qt::Orientations expandingDirections() const override { return {}; }
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int width) const override { return doLayout(QRect(0, 0, width, 0), true); }
    void setGeometry(const QRect &rect) override
    {
        QLayout::setGeometry(rect);
        doLayout(rect, false);
    }
    QSize sizeHint() const override { return minimumSize(); }
    QSize minimumSize() const override
    {
        QSize size;
        for (const QLayoutItem *item : m_items)
            size = size.expandedTo(item->minimumSize());
        const QMargins m = contentsMargins();
        return size + QSize(m.left() + m.right(), m.top() + m.bottom());
    }

private:
    int doLayout(const QRect &rect, bool testOnly) const
    {
        const QMargins m = contentsMargins();
        const QRect area = rect.adjusted(m.left(), m.top(), -m.right(), -m.bottom());
        int x = area.x();
        int y = area.y();
        int rowHeight = 0;

        for (QLayoutItem *item : m_items) {
            const QSize hint = item->sizeHint();
            if (x > area.x() && x + hint.width() > area.right() + 1) { // wrap
                x = area.x();
                y += rowHeight + m_spacing;
                rowHeight = 0;
            }
            if (!testOnly)
                item->setGeometry(QRect(QPoint(x, y), hint));
            x += hint.width() + m_spacing;
            rowHeight = qMax(rowHeight, hint.height());
        }
        return y + rowHeight - rect.y() + m.bottom();
    }

    QList<QLayoutItem *> m_items;
    int m_spacing;
};

// Clickable breadcrumb for the current remote path: "/ > home > lvd >
// Pictures", every folder except the current one a flat button that
// highlights on hover (click = go there), plus a double-click anywhere on
// the bar to copy the full path. Knows nothing about SFTP - it only
// reports which path was clicked/copied.
class PathBar : public QScrollArea
{
    Q_OBJECT

public:
    explicit PathBar(QWidget *parent = nullptr) : QScrollArea(parent), m_content(new QWidget)
    {
        setWidgetResizable(true);
        setFrameShape(QFrame::NoFrame);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setFixedHeight(26);
        setWidget(m_content);

        m_layout = new QHBoxLayout(m_content);
        m_layout->setContentsMargins(4, 0, 4, 0);
        m_layout->setSpacing(0);

        // palette()-based so it follows the light/dark theme.
        m_content->setStyleSheet(QStringLiteral(
            "QToolButton { border: none; border-radius: 3px; padding: 2px 5px; }"
            "QToolButton:hover:enabled { background-color: palette(highlight); color: palette(highlighted-text); }"
            "QToolButton:disabled { color: palette(text); font-weight: bold; }"
            "QLabel { color: palette(mid); }"));
    }

    void setPath(const QString &path)
    {
        m_path = path;

        // Rebuilt from scratch on every change - a path has a handful of
        // segments, not worth diffing. deleteLater(): this can run from
        // inside one of the old buttons' own clicked() signal.
        while (QLayoutItem *item = m_layout->takeAt(0)) {
            if (QWidget *w = item->widget()) {
                w->hide();
                w->deleteLater();
            }
            delete item;
        }

        if (path.isEmpty()) {
            m_layout->addWidget(new QLabel(QStringLiteral("(not connected)"), m_content));
            m_layout->addStretch(1);
            return;
        }

        QStringList parts = path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
        QString accumulated;
        addSegment(QStringLiteral("/"), QStringLiteral("/"), parts.isEmpty());
        for (int i = 0; i < parts.size(); ++i) {
            accumulated += QLatin1Char('/') + parts.at(i);
            m_layout->addWidget(new QLabel(QStringLiteral("\u203A"), m_content)); // single right-pointing angle quote
            addSegment(parts.at(i), accumulated, i == parts.size() - 1);
        }
        m_layout->addStretch(1);

        // Long paths: keep the tail (where the current folder is) in view.
        QTimer::singleShot(0, this, [this] { horizontalScrollBar()->setValue(horizontalScrollBar()->maximum()); });
    }

signals:
    void segmentClicked(const QString &path);
    void copyRequested(const QString &path);

protected:
    void mouseDoubleClickEvent(QMouseEvent *event) override
    {
        if (!m_path.isEmpty())
            emit copyRequested(m_path);
        event->accept();
    }

    // Buttons swallow the double-click (they treat it as another press),
    // so catch it here. After the first click of a double-click on a
    // folder, the bar has already been rebuilt to end at that folder -
    // so what gets copied is the folder that was double-clicked.
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (event->type() == QEvent::MouseButtonDblClick && !m_path.isEmpty()) {
            emit copyRequested(m_path);
            return true;
        }
        return QScrollArea::eventFilter(watched, event);
    }

private:
    void addSegment(const QString &label, const QString &fullPath, bool isCurrent)
    {
        auto *button = new QToolButton(m_content);
        button->setText(label);
        button->setAutoRaise(true);
        button->setFocusPolicy(Qt::NoFocus);
        button->installEventFilter(this);
        if (isCurrent) {
            button->setEnabled(false); // styled as the bold "you are here" segment
            button->setToolTip(QStringLiteral("%1\nDouble-click to copy the path").arg(fullPath));
        } else {
            button->setCursor(Qt::PointingHandCursor);
            button->setToolTip(QStringLiteral("Go to %1\nDouble-click to copy the path").arg(fullPath));
            connect(button, &QToolButton::clicked, this, [this, fullPath] { emit segmentClicked(fullPath); });
        }
        m_layout->addWidget(button);
    }

    QWidget *m_content = nullptr;
    QHBoxLayout *m_layout = nullptr;
    QString m_path;
};

// Shown over the SFTP file list while files are being dragged onto it:
// an accent-tinted veil with a dashed outline, a big "+" and where the
// drop will land. Transparent to the mouse, so drag events keep reaching
// the widgets underneath.
class DropOverlay : public QWidget
{
public:
    explicit DropOverlay(QWidget *parent) : QWidget(parent)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        hide();
    }

    void setTarget(const QString &dir)
    {
        if (dir == m_target)
            return;
        m_target = dir;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);

        // (The pane-border setting can be "no colour" - transparent - which
        // must not make this hint invisible.)
        QColor accent = AppSettings::instance().resolvedActivePaneColor(palette());
        if (accent.alpha() == 0)
            accent = palette().color(QPalette::Highlight);
        QColor veil = accent;
        veil.setAlpha(46);
        p.fillRect(rect(), veil);

        QPen dashed(accent, 2, Qt::DashLine);
        p.setPen(dashed);
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(rect()).adjusted(6, 6, -6, -6), 8, 8);

        // The "+": a filled circle with a white cross.
        const QPointF center(width() / 2.0, height() / 2.0 - 22);
        const qreal radius = 28;
        p.setPen(Qt::NoPen);
        p.setBrush(accent);
        p.drawEllipse(center, radius, radius);
        p.setPen(QPen(Qt::white, 4, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(center.x() - 12, center.y()), QPointF(center.x() + 12, center.y()));
        p.drawLine(QPointF(center.x(), center.y() - 12), QPointF(center.x(), center.y() + 12));

        // Caption: what happens, and into which folder.
        QFont bold = font();
        bold.setBold(true);
        p.setFont(bold);
        p.setPen(palette().color(QPalette::WindowText));
        const QRectF textArea(12, center.y() + radius + 10, width() - 24, 22);
        p.drawText(textArea, Qt::AlignHCenter | Qt::AlignVCenter, QStringLiteral("Drop to upload"));

        if (!m_target.isEmpty()) {
            p.setFont(font());
            p.setPen(palette().color(QPalette::PlaceholderText));
            const QRectF pathArea(12, textArea.bottom(), width() - 24, 20);
            p.drawText(pathArea, Qt::AlignHCenter | Qt::AlignVCenter, QFontMetrics(font()).elidedText(m_target, Qt::ElideMiddle, static_cast<int>(pathArea.width())));
        }
    }

private:
    QString m_target;
};

class SftpBrowserView : public QTableView
{
    Q_OBJECT

public:
    explicit SftpBrowserView(QWidget *parent = nullptr) : QTableView(parent)
    {
        setDragEnabled(true);
        setAcceptDrops(true);
        setDropIndicatorShown(true);
        setSelectionMode(QAbstractItemView::ExtendedSelection);
        setSelectionBehavior(QAbstractItemView::SelectRows);
        setShowGrid(false);
        verticalHeader()->setVisible(false);
    }

    // A session can exist before the connection is up; until then the
    // model has no root folder, so there's nowhere to drop.
    bool canAcceptDrops() const { return m_model && m_session && !m_model->rootPath().isEmpty(); }

    // A drop on a folder row goes into that folder, anywhere else into the
    // folder being shown.
    QString dropTargetAt(const QPoint &pos) const
    {
        const QModelIndex index = indexAt(pos);
        return (index.isValid() && m_model->isDirectory(index)) ? m_model->pathForIndex(index) : m_model->pathForIndex(rootIndex());
    }

    // The selected files and folders of the folder being shown, top to
    // bottom. (The selection can still hold the folder that was entered.)
    QModelIndexList selectedItems() const
    {
        QModelIndexList items;
        for (const QModelIndex &index : selectionModel()->selectedRows(SftpModel::NameColumn)) {
            if (index.parent() == rootIndex())
                items << index;
        }
        std::sort(items.begin(), items.end(), [](const QModelIndex &a, const QModelIndex &b) { return a.row() < b.row(); });
        return items;
    }

    void setSftpModel(SftpModel *model) { m_model = model; }
    void setSession(SftpSession *session) { m_session = session; }

signals:
    void uploadRequested(const QString &localPath, const QString &remotePath);
    void statusMessage(const QString &text); // how dragging files out is going - see startDrag()
    // Browser-style history navigation: a mouse's back/forward side
    // buttons, the Back/Forward media keys (Qt::Key_Back/Key_Forward,
    // what Logitech-style button remapping sends), or Alt+Left/Right.
    void backRequested();
    void forwardRequested();
    void deleteRequested(); // Delete key - same as the toolbar's Delete (which asks first)
    // Files are being dragged over the browser (see SftpDock's drop
    // overlay): where a drop at the cursor would land, and when they leave.
    void dragTargetChanged(const QString &dir);
    void dragLeft();

protected:
    void keyPressEvent(QKeyEvent *event) override
    {
        const bool alt = event->modifiers() == Qt::AltModifier;
        if (event->key() == Qt::Key_Back || (alt && event->key() == Qt::Key_Left)) {
            emit backRequested();
            event->accept();
        } else if (event->key() == Qt::Key_Forward || (alt && event->key() == Qt::Key_Right)) {
            emit forwardRequested();
            event->accept();
        } else if (event->key() == Qt::Key_Delete && event->modifiers() == Qt::NoModifier) {
            emit deleteRequested();
            event->accept();
        } else {
            QTableView::keyPressEvent(event);
        }
    }

    // QAbstractItemView only ever starts an item drag from a press that
    // landed on an already-selected row; a press on a row that wasn't
    // selected yet falls through to ExtendedSelection's *other* built-in
    // click-and-drag behavior instead - extending the selection to every
    // row the mouse passes over (this is documented Qt behavior, not a
    // bug in the base class) - which is exactly what was reported:
    // holding the button down and moving selects multiple rows instead
    // of dragging the one under the cursor out. Pre-selecting a plain
    // left-click (no Ctrl/Shift) on a not-yet-selected row, before the
    // base class ever sees the press, makes that same first click-drag
    // start a real item drag instead, matching Explorer.
    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::BackButton) {
            emit backRequested();
            event->accept();
            return;
        }
        if (event->button() == Qt::ForwardButton) {
            emit forwardRequested();
            event->accept();
            return;
        }
        if (event->button() == Qt::LeftButton && !(event->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier))) {
            const QModelIndex index = indexAt(event->pos());
            if (index.isValid() && selectionModel() && !selectionModel()->isSelected(index))
                selectionModel()->select(index, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
        }
        QTableView::mousePressEvent(event);
    }

    void dragEnterEvent(QDragEnterEvent *event) override
    {
        // Not connected: nothing to upload to, so don't even offer the drop.
        if (event->mimeData()->hasUrls() && canAcceptDrops()) {
            event->acceptProposedAction();
            emit dragTargetChanged(dropTargetAt(event->position().toPoint()));
        }
    }

    void dragMoveEvent(QDragMoveEvent *event) override
    {
        if (event->mimeData()->hasUrls() && canAcceptDrops()) {
            event->acceptProposedAction();
            emit dragTargetChanged(dropTargetAt(event->position().toPoint()));
        }
    }

    void dragLeaveEvent(QDragLeaveEvent *event) override
    {
        QTableView::dragLeaveEvent(event);
        emit dragLeft();
    }

    void dropEvent(QDropEvent *event) override
    {
        emit dragLeft();
        if (!event->mimeData()->hasUrls() || !canAcceptDrops()) {
            event->ignore();
            return;
        }

        const QString targetDir = dropTargetAt(event->position().toPoint());

        for (const QUrl &url : event->mimeData()->urls()) {
            if (!url.isLocalFile())
                continue;
            const QFileInfo info(url.toLocalFile());
            // Directories are uploaded recursively - onUploadRequested()
            // dispatches to uploadFile()/uploadDirectory() based on
            // whether localPath is a file or a directory.
            emit uploadRequested(info.absoluteFilePath(), joinRemotePath(targetDir, info.fileName()));
        }

        event->acceptProposedAction();
    }

    // QTableView::startDrag() would use the model's own mimeData(), which
    // SftpModel doesn't have: what is dragged is on another computer.
    //
    // Windows: any number of files and folders. The drag starts at once and
    // Explorer fetches them after the drop, see SftpDragOut.
    //
    // Elsewhere there is nothing like it, so the files have to be here before
    // the drag can start: downloaded to a temporary folder, with the window
    // waiting. Hence only files, and only a few MB; "Download..." does the rest.
    void startDrag(Qt::DropActions supportedActions) override
    {
        Q_UNUSED(supportedActions);
        if (!m_model || !m_session)
            return;

        const QModelIndexList items = selectedItems();
        if (items.isEmpty())
            return;
        // One connection, one thing at a time: the files would not come
        // before the transfers already waiting are done.
        if (m_session->pendingTransfers() > 0) {
            emit statusMessage(QStringLiteral("Wait for the transfer under way to finish, or cancel it, before dragging files out"));
            return;
        }

#ifdef Q_OS_WIN
        QStringList paths;
        for (const QModelIndex &index : items)
            paths << m_model->pathForIndex(index);
        // The copy can outlast this window: hence the QPointer.
        SftpDragOut::exec(window()->winId(), m_session->fileSource(), paths, dragPixmap(items, kPointerRoom),
                          [view = QPointer<SftpBrowserView>(this)](const QString &text) {
                              if (view)
                                  emit view->statusMessage(text);
                          });
#else
        constexpr qint64 kMaxEagerDragBytes = 5 * 1024 * 1024; // a few MB transfers near-instantly on any real link
        qint64 total = 0;
        bool filesOnly = true;
        for (const QModelIndex &index : items) {
            filesOnly = filesOnly && !m_model->isDirectory(index);
            total += m_model->sizeOf(index);
        }
        if (!filesOnly || total > kMaxEagerDragBytes) {
            emit statusMessage(filesOnly ? QStringLiteral("Too large to drag out - use \"Download...\" instead")
                                         : QStringLiteral("Folders can't be dragged out - use \"Download...\" instead"));
            return;
        }

        const QPixmap pixmap = dragPixmap(items, 0);
        const QList<QUrl> urls = downloadForDrag(items);
        if (urls.isEmpty())
            return;
        auto *mime = new QMimeData;
        mime->setUrls(urls);
        auto *drag = new QDrag(this);
        drag->setMimeData(mime);
        drag->setPixmap(pixmap);
        drag->setHotSpot(QPoint(-kPointerRoom, -kPointerRoom)); // below and right of the pointer, which stays readable
        drag->exec(Qt::CopyAction);
#endif
    }

private:
    static constexpr int kPointerRoom = 12;

#ifndef Q_OS_WIN
    // All of them, or nothing if one fails. The window waits meanwhile.
    QList<QUrl> downloadForDrag(const QModelIndexList &items)
    {
        const QString tempDir = QDir::tempPath() + QStringLiteral("/lvdterm-sftp-drag");
        QDir().mkpath(tempDir);

        QEventLoop loop;
        qsizetype left = items.size();
        bool ok = true;
        auto oneDone = [&](const QString &operation, bool succeeded) {
            if (operation != QStringLiteral("download")) // the only ones there are: see startDrag()
                return;
            ok = ok && succeeded;
            if (--left == 0)
                loop.quit();
        };
        connect(m_session, &SftpSession::operationSucceeded, &loop, [&](const QString &operation) { oneDone(operation, true); });
        connect(m_session, &SftpSession::operationFailed, &loop, [&](const QString &operation) { oneDone(operation, false); });
        // If the active connection changes meanwhile (SftpDock tears this
        // session down), nothing else would ever end the loop.
        connect(m_session, &QObject::destroyed, &loop, [&] {
            ok = false;
            loop.quit();
        });
        connect(m_session, &SftpSession::disconnected, &loop, [&] {
            ok = false;
            loop.quit();
        });

        QList<QUrl> urls;
        SftpLocalNames localNames;
        for (const QModelIndex &index : items) {
            const QString localPath = tempDir + QLatin1Char('/') + localNames.add(m_model->nameOf(index));
            urls << QUrl::fromLocalFile(localPath);
            m_session->downloadFile(m_model->pathForIndex(index), localPath);
        }
        QGuiApplication::setOverrideCursor(Qt::WaitCursor);
        loop.exec();
        QGuiApplication::restoreOverrideCursor();
        return ok ? urls : QList<QUrl>();
    }
#endif

    // What follows the pointer while files are dragged out: an icon and the
    // name, or how many. `room` is left empty above and to the left of it.
    QPixmap dragPixmap(const QModelIndexList &items, int room) const
    {
        const int iconSize = style()->pixelMetric(QStyle::PM_SmallIconSize, nullptr, this);
        const bool single = items.size() == 1;
        const QString label = single ? fontMetrics().elidedText(m_model->nameOf(items.first()), Qt::ElideMiddle, 180)
                                     : QStringLiteral("%1 items").arg(items.size());
        const auto icon = single && m_model->isDirectory(items.first()) ? QStyle::SP_DirIcon : QStyle::SP_FileIcon;
        const QSize size(iconSize + fontMetrics().horizontalAdvance(label) + 20, qMax(iconSize, fontMetrics().height()) + 8);
        QPixmap pixmap((size + QSize(room, room)) * devicePixelRatioF());
        pixmap.setDevicePixelRatio(devicePixelRatioF());
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.translate(room, room);
        painter.setPen(palette().color(QPalette::Highlight));
        painter.setBrush(palette().color(QPalette::Base));
        painter.drawRoundedRect(QRectF(0.5, 0.5, size.width() - 1, size.height() - 1), 4, 4);
        style()->standardIcon(icon, nullptr, this).paint(&painter, QRect(6, (size.height() - iconSize) / 2, iconSize, iconSize));
        painter.setFont(font());
        painter.setPen(palette().color(QPalette::Text));
        painter.drawText(QRect(iconSize + 12, 0, size.width() - iconSize - 14, size.height()), Qt::AlignVCenter | Qt::AlignLeft, label);
        return pixmap;
    }

    SftpModel *m_model = nullptr;
    SftpSession *m_session = nullptr;
};

SftpDock::SftpDock(QWidget *parent)
    : QDockWidget(QStringLiteral("SFTP"), parent)
    , m_model(new SftpModel(this))
    , m_view(new SftpBrowserView(this))
    , m_pathBar(new PathBar(this))
    , m_statusLabel(new QLabel(QStringLiteral("Not connected"), this))
    , m_progressBar(new QProgressBar(this))
{
    setObjectName(QStringLiteral("SftpDock"));

    m_view->setModel(m_model);
    m_view->setSftpModel(m_model);
    m_view->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_view, &QTableView::doubleClicked, this, &SftpDock::onItemDoubleClicked);
    connect(m_view, &QTableView::customContextMenuRequested, this, &SftpDock::showItemContextMenu);
    connect(m_view, &SftpBrowserView::backRequested, this, &SftpDock::goBack);
    connect(m_view, &SftpBrowserView::forwardRequested, this, &SftpDock::goForward);
    connect(m_view, &SftpBrowserView::deleteRequested, this, &SftpDock::deleteSelected);
    connect(m_view, &SftpBrowserView::statusMessage, this, &SftpDock::setStatus);

    // Explorer-details-view look, with columns the user can actually
    // resize by dragging (reported directly: they couldn't before -
    // Stretch/ResizeToContents both lock a column against manual
    // resizing, that's the whole point of those modes, not a fixed-width
    // quirk to work around). Interactive on every column plus explicit
    // starting widths gives the same "Name gets the room" initial look
    // without giving up drag-to-resize on any of them.
    m_view->setAlternatingRowColors(true);
    m_view->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    m_view->horizontalHeader()->setStretchLastSection(false); // otherwise Size, the last column, would stay locked
    m_view->setColumnWidth(SftpModel::NameColumn, 240);
    m_view->setColumnWidth(SftpModel::ModifiedColumn, 140);
    m_view->setColumnWidth(SftpModel::TypeColumn, 90);
    m_view->setColumnWidth(SftpModel::SizeColumn, 80);

    m_progressBar->setRange(0, 100);
    m_progressRow = new QWidget(this);
    m_cancelButton = new QToolButton(m_progressRow);
    m_cancelButton->setText(QStringLiteral("Cancel"));
    m_cancelButton->setToolTip(QStringLiteral("Stop this transfer, and the ones waiting after it"));
    auto *progressLayout = new QHBoxLayout(m_progressRow);
    progressLayout->setContentsMargins(0, 0, 0, 0);
    progressLayout->setSpacing(4);
    progressLayout->addWidget(m_progressBar, 1);
    progressLayout->addWidget(m_cancelButton);
    m_progressRow->setVisible(false);
    m_progressRow->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    connect(m_cancelButton, &QToolButton::clicked, this, [this] {
        if (!m_session)
            return;
        m_cancelButton->setEnabled(false); // until the next transfer starts
        setStatus(QStringLiteral("Cancelling..."));
        m_session->cancelTransfers();
    });

    connect(m_pathBar, &PathBar::segmentClicked, this, &SftpDock::navigateToPath);
    connect(m_pathBar, &PathBar::copyRequested, this, &SftpDock::copyPath);

    // Labelled buttons (the standard icons alone don't say which of
    // "upload"/"download"/"new folder" is which; the full "..." text stays
    // as the tooltip) in a wrapping flow, so a narrow dock gets more rows
    // rather than losing buttons.
    m_toolbar = new QWidget(this);
    auto *flow = new FlowLayout(m_toolbar);
    flow->setContentsMargins(4, 2, 4, 2);

    auto addToolAction = [&](const QIcon &icon, const QString &label, const QString &tooltip, auto slot) {
        auto *action = new QAction(icon, label, this);
        action->setToolTip(tooltip);
        connect(action, &QAction::triggered, this, slot);

        auto *button = new QToolButton(m_toolbar);
        button->setDefaultAction(action); // enabled state and tooltip follow the action
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        button->setIconSize(QSize(16, 16));
        button->setAutoRaise(true);
        flow->addWidget(button);
        m_toolButtons.append(button);
        return action;
    };
    auto stdIcon = [this](QStyle::StandardPixmap pixmap) { return style()->standardIcon(pixmap); };

    m_upAction = addToolAction(makeUpLevelIcon(), QStringLiteral("Up"), QStringLiteral("Up"), &SftpDock::goUp);
    m_upAction->setEnabled(false);
    addToolAction(stdIcon(QStyle::SP_ArrowUp), QStringLiteral("Upload"), QStringLiteral("Upload..."), &SftpDock::uploadFiles);
    addToolAction(stdIcon(QStyle::SP_DirOpenIcon), QStringLiteral("Upload Folder"), QStringLiteral("Upload Folder..."), &SftpDock::uploadFolder);
    addToolAction(stdIcon(QStyle::SP_ArrowDown), QStringLiteral("Download"), QStringLiteral("Download..."), &SftpDock::downloadSelected);
    addToolAction(stdIcon(QStyle::SP_FileDialogNewFolder), QStringLiteral("New Folder"), QStringLiteral("New Folder..."), &SftpDock::newFolder);
    // No good standard icon for rename - the text label alone, no icon.
    addToolAction(makeRenameIcon(), QStringLiteral("Rename"), QStringLiteral("Rename..."), &SftpDock::renameSelected);
    addToolAction(stdIcon(QStyle::SP_TrashIcon), QStringLiteral("Delete"), QStringLiteral("Delete"), &SftpDock::deleteSelected);
    addToolAction(stdIcon(QStyle::SP_BrowserReload), QStringLiteral("Refresh"), QStringLiteral("Refresh"), &SftpDock::refresh);

    auto *pathBar = new QWidget(this);
    auto *pathLayout = new QHBoxLayout(pathBar);
    pathLayout->setContentsMargins(2, 0, 2, 0);
    pathLayout->addWidget(m_pathBar, 1);

    // Same as double-clicking the bar, but findable without knowing that.
    m_copyPathButton = new QToolButton(this);
    m_copyPathButton->setAutoRaise(true);
    m_copyPathButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_copyPathButton->setText(QStringLiteral("Copy"));
    m_copyPathButton->setIcon(QIcon::fromTheme(QStringLiteral("edit-copy"), style()->standardIcon(QStyle::SP_FileIcon)));
    m_copyPathButton->setToolTip(QStringLiteral("Copy path"));
    m_copyPathButton->setEnabled(false);
    connect(m_copyPathButton, &QToolButton::clicked, this, [this] { copyPath(m_model->pathForIndex(m_view->rootIndex())); });
    pathLayout->addWidget(m_copyPathButton);

    auto *container = new QWidget(this);
    auto *layout = new QVBoxLayout(container);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(m_toolbar);
    layout->addWidget(pathBar);
    layout->addWidget(m_view, 1);
    layout->addWidget(m_statusLabel);
    layout->addWidget(m_progressRow);
    setWidget(container);

    // Let the dock shrink to a thin strip: none of these may impose its
    // natural minimum (a long status message's full width, a list's room
    // for scroll bars, one labelled button per row in a narrow toolbar).
    m_statusLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_progressBar->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    m_view->setMinimumSize(0, 36);
    m_toolbar->installEventFilter(this); // Resize: labels on/off, see updateToolbarCompact()

    // The hint covers just the file list (header and all) - the part that
    // actually receives the files - not the toolbar or path bar around it.
    m_dropOverlay = new DropOverlay(m_view);
    m_view->installEventFilter(this); // keeps the overlay sized to the list
    setAcceptDrops(true); // a drop on the toolbar/path bar still uploads into the current folder, with the same hint over the list
    connect(m_view, &SftpBrowserView::dragTargetChanged, this, [this](const QString &dir) { showDropOverlay(dir); });
    connect(m_view, &SftpBrowserView::dragLeft, this, &SftpDock::hideDropOverlay);

    m_reconnectTimer = new QTimer(this);
    m_reconnectTimer->setSingleShot(true);
    connect(m_reconnectTimer, &QTimer::timeout, this, [this] {
        if (m_settings && !m_session)
            startSession();
    });

    // No SSH pane is focused yet at startup - see setActiveConnection().
    m_view->setEnabled(false);
    m_toolbar->setEnabled(false);
}

SftpDock::~SftpDock()
{
    teardownSession();
    for (const Parked &parked : std::as_const(m_parked)) {
        parked.session->disconnectFromHost();
        parked.session->deleteLater();
    }
    m_parked.clear();
}

QString SftpDock::connectionKey(const SshConnectionSettings &settings)
{
    return QStringLiteral("%1@%2:%3").arg(settings.username, settings.host).arg(settings.port);
}

void SftpDock::parkSession()
{
    constexpr int kMaxParked = 6;

    // Only a session that actually got connected is worth keeping (the model
    // has a root once it has).
    if (m_session && m_settings && !m_model->rootPath().isEmpty()) {
        const QString key = connectionKey(*m_settings);
        m_session->disconnect(this);       // stop reporting to the dock while parked
        if (auto old = m_parked.take(key); old.session && old.session != m_session) {
            old.session->disconnectFromHost();
            old.session->deleteLater();
        }
        if (m_parked.size() >= kMaxParked) {
            const auto first = m_parked.begin();
            first->session->disconnectFromHost();
            first->session->deleteLater();
            m_parked.erase(first);
        }
        m_parked.insert(key, Parked{m_session, m_model->rootPath()});
        // A parked session that drops (server closed it) is forgotten, so
        // coming back to its pane logs in again rather than using a dead one.
        SftpSession *session = m_session;
        connect(session, &SftpSession::disconnected, this, [this, session] {
            for (auto it = m_parked.begin(); it != m_parked.end(); ++it) {
                if (it->session == session) {
                    session->deleteLater();
                    m_parked.erase(it);
                    return;
                }
            }
        });
        m_session = nullptr;
        m_view->setSession(nullptr);
        m_backStack.clear();
        m_forwardStack.clear();
        return;
    }
    teardownSession();
}

void SftpDock::keepOnly(const QList<SshConnectionSettings> &inUse)
{
    QStringList keys;
    for (const SshConnectionSettings &s : inUse)
        keys << connectionKey(s);

    // The pane this dock was following is gone too: stop following it (it would
    // otherwise keep reconnecting to a host nothing is using).
    if (m_settings && !keys.contains(connectionKey(*m_settings)))
        setActiveConnection(std::nullopt);

    for (auto it = m_parked.begin(); it != m_parked.end();) {
        if (!keys.contains(it.key())) {
            it->session->disconnectFromHost();
            it->session->deleteLater();
            it = m_parked.erase(it);
        } else {
            ++it;
        }
    }
}

void SftpDock::teardownSession()
{
    if (m_session) {
        m_session->disconnect(this); // going away on purpose: not a lost connection
        m_session->disconnectFromHost();
        m_session->deleteLater();
        m_session = nullptr;
    }
    m_view->setSession(nullptr);

    // Indices into the old connection's model mean nothing to the next one.
    m_backStack.clear();
    m_forwardStack.clear();
}

void SftpDock::setActiveConnection(const std::optional<SshConnectionSettings> &settings)
{
    // Same host+credentials already in use for that pane -> nothing to
    // do (avoids reconnecting every time focus merely moves within the
    // same SSH pane's split panes, or the pane just gets re-focused).
    if (settings.has_value() == m_settings.has_value() && (!settings || (settings->host == m_settings->host && settings->port == m_settings->port
                                                                          && settings->username == m_settings->username))) {
        if (!settings)
            return;
        // The same login, but the pane has newer credentials (a password corrected
        // at its prompt): the reason a failed login here could now work.
        const bool newCredentials = settings->password != m_settings->password || settings->passphrase != m_settings->passphrase;
        m_settings = settings;
        if (!m_session && (newCredentials || !m_giveUpReconnecting)) {
            m_reconnectTimer->stop();
            startSession();
        }
        return;
    }

    m_reconnectTimer->stop();
    m_reconnectDelayMs = 0;
    m_giveUpReconnecting = false;
    parkSession();
    m_settings = settings;
    m_model->setRoot(QString());
    updatePathLabel();
    m_upAction->setEnabled(false);

    if (!m_settings) {
        setStatus(QStringLiteral("Not an SSH connection"));
        m_view->setEnabled(false);
        m_toolbar->setEnabled(false);
        return;
    }

    m_view->setEnabled(true);
    m_toolbar->setEnabled(true);
    setStatus(QStringLiteral("Connecting..."));

    // Back to a pane whose session was kept: no new login.
    if (const auto parked = m_parked.take(connectionKey(*m_settings)); parked.session) {
        m_session = parked.session;
        attachSession(m_session);
        onConnected(parked.home);
        return;
    }

    startSession();
}

void SftpDock::startSession()
{
    setStatus(QStringLiteral("Connecting..."));
    m_session = new SftpSession(*m_settings, this);
    attachSession(m_session);
    m_session->connectToHost();
}

void SftpDock::connectionUp(const SshConnectionSettings &settings)
{
    if (!m_settings || connectionKey(settings) != connectionKey(*m_settings))
        return;

    if (!m_session) {
        m_reconnectTimer->stop();
        m_reconnectDelayMs = 0;
        m_giveUpReconnecting = false;
        startSession();
    } else if (!m_model->rootPath().isEmpty()) {
        m_session->checkConnection();
    }
}

void SftpDock::scheduleReconnect()
{
    constexpr int kFirstDelayMs = 2000;
    constexpr int kMaxDelayMs = 60000;
    m_reconnectDelayMs = m_reconnectDelayMs ? qMin(m_reconnectDelayMs * 2, kMaxDelayMs) : kFirstDelayMs;
    m_reconnectTimer->start(m_reconnectDelayMs);
}

void SftpDock::onSessionLost()
{
    teardownSession();
    m_model->setRoot(QString());
    updatePathLabel();
    m_upAction->setEnabled(false);
    setStatus(QStringLiteral("Connection lost - reconnecting..."));
    scheduleReconnect();
}

void SftpDock::attachSession(SftpSession *session)
{
    m_view->setSession(session);

    connect(session, &SftpSession::connected, this, &SftpDock::onConnected);
    connect(session, &SftpSession::connectFailed, this, &SftpDock::onConnectFailed);
    connect(session, &SftpSession::disconnected, this, &SftpDock::onSessionLost);
    connect(session, &SftpSession::directoryListed, this, &SftpDock::onDirectoryListed);
    connect(session, &SftpSession::operationFailed, this, &SftpDock::onOperationFailed);
    connect(session, &SftpSession::operationSucceeded, this, &SftpDock::onOperationSucceeded);
    connect(session, &SftpSession::transferStarted, this, &SftpDock::onTransferStarted);
    connect(session, &SftpSession::transferProgress, this, &SftpDock::onTransferProgress);
    connect(session, &SftpSession::transferFinished, this, &SftpDock::onTransferFinished);
    connect(m_view, &SftpBrowserView::uploadRequested, this, &SftpDock::onUploadRequested, Qt::UniqueConnection);
}

void SftpDock::onConnected(const QString &homePath)
{
    m_reconnectDelayMs = 0;
    m_giveUpReconnecting = false;
    m_model->setRoot(homePath);
    setStatus(QStringLiteral("Connected: %1").arg(homePath));
    enterDirectory(QModelIndex()); // the model's invisible root *is* homePath
}

void SftpDock::onConnectFailed(const QString &message, bool retryable)
{
    teardownSession();
    m_giveUpReconnecting = !retryable;
    if (retryable) {
        scheduleReconnect();
        setStatus(QStringLiteral("Connection failed: %1 - retrying in %2 s").arg(message).arg(m_reconnectDelayMs / 1000));
    } else {
        setStatus(QStringLiteral("Connection failed: %1 (Refresh to try again)").arg(message));
    }
}

void SftpDock::enterDirectory(const QModelIndex &dir)
{
    // Every navigation except back/forward themselves records where it
    // came from - and a fresh navigation discards the forward history,
    // like a browser.
    if (!m_navigatingHistory && QPersistentModelIndex(dir) != QPersistentModelIndex(m_view->rootIndex())) {
        m_backStack.append(QPersistentModelIndex(m_view->rootIndex()));
        m_forwardStack.clear();
    }

    m_view->setRootIndex(dir);
    updatePathLabel();
    m_upAction->setEnabled(dir.isValid());

    if (!m_model->isLoaded(dir)) {
        const QString path = m_model->pathForIndex(dir);
        m_model->markLoading(path);
        m_session->listDirectory(path);
    }
}

void SftpDock::updatePathLabel()
{
    const QString path = m_model->pathForIndex(m_view->rootIndex());
    m_pathBar->setPath(path);
    m_copyPathButton->setEnabled(!path.isEmpty());
}

bool SftpDock::dropsAccepted() const
{
    // Connected, i.e. the model has a root folder (a session can exist
    // before that, while still connecting).
    return m_session && !m_model->rootPath().isEmpty();
}

void SftpDock::showDropOverlay(const QString &dir)
{
    m_dropOverlay->setGeometry(m_view->rect());
    m_dropOverlay->setTarget(dir);
    m_dropOverlay->raise();
    m_dropOverlay->show();
}

void SftpDock::hideDropOverlay()
{
    m_dropOverlay->hide();
}

bool SftpDock::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_view && event->type() == QEvent::Resize)
        m_dropOverlay->setGeometry(m_view->rect());
    if (watched == m_toolbar && event->type() == QEvent::Resize)
        updateToolbarCompact();
    return QDockWidget::eventFilter(watched, event);
}

void SftpDock::updateToolbarCompact()
{
    // Measured while the labels are showing (they are at first), so the
    // threshold doesn't move once they're hidden.
    if (!m_toolbarCompact) {
        int total = 0;
        for (QToolButton *button : std::as_const(m_toolButtons))
            total += button->sizeHint().width() + 2;
        m_labelledToolbarWidth = total;
    }

    // Labels while they fit in two rows; narrower than that, icons only
    // (full names stay as tooltips) instead of a tall stack of rows.
    const bool compact = m_labelledToolbarWidth > 0 && m_toolbar->width() < m_labelledToolbarWidth / 2;
    if (compact == m_toolbarCompact)
        return;
    m_toolbarCompact = compact;
    const Qt::ToolButtonStyle style = compact ? Qt::ToolButtonIconOnly : Qt::ToolButtonTextBesideIcon;
    for (QToolButton *button : std::as_const(m_toolButtons))
        button->setToolButtonStyle(style);
    m_copyPathButton->setToolButtonStyle(style);
}

// Drags that land on the dock outside the file list (toolbar, path bar,
// margins) - the list itself handles its own, with per-folder targets.
void SftpDock::dragEnterEvent(QDragEnterEvent *event)
{
    if (event->mimeData()->hasUrls() && dropsAccepted()) {
        event->acceptProposedAction();
        showDropOverlay(m_model->pathForIndex(m_view->rootIndex()));
    }
}

void SftpDock::dragMoveEvent(QDragMoveEvent *event)
{
    if (event->mimeData()->hasUrls() && dropsAccepted())
        event->acceptProposedAction();
}

void SftpDock::dragLeaveEvent(QDragLeaveEvent *event)
{
    hideDropOverlay();
    QDockWidget::dragLeaveEvent(event);
}

void SftpDock::dropEvent(QDropEvent *event)
{
    hideDropOverlay();
    if (!event->mimeData()->hasUrls() || !dropsAccepted()) {
        event->ignore();
        return;
    }

    const QString targetDir = m_model->pathForIndex(m_view->rootIndex());
    for (const QUrl &url : event->mimeData()->urls()) {
        if (url.isLocalFile()) {
            const QFileInfo info(url.toLocalFile());
            onUploadRequested(info.absoluteFilePath(), joinRemotePath(targetDir, info.fileName()));
        }
    }
    event->acceptProposedAction();
}

void SftpDock::keyPressEvent(QKeyEvent *event)
{
    // The browser view handles these itself; this covers focus being on
    // something else in the dock (toolbar button, path label).
    if (event->key() == Qt::Key_Back) {
        goBack();
        event->accept();
    } else if (event->key() == Qt::Key_Forward) {
        goForward();
        event->accept();
    } else {
        QDockWidget::keyPressEvent(event);
    }
}

void SftpDock::goBack()
{
    if (!m_session || m_backStack.isEmpty())
        return;

    m_forwardStack.append(QPersistentModelIndex(m_view->rootIndex()));
    const QModelIndex target(m_backStack.takeLast());

    m_navigatingHistory = true;
    enterDirectory(target);
    m_navigatingHistory = false;
}

void SftpDock::goForward()
{
    if (!m_session || m_forwardStack.isEmpty())
        return;

    m_backStack.append(QPersistentModelIndex(m_view->rootIndex()));
    const QModelIndex target(m_forwardStack.takeLast());

    m_navigatingHistory = true;
    enterDirectory(target);
    m_navigatingHistory = false;
}

void SftpDock::copyPath(const QString &path)
{
    if (path.isEmpty())
        return;

    QGuiApplication::clipboard()->setText(path);
    setStatus(QStringLiteral("Copied: %1").arg(path));
}

void SftpDock::navigateToPath(const QString &path)
{
    if (!m_session)
        return;

    if (path == m_model->rootPath()) {
        enterDirectory(QModelIndex());
        return;
    }

    const QModelIndex index = m_model->indexForPath(path);
    if (index.isValid()) {
        enterDirectory(index);
        return;
    }

    // Above the folder this connection started in (e.g. "/home" while
    // the model is rooted at "/home/lvd"): the model only holds the
    // subtree under its root, so re-root it there - the same thing
    // onConnected() does for the home directory. Its indices are gone
    // after that, so the back/forward history goes too.
    m_backStack.clear();
    m_forwardStack.clear();
    m_model->setRoot(path);
    enterDirectory(QModelIndex());
}

void SftpDock::goUp()
{
    const QModelIndex current = m_view->rootIndex();
    if (current.isValid())
        enterDirectory(m_model->parent(current));
}

void SftpDock::onItemDoubleClicked(const QModelIndex &index)
{
    if (!index.isValid())
        return;

    if (m_model->isDirectory(index))
        enterDirectory(index);
    else
        openInEditor(index); // double-click a file to edit it; "Download..." is in the right-click menu and toolbar
}

void SftpDock::openInEditor(const QModelIndex &index)
{
    if (!m_session || !m_settings || !index.isValid() || m_model->isDirectory(index))
        return;

    if (m_model->sizeOf(index) > SftpFileEditor::kMaxBytes) {
        QMessageBox::information(this, QStringLiteral("Edit"),
                                  QStringLiteral("\"%1\" is too large to edit here (limit %2 MB). Use Download instead.")
                                      .arg(m_model->nameOf(index))
                                      .arg(SftpFileEditor::kMaxBytes / (1024 * 1024)));
        return;
    }

    const QString remotePath = m_model->pathForIndex(index);
    const QString key = QStringLiteral("%1@%2:%3:%4").arg(m_settings->username, m_settings->host).arg(m_settings->port).arg(remotePath);

    // Already open: bring that editor forward instead of downloading again.
    if (SftpFileEditor *existing = m_editors.value(key)) {
        existing->raise();
        existing->activateWindow();
        return;
    }

    auto *editor = new SftpFileEditor(*m_settings, remotePath, window());
    m_editors.insert(key, editor);
    // A saved file's size/time changed - refresh the listing it's in
    // (if this dock is still showing that connection).
    connect(editor, &SftpFileEditor::saved, this, [this](const QString &path) {
        if (!m_session)
            return;
        const int lastSlash = path.lastIndexOf(QLatin1Char('/'));
        const QString parentPath = lastSlash > 0 ? path.left(lastSlash) : QStringLiteral("/");
        m_model->markLoading(parentPath);
        m_session->listDirectory(parentPath);
    });
    editor->show();
}

void SftpDock::onDirectoryListed(const QString &path, const QVector<SftpEntry> &entries)
{
    m_model->applyDirectoryListing(path, entries);
}

void SftpDock::onOperationFailed(const QString &operation, const QString &path, const QString &message)
{
    m_model->markLoadFailed(path);
    if (message == QStringLiteral("Cancelled")) {
        setStatus(QStringLiteral("Cancelled: %1").arg(path));
        return;
    }
    if (operation == QStringLiteral("create")) {
        // Creation never overwrites (see SftpClient::createFile), and the
        // server's own wording for "already exists" is just "failure".
        setStatus(QStringLiteral("Could not create %1: %2 (a file with that name may already exist)").arg(path, message));
        return;
    }
    setStatus(QStringLiteral("%1 failed for %2: %3").arg(operation, path, message));
}

void SftpDock::onOperationSucceeded(const QString &operation, const QString &path)
{
    setStatus(QStringLiteral("%1 OK: %2").arg(operation, path));

    if (operation == QStringLiteral("delete") || operation == QStringLiteral("rename")) {
        m_model->removeEntry(path);
    } else if (operation == QStringLiteral("mkdir") || operation == QStringLiteral("upload") || operation == QStringLiteral("create")
               || operation == QStringLiteral("permissions")) {
        // Re-list the parent so the new entry (with a real size, for an
        // upload) shows up, rather than trying to patch the tree by hand.
        const int lastSlash = path.lastIndexOf(QLatin1Char('/'));
        const QString parentPath = lastSlash > 0 ? path.left(lastSlash) : QStringLiteral("/");
        m_model->markLoading(parentPath);
        m_session->listDirectory(parentPath);
    }
}

void SftpDock::onTransferStarted(const QString &path, qint64 totalBytes)
{
    Q_UNUSED(totalBytes);
    m_progressRow->setVisible(true);
    m_cancelButton->setEnabled(true);
    m_progressBar->setValue(0);
    const int waiting = m_session ? m_session->pendingTransfers() - 1 : 0;
    setStatus(waiting > 0 ? QStringLiteral("Transferring %1... (%2 more waiting)").arg(path).arg(waiting)
                          : QStringLiteral("Transferring %1...").arg(path));
}

void SftpDock::onTransferProgress(const QString &path, qint64 bytesDone, qint64 totalBytes)
{
    Q_UNUSED(path);
    if (totalBytes > 0)
        m_progressBar->setValue(static_cast<int>(bytesDone * 100 / totalBytes));
}

void SftpDock::onTransferFinished(const QString &path, bool ok)
{
    m_progressRow->setVisible(false);
    setStatus(ok ? QStringLiteral("Done: %1").arg(path) : QStringLiteral("Failed: %1").arg(path));
}

void SftpDock::onUploadRequested(const QString &localPath, const QString &remotePath)
{
    if (!m_session)
        return;

    if (QFileInfo(localPath).isDir())
        m_session->uploadDirectory(localPath, remotePath);
    else
        m_session->uploadFile(localPath, remotePath);
}

void SftpDock::uploadFiles()
{
    if (!m_session)
        return;

    const QStringList localPaths = QFileDialog::getOpenFileNames(this, QStringLiteral("Upload Files"));
    const QString targetDir = m_model->pathForIndex(m_view->rootIndex());

    for (const QString &localPath : localPaths) {
        const QFileInfo info(localPath);
        m_session->uploadFile(localPath, joinRemotePath(targetDir, info.fileName()));
    }
}

void SftpDock::showItemContextMenu(const QPoint &pos)
{
    if (!m_session)
        return;

    const QModelIndex index = m_view->indexAt(pos);

    // Empty space in the list: only the "create something here" actions.
    if (!index.isValid()) {
        QMenu emptyMenu(this);
        connect(emptyMenu.addAction(QStringLiteral("New File...")), &QAction::triggered, this, &SftpDock::newFile);
        connect(emptyMenu.addAction(QStringLiteral("New Folder...")), &QAction::triggered, this, &SftpDock::newFolder);
        emptyMenu.exec(m_view->viewport()->mapToGlobal(pos));
        return;
    }

    // Right-clicking a row that wasn't already selected should act on
    // that row, not whatever was selected before - same reasoning as the
    // tab bar's own right-click context menu (showTabContextMenu()).
    QMenu menu(this);
    const qsizetype selected = m_view->selectedItems().size();
    if (selected > 1 && m_view->selectionModel()->isSelected(index)) {
        // The other actions are about one file or folder.
        connect(menu.addAction(QStringLiteral("Download %1 Items...").arg(selected)), &QAction::triggered, this, &SftpDock::downloadSelected);
        menu.exec(m_view->viewport()->mapToGlobal(pos));
        return;
    }
    m_view->setCurrentIndex(index);

    if (!m_model->isDirectory(index)) {
        connect(menu.addAction(QStringLiteral("Edit")), &QAction::triggered, this, [this, index] { openInEditor(index); });
        menu.addSeparator();
    }
    connect(menu.addAction(QStringLiteral("Download...")), &QAction::triggered, this, &SftpDock::downloadSelected);
    connect(menu.addAction(QStringLiteral("Rename...")), &QAction::triggered, this, &SftpDock::renameSelected);
    if (m_model->permissionsOf(index) >= 0)
        connect(menu.addAction(QStringLiteral("Permissions...")), &QAction::triggered, this, &SftpDock::changePermissions);
    menu.addSeparator();
    connect(menu.addAction(QStringLiteral("New File...")), &QAction::triggered, this, &SftpDock::newFile);
    menu.addSeparator();
    connect(menu.addAction(QStringLiteral("Delete")), &QAction::triggered, this, &SftpDock::deleteSelected);
    menu.exec(m_view->viewport()->mapToGlobal(pos));
}

void SftpDock::downloadSelected()
{
    if (!m_session)
        return;

    if (const QModelIndexList items = m_view->selectedItems(); items.size() > 1) {
        downloadItems(items);
        return;
    }

    const QModelIndex current = m_view->currentIndex();
    if (!current.isValid()) {
        QMessageBox::information(this, QStringLiteral("Download"), QStringLiteral("Select a file or folder to download."));
        return;
    }

    if (m_model->isDirectory(current)) {
        const QString destParent = QFileDialog::getExistingDirectory(this, QStringLiteral("Download Folder To"), AppSettings::instance().lastDownloadDirectory());
        if (destParent.isEmpty())
            return;
        AppSettings::instance().setLastDownloadDirectory(destParent);
        const QString localPath = QDir(destParent).filePath(sftpLocalName(m_model->nameOf(current)));
        m_session->downloadDirectory(m_model->pathForIndex(current), localPath);
        return;
    }

    const QString remotePath = m_model->pathForIndex(current);
    const QString localPath = QFileDialog::getSaveFileName(this, QStringLiteral("Download File"),
                                                           QDir(AppSettings::instance().lastDownloadDirectory()).filePath(sftpLocalName(m_model->nameOf(current))));
    if (localPath.isEmpty())
        return;
    AppSettings::instance().setLastDownloadDirectory(QFileInfo(localPath).absolutePath());
    m_session->downloadFile(remotePath, localPath);
}

// Several at once: one folder to put them in, and one question about what is
// already there.
void SftpDock::downloadItems(const QModelIndexList &items)
{
    struct Item
    {
        QString remotePath;
        QString localName;
        bool isDirectory;
    };
    // Taken down before asking: the listing can change while a dialog is open.
    QVector<Item> wanted;
    SftpLocalNames localNames;
    for (const QModelIndex &index : items)
        wanted.append({m_model->pathForIndex(index), localNames.add(m_model->nameOf(index)), m_model->isDirectory(index)});
    const QPointer<SftpSession> session = m_session;

    const QString destination = QFileDialog::getExistingDirectory(this, QStringLiteral("Download %1 Items To").arg(wanted.size()),
                                                                  AppSettings::instance().lastDownloadDirectory());
    if (destination.isEmpty())
        return;
    AppSettings::instance().setLastDownloadDirectory(destination);

    const QDir dir(destination);
    auto isThere = [&dir](const Item &item) { return QFileInfo::exists(dir.filePath(item.localName)); };
    const auto existing = std::count_if(wanted.cbegin(), wanted.cend(), isThere);
    if (existing > 0) {
        QMessageBox box(QMessageBox::Question, QStringLiteral("Download"),
                        QStringLiteral("%1 of the %2 items are already in \"%3\".").arg(existing).arg(wanted.size()).arg(QDir::toNativeSeparators(destination)),
                        QMessageBox::Cancel, this);
        box.setInformativeText(QStringLiteral("Replace overwrites the files; a folder keeps what is only there."));
        box.addButton(QStringLiteral("Replace"), QMessageBox::AcceptRole);
        QPushButton *skip = box.addButton(QStringLiteral("Skip These"), QMessageBox::NoRole);
        box.setDefaultButton(skip);
        if (box.exec() == QMessageBox::Cancel)
            return;
        if (box.clickedButton() == skip)
            wanted.erase(std::remove_if(wanted.begin(), wanted.end(), isThere), wanted.end());
    }

    // The connection can have gone, or been exchanged for another pane's.
    if (!session || session != m_session) {
        setStatus(QStringLiteral("Not downloaded: the connection changed meanwhile"));
        return;
    }
    for (const Item &item : std::as_const(wanted)) {
        if (item.isDirectory)
            session->downloadDirectory(item.remotePath, dir.filePath(item.localName));
        else
            session->downloadFile(item.remotePath, dir.filePath(item.localName));
    }
}

void SftpDock::uploadFolder()
{
    if (!m_session)
        return;

    const QString localPath = QFileDialog::getExistingDirectory(this, QStringLiteral("Upload Folder"));
    if (localPath.isEmpty())
        return;

    const QFileInfo info(localPath);
    const QString targetDir = m_model->pathForIndex(m_view->rootIndex());
    m_session->uploadDirectory(localPath, joinRemotePath(targetDir, info.fileName()));
}

void SftpDock::newFile()
{
    if (!m_session)
        return;

    bool ok = false;
    const QString name = QInputDialog::getText(this, QStringLiteral("New File"), QStringLiteral("File name:"), QLineEdit::Normal, QString(), &ok).trimmed();
    if (!ok || name.isEmpty())
        return;

    // A name, not a path - "a/b.txt" would silently target another folder.
    if (name.contains(QLatin1Char('/'))) {
        QMessageBox::warning(this, QStringLiteral("New File"), QStringLiteral("A file name can't contain \"/\"."));
        return;
    }

    // The dock re-lists the folder once the server confirms (see
    // onOperationSucceeded()), so the new file shows up with real details.
    m_session->createFile(joinRemotePath(m_model->pathForIndex(m_view->rootIndex()), name));
}

void SftpDock::newFolder()
{
    if (!m_session)
        return;

    bool ok = false;
    const QString name = QInputDialog::getText(this, QStringLiteral("New Folder"), QStringLiteral("Folder name:"), QLineEdit::Normal, QString(), &ok);
    if (!ok || name.isEmpty())
        return;

    const QString parentDir = m_model->pathForIndex(m_view->rootIndex());
    m_model->addPlaceholderDirectory(parentDir, name);
    m_session->makeDirectory(joinRemotePath(parentDir, name));
}

void SftpDock::deleteSelected()
{
    if (!m_session)
        return;

    const QModelIndex current = m_view->currentIndex();
    if (!current.isValid())
        return;

    const QString path = m_model->pathForIndex(current);
    const auto reply = QMessageBox::question(this, QStringLiteral("Delete"), QStringLiteral("Delete \"%1\"?").arg(m_model->nameOf(current)));
    if (reply != QMessageBox::Yes)
        return;

    if (m_model->isDirectory(current))
        m_session->removeDirectory(path); // recursive if not empty, see SftpClient::removeDirectory
    else
        m_session->removeFile(path);
}

// The nine permission bits as check boxes, with the number chmod takes
// beside them (which also reaches setuid, setgid and sticky).
static bool askPermissions(QWidget *parent, const QString &name, int *mode)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(QStringLiteral("Permissions"));
    auto *layout = new QVBoxLayout(&dialog);
    layout->addWidget(new QLabel(QStringLiteral("Permissions of \"%1\":").arg(name), &dialog));

    auto *grid = new QGridLayout();
    const QStringList who = {QStringLiteral("Owner"), QStringLiteral("Group"), QStringLiteral("Others")};
    const QStringList what = {QStringLiteral("Read"), QStringLiteral("Write"), QStringLiteral("Execute")};
    QVector<QCheckBox *> boxes; // from the highest bit (owner read) down
    for (int row = 0; row < 3; ++row) {
        grid->addWidget(new QLabel(who.at(row), &dialog), row, 0);
        for (int column = 0; column < 3; ++column) {
            auto *box = new QCheckBox(what.at(column), &dialog);
            grid->addWidget(box, row, column + 1);
            boxes.append(box);
        }
    }
    layout->addLayout(grid);

    auto *octal = new QLineEdit(&dialog);
    octal->setValidator(new QRegularExpressionValidator(QRegularExpression(QStringLiteral("[0-7]{1,4}")), octal));
    octal->setMaximumWidth(80);
    auto *octalRow = new QHBoxLayout();
    octalRow->addWidget(new QLabel(QStringLiteral("As a number:"), &dialog));
    octalRow->addWidget(octal);
    octalRow->addStretch();
    layout->addLayout(octalRow);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    int value = *mode & 07777;
    auto showValue = [&](bool boxesToo, bool numberToo) {
        if (boxesToo) {
            for (int bit = 0; bit < 9; ++bit) {
                const QSignalBlocker blocker(boxes.at(bit));
                boxes.at(bit)->setChecked(value & (0400 >> bit));
            }
        }
        if (numberToo) {
            const QSignalBlocker blocker(octal);
            octal->setText(QString::number(value, 8).rightJustified(3, QLatin1Char('0')));
        }
    };
    for (int bit = 0; bit < 9; ++bit) {
        QObject::connect(boxes.at(bit), &QCheckBox::toggled, &dialog, [&, bit](bool on) {
            value = on ? value | (0400 >> bit) : value & ~(0400 >> bit);
            showValue(false, true);
        });
    }
    QObject::connect(octal, &QLineEdit::textEdited, &dialog, [&](const QString &text) {
        bool isNumber = false;
        const int typed = text.toInt(&isNumber, 8);
        if (isNumber) {
            value = typed & 07777;
            showValue(true, false);
        }
    });
    showValue(true, true);

    if (dialog.exec() != QDialog::Accepted || value == (*mode & 07777))
        return false;
    *mode = value;
    return true;
}

void SftpDock::changePermissions()
{
    if (!m_session)
        return;

    const QModelIndex current = m_view->currentIndex();
    if (!current.isValid() || m_model->permissionsOf(current) < 0)
        return;

    const QString path = m_model->pathForIndex(current);
    int mode = m_model->permissionsOf(current);
    if (askPermissions(this, m_model->nameOf(current), &mode))
        m_session->setPermissions(path, mode);
}

void SftpDock::renameSelected()
{
    if (!m_session)
        return;

    const QModelIndex current = m_view->currentIndex();
    if (!current.isValid())
        return;

    const QString oldPath = m_model->pathForIndex(current);
    bool ok = false;
    const QString newName =
        QInputDialog::getText(this, QStringLiteral("Rename"), QStringLiteral("New name:"), QLineEdit::Normal, m_model->nameOf(current), &ok);
    if (!ok || newName.isEmpty() || newName == m_model->nameOf(current))
        return;

    const QString newPath = joinRemotePath(m_model->pathForIndex(current.parent()), newName);
    m_session->renameEntry(oldPath, newPath);
}

void SftpDock::refresh()
{
    if (!m_session) {
        if (m_settings) {
            m_reconnectTimer->stop();
            m_giveUpReconnecting = false;
            startSession();
        }
        return;
    }

    const QModelIndex dir = m_view->rootIndex();
    const QString path = m_model->pathForIndex(dir);

    m_model->markLoading(path);
    m_session->listDirectory(path);
}

void SftpDock::setStatus(const QString &text)
{
    m_statusLabel->setText(text);
}

#include "SftpDock.moc"
