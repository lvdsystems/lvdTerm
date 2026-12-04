#include "SettingsDialog.h"

#include <QAction>
#include <QApplication>
#include <QColorDialog>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFontComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QListWidget>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QSpinBox>
#include <QStackedWidget>
#include <QVBoxLayout>

#include "app/Theme.h"
#include "core/AppSettings.h"
#include "ShortcutsPage.h"
#include "terminal/ColorSchemes.h"
#include "terminal/KeyboardProfiles.h"

namespace
{
// KeyboardProfiles::names() returns lookup keys ("default", "linux",
// "vt100") - capitalize just for display, item data still carries the raw
// name AppSettings::setDefaultKeyboardProfile() expects.
QString prettyProfileName(const QString &name)
{
    QString pretty = name;
    if (!pretty.isEmpty())
        pretty[0] = pretty[0].toUpper();
    return pretty;
}
} // namespace

SettingsDialog::SettingsDialog(QWidget *parent)
    : QDialog(parent)
    , m_themeCombo(new QComboBox(this))
    , m_colorSchemeCombo(new QComboBox(this))
    , m_fontCombo(new QFontComboBox(this))
    , m_fontSizeSpin(new QSpinBox(this))
    , m_fontNote(new QLabel(this))
    , m_ligaturesCombo(new QComboBox(this))
    , m_lineSpacingSpin(new QSpinBox(this))
    , m_keyboardProfileCombo(new QComboBox(this))
    , m_activeColorButton(new QPushButton(this))
    , m_inactiveColorButton(new QPushButton(this))
    , m_paddingSpin(new QSpinBox(this))
    , m_gapSpin(new QSpinBox(this))
    , m_rightClickCombo(new QComboBox(this))
    , m_copyOnSelectCombo(new QComboBox(this))
    , m_tabActivityCombo(new QComboBox(this))
    , m_tabTitleCombo(new QComboBox(this))
    , m_scrollbackSpin(new QSpinBox(this))
    , m_confirmPasteCombo(new QComboBox(this))
    , m_bellCombo(new QComboBox(this))
{
    setWindowTitle(QStringLiteral("Settings"));

    m_themeCombo->addItems({QStringLiteral("Dark"), QStringLiteral("Light")});
    m_themeCombo->setCurrentText(AppSettings::instance().theme());
    connect(m_themeCombo, &QComboBox::currentTextChanged, this, &SettingsDialog::applyTheme);

    m_colorSchemeCombo->addItems(ColorSchemes::names());
    m_colorSchemeCombo->setCurrentText(AppSettings::instance().colorScheme());
    // Colour scheme, font family, size... each control saves only its own
    // setting: saving them all together used to replace the font with
    // whatever the font box showed whenever the colour scheme was changed.
    connect(m_colorSchemeCombo, &QComboBox::currentTextChanged, this,
            [](const QString &name) { AppSettings::instance().setColorScheme(name); });

    // ScalableFonts excludes legacy bitmap/raster fonts (e.g. Windows'
    // own "Terminal" font) - see AppSettings::terminalFont()'s comment on
    // why one of those caused a real, reported GUI lag.
    m_fontCombo->setFontFilters(QFontComboBox::MonospacedFonts | QFontComboBox::ScalableFonts);
    m_fontCombo->setCurrentFont(AppSettings::instance().terminalFont());
    // The saved font may be one this machine doesn't have (settings copied
    // from another one, a font since removed). The box can only show an
    // installed font, so say what is going on - and leave the saved name alone
    // until the user actually picks another.
    m_fontNote->setWordWrap(true);
    const QString savedFamily = AppSettings::instance().terminalFontFamily();
    if (m_fontCombo->findText(savedFamily, Qt::MatchFixedString) < 0) {
        m_fontNote->setText(QStringLiteral("The saved font \"%1\" is not an installed fixed-width font; \"%2\" is used instead. "
                                           "Pick a font here to replace it.")
                                .arg(savedFamily, m_fontCombo->currentFont().family()));
    } else {
        m_fontNote->hide();
    }
    connect(m_fontCombo, &QFontComboBox::currentFontChanged, this, [this](const QFont &font) {
        AppSettings::instance().setTerminalFontFamily(font.family());
        m_fontNote->hide();
    });

    m_fontSizeSpin->setRange(AppSettings::kMinFontSize, AppSettings::kMaxFontSize);
    // zooming in a terminal (Ctrl+wheel, Ctrl++ / Ctrl+-) changes the same setting
    connect(&AppSettings::instance(), &AppSettings::terminalAppearanceChanged, this, [this] {
        const QSignalBlocker blocker(m_fontSizeSpin);
        m_fontSizeSpin->setValue(AppSettings::instance().terminalFont().pointSize());
    });
    m_fontSizeSpin->setValue(AppSettings::instance().terminalFont().pointSize());
    connect(m_fontSizeSpin, &QSpinBox::valueChanged, this, [](int size) { AppSettings::instance().setTerminalFontSize(size); });

    m_ligaturesCombo->addItem(QStringLiteral("Disabled - every character as it is"), false);
    m_ligaturesCombo->addItem(QStringLiteral("Enabled - the font may join characters (-> != >=)"), true);
    m_ligaturesCombo->setCurrentIndex(AppSettings::instance().terminalLigatures() ? 1 : 0);
    m_ligaturesCombo->setToolTip(QStringLiteral("Only fonts that have programming ligatures (Cascadia Code, Fira Code, JetBrains Mono...) are affected."));
    connect(m_ligaturesCombo, &QComboBox::currentIndexChanged, this,
            [this] { AppSettings::instance().setTerminalLigatures(m_ligaturesCombo->currentData().toBool()); });

    m_lineSpacingSpin->setRange(0, AppSettings::kMaxLineSpacing);
    m_lineSpacingSpin->setSuffix(QStringLiteral(" px"));
    m_lineSpacingSpin->setValue(AppSettings::instance().terminalLineSpacing());
    m_lineSpacingSpin->setToolTip(QStringLiteral("Extra space between the terminal's rows."));
    connect(m_lineSpacingSpin, &QSpinBox::valueChanged, this, [](int pixels) { AppSettings::instance().setTerminalLineSpacing(pixels); });

    for (const QString &name : KeyboardProfiles::names())
        m_keyboardProfileCombo->addItem(prettyProfileName(name), name);
    m_keyboardProfileCombo->setCurrentIndex(qMax(0, m_keyboardProfileCombo->findData(AppSettings::instance().defaultKeyboardProfile())));
    connect(m_keyboardProfileCombo, &QComboBox::currentIndexChanged, this, &SettingsDialog::applyKeyboardProfile);

    // --- Split panes: colours, padding, gap
    connect(m_activeColorButton, &QPushButton::clicked, this, [this] { pickPaneColor(true); });
    connect(m_inactiveColorButton, &QPushButton::clicked, this, [this] { pickPaneColor(false); });

    m_paddingSpin->setRange(AppSettings::kMinPanePadding, AppSettings::kMaxPanePadding);
    m_paddingSpin->setSuffix(QStringLiteral(" px"));
    m_paddingSpin->setValue(AppSettings::instance().panePadding());
    m_paddingSpin->setToolTip(QStringLiteral("Space between a pane's border and its terminal. 0 puts the terminal right against the border."));
    connect(m_paddingSpin, &QSpinBox::valueChanged, this, &SettingsDialog::applyPaneAppearance);

    m_gapSpin->setRange(AppSettings::kMinPaneGap, AppSettings::kMaxPaneGap);
    m_gapSpin->setSuffix(QStringLiteral(" px"));
    m_gapSpin->setValue(AppSettings::instance().paneGap());
    m_gapSpin->setToolTip(QStringLiteral("Width of the draggable gap between split panes. At 0 the panes touch and there is nothing to drag - resize them back with a gap of 1 or more."));
    connect(m_gapSpin, &QSpinBox::valueChanged, this, &SettingsDialog::applyPaneAppearance);

    // --- Mouse
    m_rightClickCombo->addItem(QStringLiteral("Show the pane menu"), static_cast<int>(AppSettings::RightClickAction::ShowMenu));
    m_rightClickCombo->addItem(QStringLiteral("Paste straight away"), static_cast<int>(AppSettings::RightClickAction::Paste));
    m_rightClickCombo->setCurrentIndex(qMax(0, m_rightClickCombo->findData(static_cast<int>(AppSettings::instance().rightClickAction()))));
    connect(m_rightClickCombo, &QComboBox::currentIndexChanged, this, &SettingsDialog::applyRightClickAction);

    // A labelled Disabled/Enabled choice, like the other rows (data: bool).
    m_copyOnSelectCombo->addItem(QStringLiteral("Disabled"), false);
    m_copyOnSelectCombo->addItem(QStringLiteral("Enabled - copy as soon as text is selected"), true);
    m_copyOnSelectCombo->setCurrentIndex(AppSettings::instance().copyOnSelect() ? 1 : 0);
    connect(m_copyOnSelectCombo, &QComboBox::currentIndexChanged, this,
            [this] { AppSettings::instance().setCopyOnSelect(m_copyOnSelectCombo->currentData().toBool()); });

    m_tabActivityCombo->addItem(QStringLiteral("Disabled"), false);
    m_tabActivityCombo->addItem(QStringLiteral("Enabled - halo on the tab's LED when it has unseen output"), true);
    m_tabActivityCombo->setCurrentIndex(AppSettings::instance().tabActivityIndicator() ? 1 : 0);
    connect(m_tabActivityCombo, &QComboBox::currentIndexChanged, this,
            [this] { AppSettings::instance().setTabActivityIndicator(m_tabActivityCombo->currentData().toBool()); });

    m_tabTitleCombo->addItem(QStringLiteral("The connection's name"), false);
    m_tabTitleCombo->addItem(QStringLiteral("The title set by the remote program"), true);
    m_tabTitleCombo->setCurrentIndex(AppSettings::instance().tabTitleFromProgram() ? 1 : 0);
    m_tabTitleCombo->setToolTip(QStringLiteral("A shell or program can set a window title (often user@host: directory).\n"
                                               "A tab renamed by hand keeps its name."));
    connect(m_tabTitleCombo, &QComboBox::currentIndexChanged, this,
            [this] { AppSettings::instance().setTabTitleFromProgram(m_tabTitleCombo->currentData().toBool()); });

    // --- Terminal
    m_scrollbackSpin->setRange(AppSettings::kMinScrollbackLines, AppSettings::kMaxScrollbackLines);
    m_scrollbackSpin->setSingleStep(1000);
    m_scrollbackSpin->setGroupSeparatorShown(true);
    m_scrollbackSpin->setSuffix(QStringLiteral(" lines"));
    m_scrollbackSpin->setValue(AppSettings::instance().scrollbackLines());
    m_scrollbackSpin->setToolTip(QStringLiteral("How much output each terminal keeps to scroll back to and search."));
    // On leaving the field, not on every digit typed: shrinking drops lines.
    connect(m_scrollbackSpin, &QSpinBox::editingFinished, this,
            [this] { AppSettings::instance().setScrollbackLines(m_scrollbackSpin->value()); });

    m_confirmPasteCombo->addItem(QStringLiteral("Paste straight away"), false);
    m_confirmPasteCombo->addItem(QStringLiteral("Ask first"), true);
    m_confirmPasteCombo->setCurrentIndex(AppSettings::instance().confirmMultilinePaste() ? 1 : 0);
    m_confirmPasteCombo->setToolTip(QStringLiteral("Several lines pasted into a shell run as commands, one after the other."));
    connect(m_confirmPasteCombo, &QComboBox::currentIndexChanged, this,
            [this] { AppSettings::instance().setConfirmMultilinePaste(m_confirmPasteCombo->currentData().toBool()); });

    m_bellCombo->addItem(QStringLiteral("Nothing"), static_cast<int>(AppSettings::BellAction::Nothing));
    m_bellCombo->addItem(QStringLiteral("Flash the tab and the taskbar"), static_cast<int>(AppSettings::BellAction::Flash));
    m_bellCombo->addItem(QStringLiteral("Flash and play the system sound"), static_cast<int>(AppSettings::BellAction::FlashAndSound));
    m_bellCombo->setCurrentIndex(qMax(0, m_bellCombo->findData(static_cast<int>(AppSettings::instance().bellAction()))));
    connect(m_bellCombo, &QComboBox::currentIndexChanged, this,
            [this] { AppSettings::instance().setBellAction(static_cast<AppSettings::BellAction>(m_bellCombo->currentData().toInt())); });

    refreshColorButtons();

    auto *form = new QFormLayout();
    form->addRow(QStringLiteral("App theme:"), m_themeCombo);
    form->addRow(QStringLiteral("Terminal color scheme:"), m_colorSchemeCombo);
    form->addRow(QStringLiteral("Terminal font:"), m_fontCombo);
    form->addRow(QString(), m_fontNote);
    form->addRow(QStringLiteral("Font size:"), m_fontSizeSpin);
    form->addRow(QStringLiteral("Line spacing:"), m_lineSpacingSpin);
    form->addRow(QStringLiteral("Font ligatures:"), m_ligaturesCombo);
    form->addRow(QStringLiteral("Default keyboard profile:"), m_keyboardProfileCombo);
    form->addRow(QStringLiteral("Tab activity:"), m_tabActivityCombo);
    form->addRow(QStringLiteral("Tab title:"), m_tabTitleCombo);

    auto *terminalHeading = new QLabel(QStringLiteral("<b>Terminal</b>"), this);
    form->addRow(terminalHeading);
    form->addRow(QStringLiteral("Scrollback:"), m_scrollbackSpin);
    form->addRow(QStringLiteral("Pasting several lines:"), m_confirmPasteCombo);
    form->addRow(QStringLiteral("Bell:"), m_bellCombo);

    auto *panesHeading = new QLabel(QStringLiteral("<b>Split panes</b>"), this);
    form->addRow(panesHeading);
    form->addRow(QStringLiteral("Active pane border:"), makeColorRow(m_activeColorButton, true));
    form->addRow(QStringLiteral("Other panes' border:"), makeColorRow(m_inactiveColorButton, false));
    form->addRow(QStringLiteral("Padding inside panes:"), m_paddingSpin);
    form->addRow(QStringLiteral("Gap between panes:"), m_gapSpin);

    auto *mouseHeading = new QLabel(QStringLiteral("<b>Mouse</b>"), this);
    form->addRow(mouseHeading);
    form->addRow(QStringLiteral("Right-click in a terminal:"), m_rightClickCombo);
    form->addRow(QStringLiteral("Copy on select:"), m_copyOnSelectCombo);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);

    // Sections down the left, one page each on the right. "General" is the
    // form above; Keyboard Shortcuts is a page of its own (ShortcutsPage).
    auto *generalPage = new QWidget(this);
    auto *generalLayout = new QVBoxLayout(generalPage);
    generalLayout->setContentsMargins(0, 0, 0, 0);
    generalLayout->addLayout(form);
    generalLayout->addStretch();

    auto *pages = new QStackedWidget(this);
    pages->addWidget(generalPage);
    pages->addWidget(new ShortcutsPage(this));

    auto *sections = new QListWidget(this);
    sections->addItems({QStringLiteral("General"), QStringLiteral("Keyboard Shortcuts")});
    sections->setFixedWidth(170);
    sections->setCurrentRow(0);
    connect(sections, &QListWidget::currentRowChanged, pages, &QStackedWidget::setCurrentIndex);

    auto *body = new QHBoxLayout();
    body->addWidget(sections);
    body->addWidget(pages, 1);

    auto *layout = new QVBoxLayout(this);
    layout->addLayout(body, 1);
    layout->addWidget(buttons);

    resize(780, 540);
}

void SettingsDialog::applyTheme()
{
    AppSettings::instance().setTheme(m_themeCombo->currentText());
    Theme::apply(m_themeCombo->currentText());
}

void SettingsDialog::applyKeyboardProfile()
{
    // Only affects new connections from here on - see AppSettings::
    // setDefaultKeyboardProfile()'s own comment.
    AppSettings::instance().setDefaultKeyboardProfile(m_keyboardProfileCombo->currentData().toString());
}

void SettingsDialog::applyPaneAppearance()
{
    AppSettings::instance().setPanePadding(m_paddingSpin->value());
    AppSettings::instance().setPaneGap(m_gapSpin->value());
}

void SettingsDialog::applyRightClickAction()
{
    AppSettings::instance().setRightClickAction(static_cast<AppSettings::RightClickAction>(m_rightClickCombo->currentData().toInt()));
}

void SettingsDialog::pickPaneColor(bool active)
{
    AppSettings &settings = AppSettings::instance();
    const QPalette palette = QApplication::palette();
    QColor current = active ? settings.resolvedActivePaneColor(palette) : settings.resolvedInactivePaneColor(palette);
    if (current.alpha() == 0) // currently "None" - start the chooser from something visible
        current = palette.color(QPalette::Highlight);

    // Cancel/Esc leaves things as they were; "Auto" and "None" are the
    // buttons next to each swatch.
    QColorDialog chooser(current, this);
    chooser.setWindowTitle(active ? QStringLiteral("Active pane border") : QStringLiteral("Other panes' border"));
    if (chooser.exec() != QDialog::Accepted)
        return;

    QColor chosen = chooser.selectedColor();
    chosen.setAlpha(255); // a picked colour is always solid - "None" is its own button
    if (active)
        settings.setActivePaneColor(chosen);
    else
        settings.setInactivePaneColor(chosen);
    refreshColorButtons();
}

void SettingsDialog::setPaneColorChoice(bool active, const QColor &value)
{
    if (active)
        AppSettings::instance().setActivePaneColor(value);
    else
        AppSettings::instance().setInactivePaneColor(value);
    refreshColorButtons();
}

QWidget *SettingsDialog::makeColorRow(QPushButton *colorButton, bool active)
{
    // [ swatch + hex ............ ] [Auto] [None]
    auto *autoButton = new QPushButton(QStringLiteral("Auto"), this);
    autoButton->setToolTip(QStringLiteral("Follow the theme"));
    connect(autoButton, &QPushButton::clicked, this, [this, active] { setPaneColorChoice(active, QColor()); });

    auto *noneButton = new QPushButton(QStringLiteral("None"), this);
    noneButton->setToolTip(QStringLiteral("No border"));
    connect(noneButton, &QPushButton::clicked, this, [this, active] { setPaneColorChoice(active, AppSettings::noColor()); });

    auto *row = new QWidget(this);
    auto *layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(colorButton, 1);
    layout->addWidget(autoButton);
    layout->addWidget(noneButton);
    return row;
}

void SettingsDialog::refreshColorButtons()
{
    // A swatch icon + text rather than a stylesheet background: the
    // stylesheet engine's colour defaults have burned this app's dark
    // theme before (see SftpDock's ".." button history).
    const AppSettings &settings = AppSettings::instance();
    const QPalette palette = QApplication::palette();

    auto setup = [&](QPushButton *button, const QColor &custom, const QColor &resolved) {
        QPixmap swatch(28, 14);
        swatch.fill(AppSettings::isNoColor(custom) ? palette.color(QPalette::Window) : resolved);
        QPainter p(&swatch);
        p.setPen(palette.color(QPalette::Mid));
        p.drawRect(swatch.rect().adjusted(0, 0, -1, -1));
        p.end();

        button->setIcon(QIcon(swatch));
        button->setText(AppSettings::isNoColor(custom) ? QStringLiteral("None (no border)")
                                                       : (custom.isValid() ? custom.name().toUpper() : QStringLiteral("Automatic (theme)")));
        button->setToolTip(QStringLiteral("Click to choose a colour"));
    };
    setup(m_activeColorButton, settings.activePaneColor(), settings.resolvedActivePaneColor(palette));
    setup(m_inactiveColorButton, settings.inactivePaneColor(), settings.resolvedInactivePaneColor(palette));
}
