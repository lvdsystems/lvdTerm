#pragma once

#include <functional>
#include <optional>

#include <QElapsedTimer>
#include <QWidget>

#include "PaneDropZone.h"
#include "TerminalDisplay.h"
#include "core/ConnectionProfile.h"
#include "core/Transport.h"
#include "transports/ssh/SshConnectionSettings.h"

using Konsole::TerminalDisplay; // TerminalDisplay lives in namespace Konsole

class Transport;
class TerminalSession;
class HexDumpWidget;
class VncWidget;
class RdpWidget;
class QLabel;
class QVBoxLayout;
class QLineEdit;
class QPushButton;
class QToolButton;
class QRegularExpression;
class QTimer;
class QFile;
class QMimeData;
class QDropEvent;

// The widget a tab/split pane actually shows: a TerminalDisplay (vendored
// QTermWidget core) driven by a TerminalSession, fed by a Transport handed
// in from outside. This is lvdterm's replacement for upstream's
// QTermWidget facade (see third_party/qtermwidget/VENDORING.md) — it knows
// nothing about shells or ptys, only about Transport.
//
// Also owns auto-reconnect: if the Transport drops to
// Disconnected/Error while this view is still alive - which, since there
// is no "disconnect but keep the pane open" action, can only mean the
// far end/link actually died, not that the user asked to close anything -
// it swaps in a fresh Transport (built by `recreate`) after a backoff
// delay (see ReconnectPolicy) and shows a small overlay with a countdown
// and a Cancel button. MainWindow never talks to the Transport directly;
// it connects to this class's own stateChanged/errorOccurred signals,
// which keep working across a transport swap.
class TerminalView : public QWidget
{
    Q_OBJECT

public:
    using TransportFactory = std::function<Transport *()>;

    // `recreate` must build a fresh, equivalent Transport (same settings,
    // not yet connected) - used both by MainWindow when splitting
    // ("duplicate this connection") and internally when reconnecting.
    // `sshSettings`, when present, feeds the SFTP dock: it
    // connects a second session to the same host/credentials as
    // whichever SSH pane currently has focus. `sessionSnapshot`, when
    // present, is "how to reconnect this pane" for session save/restore
    // (SessionStore) - std::nullopt for panes that are never persisted
    // (loopback).
    TerminalView(Transport *transport, TransportFactory recreate, std::optional<SshConnectionSettings> sshSettings,
                 std::optional<ConnectionProfile> sessionSnapshot, QWidget *parent = nullptr);
    ~TerminalView() override;

    void connectToHost();

    // "Respawn Terminal": tears down the current Transport and starts a
    // fresh one from the same settings, whether or not the old one is still
    // alive. No-op while a connection attempt is in progress (see
    // doReconnectNow()).
    void respawn();
    // "Change Settings": like respawn(), but with a different Transport
    // (already built from the new settings - `recreate`, `sshSettings` and
    // `sessionSnapshot` describe it, as in the constructor). Returns false,
    // leaving everything untouched, while a connection attempt is in
    // progress; the caller still owns `transport` in that case.
    bool reconfigure(Transport *transport, TransportFactory recreate, std::optional<SshConnectionSettings> sshSettings,
                     std::optional<ConnectionProfile> sessionSnapshot);
    bool canRespawn() const { return m_transport->state() != Transport::State::Connecting; }

    // "Disconnect": closes the connection and leaves the pane as it is, with
    // its output and a Reconnect button - no automatic reconnect follows.
    bool canDisconnect() const { return m_transport->state() == Transport::State::Connected; }
    void disconnectFromHost();
    // "Reconnect": a fresh connection with the same settings, keeping the
    // pane's output. No-op while a connection attempt is in progress.
    bool canReconnect() const { return m_transport->state() != Transport::State::Connecting; }
    void reconnect() { doReconnectNow(); }

    // The link (URL, e-mail address) shown at a global position, or "".
    QString linkAt(const QPoint &globalPos) const;
    static void openLink(const QString &link); // in the browser / mail program; http(s), ftp and mailto only
    // A marker in the status strip while what is typed here also goes to
    // the tab's other panes (MainWindow does the sending).
    void setBroadcastMarker(bool on);

    // The pane's transport, for what only MainWindow's pane menu needs of
    // it (a serial port's control lines). Not to be kept: a reconnect
    // replaces it.
    Transport *transport() const { return m_transport; }

    // Remote desktop panes (VNC, RDP) only; no-ops elsewhere.
    void sendCtrlAltDel();
    bool remoteScaleToFit() const;        // false = actual size
    void setRemoteScaleToFit(bool fit);

    // One step bigger (+1) or smaller (-1), or back to the normal size (0).
    // A pane whose connection has its own font size changes only itself;
    // the others change the size in Settings, and with it each other.
    void zoom(int direction);
    void setAutoReconnectEnabled(bool enabled) { m_autoReconnect = enabled; }
    bool autoReconnectEnabled() const { return m_autoReconnect; }

    // Explicitly resizes the display to `size` and forces it to recompute
    // its column/line count. Needed after session restore: a hidden
    // QTabWidget page's actual widget geometry is never kept in sync with
    // the current page's (confirmed empirically - QStackedWidget does not
    // resize non-current pages to match), so a restored pane that isn't
    // the tab that ends up current stays at whatever size it happened to
    // have right after construction - which, before the window is even
    // shown for the first time, is a genuinely tiny placeholder size, not
    // just a stale-but-reasonable one. `size` should be the visible tab's
    // real size, read only after the window has actually been shown (see
    // MainWindow::showEvent()) - anything read before that reflects
    // provisional pre-show layout, not the window manager's true final
    // geometry.
    void ensureCorrectSize(const QSize &size);

    void showFindBar(); // MainWindow's "Find in Scrollback" shortcut (configurable, default Ctrl+Shift+F)

    // Used by MainWindow's "Terminal" menu (enabled only while a terminal
    // pane has focus - see MainWindow::createMenus()) and by the
    // right-click menu (see MainWindow::showPaneContextMenu()).
    void copySelection();
    void pasteFromClipboard();
    // Types raw bytes into the session (custom "send text" shortcuts); dropped
    // while not connected.
    void sendBytes(const QByteArray &bytes);
    void clearScreen(); // Emulation::clearEntireScreen() - visible screen only, pushed into history
    void clearBuffer(); // Emulation::clearScreenAndHistory() - screen + all scrollback + homes the cursor

    bool isLogging() const { return m_logFile != nullptr; }
    // no-op (silently) if the file can't be opened. includeTimestamps
    // prefixes each line with "[HH:mm:ss.zzz] " as it's written - see
    // onDataForLogging().
    // maxBytes > 0: past that size the file is moved aside (see
    // ConnectionProfile::logMaxSizeMb) and a new one started.
    void startLogging(const QString &path, bool includeTimestamps = false, qint64 maxBytes = 0);
    // A saved connection's log file name with its placeholders filled in:
    // %D date, %T time, %H host (or serial port), %N the connection's name.
    static QString expandLogPath(const QString &pattern, const ConnectionProfile &profile);
    void stopLogging();

    Transport::State transportState() const { return m_transport->state(); }
    TransportFactory recreateFactory() const { return m_recreate; }
    const std::optional<SshConnectionSettings> &sshSettings() const { return m_sshSettings; }
    const std::optional<ConnectionProfile> &sessionSnapshot() const { return m_sessionSnapshot; }
    bool isHexMode() const { return m_hexMode; }
    bool isVncMode() const { return m_vncMode; }
    bool isRdpMode() const { return m_rdpMode; }

    // The pane the user is working in gets an accent-coloured border,
    // the others a neutral one - set by MainWindow::updatePaneFrames().
    void setPaneActive(bool active);

    // Output arrived while the user wasn't looking at this pane (kept by
    // MainWindow for the tab activity halo; travels with the pane on splits,
    // moves and tab detaches).
    bool hasUnseenOutput() const { return m_unseenOutput; }
    void setUnseenOutput(bool unseen) { m_unseenOutput = unseen; }

    // Deliberately small (the natural minimum is ~130 px per pane): every
    // pane adds its minimum to its split's, so with several side by side
    // the window couldn't otherwise be made narrow enough to snap to half
    // a screen. A pane squeezed this small just shows fewer columns.
    QSize minimumSizeHint() const override { return QSize(80, 60); }

signals:
    // Forwarded from whichever Transport is currently active - stable
    // across a reconnect's transport swap, unlike connecting to the
    // Transport's own signals directly.
    void stateChanged(Transport::State state);
    void errorOccurred(const QString &message);
    // sshSettings() changed while connected: a password corrected at the prompt.
    void sshSettingsChanged();
    // Right-click inside the pane (terminal, or hex dump) - MainWindow
    // owns what the menu offers, since every item acts on the pane tree.
    void contextMenuRequested(const QPoint &globalPos);
    // Another pane was dragged (by its status strip) and dropped on this
    // one. MainWindow owns the pane tree, so it does the actual move.
    void paneDropped(TerminalView *source, PaneDropZone zone);
    // The terminal (or hex dump) received output. Not emitted for VNC/RDP
    // panes, nor for the first few seconds after connecting (login banner
    // and prompt) - see MainWindow's tab activity halo.
    void outputActivity();
    // The remote program set a window title (OSC 0/2). Never empty.
    void remoteTitleChanged(const QString &title);
    // The user typed or pasted this into the terminal (already sent to this
    // pane's connection) - for "send input to all panes".
    void userInput(const QByteArray &data);
    // The remote program rang the bell (at most twice a second).
    void bellRang();
    // The buttons at the right of the title strip.
    void splitRequested(Qt::Orientation orientation);
    void closeRequested();

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override; // Copy/Paste media keys, status strip drag start, pane drops over the display
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private:
    // Border geometry (see paintEvent()). Square corners; the layout
    // margin is this width plus the configurable padding.
    static constexpr int kBorderWidth = 2;
    bool m_paneActive = false;
    bool m_unseenOutput = false;
    QVBoxLayout *m_rootLayout = nullptr;
    QWidget *m_toast = nullptr; // "Copied to clipboard", created on first use - see showCopiedToast()
    QTimer *m_toastTimer = nullptr;
    // Moving a pane by drag and drop: the status strip is the handle
    // (startPaneDrag()), any pane is a target. Only drags started by
    // startPaneDrag() count (see isPaneDrag()) - text/files dropped on the
    // terminal still paste as before.
    bool isPaneDrag(const QMimeData *mime) const;
    void startPaneDrag();
    PaneDropZone zoneAt(const QPoint &pos) const;
    void showDropIndicator(const QPoint &pos);
    void hideDropIndicator();
    void finishPaneDrop(QDropEvent *event, const QPoint &posInThis); // posInThis: in this widget's coordinates
    QWidget *m_statusBarWidget = nullptr;
    QWidget *m_statusButtons = nullptr; // clear, split, close - hidden while the pane is too narrow for them
    QWidget *m_dropIndicator = nullptr; // translucent highlight of where the drop would land
    QPoint m_dragPressPos;
    bool m_dragArmed = false; // left button went down on the status strip, drag not yet started

    void showCopiedToast();
    void positionToast();
    void applyPaneAppearance(); // padding + border colours, from AppSettings

    void hookTransportSignals();
    void replaceTransport(Transport *newTransport);
    void applyAppearance(); // font + color scheme, from AppSettings and the connection's own
    void applyBehaviour();  // scrollback size + paste confirmation, from AppSettings
    QString colorSchemeName() const; // the connection's own, else the one in Settings
    int m_ownFontSize = 0;           // points; 0 = follow Settings (see zoom())
    bool m_userDisconnected = false; // disconnectFromHost(): no automatic reconnect
    QElapsedTimer m_lastBell;
    int m_zoomWheelDelta = 0; // Ctrl+wheel angle not yet turned into a zoom step

    void onStateChanged(Transport::State state);
    void scheduleReconnect();
    void showManualReconnectPrompt(); // auto-reconnect disabled: still always show a way back
    void doReconnectNow();
    void cancelReconnect();
    void tickCountdown();
    void updateOverlayText();
    void ensureOverlay();
    void showOverlay();
    void hideOverlay();

    void ensureFindBar();
    void performSearch(bool forwards);
    QRegularExpression findPattern() const; // what the find bar asks for; invalid if the text isn't a valid regex
    void refreshFindMarks();                // highlight + match count, after the text or an option changed
    void updateFindCount();
    void closeFindBar();
    void onDataForLogging(const QByteArray &data);
    void updateStatusBar(Transport::State state);

    TerminalDisplay *m_display = nullptr;
    TerminalSession *m_session = nullptr;
    Transport *m_transport = nullptr;
    TransportFactory m_recreate;
    std::optional<SshConnectionSettings> m_sshSettings;
    std::optional<ConnectionProfile> m_sessionSnapshot;

    // ConnectionProfile::Viewer::Hex: bytes bypass m_session/m_display
    // (the VT100 emulation) entirely and go straight to m_hexView
    // instead - see the constructor and hookTransportSignals(). m_display
    // still exists either way (simpler than conditionally-constructed
    // members), it's just never attached to a session or added to the
    // layout in this mode.
    const bool m_hexMode = false;
    HexDumpWidget *m_hexView = nullptr;

    // ConnectionProfile::Type::Vnc: same idea as hex mode, the pane shows a
    // remote desktop (VncWidget, fed by VncTransport's client) instead of a
    // terminal. Everything around it - status strip, border, drag and drop,
    // auto-reconnect and its overlay - is shared with the terminal panes.
    // Copy/Paste/Find/Clear and logging have nothing to act on here.
    const bool m_vncMode = false;
    VncWidget *m_vncView = nullptr;

    // ConnectionProfile::Type::Rdp: likewise, with RdpWidget fed by RdpTransport.
    const bool m_rdpMode = false;
    RdpWidget *m_rdpView = nullptr;

    // When the transport last reached Connected - output during the grace
    // period after it doesn't count as activity (see outputActivity()).
    QElapsedTimer m_connectedSince;

    bool m_autoReconnect = true;
    int m_attempt = 0;
    int m_secondsRemaining = 0;
    bool m_gaveUp = false;
    QTimer *m_reconnectTimer = nullptr; // single-shot, fires the actual reconnect attempt
    QTimer *m_countdownTimer = nullptr; // 1 Hz, just updates the overlay label

    QWidget *m_overlay = nullptr;
    QLabel *m_overlayLabel = nullptr;
    QPushButton *m_overlayButton = nullptr; // "Cancel" while counting down, "Retry Now" after giving up

    QWidget *m_findBar = nullptr;
    QLineEdit *m_findEdit = nullptr;
    QLabel *m_findStatusLabel = nullptr;
    QToolButton *m_findCaseButton = nullptr;
    QToolButton *m_findRegexButton = nullptr;
    QTimer *m_findCountTimer = nullptr; // counting waits for a pause in the typing
    bool m_hasMatch = false;
    int m_matchStartColumn = 0;
    int m_matchStartLine = 0;
    int m_matchEndColumn = 0;
    int m_matchEndLine = 0;

    QFile *m_logFile = nullptr;
    bool m_logIncludeTimestamps = false;
    bool m_logAtLineStart = true; // next byte written begins a fresh line - see onDataForLogging()
    qint64 m_logMaxBytes = 0;     // 0 = no rotation
    void rotateLogIfNeeded();

    // Always visible (unlike m_findBar), a thin strip at the top of the
    // pane showing this pane's own live connection state - see
    // updateStatusBar()/StateIcon.h.
    QLabel *m_statusIconLabel = nullptr;
    QLabel *m_statusTextLabel = nullptr;
    QLabel *m_statusLockLabel = nullptr; // a padlock, shown while a VNC session is encrypted
    QLabel *m_statusBroadcastLabel = nullptr; // "input to all panes"

    // True for the duration of one in-progress mouse-driven selection (see
    // TerminalDisplay::isBusySelecting) - gates the auto-copy-on-select
    // hookup so it writes to the clipboard once, when the selection
    // settles, rather than on every intermediate mouse-move.
    bool m_selectionBusy = false;
};
