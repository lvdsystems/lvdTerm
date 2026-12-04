#include "SshSettingsWidget.h"

#include <QCheckBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStandardPaths>

SshSettingsWidget::SshSettingsWidget(QWidget *parent)
    : QWidget(parent)
    , m_hostEdit(new QLineEdit(this))
    , m_portSpin(new QSpinBox(this))
    , m_usernameEdit(new QLineEdit(this))
    , m_promptUsernameCheck(new QCheckBox(QStringLiteral("Ask each time"), this))
    , m_passwordRadio(new QRadioButton(QStringLiteral("Password"), this))
    , m_keyRadio(new QRadioButton(QStringLiteral("Private key"), this))
    , m_agentRadio(new QRadioButton(QStringLiteral("SSH agent"), this))
    , m_authStack(new QStackedWidget(this))
    , m_passwordEdit(new QLineEdit(this))
    , m_promptPasswordCheck(new QCheckBox(QStringLiteral("Ask each time"), this))
    , m_keyPathEdit(new QLineEdit(this))
    , m_passphraseEdit(new QLineEdit(this))
    , m_forwardX11Check(new QCheckBox(QStringLiteral("Forward X11 (display remote graphical programs locally)"), this))
{
    m_forwardX11Check->setChecked(true);
    m_hostEdit->setPlaceholderText(QStringLiteral("hostname or IP address"));
    m_portSpin->setRange(1, 65535);
    m_portSpin->setValue(22);

    // Deliberately independent of just leaving the field blank: a blank
    // *saved* password is still a real, distinct choice (some servers
    // genuinely allow it) from "don't save one, ask me at connect time" -
    // collapsing the two meant there was no way to express the former,
    // and a connection with neither ended up silently trying a blank
    // password and failing as if it were simply wrong.
    connect(m_promptUsernameCheck, &QCheckBox::toggled, m_usernameEdit, &QLineEdit::setDisabled);
    connect(m_promptPasswordCheck, &QCheckBox::toggled, m_passwordEdit, &QLineEdit::setDisabled);

    auto *usernameRow = new QWidget(this);
    auto *usernameLayout = new QHBoxLayout(usernameRow);
    usernameLayout->setContentsMargins(0, 0, 0, 0);
    usernameLayout->addWidget(m_usernameEdit, 1);
    usernameLayout->addWidget(m_promptUsernameCheck);

    m_passwordRadio->setChecked(true);
    connect(m_passwordRadio, &QRadioButton::toggled, this, &SshSettingsWidget::updateAuthStack);
    connect(m_keyRadio, &QRadioButton::toggled, this, &SshSettingsWidget::updateAuthStack);
    m_agentRadio->setToolTip(QStringLiteral("The keys held by the SSH agent running on this computer"));

    auto *authMethodRow = new QWidget(this);
    auto *authMethodLayout = new QHBoxLayout(authMethodRow);
    authMethodLayout->setContentsMargins(0, 0, 0, 0);
    authMethodLayout->addWidget(m_passwordRadio);
    authMethodLayout->addWidget(m_keyRadio);
    authMethodLayout->addWidget(m_agentRadio);
    authMethodLayout->addStretch();

    m_passwordEdit->setEchoMode(QLineEdit::Password);

    auto *passwordRow = new QWidget(this);
    auto *passwordRowLayout = new QHBoxLayout(passwordRow);
    passwordRowLayout->setContentsMargins(0, 0, 0, 0);
    passwordRowLayout->addWidget(m_passwordEdit, 1);
    passwordRowLayout->addWidget(m_promptPasswordCheck);

    auto *passwordPage = new QWidget(this);
    auto *passwordForm = new QFormLayout(passwordPage);
    passwordForm->setContentsMargins(0, 0, 0, 0);
    passwordForm->addRow(QStringLiteral("Password:"), passwordRow);

    m_keyPathEdit->setPlaceholderText(QStringLiteral("path to private key file"));
    auto *browseButton = new QPushButton(QStringLiteral("Browse..."), this);
    connect(browseButton, &QPushButton::clicked, this, &SshSettingsWidget::browseForKeyFile);

    auto *keyPathRow = new QWidget(this);
    auto *keyPathLayout = new QHBoxLayout(keyPathRow);
    keyPathLayout->setContentsMargins(0, 0, 0, 0);
    keyPathLayout->addWidget(m_keyPathEdit, 1);
    keyPathLayout->addWidget(browseButton);

    m_passphraseEdit->setEchoMode(QLineEdit::Password);

    auto *keyPage = new QWidget(this);
    auto *keyForm = new QFormLayout(keyPage);
    keyForm->setContentsMargins(0, 0, 0, 0);
    keyForm->addRow(QStringLiteral("Key file:"), keyPathRow);
    keyForm->addRow(QStringLiteral("Passphrase:"), m_passphraseEdit);

    m_authStack->addWidget(passwordPage);
    m_authStack->addWidget(keyPage);

    // Nothing to fill in for the agent: it holds the keys.
#ifdef _WIN32
    auto *agentNote = new QLabel(QStringLiteral("Uses the keys of the OpenSSH Authentication Agent service, or of Pageant."), this);
#else
    auto *agentNote = new QLabel(QStringLiteral("Uses the keys of the running ssh-agent (SSH_AUTH_SOCK)."), this);
#endif
    agentNote->setWordWrap(true);
    agentNote->setEnabled(false); // dimmed: a note
    m_authStack->addWidget(agentNote);

    auto *form = new QFormLayout(this);
    form->setContentsMargins(0, 0, 0, 0);
    form->addRow(QStringLiteral("Host:"), m_hostEdit);
    form->addRow(QStringLiteral("Port:"), m_portSpin);
    form->addRow(QStringLiteral("Username:"), usernameRow);
    form->addRow(QStringLiteral("Authenticate with:"), authMethodRow);
    form->addRow(m_authStack);
    form->addRow(m_forwardX11Check);
#ifdef Q_OS_WIN
    // lvdterm bundles no X server: on Windows one has to be installed
    // separately (on Linux the desktop's own is used).
    auto *x11Note = new QLabel(
        QStringLiteral("Requires a local X server installed: "
                       "<a href=\"https://sourceforge.net/projects/vcxsrv/\">get VcXsrv</a>"),
        this);
    x11Note->setOpenExternalLinks(true);
    x11Note->setWordWrap(true);
    form->addRow(x11Note);
#endif

    // Tab follows the layout: Browse... sits right of the key path, before
    // Passphrase (it is created after Passphrase, which Tab would follow).
    setTabOrder(m_keyPathEdit, browseButton);

    updateAuthStack();
}

void SshSettingsWidget::updateAuthStack()
{
    m_authStack->setCurrentIndex(m_passwordRadio->isChecked() ? 0 : m_keyRadio->isChecked() ? 1 : 2);
}

void SshSettingsWidget::browseForKeyFile()
{
    const QString startDir = QStandardPaths::writableLocation(QStandardPaths::HomeLocation) + QStringLiteral("/.ssh");
    const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("Select Private Key"), startDir);
    if (!path.isEmpty())
        m_keyPathEdit->setText(path);
}

SshConnectionSettings SshSettingsWidget::settings() const
{
    SshConnectionSettings s;
    s.host = m_hostEdit->text().trimmed();
    s.port = static_cast<quint16>(m_portSpin->value());
    s.username = m_usernameEdit->text().trimmed();
    s.promptForUsername = m_promptUsernameCheck->isChecked();
    s.forwardX11 = m_forwardX11Check->isChecked();

    if (m_keyRadio->isChecked()) {
        s.authMethod = SshConnectionSettings::AuthMethod::PublicKey;
        s.privateKeyPath = m_keyPathEdit->text().trimmed();
        s.passphrase = m_passphraseEdit->text();
    } else if (m_agentRadio->isChecked()) {
        s.authMethod = SshConnectionSettings::AuthMethod::Agent;
    } else {
        s.authMethod = SshConnectionSettings::AuthMethod::Password;
        s.password = m_passwordEdit->text();
        s.promptForPassword = m_promptPasswordCheck->isChecked();
    }

    return s;
}

void SshSettingsWidget::setSettings(const SshConnectionSettings &settings)
{
    m_hostEdit->setText(settings.host);
    m_portSpin->setValue(settings.port);
    m_usernameEdit->setText(settings.username);
    m_promptUsernameCheck->setChecked(settings.promptForUsername);
    m_forwardX11Check->setChecked(settings.forwardX11);

    if (settings.authMethod == SshConnectionSettings::AuthMethod::PublicKey) {
        m_keyRadio->setChecked(true);
        m_keyPathEdit->setText(settings.privateKeyPath);
        m_passphraseEdit->setText(settings.passphrase);
    } else if (settings.authMethod == SshConnectionSettings::AuthMethod::Agent) {
        m_agentRadio->setChecked(true);
    } else {
        m_passwordRadio->setChecked(true);
        m_passwordEdit->setText(settings.password);
        m_promptPasswordCheck->setChecked(settings.promptForPassword);
    }
    updateAuthStack();
}
