#include "TerminalView.h"

#include <QAction>
#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QPointer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QApplication>
#include <QPainter>
#include <QShortcut>
#include <QTextStream>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include "Filter.h"
#include "HexDumpWidget.h"
#include "HistorySearch.h"
#include "ScreenWindow.h"
#include "TerminalCharacterDecoder.h"
#include "TerminalSession.h"
#include "core/AppSettings.h"
#include "core/ReconnectPolicy.h"
#include "core/StateIcon.h"
#include "core/Transport.h"
#include "transports/rdp/RdpTransport.h"
#include "transports/ssh/SshTransport.h"
#include "transports/vnc/VncClient.h"
#include "transports/vnc/VncTransport.h"
#include "ui/RdpWidget.h"
#include "ui/VncWidget.h"
#include "ColorSchemes.h"

namespace
{
// Marks a drag as "a pane being moved"; the payload is irrelevant (the
// dragged pane is s_dragSource - the drag never leaves this process).
const char *const kPaneMime = "application/x-lvdterm-pane";
QPointer<TerminalView> s_dragSource;

// The translucent highlight shown over a pane while another is dragged
// across it, covering the half (or whole, for a swap) the drop would take.
class DropIndicator : public QWidget
{
public:
    explicit DropIndicator(QWidget *parent) : QWidget(parent)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        hide();
    }
    void setLook(const QColor &color, const QString &label)
    {
        m_color = color;
        m_label = label;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        QColor fill = m_color;
        fill.setAlpha(80);
        p.fillRect(rect(), fill);
        p.setPen(QPen(m_color, 2));
        p.setBrush(Qt::NoBrush);
        p.drawRect(rect().adjusted(1, 1, -1, -1));
        if (!m_label.isEmpty()) {
            QFont f = font();
            f.setBold(true);
            p.setFont(f);
            p.setPen(Qt::white);
            p.drawText(rect(), Qt::AlignCenter, m_label);
        }
    }

private:
    QColor m_color;
    QString m_label;
};

// The small "Copied to clipboard" pill that flashes at a pane's bottom
// right after a copy. Transparent to the mouse so it never gets in the
// way of the terminal underneath.
// A button of the pane's title strip. Draws its own sign with the palette's
// text colour, so it follows the theme.
class PaneButton : public QToolButton
{
public:
    enum Sign
    {
        ClearScreen,
        ClearBuffer,
        SplitHorizontally,
        SplitVertically,
        Close,
    };

    PaneButton(Sign sign, const QString &toolTip, QWidget *parent)
        : QToolButton(parent)
        , m_sign(sign)
    {
        setToolTip(toolTip);
        setAutoRaise(true);
        setFocusPolicy(Qt::NoFocus); // the keyboard stays with the terminal
        setCursor(Qt::ArrowCursor);  // not the strip's "drag me" hand
        const int height = qMax(16, fontMetrics().height());
        setFixedSize(height + 6, height);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        if (underMouse() && isEnabled()) {
            painter.setPen(Qt::NoPen);
            QColor back = m_sign == Close ? QColor(0xc0, 0x39, 0x2b) : palette().color(QPalette::Text);
            back.setAlpha(m_sign == Close ? (isDown() ? 255 : 210) : (isDown() ? 70 : 40));
            painter.setBrush(back);
            painter.drawRoundedRect(rect(), 3, 3);
        }

        QColor ink = palette().color(QPalette::Text);
        if (m_sign == Close && underMouse())
            ink = Qt::white;
        else
            ink.setAlpha(underMouse() ? 255 : 170);
        painter.setPen(QPen(ink, 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);

        // A 12 x 10 box in the middle.
        const QRectF box(width() / 2.0 - 6, height() / 2.0 - 5, 12, 10);
        switch (m_sign) {
        case ClearScreen: // an empty screen, struck out
            painter.drawRoundedRect(box, 1.5, 1.5);
            painter.drawLine(QPointF(box.left() + 3, box.bottom() - 2.5), QPointF(box.right() - 3, box.top() + 2.5));
            break;
        case ClearBuffer: // lines of text, struck out
            for (int line = 0; line < 4; ++line) {
                const qreal y = box.top() + 0.5 + line * 3;
                painter.drawLine(QPointF(box.left(), y), QPointF(box.right() - (line % 2 ? 4 : 0), y));
            }
            painter.setPen(QPen(ink, 1.6, Qt::SolidLine, Qt::RoundCap));
            painter.drawLine(QPointF(box.left() + 1, box.bottom()), QPointF(box.right() - 1, box.top()));
            break;
        case SplitHorizontally: // two panes side by side
            painter.drawRoundedRect(box, 1.5, 1.5);
            painter.drawLine(QPointF(box.center().x(), box.top()), QPointF(box.center().x(), box.bottom()));
            break;
        case SplitVertically: // one pane above the other
            painter.drawRoundedRect(box, 1.5, 1.5);
            painter.drawLine(QPointF(box.left(), box.center().y()), QPointF(box.right(), box.center().y()));
            break;
        case Close:
            painter.setPen(QPen(ink, 1.5, Qt::SolidLine, Qt::RoundCap));
            painter.drawLine(QPointF(box.center().x() - 4, box.center().y() - 4), QPointF(box.center().x() + 4, box.center().y() + 4));
            painter.drawLine(QPointF(box.center().x() + 4, box.center().y() - 4), QPointF(box.center().x() - 4, box.center().y() + 4));
            break;
        }
    }

    void enterEvent(QEnterEvent *event) override
    {
        QToolButton::enterEvent(event);
        update();
    }
    void leaveEvent(QEvent *event) override
    {
        QToolButton::leaveEvent(event);
        update();
    }

private:
    Sign m_sign;
};

class CopiedToast : public QWidget
{
public:
    explicit CopiedToast(QWidget *parent) : QWidget(parent)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        hide();
    }

    QSize sizeHint() const override
    {
        const QFontMetrics fm(font());
        return QSize(fm.horizontalAdvance(text()) + 2 * kPaddingX, fm.height() + 2 * kPaddingY);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        QColor background(20, 20, 20, 225);
        p.setPen(Qt::NoPen);
        p.setBrush(background);
        p.drawRoundedRect(rect(), 6, 6);
        p.setPen(Qt::white);
        p.drawText(rect(), Qt::AlignCenter, text());
    }

private:
    static QString text() { return QStringLiteral("\u2713 Copied to clipboard"); } // check mark
    static constexpr int kPaddingX = 12;
    static constexpr int kPaddingY = 6;
};
} // namespace

TerminalView::TerminalView(Transport *transport, TransportFactory recreate, std::optional<SshConnectionSettings> sshSettings,
                           std::optional<ConnectionProfile> sessionSnapshot, QWidget *parent)
    : QWidget(parent)
    , m_display(new TerminalDisplay(this))
    , m_session(new TerminalSession(this))
    , m_transport(transport)
    , m_recreate(std::move(recreate))
    , m_sshSettings(std::move(sshSettings))
    , m_sessionSnapshot(std::move(sessionSnapshot))
    , m_hexMode(m_sessionSnapshot && m_sessionSnapshot->viewer == ConnectionProfile::Viewer::Hex && m_sessionSnapshot->type != ConnectionProfile::Type::Vnc && m_sessionSnapshot->type != ConnectionProfile::Type::Rdp)
    , m_vncMode(m_sessionSnapshot && m_sessionSnapshot->type == ConnectionProfile::Type::Vnc)
    , m_rdpMode(m_sessionSnapshot && m_sessionSnapshot->type == ConnectionProfile::Type::Rdp)
    , m_reconnectTimer(new QTimer(this))
    , m_countdownTimer(new QTimer(this))
{
    m_transport->setParent(this);
    if (m_sessionSnapshot)
        m_ownFontSize = m_sessionSnapshot->fontSize;

    if (m_hexMode) {
        m_hexView = new HexDumpWidget(this);
        // m_display is still constructed unconditionally above (simpler
        // than conditionally-constructed members) but never added to the
        // layout in this mode - reported directly as a visual glitch (an
        // unstyled blank rectangle): a child widget that's never put in
        // a layout still inherits visibility from its shown parent and
        // paints itself at whatever default/stale geometry it happens to
        // have, it doesn't just stay invisible on its own.
        m_display->hide();
        // QPlainTextEdit would otherwise swallow (and reject) a dragged
        // pane before it reaches dragEnterEvent() below.
        m_hexView->setAcceptDrops(false);
        for (QWidget *child : m_hexView->findChildren<QWidget *>())
            child->setAcceptDrops(false);
        connect(m_hexView, &HexDumpWidget::contextMenuRequested, this, &TerminalView::contextMenuRequested);
    }

    if (m_vncMode) {
        m_vncView = new VncWidget(this);
        m_display->hide(); // never added to the layout in this mode, see the hex mode comment above
        connect(m_vncView, &VncWidget::contextMenuRequested, this, &TerminalView::contextMenuRequested);
    }

    if (m_rdpMode) {
        m_rdpView = new RdpWidget(this);
        m_display->hide();
        connect(m_rdpView, &RdpWidget::contextMenuRequested, this, &TerminalView::contextMenuRequested);
    }

    // Room for the border paintEvent() draws, plus the configurable
    // padding (see AppSettings::panePadding()) between it and the content.
    auto *layout = new QVBoxLayout(this);
    m_rootLayout = layout;
    applyPaneAppearance();
    connect(&AppSettings::instance(), &AppSettings::paneAppearanceChanged, this, &TerminalView::applyPaneAppearance);

    auto *statusBar = new QWidget(this);
    statusBar->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed); // never taller than its own contents
    // Solid window colour: the pane's canvas is the terminal background
    // (see paintEvent()), so without this the status strip would blend
    // into it instead of reading as a title bar.
    statusBar->setAutoFillBackground(true);
    auto *statusLayout = new QHBoxLayout(statusBar);
    statusLayout->setContentsMargins(6, 2, 6, 2);
    m_statusIconLabel = new QLabel(statusBar);
    m_statusTextLabel = new QLabel(statusBar);
    m_statusTextLabel->setStyleSheet(QStringLiteral("color: palette(mid);"));
    m_statusLockLabel = new QLabel(statusBar);
    m_statusLockLabel->setToolTip(QStringLiteral("This session is encrypted"));
    m_statusLockLabel->hide();
    statusLayout->addWidget(m_statusIconLabel);
    statusLayout->addWidget(m_statusLockLabel);
    statusLayout->addWidget(m_statusTextLabel, 1);
    m_statusBroadcastLabel = new QLabel(QStringLiteral("input to all panes"), statusBar);
    m_statusBroadcastLabel->setStyleSheet(QStringLiteral("color: white; background-color: #c0392b; padding: 0px 6px; border-radius: 3px;"));
    m_statusBroadcastLabel->setToolTip(QStringLiteral("What you type in a pane of this tab is sent to all of its panes"));
    m_statusBroadcastLabel->hide();
    statusLayout->addWidget(m_statusBroadcastLabel);

    // At the right: what is otherwise a right-click away.
    m_statusButtons = new QWidget(statusBar);
    auto *buttonsLayout = new QHBoxLayout(m_statusButtons);
    buttonsLayout->setContentsMargins(0, 0, 0, 0);
    buttonsLayout->setSpacing(1);
    if (!m_hexMode && !m_vncMode && !m_rdpMode) {
        auto *clearScreenButton = new PaneButton(PaneButton::ClearScreen, QStringLiteral("Clear Screen"), m_statusButtons);
        connect(clearScreenButton, &QToolButton::clicked, this, &TerminalView::clearScreen);
        buttonsLayout->addWidget(clearScreenButton);
        auto *clearBufferButton =
            new PaneButton(PaneButton::ClearBuffer, QStringLiteral("Clear Buffer (the screen and the scrollback)"), m_statusButtons);
        connect(clearBufferButton, &QToolButton::clicked, this, &TerminalView::clearBuffer);
        buttonsLayout->addWidget(clearBufferButton);
        buttonsLayout->addSpacing(6);
    }
    auto *splitHorizontallyButton = new PaneButton(PaneButton::SplitHorizontally, QStringLiteral("Split Horizontally"), m_statusButtons);
    connect(splitHorizontallyButton, &QToolButton::clicked, this, [this] { emit splitRequested(Qt::Horizontal); });
    buttonsLayout->addWidget(splitHorizontallyButton);
    auto *splitVerticallyButton = new PaneButton(PaneButton::SplitVertically, QStringLiteral("Split Vertically"), m_statusButtons);
    connect(splitVerticallyButton, &QToolButton::clicked, this, [this] { emit splitRequested(Qt::Vertical); });
    buttonsLayout->addWidget(splitVerticallyButton);
    buttonsLayout->addSpacing(6);
    auto *closeButton = new PaneButton(PaneButton::Close, QStringLiteral("Close Pane"), m_statusButtons);
    connect(closeButton, &QToolButton::clicked, this, &TerminalView::closeRequested);
    buttonsLayout->addWidget(closeButton);
    statusLayout->addWidget(m_statusButtons);

    // The pane's drag handle - see startPaneDrag().
    m_statusBarWidget = statusBar;
    statusBar->setCursor(Qt::OpenHandCursor);
    statusBar->setToolTip(QStringLiteral("Drag to move this pane"));
    statusBar->installEventFilter(this);
    setAcceptDrops(true);

    statusBar->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(statusBar, &QWidget::customContextMenuRequested, this, [this, statusBar](const QPoint &pos) {
        QMenu menu(this);
        // Available regardless of the overlay's own state - a second,
        // direct path to reconnect that doesn't depend on the
        // auto-reconnect backoff/overlay machinery working correctly -
        // *except* while a connection attempt is already in progress.
        // Reported directly (a real crash, not just a bad idea): tearing
        // down a Transport that's mid-connect can leave it with no way
        // to safely/promptly stop whatever blocking or in-flight
        // operation it's in the middle of - true of any transport, not
        // just one kind - so the structural fix is to never let this be
        // triggered while Connecting, for every transport uniformly,
        // rather than chasing down and bounding each transport's own
        // internal blocking operations one at a time.
        QAction *reconnectAction = menu.addAction(QStringLiteral("Reconnect"));
        reconnectAction->setEnabled(m_transport->state() != Transport::State::Connecting);
        connect(reconnectAction, &QAction::triggered, this, &TerminalView::doReconnectNow);
        QAction *disconnectAction = menu.addAction(QStringLiteral("Disconnect"));
        disconnectAction->setEnabled(canDisconnect());
        connect(disconnectAction, &QAction::triggered, this, &TerminalView::disconnectFromHost);
        // Clear Screen/Clear Buffer act on the VT100 emulation, which
        // hex mode doesn't have (see m_hexMode) - nothing for them to do.
        if (!m_hexMode && !m_vncMode && !m_rdpMode) {
            menu.addSeparator();
            connect(menu.addAction(QStringLiteral("Clear Screen")), &QAction::triggered, this, &TerminalView::clearScreen);
            connect(menu.addAction(QStringLiteral("Clear Buffer")), &QAction::triggered, this, &TerminalView::clearBuffer);
        }
        menu.exec(statusBar->mapToGlobal(pos));
    });

    layout->addWidget(statusBar); // stretch 0 (default): fixed to its sizeHint, above the display
    layout->addWidget(m_rdpMode ? static_cast<QWidget *>(m_rdpView) : m_vncMode ? static_cast<QWidget *>(m_vncView) : m_hexMode ? static_cast<QWidget *>(m_hexView) : static_cast<QWidget *>(m_display), 1); // stretch 1: everything not needed by the status bar
    updateStatusBar(m_transport->state());

    if (!m_hexMode && !m_vncMode && !m_rdpMode) {
        applyAppearance();
        applyBehaviour();
        connect(&AppSettings::instance(), &AppSettings::terminalBehaviourChanged, this, &TerminalView::applyBehaviour);
        m_display->setScrollBarPosition(QTermWidget::ScrollBarRight);
        m_display->setKeyboardCursorShape(QTermWidget::KeyboardCursorShape::BlockCursor);
        m_display->setBlinkingCursor(true);
    }

    if (!m_hexMode && !m_vncMode && !m_rdpMode) {
        // Auto-copy on select: TerminalDisplay's own setSelection() (called
        // internally whenever the mouse selection changes) only ever writes to
        // QClipboard::Selection - the X11 "primary selection", which doesn't
        // exist on Windows (QClipboard::supportsSelection() is false there), so
        // that call is silently a no-op on this platform. copyAvailable(bool)
        // fires on *every* selection change though, including every intermediate
        // mouseMoveEvent while a drag is still in progress (extendSelection()
        // calls setSelectionStart/setSelectionEnd on each move) - copying to the
        // real, OS-level clipboard on every one of those (a synchronous call
        // that other apps, e.g. Windows' own clipboard history, can hook and
        // slow down further) made drag-selecting visibly lag the whole GUI.
        // isBusySelecting(bool) brackets exactly one in-progress
        // drag/double-click/triple-click selection (true at its start, false
        // once the mouse is released - TerminalDisplay.cpp's mouseReleaseEvent/
        // mouseMoveEvent/mouseTripleClickEvent), so gate the frequent signal on
        // it and instead do the actual copy once, when the selection settles.
        //
        // Only when "copy on select" is enabled (Settings; off by default) -
        // otherwise a selection is copied explicitly (Copy, the pane menu).
        connect(m_display, &TerminalDisplay::isBusySelecting, this, [this](bool busy) {
            m_selectionBusy = busy;
            if (!busy && AppSettings::instance().copyOnSelect())
                copySelection(); // no-op if selection ended up empty (e.g. a plain click)
        });
        connect(m_display, &TerminalDisplay::copyAvailable, this, [this](bool available) {
            if (available && !m_selectionBusy && AppSettings::instance().copyOnSelect())
                copySelection();
        });

        // Right-click menu: configureRequest() is TerminalDisplay's own
        // "user right-clicked (and no mouse-aware program has the mouse right
        // now, or Shift is held)" signal. It used to paste directly; now it
        // asks MainWindow for the pane menu (split/copy/paste/close - see
        // MainWindow::showPaneContextMenu()). Paste stays one click away
        // in that menu.
        connect(m_display, &TerminalDisplay::configureRequest, this, [this](const QPoint &pos) {
            if (AppSettings::instance().rightClickAction() == AppSettings::RightClickAction::Paste)
                m_display->pasteClipboard();
            else
                emit contextMenuRequested(m_display->mapToGlobal(pos));
        });

        m_session->setTransport(m_transport);
        // See KeyboardProfiles.h/ConnectionProfile::keyboardProfile: an
        // explicit per-connection choice wins; otherwise fall back to the
        // global default (itself "default" unless changed in Settings).
        const QString keyboardProfile = (m_sessionSnapshot && !m_sessionSnapshot->keyboardProfile.isEmpty()) ? m_sessionSnapshot->keyboardProfile
                                                                                                               : AppSettings::instance().defaultKeyboardProfile();
        m_session->setKeyboardProfile(keyboardProfile);
        m_session->attachView(m_display);

        // The window title a shell or program sets (OSC 0 = icon name and
        // title, 2 = title) and its bell - MainWindow decides what they do.
        connect(m_session, &TerminalSession::titleChanged, this, [this](int which, const QString &title) {
            if ((which == 0 || which == 2) && !title.trimmed().isEmpty())
                emit remoteTitleChanged(title.trimmed());
        });
        connect(m_session, &TerminalSession::userInput, this, &TerminalView::userInput);

        // Links: URLs and e-mail addresses in the output are underlined
        // under the mouse; Ctrl+click opens one (a plain click stays a
        // click), and the pane menu offers Open / Copy.
        auto *urlFilter = new Konsole::UrlFilter();
        m_display->filterChain()->addFilter(urlFilter); // the chain owns it
        connect(urlFilter, &Konsole::UrlFilter::activated, this, [](const QUrl &url, bool fromContextMenu) {
            if (fromContextMenu || QApplication::keyboardModifiers().testFlag(Qt::ControlModifier))
                openLink(url.toString());
        });

        connect(m_session, &TerminalSession::bellRequest, this, [this] {
            // Not for what arrives with the login banner, nor more than twice a second.
            if (m_lastBell.isValid() && m_lastBell.elapsed() < 500)
                return;
            m_lastBell.start();
            emit bellRang();
        });

        setFocusProxy(m_display);
    } else {
        setFocusProxy(m_rdpMode ? static_cast<QWidget *>(m_rdpView) : m_vncMode ? static_cast<QWidget *>(m_vncView) : static_cast<QWidget *>(m_hexView));
    }

    m_reconnectTimer->setSingleShot(true);
    connect(m_reconnectTimer, &QTimer::timeout, this, &TerminalView::doReconnectNow);
    connect(m_countdownTimer, &QTimer::timeout, this, &TerminalView::tickCountdown);

    // Live-apply Settings dialog changes to every already-open pane.
    connect(&AppSettings::instance(), &AppSettings::terminalAppearanceChanged, this, &TerminalView::applyAppearance);

    // Dedicated Copy/Paste keys (Qt::Key_Copy/Key_Paste - what a remapped
    // mouse button or a multimedia keyboard sends, XF86Copy/XF86Paste on
    // X11/Wayland). The emulation would otherwise just drop them.
    if (!m_hexMode && !m_vncMode && !m_rdpMode)
        m_display->installEventFilter(this);

    hookTransportSignals();

    // Auto-start session logging for a saved connection that asks for it
    // (ConnectionEditDialog), rather than needing MainWindow's ad hoc
    // "Log Session to File..." action every time. Starts immediately
    // (not gated on reaching Connected) so nothing - including any
    // pre-connection banner - is missed.
    if (m_sessionSnapshot && m_sessionSnapshot->logSessionToFile && !m_sessionSnapshot->logFilePath.isEmpty())
        startLogging(expandLogPath(m_sessionSnapshot->logFilePath, *m_sessionSnapshot), m_sessionSnapshot->logIncludeTimestamps,
                     static_cast<qint64>(m_sessionSnapshot->logMaxSizeMb) * 1024 * 1024);
}

void TerminalView::applyAppearance()
{
    const AppSettings &settings = AppSettings::instance();
    m_display->setLigatures(settings.terminalLigatures());
    if (m_display->lineSpacing() != static_cast<uint>(settings.terminalLineSpacing()))
        m_display->setLineSpacing(static_cast<uint>(settings.terminalLineSpacing()));
    QFont font = settings.terminalFont();
    if (m_ownFontSize > 0)
        font.setPointSize(m_ownFontSize);
    m_display->setVTFont(font);
    m_display->setColorTable(ColorSchemes::table(colorSchemeName()));
    update(); // the canvas behind the content follows the scheme's background
}

QString TerminalView::colorSchemeName() const
{
    if (m_sessionSnapshot && !m_sessionSnapshot->colorScheme.isEmpty() && ColorSchemes::names().contains(m_sessionSnapshot->colorScheme))
        return m_sessionSnapshot->colorScheme;
    return AppSettings::instance().colorScheme();
}

void TerminalView::applyBehaviour()
{
    const AppSettings &settings = AppSettings::instance();
    m_session->setScrollbackLines(settings.scrollbackLines());
    m_display->setConfirmMultilinePaste(settings.confirmMultilinePaste());
}

void TerminalView::zoom(int direction)
{
    if (m_hexMode || m_vncMode || m_rdpMode || m_ownFontSize <= 0) {
        AppSettings::instance().zoomTerminalFont(direction);
        return;
    }
    // This pane has its connection's own size: only it changes.
    m_ownFontSize = direction == 0 ? m_sessionSnapshot->fontSize
                                   : qBound(AppSettings::kMinFontSize, m_ownFontSize + direction, AppSettings::kMaxFontSize);
    applyAppearance();
}

QString TerminalView::linkAt(const QPoint &globalPos) const
{
    if (m_hexMode || m_vncMode || m_rdpMode)
        return QString();
    return m_display->linkAt(m_display->mapFromGlobal(globalPos));
}

void TerminalView::openLink(const QString &link)
{
    QString text = link.trimmed();
    if (text.isEmpty())
        return;
    if (!text.contains(QLatin1String("://")))
        text.prepend(text.contains(QLatin1Char('@')) ? QLatin1String("mailto:") : QLatin1String("http://"));
    const QUrl url(text, QUrl::StrictMode);
    // What a remote program prints must not be able to start anything but
    // the browser or the mail program.
    static const QStringList allowed = {QStringLiteral("http"), QStringLiteral("https"), QStringLiteral("ftp"), QStringLiteral("mailto")};
    if (url.isValid() && allowed.contains(url.scheme().toLower()))
        QDesktopServices::openUrl(url);
}

void TerminalView::setBroadcastMarker(bool on)
{
    m_statusBroadcastLabel->setVisible(on);
}

void TerminalView::sendCtrlAltDel()
{
    if (m_vncMode)
        m_vncView->sendCtrlAltDel();
    else if (m_rdpMode)
        m_rdpView->sendCtrlAltDel();
}

bool TerminalView::remoteScaleToFit() const
{
    return m_vncMode ? m_vncView->scaleToFit() : m_rdpMode ? m_rdpView->scaleToFit() : true;
}

void TerminalView::setRemoteScaleToFit(bool fit)
{
    if (m_vncMode)
        m_vncView->setScaleToFit(fit);
    else if (m_rdpMode)
        m_rdpView->setScaleToFit(fit);
}

void TerminalView::disconnectFromHost()
{
    if (!canDisconnect())
        return;
    m_userDisconnected = true;
    m_countdownTimer->stop();
    m_reconnectTimer->stop();
    m_transport->disconnectFromHost();
    // A transport that doesn't report the change by itself still leaves the
    // pane with a way back.
    if (m_transport->state() != Transport::State::Connected && m_transport->state() != Transport::State::Connecting)
        showManualReconnectPrompt();
}

TerminalView::~TerminalView() = default;

void TerminalView::connectToHost()
{
    m_transport->connectToHost();
}

void TerminalView::copySelection()
{
    // Nothing selected: copyClipboard() would do nothing, and so should the
    // "Copied" feedback.
    Konsole::ScreenWindow *window = m_display->screenWindow();
    if (!window || window->selectedText(true).isEmpty())
        return;

    m_display->copyClipboard();
    showCopiedToast();
}

void TerminalView::showCopiedToast()
{
    if (!m_toast) {
        m_toast = new CopiedToast(this);
        m_toastTimer = new QTimer(this);
        m_toastTimer->setSingleShot(true);
        connect(m_toastTimer, &QTimer::timeout, m_toast, &QWidget::hide);
    }

    m_toast->adjustSize();
    positionToast();
    m_toast->raise();
    m_toast->show();
    m_toastTimer->start(1500);
}

void TerminalView::positionToast()
{
    constexpr int kMargin = 14;
    // Bottom-right of the pane, clear of its border and the scroll bar.
    m_toast->move(width() - m_toast->width() - kMargin - 12, height() - m_toast->height() - kMargin);
}

void TerminalView::pasteFromClipboard()
{
    m_display->pasteClipboard();
}

void TerminalView::sendBytes(const QByteArray &bytes)
{
    if (!bytes.isEmpty() && m_transport->state() == Transport::State::Connected)
        m_transport->write(bytes);
}

void TerminalView::clearScreen()
{
    m_session->emulation()->clearEntireScreen();
    // The find bar counts what is left.
    if (m_findCountTimer && m_findBar->isVisible() && !m_findEdit->text().isEmpty())
        m_findCountTimer->start();
}

void TerminalView::clearBuffer()
{
    // Clears the current screen too and homes the cursor, not just
    // scrollback - see Emulation::clearScreenAndHistory()'s comment for
    // why clearHistory() alone left stale content/cursor position behind.
    m_session->emulation()->clearScreenAndHistory();
    // The find bar counts what is left.
    if (m_findCountTimer && m_findBar->isVisible() && !m_findEdit->text().isEmpty())
        m_findCountTimer->start();
}

void TerminalView::ensureCorrectSize(const QSize &size)
{
    resize(size);

    if (m_vncMode || m_rdpMode) {
        (m_vncMode ? static_cast<QWidget *>(m_vncView) : static_cast<QWidget *>(m_rdpView))->resize(size);
        return;
    }

    if (m_hexMode) {
        // HexDumpWidget has no column/line concept to re-derive from
        // geometry (unlike TerminalDisplay below) - an ordinary resize is
        // enough.
        m_hexView->resize(size);
        return;
    }

    // resize() updates real widget geometry (unlike a synthetic
    // QResizeEvent alone, which would just re-derive columns/lines from
    // whatever geometry the display already has - insufficient here since
    // a hidden tab page's geometry can genuinely be stale/wrong, not just
    // un-notified). TerminalDisplay::resizeEvent() ignores its event
    // argument entirely and just recomputes columns/lines from the
    // widget's actual current geometry, so resize() alone triggers the fix
    // whenever the size actually changes; the explicit event covers the
    // (harmless either way) case where it happens to already match.
    m_display->resize(size);
    QResizeEvent event(m_display->size(), QSize());
    QCoreApplication::sendEvent(m_display, &event);
}

bool TerminalView::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_statusBarWidget) {
        switch (event->type()) {
        case QEvent::MouseButtonPress: {
            auto *e = static_cast<QMouseEvent *>(event);
            if (e->button() == Qt::LeftButton) {
                m_dragArmed = true;
                m_dragPressPos = e->pos();
                return true;
            }
            break;
        }
        case QEvent::MouseMove: {
            auto *e = static_cast<QMouseEvent *>(event);
            if (m_dragArmed && (e->buttons() & Qt::LeftButton) && (e->pos() - m_dragPressPos).manhattanLength() >= QApplication::startDragDistance()) {
                m_dragArmed = false;
                startPaneDrag();
                return true;
            }
            break;
        }
        case QEvent::MouseButtonRelease:
            m_dragArmed = false;
            break;
        case QEvent::Resize:
            // A narrow pane keeps its state and name; the buttons' actions
            // are in the pane menu too.
            m_statusButtons->setVisible(m_statusBarWidget->width() >= 280);
            break;
        default:
            break;
        }
    }

    // The terminal display accepts text/file drops itself (pasting them),
    // so a dragged *pane* has to be picked off before it gets there; the
    // other children (hex view, status strip) don't accept drops at all
    // and let the drag bubble up to this widget's own handlers.
    if (watched == m_display) {
        switch (event->type()) {
        case QEvent::DragEnter:
        case QEvent::DragMove: {
            auto *e = static_cast<QDropEvent *>(event);
            if (isPaneDrag(e->mimeData())) {
                e->acceptProposedAction();
                showDropIndicator(m_display->mapTo(this, e->position().toPoint()));
                return true;
            }
            break;
        }
        case QEvent::DragLeave:
            hideDropIndicator();
            break;
        case QEvent::Drop: {
            auto *e = static_cast<QDropEvent *>(event);
            if (isPaneDrag(e->mimeData())) {
                finishPaneDrop(e, m_display->mapTo(this, e->position().toPoint()));
                return true;
            }
            break;
        }
        default:
            break;
        }
    }

    // Ctrl+wheel zooms (the terminal font size, a global setting).
    if (watched == m_display && event->type() == QEvent::Wheel) {
        auto *e = static_cast<QWheelEvent *>(event);
        if (e->modifiers() == Qt::ControlModifier) {
            m_zoomWheelDelta += e->angleDelta().y();
            const int steps = m_zoomWheelDelta / 120; // one notch; a touchpad sends fractions of it
            if (steps != 0) {
                m_zoomWheelDelta -= steps * 120;
                zoom(steps > 0 ? 1 : -1);
            }
            return true;
        }
    }

    if (watched == m_display && event->type() == QEvent::KeyPress) {
        switch (static_cast<QKeyEvent *>(event)->key()) {
        case Qt::Key_Copy:
            copySelection();
            return true;
        case Qt::Key_Paste:
            pasteFromClipboard();
            return true;
        default:
            break;
        }
    }
    return QWidget::eventFilter(watched, event);
}

bool TerminalView::isPaneDrag(const QMimeData *mime) const
{
    return mime && mime->hasFormat(QLatin1String(kPaneMime)) && s_dragSource && s_dragSource != this;
}

void TerminalView::startPaneDrag()
{
    // Dragging a pane at the same moment it is being rebuilt is pointless
    // and the source widget must outlive the drag.
    QPointer<TerminalView> self(this);

    auto *mime = new QMimeData;
    mime->setData(QLatin1String(kPaneMime), QByteArray("pane"));

    // A small, see-through snapshot of the pane follows the cursor.
    QPixmap pixmap = grab().scaledToWidth(qMin(width(), 240), Qt::SmoothTransformation);
    QPixmap faded(pixmap.size());
    faded.fill(Qt::transparent);
    {
        QPainter p(&faded);
        p.setOpacity(0.6);
        p.drawPixmap(0, 0, pixmap);
    }

    auto *drag = new QDrag(this);
    drag->setMimeData(mime);
    drag->setPixmap(faded);
    drag->setHotSpot(QPoint(faded.width() / 2, 10));

    s_dragSource = this;
    drag->exec(Qt::MoveAction);
    if (!self)
        return;
    s_dragSource = nullptr;
}

PaneDropZone TerminalView::zoneAt(const QPoint &pos) const
{
    const qreal fx = qBound<qreal>(0, qreal(pos.x()) / qMax(1, width()), 1);
    const qreal fy = qBound<qreal>(0, qreal(pos.y()) / qMax(1, height()), 1);

    // The middle of the pane swaps; towards the edges the nearest one wins.
    if (fx > 0.28 && fx < 0.72 && fy > 0.28 && fy < 0.72)
        return PaneDropZone::Swap;

    const qreal left = fx, right = 1 - fx, top = fy, bottom = 1 - fy;
    const qreal nearest = qMin(qMin(left, right), qMin(top, bottom));
    if (nearest == left)
        return PaneDropZone::Left;
    if (nearest == right)
        return PaneDropZone::Right;
    return nearest == top ? PaneDropZone::Top : PaneDropZone::Bottom;
}

void TerminalView::showDropIndicator(const QPoint &pos)
{
    if (!m_dropIndicator)
        m_dropIndicator = new DropIndicator(this);

    const PaneDropZone zone = zoneAt(pos);
    const QRect r = rect();
    const int halfW = r.width() / 2, halfH = r.height() / 2;
    QRect zoneRect = r;
    switch (zone) {
    case PaneDropZone::Left: zoneRect = QRect(r.left(), r.top(), halfW, r.height()); break;
    case PaneDropZone::Right: zoneRect = QRect(r.left() + halfW, r.top(), r.width() - halfW, r.height()); break;
    case PaneDropZone::Top: zoneRect = QRect(r.left(), r.top(), r.width(), halfH); break;
    case PaneDropZone::Bottom: zoneRect = QRect(r.left(), r.top() + halfH, r.width(), r.height() - halfH); break;
    case PaneDropZone::Swap: zoneRect = r.adjusted(halfW / 4, halfH / 4, -halfW / 4, -halfH / 4); break;
    }

    auto *indicator = static_cast<DropIndicator *>(m_dropIndicator);
    indicator->setLook(AppSettings::instance().resolvedActivePaneColor(palette()),
                       zone == PaneDropZone::Swap ? QStringLiteral("Swap") : QString());
    indicator->setGeometry(zoneRect);
    indicator->show();
    indicator->raise();
}

void TerminalView::hideDropIndicator()
{
    if (m_dropIndicator)
        m_dropIndicator->hide();
}

void TerminalView::dragEnterEvent(QDragEnterEvent *event)
{
    if (!isPaneDrag(event->mimeData())) {
        event->ignore();
        return;
    }
    event->acceptProposedAction();
    showDropIndicator(event->position().toPoint());
}

void TerminalView::dragMoveEvent(QDragMoveEvent *event)
{
    if (!isPaneDrag(event->mimeData())) {
        event->ignore();
        return;
    }
    event->acceptProposedAction();
    showDropIndicator(event->position().toPoint());
}

void TerminalView::dragLeaveEvent(QDragLeaveEvent *event)
{
    hideDropIndicator();
    QWidget::dragLeaveEvent(event);
}

void TerminalView::dropEvent(QDropEvent *event)
{
    if (!isPaneDrag(event->mimeData())) {
        hideDropIndicator();
        event->ignore();
        return;
    }
    finishPaneDrop(event, event->position().toPoint());
}

void TerminalView::finishPaneDrop(QDropEvent *event, const QPoint &posInThis)
{
    hideDropIndicator();
    const PaneDropZone zone = zoneAt(posInThis);
    event->acceptProposedAction();
    emit paneDropped(s_dragSource, zone);
}

void TerminalView::hookTransportSignals()
{
    connect(m_transport, &Transport::stateChanged, this, &TerminalView::stateChanged);
    connect(m_transport, &Transport::stateChanged, this, &TerminalView::onStateChanged);
    connect(m_transport, &Transport::errorOccurred, this, &TerminalView::errorOccurred);
    connect(m_transport, &Transport::readyRead, this, &TerminalView::onDataForLogging);
    if (!m_vncMode && !m_rdpMode) {
        connect(m_transport, &Transport::readyRead, this, [this](const QByteArray &data) {
            constexpr qint64 kGraceMs = 3000;
            if (!data.isEmpty() && m_connectedSince.isValid() && m_connectedSince.elapsed() >= kGraceMs)
                emit outputActivity();
            // New output may hold new matches: count again once it pauses.
            if (m_findCountTimer && m_findBar->isVisible() && !m_findEdit->text().isEmpty())
                m_findCountTimer->start();
        });
    }

    if (auto *ssh = qobject_cast<SshTransport *>(m_transport)) {
        connect(ssh, &SshTransport::passwordAccepted, this, [this](const QString &password) {
            if (m_sshSettings) {
                m_sshSettings->password = password;
                emit sshSettingsChanged();
            }
        });
    }

    // Hex mode: bytes go straight to the dump view instead of through
    // m_session/the VT100 emulation (see m_hexMode's declaration).
    if (m_hexMode)
        connect(m_transport, &Transport::readyRead, m_hexView, &HexDumpWidget::appendData);

    // VNC mode: the pane draws straight from the transport's client.
    if (m_vncMode) {
        if (auto *vnc = qobject_cast<VncTransport *>(m_transport))
            m_vncView->setClient(vnc->client());
    }
    if (m_rdpMode) {
        if (auto *rdp = qobject_cast<RdpTransport *>(m_transport))
            m_rdpView->setClient(rdp->client());
    }
}

void TerminalView::replaceTransport(Transport *newTransport)
{
    Transport *old = m_transport;
    disconnect(old, nullptr, this, nullptr);
    if (m_hexMode)
        disconnect(old, nullptr, m_hexView, nullptr); // hookTransportSignals() connects readyRead straight to m_hexView, not `this`

    m_transport = newTransport;
    m_transport->setParent(this);
    if (!m_hexMode && !m_vncMode && !m_rdpMode)
        m_session->setTransport(m_transport);
    hookTransportSignals();

    old->deleteLater();
}

void TerminalView::onStateChanged(Transport::State state)
{
    updateStatusBar(state);

    if (state == Transport::State::Connected) {
        m_attempt = 0;
        m_gaveUp = false;
        m_userDisconnected = false;
        m_lastBell.start(); // a bell in the login banner doesn't count
        hideOverlay();
        m_connectedSince.start();
        // Belt and braces: whatever size the transport was given while
        // connecting, the remote side gets the one the pane shows now.
        if (!m_hexMode && !m_vncMode && !m_rdpMode)
            m_session->resendTerminalSize();
    } else if (state == Transport::State::Disconnected || state == Transport::State::Error) {
        // The only way this view sees a Disconnected/Error transition
        // while still alive is the far end/link actually dying: there is
        // no "disconnect but keep the pane open" action, and closing the
        // pane deletes this object rather than leaving it around to
        // observe a deliberate disconnect.
        if (m_autoReconnect && !m_userDisconnected) {
            if (!m_gaveUp)
                scheduleReconnect();
        } else {
            // Reported directly: with auto-reconnect off for this pane,
            // nothing ever showed the overlay at all - scheduleReconnect()
            // is the only place that does, and it's never called here.
            // A disconnected pane must always have *some* visible way
            // back, regardless of this setting.
            showManualReconnectPrompt();
        }
    }
}

void TerminalView::scheduleReconnect()
{
    if (m_attempt >= ReconnectPolicy::kMaxAttempts) {
        m_gaveUp = true;
        ensureOverlay();
        m_overlayLabel->setText(QStringLiteral("Connection lost. Gave up after %1 attempts.").arg(ReconnectPolicy::kMaxAttempts));
        m_overlayButton->setText(QStringLiteral("Retry Now"));
        showOverlay();
        return;
    }

    ++m_attempt;
    m_secondsRemaining = ReconnectPolicy::delaySecondsForAttempt(m_attempt);

    ensureOverlay();
    m_overlayButton->setText(QStringLiteral("Cancel"));
    updateOverlayText();
    showOverlay();

    m_countdownTimer->start(1000);
    m_reconnectTimer->start(m_secondsRemaining * 1000);
}

void TerminalView::showManualReconnectPrompt()
{
    ensureOverlay();
    m_overlayLabel->setText(QStringLiteral("Disconnected."));
    m_overlayButton->setText(QStringLiteral("Reconnect Now"));
    showOverlay();
}

void TerminalView::tickCountdown()
{
    --m_secondsRemaining;
    if (m_secondsRemaining <= 0) {
        m_countdownTimer->stop();
        return;
    }
    updateOverlayText();
}

void TerminalView::updateOverlayText()
{
    m_overlayLabel->setText(QStringLiteral("Disconnected. Reconnecting in %1s… (attempt %2/%3)")
                                 .arg(m_secondsRemaining)
                                 .arg(m_attempt)
                                 .arg(ReconnectPolicy::kMaxAttempts));
}

void TerminalView::doReconnectNow()
{
    // Defense in depth alongside the status bar menu's own check: never
    // tear down a Transport that's still in the middle of connecting,
    // regardless of which of doReconnectNow()'s several callers (the
    // status bar menu, the overlay button, the automatic backoff timer)
    // triggered this - none of the others can currently reach here while
    // Connecting either, but this makes it structurally true rather than
    // relying on every current and future caller remembering to check.
    if (m_transport->state() == Transport::State::Connecting)
        return;

    m_countdownTimer->stop();
    m_reconnectTimer->stop();
    hideOverlay();

    // Reported directly: a manual "Retry Now" that itself fails again
    // could silently strand the pane with no overlay and no way back -
    // onStateChanged()'s Disconnected/Error branch only calls
    // scheduleReconnect() while !m_gaveUp, but nothing here ever cleared
    // m_gaveUp after a manual retry, so a second failure just skipped
    // straight past that branch with the overlay already hidden above.
    // Resetting here means a failed manual/automatic retry always
    // resumes the normal backoff-then-overlay flow instead of going
    // silent.
    m_gaveUp = false;
    m_attempt = 0;
    m_userDisconnected = false;

    replaceTransport(m_recreate());
    connectToHost();
}

void TerminalView::respawn()
{
    if (!canRespawn())
        return;

    // A fresh terminal: drop the previous session's output (screen and
    // scrollback, or the hex dump) rather than stacking the new one under it.
    // A session log file, if any, is left alone.
    if (m_hexMode)
        m_hexView->clear();
    else if (!m_vncMode && !m_rdpMode)
        clearBuffer();

    doReconnectNow();
}

bool TerminalView::reconfigure(Transport *transport, TransportFactory recreate, std::optional<SshConnectionSettings> sshSettings,
                               std::optional<ConnectionProfile> sessionSnapshot)
{
    // Same reason as doReconnectNow(): never tear down a mid-connect Transport.
    if (!canRespawn())
        return false;

    m_recreate = std::move(recreate);
    m_sshSettings = std::move(sshSettings);
    m_sessionSnapshot = std::move(sessionSnapshot);
    m_userDisconnected = false;
    // The connection's own look may be among what changed.
    m_ownFontSize = m_sessionSnapshot ? m_sessionSnapshot->fontSize : 0;
    if (!m_hexMode && !m_vncMode && !m_rdpMode)
        applyAppearance();

    m_countdownTimer->stop();
    m_reconnectTimer->stop();
    hideOverlay();
    m_gaveUp = false;
    m_attempt = 0;

    replaceTransport(transport);
    connectToHost();
    return true;
}

void TerminalView::cancelReconnect()
{
    m_countdownTimer->stop();
    m_reconnectTimer->stop();
    m_attempt = 0;
    m_gaveUp = false;
    hideOverlay();
}

void TerminalView::ensureOverlay()
{
    if (m_overlay)
        return;

    m_overlay = new QWidget(this);
    m_overlay->setStyleSheet(QStringLiteral("background-color: rgba(0, 0, 0, 160);"));

    m_overlayLabel = new QLabel(m_overlay);
    m_overlayLabel->setStyleSheet(QStringLiteral("color: white;"));
    m_overlayLabel->setAlignment(Qt::AlignCenter);

    m_overlayButton = new QPushButton(m_overlay);
    connect(m_overlayButton, &QPushButton::clicked, this, [this] {
        // Whether a countdown is actively running - not m_gaveUp - is
        // what actually distinguishes "Cancel" from "Reconnect Now"/
        // "Retry Now": m_gaveUp is false in the auto-reconnect-disabled
        // case too (showManualReconnectPrompt()), which also needs this
        // button to reconnect, not cancel a countdown that was never
        // started.
        if (m_countdownTimer->isActive() || m_reconnectTimer->isActive())
            cancelReconnect();
        else
            doReconnectNow();
    });

    auto *layout = new QVBoxLayout(m_overlay);
    layout->addStretch();
    layout->addWidget(m_overlayLabel);
    auto *buttonRow = new QHBoxLayout();
    buttonRow->addStretch();
    buttonRow->addWidget(m_overlayButton);
    buttonRow->addStretch();
    layout->addLayout(buttonRow);
    layout->addStretch();

    m_overlay->setGeometry(rect());
    m_overlay->hide();
}

void TerminalView::showOverlay()
{
    m_overlay->setGeometry(rect());
    m_overlay->raise();
    m_overlay->show();
}

void TerminalView::hideOverlay()
{
    if (m_overlay)
        m_overlay->hide();
}

void TerminalView::applyPaneAppearance()
{
    // The border is drawn in this margin, so the content starts after it
    // plus the padding - padding 0 means flush against the border.
    const int inset = kBorderWidth + AppSettings::instance().panePadding();
    m_rootLayout->setContentsMargins(inset, inset, inset, inset);
    update(); // the border colours
}

void TerminalView::setPaneActive(bool active)
{
    if (m_paneActive == active)
        return;
    m_paneActive = active;
    update();
}

void TerminalView::paintEvent(QPaintEvent *)
{
    QPainter p(this);

    // The canvas behind the content and its border: the terminal's own
    // background rather than the app's window colour, so the padding (and,
    // via PaneSplitter, the gap between panes) doesn't show as a lighter
    // band between dark terminals.
    p.fillRect(rect(), ColorSchemes::background(colorSchemeName()));

    // Accent for the active pane, a quiet outline for the others - so
    // the edges of every pane read clearly in a split layout.
    const AppSettings &settings = AppSettings::instance();
    const QColor color = m_paneActive ? settings.resolvedActivePaneColor(palette()) : settings.resolvedInactivePaneColor(palette());
    p.setPen(QPen(color, kBorderWidth));
    p.setBrush(Qt::NoBrush);

    const qreal half = kBorderWidth / 2.0;
    p.drawRect(QRectF(rect()).adjusted(half, half, -half, -half)); // square corners, pixel-aligned (no antialiasing)
}

void TerminalView::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    if (m_toast && m_toast->isVisible())
        positionToast();
    if (m_overlay)
        m_overlay->setGeometry(rect());
}

namespace
{
// The find bar's options, shared by every pane for as long as the app runs.
bool s_findMatchCase = false;
bool s_findRegex = false;

// Above this the count would take longer than it is worth.
constexpr int kMaxLinesToCount = 300000;
} // namespace

void TerminalView::ensureFindBar()
{
    if (m_findBar)
        return;

    m_findBar = new QWidget(this);
    m_findEdit = new QLineEdit(m_findBar);
    m_findEdit->setPlaceholderText(QStringLiteral("Find in scrollback..."));
    m_findEdit->setClearButtonEnabled(true);
    m_findStatusLabel = new QLabel(m_findBar);

    auto makeToggle = [this](const QString &text, const QString &toolTip, bool checked) {
        auto *button = new QToolButton(m_findBar);
        button->setText(text);
        button->setToolTip(toolTip);
        button->setCheckable(true);
        button->setChecked(checked);
        button->setFocusPolicy(Qt::NoFocus); // the keyboard stays in the search box
        return button;
    };
    m_findCaseButton = makeToggle(QStringLiteral("Aa"), QStringLiteral("Match case"), s_findMatchCase);
    m_findRegexButton = makeToggle(QStringLiteral(".*"), QStringLiteral("Regular expression"), s_findRegex);
    connect(m_findCaseButton, &QToolButton::toggled, this, [this](bool on) {
        s_findMatchCase = on;
        refreshFindMarks();
    });
    connect(m_findRegexButton, &QToolButton::toggled, this, [this](bool on) {
        s_findRegex = on;
        refreshFindMarks();
    });

    auto *prevButton = new QPushButton(QStringLiteral("Previous"), m_findBar);
    auto *nextButton = new QPushButton(QStringLiteral("Next"), m_findBar);
    auto *closeButton = new QPushButton(QStringLiteral("\u00d7"), m_findBar);
    closeButton->setFixedWidth(24);
    prevButton->setToolTip(QStringLiteral("Enter"));
    nextButton->setToolTip(QStringLiteral("Shift+Enter"));

    // Enter looks further back (the newest output is at the bottom),
    // Shift+Enter comes forward again.
    connect(m_findEdit, &QLineEdit::returnPressed, this,
            [this] { performSearch(QApplication::keyboardModifiers().testFlag(Qt::ShiftModifier)); });
    connect(prevButton, &QPushButton::clicked, this, [this] { performSearch(false); });
    connect(nextButton, &QPushButton::clicked, this, [this] { performSearch(true); });
    connect(closeButton, &QPushButton::clicked, this, &TerminalView::closeFindBar);
    connect(m_findEdit, &QLineEdit::textChanged, this, &TerminalView::refreshFindMarks);

    m_findCountTimer = new QTimer(this);
    m_findCountTimer->setSingleShot(true);
    m_findCountTimer->setInterval(200);
    connect(m_findCountTimer, &QTimer::timeout, this, &TerminalView::updateFindCount);

    auto *escapeShortcut = new QShortcut(Qt::Key_Escape, m_findBar);
    escapeShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(escapeShortcut, &QShortcut::activated, this, &TerminalView::closeFindBar);

    auto *layout = new QHBoxLayout(m_findBar);
    layout->setContentsMargins(4, 2, 4, 2);
    layout->addWidget(m_findEdit, 1);
    layout->addWidget(m_findCaseButton);
    layout->addWidget(m_findRegexButton);
    layout->addWidget(prevButton);
    layout->addWidget(nextButton);
    layout->addWidget(m_findStatusLabel);
    layout->addWidget(closeButton);

    // Insert above the terminal display, which is index 0 in our own
    // QVBoxLayout (see the constructor).
    qobject_cast<QVBoxLayout *>(this->layout())->insertWidget(0, m_findBar);
    m_findBar->hide();
}

void TerminalView::showFindBar()
{
    if (m_vncMode || m_rdpMode)
        return;
    ensureFindBar();
    // The options may have been changed in another pane meanwhile.
    m_findCaseButton->setChecked(s_findMatchCase);
    m_findRegexButton->setChecked(s_findRegex);
    m_findBar->show();
    m_findEdit->setFocus();
    m_findEdit->selectAll();
    refreshFindMarks();
}

void TerminalView::closeFindBar()
{
    if (!m_findBar)
        return;

    m_findBar->hide();
    m_hasMatch = false;
    m_findCountTimer->stop();

    if (!m_hexMode)
        m_display->setSearchHighlight(QRegularExpression());
    if (Konsole::ScreenWindow *window = m_display->screenWindow()) {
        window->clearSelection();
        window->setTrackOutput(true);
        window->scrollToEnd();
    }

    setFocus(); // the focus proxy: the terminal display, or the hex view
}

QRegularExpression TerminalView::findPattern() const
{
    const QString text = m_findEdit->text();
    return QRegularExpression(s_findRegex ? text : QRegularExpression::escape(text),
                              s_findMatchCase ? QRegularExpression::NoPatternOption : QRegularExpression::CaseInsensitiveOption);
}

void TerminalView::refreshFindMarks()
{
    if (!m_findBar || !m_findBar->isVisible())
        return;
    m_hasMatch = false;

    const QRegularExpression regex = findPattern();
    const bool usable = !m_findEdit->text().isEmpty() && regex.isValid();
    if (!m_hexMode)
        m_display->setSearchHighlight(usable ? regex : QRegularExpression());

    if (m_findEdit->text().isEmpty()) {
        m_findCountTimer->stop();
        m_findStatusLabel->clear();
    } else if (!regex.isValid()) {
        m_findCountTimer->stop();
        m_findStatusLabel->setText(QStringLiteral("Invalid pattern"));
    } else {
        m_findCountTimer->start();
    }
}

// "3 of 17" once a match is selected, "17 matches" before that. Counted
// block by block over the whole scrollback, the same way HistorySearch
// reads it (a match across two blocks is missed: one in ten thousand lines).
void TerminalView::updateFindCount()
{
    if (!m_findBar || !m_findBar->isVisible() || m_hexMode || m_findEdit->text().isEmpty())
        return;
    const QRegularExpression regex = findPattern();
    if (!regex.isValid())
        return;

    Konsole::Emulation *emulation = m_session->emulation();
    const int lineCount = emulation->lineCount();
    if (lineCount > kMaxLinesToCount) {
        m_findStatusLabel->clear();
        return;
    }

    int total = 0;
    int before = 0; // matches that start before the selected one
    constexpr int kBlock = 10000;
    for (int first = 0; first < lineCount; first += kBlock) {
        const int last = qMin(first + kBlock, lineCount) - 1;
        QString text;
        QTextStream stream(&text);
        Konsole::PlainTextDecoder decoder;
        decoder.begin(&stream);
        decoder.setRecordLinePositions(true);
        emulation->writeToStream(&decoder, first, last);
        decoder.end();

        // Where the selected match starts in this block's text, if it is in it or after it.
        qsizetype selectedAt = -1;
        if (m_hasMatch) {
            const QList<int> positions = decoder.linePositions();
            if (m_matchStartLine > last)
                selectedAt = text.size();
            else if (m_matchStartLine >= first && m_matchStartLine - first < positions.size())
                selectedAt = positions.at(m_matchStartLine - first) + m_matchStartColumn;
        }

        QRegularExpressionMatchIterator matches = regex.globalMatch(text);
        while (matches.hasNext()) {
            const QRegularExpressionMatch match = matches.next();
            if (match.capturedLength() == 0)
                continue;
            ++total;
            if (match.capturedStart() < selectedAt)
                ++before;
        }
    }

    if (total == 0)
        m_findStatusLabel->setText(QStringLiteral("No matches"));
    else if (m_hasMatch)
        m_findStatusLabel->setText(QStringLiteral("%1 of %2").arg(qMin(before + 1, total)).arg(total));
    else
        m_findStatusLabel->setText(total == 1 ? QStringLiteral("1 match") : QStringLiteral("%1 matches").arg(total));
}

void TerminalView::performSearch(bool forwards)
{
    if (!m_findBar || m_findEdit->text().isEmpty())
        return;

    const QRegularExpression regex = findPattern();
    if (!regex.isValid()) {
        m_findStatusLabel->setText(QStringLiteral("Invalid pattern"));
        return;
    }

    // A hex pane has no VT100 buffer - it searches the dump's own text.
    if (m_hexMode) {
        m_findStatusLabel->setText(m_hexView->find(regex, forwards) ? QString() : QStringLiteral("No matches"));
        return;
    }

    Konsole::ScreenWindow *window = m_display->screenWindow();
    if (!window)
        return;

    const int startColumn = m_hasMatch ? (forwards ? m_matchEndColumn : m_matchStartColumn) : 0;
    const int startLine = m_hasMatch ? (forwards ? m_matchEndLine : m_matchStartLine) : (forwards ? 0 : window->lineCount() - 1);

    auto *search = new HistorySearch(m_session->emulation(), regex, forwards, startColumn, startLine, this);
    connect(search, &HistorySearch::matchFound, this, [this, window](int sc, int sl, int ec, int el) {
        m_hasMatch = true;
        m_matchStartColumn = sc;
        m_matchStartLine = sl;
        m_matchEndColumn = ec;
        m_matchEndLine = el;

        window->setTrackOutput(false);
        window->scrollTo(sl);
        // The match is in lines of the whole buffer, the window's selection in
        // lines of what it shows (it adds its own first line back).
        window->setSelectionStart(sc, sl - window->currentLine(), false);
        window->setSelectionEnd(ec, el - window->currentLine());
        window->notifyOutputChanged();

        updateFindCount();
    });
    connect(search, &HistorySearch::noMatchFound, this, [this] {
        m_hasMatch = false;
        m_findStatusLabel->setText(QStringLiteral("No matches"));
    });
    search->search();
    search->deleteLater();
}

QString TerminalView::expandLogPath(const QString &pattern, const ConnectionProfile &profile)
{
    if (!pattern.contains(QLatin1Char('%')))
        return pattern;

    QString host;
    switch (profile.type) {
    case ConnectionProfile::Type::Serial: host = profile.serial.portName; break;
    case ConnectionProfile::Type::Telnet: host = profile.telnetHost; break;
    case ConnectionProfile::Type::Ssh: host = profile.ssh.host; break;
    case ConnectionProfile::Type::Local: host = QStringLiteral("local"); break;
    case ConnectionProfile::Type::Vnc: host = profile.vnc.host; break;
    case ConnectionProfile::Type::Rdp: host = profile.rdp.host; break;
    }
    // Only what can be part of a file name on every system.
    auto safe = [](QString text) {
        static const QString forbidden = QStringLiteral("\\/:*?\"<>|");
        for (QChar &c : text) {
            if (forbidden.contains(c) || c.unicode() < 0x20)
                c = QLatin1Char('_');
        }
        return text.trimmed();
    };

    const QDateTime now = QDateTime::currentDateTime();
    QString result;
    for (int i = 0; i < pattern.size(); ++i) {
        const QChar c = pattern.at(i);
        if (c != QLatin1Char('%') || i + 1 >= pattern.size()) {
            result += c;
            continue;
        }
        const QChar what = pattern.at(++i);
        switch (what.unicode()) {
        case 'D': result += now.toString(QStringLiteral("yyyy-MM-dd")); break;
        case 'T': result += now.toString(QStringLiteral("HHmmss")); break;
        case 'H': result += safe(host); break;
        case 'N': result += safe(profile.name); break;
        case '%': result += QLatin1Char('%'); break;
        default: // not a placeholder: left as typed
            result += c;
            result += what;
            break;
        }
    }
    return result;
}

void TerminalView::rotateLogIfNeeded()
{
    if (m_logMaxBytes <= 0 || !m_logFile || m_logFile->size() < m_logMaxBytes)
        return;

    // <file> -> <file>.1 -> ... -> <file>.5, the oldest dropped.
    constexpr int kKept = 5;
    const QString path = m_logFile->fileName();
    m_logFile->close();
    QFile::remove(QStringLiteral("%1.%2").arg(path).arg(kKept));
    for (int n = kKept - 1; n >= 1; --n)
        QFile::rename(QStringLiteral("%1.%2").arg(path).arg(n), QStringLiteral("%1.%2").arg(path).arg(n + 1));
    QFile::rename(path, path + QStringLiteral(".1"));
    if (!m_logFile->open(QIODevice::WriteOnly | QIODevice::Append))
        stopLogging(); // nowhere left to write
}

void TerminalView::startLogging(const QString &path, bool includeTimestamps, qint64 maxBytes)
{
    stopLogging();
    m_logMaxBytes = maxBytes;

    // A pattern may name a folder that isn't there yet (logs/%D/...).
    QDir().mkpath(QFileInfo(path).absolutePath());
    auto *file = new QFile(path, this);
    if (!file->open(QIODevice::WriteOnly | QIODevice::Append)) {
        delete file;
        return;
    }
    m_logFile = file;
    m_logIncludeTimestamps = includeTimestamps;
    m_logAtLineStart = true; // a fresh log (or a fresh append session) starts a new line
}

void TerminalView::stopLogging()
{
    delete m_logFile;
    m_logFile = nullptr;
}

void TerminalView::onDataForLogging(const QByteArray &data)
{
    if (!m_logFile)
        return;

    // Between two chunks, so that a chunk is never split across files.
    rotateLogIfNeeded();
    if (!m_logFile)
        return;

    if (!m_logIncludeTimestamps) {
        m_logFile->write(data);
        return;
    }

    // Raw transport bytes, not rendered lines - chunk boundaries don't
    // align to lines at all (a chunk can be a partial line, several
    // lines, or land mid-escape-sequence), so "per line" means: prepend
    // a timestamp right after every '\n', tracked across calls via
    // m_logAtLineStart since the next line's start can arrive in a
    // later, separate chunk.
    int start = 0;
    while (start < data.size()) {
        if (m_logAtLineStart) {
            m_logFile->write(QDateTime::currentDateTime().toString(QStringLiteral("[HH:mm:ss.zzz] ")).toUtf8());
            m_logAtLineStart = false;
        }
        const int newlineIndex = data.indexOf('\n', start);
        if (newlineIndex == -1) {
            m_logFile->write(data.mid(start));
            break;
        }
        m_logFile->write(data.mid(start, newlineIndex - start + 1));
        m_logAtLineStart = true;
        start = newlineIndex + 1;
    }
}

void TerminalView::updateStatusBar(Transport::State state)
{
    if (!m_sessionSnapshot) {
        // Loopback (or anything else that never gets a snapshot) has no
        // real endpoint to report and no real connection to lose - a
        // plain label, no state dot.
        m_statusIconLabel->clear();
        m_statusTextLabel->setText(QStringLiteral("loopback"));
        return;
    }

    QString stateText;
    switch (state) {
    case Transport::State::Connected:
        stateText = QStringLiteral("Connected");
        break;
    case Transport::State::Connecting:
        stateText = QStringLiteral("Connecting...");
        break;
    case Transport::State::Disconnected:
        stateText = QStringLiteral("Disconnected");
        break;
    case Transport::State::Error:
        stateText = QStringLiteral("Error");
        break;
    }

    QString text;
    switch (m_sessionSnapshot->type) {
    case ConnectionProfile::Type::Serial:
        // "attached"/"ERROR" per the port itself, matching how a serial
        // port is usually talked about (it's "attached", not "connected"),
        // and making a real problem impossible to mistake for the merely
        // idle Disconnected state.
        text = state == Transport::State::Error ? QStringLiteral("%1 - ERROR").arg(m_sessionSnapshot->serial.portName)
                                                 : QStringLiteral("%1 - %2").arg(m_sessionSnapshot->serial.portName, stateText);
        break;
    case ConnectionProfile::Type::Ssh:
        text = QStringLiteral("%1@%2:%3 - %4").arg(m_sessionSnapshot->ssh.username, m_sessionSnapshot->ssh.host).arg(m_sessionSnapshot->ssh.port).arg(stateText);
        break;
    case ConnectionProfile::Type::Telnet:
        text = QStringLiteral("%1:%2 - %3").arg(m_sessionSnapshot->telnetHost).arg(m_sessionSnapshot->telnetPort).arg(stateText);
        break;
    case ConnectionProfile::Type::Rdp:
        text = QStringLiteral("RDP %1:%2 - %3").arg(m_sessionSnapshot->rdp.host).arg(m_sessionSnapshot->rdp.port).arg(stateText);
        break;
    case ConnectionProfile::Type::Vnc:
        text = QStringLiteral("VNC %1:%2 - %3").arg(m_sessionSnapshot->vnc.host).arg(m_sessionSnapshot->vnc.port).arg(stateText);
        break;
    case ConnectionProfile::Type::Local:
        text = state == Transport::State::Disconnected ? QStringLiteral("local - shell exited") : QStringLiteral("local - %1").arg(stateText);
        break;
    }

    // A padlock while a VNC session runs inside TLS (VNC is otherwise in the clear).
    bool encrypted = false;
    if (m_vncMode && state == Transport::State::Connected) {
        if (auto *vnc = qobject_cast<VncTransport *>(m_transport))
            encrypted = vnc->client()->isEncrypted();
    }
    if (encrypted && m_statusLockLabel->pixmap().isNull()) {
        const qreal dpr = devicePixelRatioF();
        QPixmap lock(qRound(10 * dpr), qRound(12 * dpr));
        lock.setDevicePixelRatio(dpr);
        lock.fill(Qt::transparent);
        QPainter p(&lock);
        p.setRenderHint(QPainter::Antialiasing);
        const QColor color(0x2e, 0x9e, 0x5b);
        p.setPen(QPen(color, 1.5));
        p.setBrush(Qt::NoBrush);
        p.drawArc(QRectF(2.5, 1, 5, 7), 0, 180 * 16); // the shackle
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawRoundedRect(QRectF(1, 5, 8, 6.5), 1.2, 1.2); // the body
        p.end();
        m_statusLockLabel->setPixmap(lock);
    }
    m_statusLockLabel->setVisible(encrypted);
    if (encrypted)
        text += QStringLiteral(" (encrypted)");

    m_statusIconLabel->setPixmap(StateIcon::icon(state).pixmap(10, 10));
    m_statusTextLabel->setText(text);
}
