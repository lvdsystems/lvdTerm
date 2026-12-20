#pragma once

#include <QColor>
#include <QFont>
#include <QPalette>
#include <QObject>
#include <QSettings>

// Persisted appearance preferences (%APPDATA%/lvdterm/lvdterm/lvdterm.ini
// via QSettings), shared app-wide as a singleton so every open
// TerminalView can react live when SettingsDialog changes them, without
// MainWindow having to thread a settings object through everywhere.
class AppSettings : public QObject
{
    Q_OBJECT

public:
    static AppSettings &instance();

    QString theme() const; // "Dark" or "Light" - the app's own Fusion palette, see Theme.h
    void setTheme(const QString &theme);

    QString colorScheme() const; // terminal color scheme name, see ColorSchemes.h
    void setColorScheme(const QString &name);

    QFont terminalFont() const;
    void setTerminalFont(const QFont &font);
    // The parts of the terminal's look, each saved on its own - so changing
    // one never rewrites another with whatever a dialog happened to show.
    QString terminalFontFamily() const; // as saved; may not be installed (terminalFont() then falls back)
    void setTerminalFontFamily(const QString &family);
    void setTerminalFontSize(int pointSize);
    // Zoom: one step bigger (+1) or smaller (-1), or back to the default size (0).
    static constexpr int kMinFontSize = 6;
    static constexpr int kMaxFontSize = 36;
    void zoomTerminalFont(int direction);
    // Programming ligatures ("->" drawn as an arrow). Off by default: a
    // terminal keeps every character in its own cell.
    bool terminalLigatures() const;
    void setTerminalLigatures(bool enabled);
    // Extra pixels between the terminal's rows, 0..kMaxLineSpacing.
    static constexpr int kMaxLineSpacing = 12;
    int terminalLineSpacing() const;
    void setTerminalLineSpacing(int pixels);

    // See KeyboardProfiles.h - what an ad-hoc quick-connect (or a saved
    // profile with no per-connection override) uses. Defaults to
    // "default", one of KeyboardProfiles::names().
    QString defaultKeyboardProfile() const;
    void setDefaultKeyboardProfile(const QString &name);

    // ---- Split-pane look. The colours are "automatic" (invalid QColor)
    // by default: the theme's accent for the active pane, a lightened
    // window colour for the others - so they keep following the theme
    // until the user picks one explicitly.
    // "No border" is a fully transparent colour (alpha 0, see
    // isNoColor()): still a valid, saved choice, distinct from invalid
    // (= automatic).
    static QColor noColor() { return QColor(0, 0, 0, 0); }
    static bool isNoColor(const QColor &color) { return color.isValid() && color.alpha() == 0; }

    QColor activePaneColor() const;
    void setActivePaneColor(const QColor &color); // invalid = back to automatic
    QColor inactivePaneColor() const;
    void setInactivePaneColor(const QColor &color);
    // What the pane painters actually use: the custom colour, else the
    // automatic one derived from `palette`.
    QColor resolvedActivePaneColor(const QPalette &palette) const;
    QColor resolvedInactivePaneColor(const QPalette &palette) const;

    // Pixels between a pane's border (measured from its inner edge) and
    // its content; 0 puts the terminal right against the border.
    static constexpr int kMinPanePadding = 0;
    static constexpr int kDefaultPanePadding = 2;
    static constexpr int kMaxPanePadding = 24;
    int panePadding() const;
    void setPanePadding(int pixels);

    // The draggable gap between split panes.
    static constexpr int kMinPaneGap = 0; // 0 = panes touch, and there is no handle left to drag
    static constexpr int kMaxPaneGap = 24;
    int paneGap() const;
    void setPaneGap(int pixels);

    // What right-clicking inside a terminal does: open the pane menu
    // (split/close/copy/paste), or paste straight away (the original
    // behaviour).
    enum class RightClickAction
    {
        ShowMenu,
        Paste,
    };
    RightClickAction rightClickAction() const;
    void setRightClickAction(RightClickAction action);

    // Copy to the clipboard as soon as a text selection is made, instead
    // of needing Copy. Off by default. Read when a selection settles, so
    // no change signal.
    bool copyOnSelect() const;
    void setCopyOnSelect(bool enabled);

    // A halo around a tab's status LED when one of its terminals printed
    // something the user hasn't seen yet. On by default.
    bool tabActivityIndicator() const;
    void setTabActivityIndicator(bool enabled);

    // VNC servers' TLS certificates the user chose to trust (VeNCrypt
    // X509), as SHA-256 fingerprints keyed by "host:port". Empty = unknown.
    QString knownVncCertificate(const QString &hostPort) const;
    void setKnownVncCertificate(const QString &hostPort, const QString &fingerprint);

    // ---- Terminal behaviour (terminalBehaviourChanged()).
    // Lines of scrollback each terminal keeps.
    static constexpr int kMinScrollbackLines = 100;
    static constexpr int kDefaultScrollbackLines = 5000;
    static constexpr int kMaxScrollbackLines = 1000000;
    int scrollbackLines() const;
    void setScrollbackLines(int lines);
    // Ask before pasting text of more than one line. On by default.
    bool confirmMultilinePaste() const;
    void setConfirmMultilinePaste(bool enabled);

    // What a bell (BEL) from the remote program does. Read when one rings.
    enum class BellAction
    {
        Nothing,
        Flash,         // the tab's halo, and the taskbar entry when the window is in the background
        FlashAndSound, // the same, plus the system's sound
    };
    BellAction bellAction() const;
    void setBellAction(BellAction action);

    // The tab takes the title the remote program sets (unless the tab was
    // renamed by hand). Off by default. Read when a title arrives.
    bool tabTitleFromProgram() const;
    // Where the SFTP dock last saved a download: its next one starts there.
    // The Downloads folder at first, or when that folder is gone.
    QString lastDownloadDirectory() const;
    void setLastDownloadDirectory(const QString &path);
    void setTabTitleFromProgram(bool enabled);

    // ---- The saved connections tree (ProfileTreeWidget), shared by every
    // view of it.
    // The saved connections opened last, newest first, as id strings.
    static constexpr int kMaxRecentConnections = 5;
    QStringList recentConnections() const;
    void noteConnectionUsed(const QString &id);
    // The folders the user closed, by path (":recent" = the Recent group).
    // Everything else is shown open.
    QStringList collapsedConnectionFolders() const;
    void setConnectionFolderCollapsed(const QString &path, bool collapsed);

signals:
    void connectionTreeStateChanged(); // recent connections and/or closed folders
    void themeChanged(const QString &theme);
    void tabActivityIndicatorChanged(bool enabled);
    void paneAppearanceChanged(); // pane colours, padding and/or gap
    void terminalAppearanceChanged(); // color scheme and/or font
    void terminalBehaviourChanged(); // scrollback size, paste confirmation

private:
    AppSettings();

    QSettings m_settings;
};
