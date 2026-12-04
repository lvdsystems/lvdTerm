#include "ConnectionEditDialog.h"

#include <QAbstractButton>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QStackedWidget>
#include <QVBoxLayout>

#include "SerialSettingsWidget.h"
#include "SshSettingsWidget.h"
#include "RdpSettingsWidget.h"
#include "VncSettingsWidget.h"
#include "core/AppSettings.h"
#include "terminal/ColorSchemes.h"
#include "terminal/KeyboardProfiles.h"

namespace
{
// KeyboardProfiles::names() returns lookup keys ("default", "linux",
// "vt100") - capitalize just for display, item data still carries the raw
// name ConnectionProfile::keyboardProfile/setKeyBindings() expect.
QString prettyProfileName(const QString &name)
{
    QString pretty = name;
    if (!pretty.isEmpty())
        pretty[0] = pretty[0].toUpper();
    return pretty;
}

// The keyboard-focusable widgets inside `root`, in their current Tab order
// (the window's focus chain filtered to root's descendants), each one
// resolved to what actually takes focus (its focus proxy), without repeats.
QList<QWidget *> focusChainOf(QWidget *root)
{
    QList<QWidget *> result;
    QWidget *start = root->window();
    QWidget *w = start;
    do {
        w = w->nextInFocusChain();
        if (!root->isAncestorOf(w))
            continue;
        QWidget *target = w;
        while (target->focusProxy())
            target = target->focusProxy();
        if ((target->focusPolicy() & Qt::TabFocus) && !result.contains(target))
            result.append(target);
    } while (w != start);
    return result;
}

// Makes Tab visit `widgets` in exactly this order.
void setTabChain(const QList<QWidget *> &widgets)
{
    for (qsizetype i = 1; i < widgets.size(); ++i) {
        if (widgets[i - 1] != widgets[i])
            QWidget::setTabOrder(widgets[i - 1], widgets[i]);
    }
}
} // namespace

namespace
{
// Index order in m_typeCombo/m_typeStack.
constexpr int kSerialIndex = 0;
constexpr int kTelnetIndex = 1;
constexpr int kSshIndex = 2;
constexpr int kLocalIndex = 3;
constexpr int kVncIndex = 4;
constexpr int kRdpIndex = 5;
} // namespace

ConnectionEditDialog::ConnectionEditDialog(QWidget *parent, const QString &defaultFolder, const QStringList &existingFolders)
    : QDialog(parent)
    , m_id(QUuid::createUuid())
    , m_nameEdit(new QLineEdit(this))
    , m_folderCombo(new QComboBox(this))
    , m_typeCombo(new QComboBox(this))
    , m_autoReconnectCheck(new QCheckBox(QStringLiteral("Reconnect automatically if the connection drops"), this))
    , m_keyboardProfileCombo(new QComboBox(this))
    , m_viewerCombo(new QComboBox(this))
    , m_colorSchemeCombo(new QComboBox(this))
    , m_fontSizeSpin(new QSpinBox(this))
    , m_logSessionCheck(new QCheckBox(QStringLiteral("Log session to file"), this))
    , m_logFilePathEdit(new QLineEdit(this))
    , m_logFileBrowseButton(new QPushButton(QStringLiteral("Browse..."), this))
    , m_logTimestampCheck(new QCheckBox(QStringLiteral("Include timestamp for each line"), this))
    , m_typeStack(new QStackedWidget(this))
    , m_serialWidget(new SerialSettingsWidget(this))
    , m_telnetHostEdit(new QLineEdit(this))
    , m_telnetPortSpin(new QSpinBox(this))
    , m_telnetRawModeCheck(new QCheckBox(QStringLiteral("Raw (no Telnet protocol negotiation)"), this))
    , m_sshWidget(new SshSettingsWidget(this))
    , m_localShellEdit(new QLineEdit(this))
    , m_vncWidget(new VncSettingsWidget(this))
    , m_rdpWidget(new RdpSettingsWidget(this))
{
    setWindowTitle(QStringLiteral("New Connection"));

    m_nameEdit->setPlaceholderText(QStringLiteral("shown in the connection tree"));
    m_folderCombo->setEditable(true);
    m_folderCombo->setInsertPolicy(QComboBox::NoInsert); // typed text is read back in profile(), not added to the list
    m_folderCombo->addItems(existingFolders);
    m_folderCombo->setEditText(defaultFolder);
    m_folderCombo->lineEdit()->setPlaceholderText(QStringLiteral("pick one, or type a new one (e.g. Work/Servers) - blank for the root"));
    m_folderCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_folderCombo->setMinimumContentsLength(24);

    m_typeCombo->addItem(QStringLiteral("Serial"));
    m_typeCombo->addItem(QStringLiteral("Telnet"));
    m_typeCombo->addItem(QStringLiteral("SSH"));
    m_typeCombo->addItem(QStringLiteral("Local Shell"));
    m_typeCombo->addItem(QStringLiteral("VNC"));
    m_typeCombo->addItem(QStringLiteral("RDP"));
    m_typeCombo->setCurrentIndex(kSshIndex); // most new connections are SSH; setProfile() overrides this when editing an existing one
    connect(m_typeCombo, &QComboBox::currentIndexChanged, this, &ConnectionEditDialog::updateTypeStack);

    m_autoReconnectCheck->setChecked(true);

    m_keyboardProfileCombo->addItem(QStringLiteral("(Use Default)"), QString());
    for (const QString &name : KeyboardProfiles::names())
        m_keyboardProfileCombo->addItem(prettyProfileName(name), name);

    m_viewerCombo->addItem(QStringLiteral("Terminal"), static_cast<int>(ConnectionProfile::Viewer::Terminal));
    m_viewerCombo->addItem(QStringLiteral("Hex"), static_cast<int>(ConnectionProfile::Viewer::Hex));

    // This connection's own look - to tell a production host from the rest
    // at a glance, say.
    m_colorSchemeCombo->addItem(QStringLiteral("(Use Default)"), QString());
    for (const QString &name : ColorSchemes::names())
        m_colorSchemeCombo->addItem(name, name);
    m_fontSizeSpin->setRange(AppSettings::kMinFontSize - 1, AppSettings::kMaxFontSize);
    m_fontSizeSpin->setSpecialValueText(QStringLiteral("(Use Default)"));
    m_fontSizeSpin->setSuffix(QStringLiteral(" pt"));
    m_fontSizeSpin->setValue(m_fontSizeSpin->minimum());

    m_logFilePathEdit->setPlaceholderText(QStringLiteral("where to write the log file"));
    m_logFilePathEdit->setToolTip(QStringLiteral("The name may contain %D (date), %T (time), %H (host or port) and %N (this connection's name),\n"
                                                 "for instance logs/%N_%D_%T.log - a new file for each session."));
    m_logMaxSizeSpin = new QSpinBox(this);
    m_logMaxSizeSpin->setRange(0, 100000);
    m_logMaxSizeSpin->setSpecialValueText(QStringLiteral("(No Limit)"));
    m_logMaxSizeSpin->setSuffix(QStringLiteral(" MB"));
    m_logMaxSizeSpin->setToolTip(QStringLiteral("Past this size the log is moved to \"<file>.1\" and a new one is started; the last five are kept"));
    connect(m_logFileBrowseButton, &QPushButton::clicked, this, &ConnectionEditDialog::browseLogFilePath);
    // Timestamps only make sense while logging is actually enabled -
    // greyed out (not hidden) so its own checked state stays visible/
    // preserved even while logging is temporarily off.
    auto updateLogFieldsEnabled = [this] {
        const bool on = m_logSessionCheck->isChecked();
        m_logFilePathEdit->setEnabled(on);
        m_logFileBrowseButton->setEnabled(on);
        m_logTimestampCheck->setEnabled(on);
        m_logMaxSizeSpin->setEnabled(on);
    };
    connect(m_logSessionCheck, &QCheckBox::toggled, this, updateLogFieldsEnabled);
    updateLogFieldsEnabled();

    auto *logFileRow = new QWidget(this);
    auto *logFileRowLayout = new QHBoxLayout(logFileRow);
    logFileRowLayout->setContentsMargins(0, 0, 0, 0);
    logFileRowLayout->addWidget(m_logFilePathEdit, 1);
    logFileRowLayout->addWidget(m_logFileBrowseButton);

    auto *telnetPage = new QWidget(this);
    auto *telnetForm = new QFormLayout(telnetPage);
    telnetForm->setContentsMargins(0, 0, 0, 0);
    m_telnetPortSpin->setRange(1, 65535);
    m_telnetPortSpin->setValue(23);
    telnetForm->addRow(QStringLiteral("Host:"), m_telnetHostEdit);
    telnetForm->addRow(QStringLiteral("Port:"), m_telnetPortSpin);
    telnetForm->addRow(QString(), m_telnetRawModeCheck);

    auto *localPage = new QWidget(this);
    auto *localForm = new QFormLayout(localPage);
    localForm->setContentsMargins(0, 0, 0, 0);
    m_localShellEdit->setPlaceholderText(QStringLiteral("blank = default shell ($SHELL / PowerShell)"));
    localForm->addRow(QStringLiteral("Shell:"), m_localShellEdit);

    m_typeStack->insertWidget(kSerialIndex, m_serialWidget);
    m_typeStack->insertWidget(kTelnetIndex, telnetPage);
    m_typeStack->insertWidget(kSshIndex, m_sshWidget);
    m_typeStack->insertWidget(kLocalIndex, localPage);
    m_typeStack->insertWidget(kVncIndex, m_vncWidget);
    m_typeStack->insertWidget(kRdpIndex, m_rdpWidget);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    // Name/Folder/Type, then immediately the type-specific fields
    // (host/port/username/authentication, via m_typeStack) - what a
    // connection actually connects *to* belongs right after choosing its
    // type, not after a run of secondary preferences (auto-reconnect,
    // keyboard, viewer, logging) that apply regardless of type.
    auto *topForm = new QFormLayout();
    topForm->addRow(QStringLiteral("Name:"), m_nameEdit);
    topForm->addRow(QStringLiteral("Folder:"), m_folderCombo);
    topForm->addRow(QStringLiteral("Type:"), m_typeCombo);

    auto *bottomForm = new QFormLayout();
    bottomForm->addRow(QString(), m_autoReconnectCheck);
    bottomForm->addRow(QStringLiteral("Keyboard:"), m_keyboardProfileCombo);
    bottomForm->addRow(QStringLiteral("Viewer:"), m_viewerCombo);
    bottomForm->addRow(QStringLiteral("Color scheme:"), m_colorSchemeCombo);
    bottomForm->addRow(QStringLiteral("Font size:"), m_fontSizeSpin);
    bottomForm->addRow(QString(), m_logSessionCheck);
    bottomForm->addRow(QStringLiteral("Log file:"), logFileRow);
    bottomForm->addRow(QStringLiteral("New log file every:"), m_logMaxSizeSpin);
    bottomForm->addRow(QString(), m_logTimestampCheck);

#ifdef _WIN32
    const QString secretsNoteText = QStringLiteral(
        "Saved passwords/passphrases are encrypted with your Windows account (DPAPI). "
        "That protects the file if it's copied elsewhere, but not against other software "
        "running as you on this PC - local storage is never fully safe.");
#else
    const QString secretsNoteText = QStringLiteral(
        "Saved passwords/passphrases are encrypted with a key kept in your login keyring. "
        "That protects the file if it's copied elsewhere, but not against other software "
        "running as you on this PC - local storage is never fully safe.");
#endif
    auto *dpapiNote = new QLabel(secretsNoteText, this);
    dpapiNote->setWordWrap(true);
    dpapiNote->setStyleSheet(QStringLiteral("color: palette(mid);"));

    auto *layout = new QVBoxLayout(this);
    layout->addLayout(topForm);
    layout->addWidget(m_typeStack);
    layout->addLayout(bottomForm);
    layout->addWidget(dpapiNote);
    layout->addWidget(buttons);

    // Tab follows the layout top to bottom: Name, Folder, Type, the chosen
    // type's own fields, then the general options and the buttons. Left to
    // creation order, Tab went from Type to the options at the bottom and
    // only then back up to Host/Port. The pages of every type are in the
    // chain; Tab only stops in the one that is showing.
    QList<QWidget *> chain{m_nameEdit, m_folderCombo, m_typeCombo};
    chain += focusChainOf(m_typeStack);
    chain += QList<QWidget *>{m_autoReconnectCheck, m_keyboardProfileCombo, m_viewerCombo, m_colorSchemeCombo, m_fontSizeSpin,
                              m_logSessionCheck,    m_logFilePathEdit,     m_logFileBrowseButton, m_logMaxSizeSpin, m_logTimestampCheck};
    for (QAbstractButton *button : buttons->buttons())
        chain.append(button);
    setTabChain(chain);

    updateTypeStack();
    m_nameEdit->setFocus();
}

void ConnectionEditDialog::updateTypeStack()
{
    m_typeStack->setCurrentIndex(m_typeCombo->currentIndex());
}

void ConnectionEditDialog::browseLogFilePath()
{
    const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Log Session To"), m_logFilePathEdit->text());
    if (!path.isEmpty())
        m_logFilePathEdit->setText(path);
}

ConnectionProfile::Type ConnectionEditDialog::indexToType(int index) const
{
    switch (index) {
    case kTelnetIndex:
        return ConnectionProfile::Type::Telnet;
    case kSshIndex:
        return ConnectionProfile::Type::Ssh;
    case kLocalIndex:
        return ConnectionProfile::Type::Local;
    case kVncIndex:
        return ConnectionProfile::Type::Vnc;
    case kRdpIndex:
        return ConnectionProfile::Type::Rdp;
    default:
        return ConnectionProfile::Type::Serial;
    }
}

int ConnectionEditDialog::typeToIndex(ConnectionProfile::Type type) const
{
    switch (type) {
    case ConnectionProfile::Type::Telnet:
        return kTelnetIndex;
    case ConnectionProfile::Type::Ssh:
        return kSshIndex;
    case ConnectionProfile::Type::Local:
        return kLocalIndex;
    case ConnectionProfile::Type::Vnc:
        return kVncIndex;
    case ConnectionProfile::Type::Rdp:
        return kRdpIndex;
    case ConnectionProfile::Type::Serial:
        return kSerialIndex;
    }
    return kSerialIndex;
}

void ConnectionEditDialog::setProfile(const ConnectionProfile &profile)
{
    setWindowTitle(QStringLiteral("Edit Connection"));

    m_id = profile.id;
    m_nameEdit->setText(profile.name);
    m_folderCombo->setEditText(profile.folder);
    m_autoReconnectCheck->setChecked(profile.autoReconnect);
    m_keyboardProfileCombo->setCurrentIndex(qMax(0, m_keyboardProfileCombo->findData(profile.keyboardProfile)));
    m_viewerCombo->setCurrentIndex(qMax(0, m_viewerCombo->findData(static_cast<int>(profile.viewer))));
    m_colorSchemeCombo->setCurrentIndex(qMax(0, m_colorSchemeCombo->findData(profile.colorScheme)));
    m_fontSizeSpin->setValue(profile.fontSize > 0 ? profile.fontSize : m_fontSizeSpin->minimum());
    m_logSessionCheck->setChecked(profile.logSessionToFile);
    m_logFilePathEdit->setText(profile.logFilePath);
    m_logTimestampCheck->setChecked(profile.logIncludeTimestamps);
    m_logMaxSizeSpin->setValue(profile.logMaxSizeMb);

    m_typeCombo->setCurrentIndex(typeToIndex(profile.type));
    updateTypeStack();

    switch (profile.type) {
    case ConnectionProfile::Type::Serial:
        m_serialWidget->setSettings(profile.serial);
        break;
    case ConnectionProfile::Type::Telnet:
        m_telnetHostEdit->setText(profile.telnetHost);
        m_telnetPortSpin->setValue(profile.telnetPort);
        m_telnetRawModeCheck->setChecked(profile.rawMode);
        break;
    case ConnectionProfile::Type::Ssh:
        m_sshWidget->setSettings(profile.ssh);
        break;
    case ConnectionProfile::Type::Local:
        m_localShellEdit->setText(profile.localShell);
        break;
    case ConnectionProfile::Type::Vnc:
        m_vncWidget->setSettings(profile.vnc);
        break;
    case ConnectionProfile::Type::Rdp:
        m_rdpWidget->setSettings(profile.rdp);
        break;
    }
}

ConnectionProfile ConnectionEditDialog::profile() const
{
    ConnectionProfile p;
    p.id = m_id;
    p.name = m_nameEdit->text().trimmed();
    // Normalised so "Work//Servers/ " and "/Work/Servers" are the same
    // folder as "Work/Servers" rather than a lookalike sibling.
    QStringList folderParts;
    for (const QString &part : m_folderCombo->currentText().split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
        if (!part.trimmed().isEmpty())
            folderParts << part.trimmed();
    }
    p.folder = folderParts.join(QLatin1Char('/'));
    p.type = indexToType(m_typeCombo->currentIndex());
    p.autoReconnect = m_autoReconnectCheck->isChecked();
    p.keyboardProfile = m_keyboardProfileCombo->currentData().toString();
    p.viewer = static_cast<ConnectionProfile::Viewer>(m_viewerCombo->currentData().toInt());
    p.colorScheme = m_colorSchemeCombo->currentData().toString();
    p.fontSize = m_fontSizeSpin->value() > m_fontSizeSpin->minimum() ? m_fontSizeSpin->value() : 0;
    p.logSessionToFile = m_logSessionCheck->isChecked();
    p.logFilePath = m_logFilePathEdit->text().trimmed();
    p.logIncludeTimestamps = m_logTimestampCheck->isChecked();
    p.logMaxSizeMb = m_logMaxSizeSpin->value();

    switch (p.type) {
    case ConnectionProfile::Type::Serial:
        p.serial = m_serialWidget->settings();
        break;
    case ConnectionProfile::Type::Telnet:
        p.telnetHost = m_telnetHostEdit->text().trimmed();
        p.telnetPort = static_cast<quint16>(m_telnetPortSpin->value());
        p.rawMode = m_telnetRawModeCheck->isChecked();
        break;
    case ConnectionProfile::Type::Ssh:
        p.ssh = m_sshWidget->settings();
        break;
    case ConnectionProfile::Type::Local:
        p.localShell = m_localShellEdit->text().trimmed();
        break;
    case ConnectionProfile::Type::Vnc:
        p.vnc = m_vncWidget->settings();
        break;
    case ConnectionProfile::Type::Rdp:
        p.rdp = m_rdpWidget->settings();
        break;
    }

    return p;
}
