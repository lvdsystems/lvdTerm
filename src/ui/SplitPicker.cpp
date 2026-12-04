#include "SplitPicker.h"

#include <QAction>
#include <QFont>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QToolBar>
#include <QVBoxLayout>

#include "ProfileTreeWidget.h"
#include "core/ProfileStore.h"

SplitPicker::SplitPicker(ProfileStore *store, QWidget *parent)
    : QWidget(parent)
    , m_search(new QLineEdit(this))
    , m_tree(new ProfileTreeWidget(store, this))
    , m_status(new QLabel(this))
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->setSpacing(6);

    auto *heading = new QLabel(QStringLiteral("New pane - connect to:"), this);
    QFont headingFont = heading->font();
    headingFont.setBold(true);
    heading->setFont(headingFont);
    heading->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed); // may be cut short: the pane decides the width
    layout->addWidget(heading);

    m_search->setPlaceholderText(QStringLiteral("Search saved connections (name, folder, host, user)"));
    m_search->setClearButtonEnabled(true);
    m_search->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    m_search->installEventFilter(this);
    layout->addWidget(m_search);
    // Whoever gives the picker the focus (MainWindow, right after the split)
    // puts the cursor in the search box.
    setFocusProxy(m_search);

    // The quick choices. A tool bar, so that in a narrow pane what doesn't
    // fit moves into its ">>" menu instead of forcing the pane wider.
    auto *quick = new QToolBar(this);
    quick->setIconSize(QSize(16, 16));
    quick->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    quick->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    QAction *same = quick->addAction(QStringLiteral("Same as This Pane"));
    same->setToolTip(QStringLiteral("Open the connection of the pane being split once more"));
    connect(same, &QAction::triggered, this, &SplitPicker::duplicateRequested);
    quick->addSeparator();

    using Type = ConnectionProfile::Type;
    struct Choice
    {
        Type type;
        const char *text;
        void (SplitPicker::*signal)();
    };
    for (const Choice &choice : {Choice{Type::Local, "Local Shell", &SplitPicker::newLocalRequested},
                                 Choice{Type::Ssh, "SSH...", &SplitPicker::newSshRequested},
                                 Choice{Type::Telnet, "Telnet...", &SplitPicker::newTelnetRequested},
                                 Choice{Type::Serial, "Serial...", &SplitPicker::newSerialRequested},
                                 Choice{Type::Vnc, "VNC...", &SplitPicker::newVncRequested},
                                 Choice{Type::Rdp, "RDP...", &SplitPicker::newRdpRequested}}) {
        QAction *action = quick->addAction(ProfileTreeWidget::typeIcon(choice.type), QString::fromLatin1(choice.text));
        action->setToolTip(choice.type == Type::Local ? QStringLiteral("A shell on this computer")
                                                      : QStringLiteral("A new %1 connection").arg(ProfileTreeWidget::typeName(choice.type)));
        connect(action, &QAction::triggered, this, choice.signal);
    }
    layout->addWidget(quick);

    m_haveProfiles = !store->profiles().isEmpty();
    m_tree->setShowRecent(true);
    m_tree->setShowSummary(true);
    m_tree->installEventFilter(this);
    layout->addWidget(m_tree, 1);
    connect(m_tree, &ProfileTreeWidget::profileActivated, this, &SplitPicker::profileChosen);
    connect(m_tree, &ProfileTreeWidget::shownConnectionsChanged, this, [this] { updateStatus(); });
    connect(m_search, &QLineEdit::textChanged, m_tree, &ProfileTreeWidget::setFilter);
    connect(store, &ProfileStore::changed, this, [this, store] {
        m_haveProfiles = !store->profiles().isEmpty();
        updateStatus();
    });

    auto *bottom = new QHBoxLayout();
    m_status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    m_status->setEnabled(false); // dimmed: a hint, not a message
    bottom->addWidget(m_status, 1);
    auto *cancelButton = new QPushButton(QStringLiteral("Cancel"), this);
    cancelButton->setAutoDefault(false);
    connect(cancelButton, &QPushButton::clicked, this, &SplitPicker::cancelled);
    bottom->addWidget(cancelButton);
    layout->addLayout(bottom);

    updateStatus();
}

void SplitPicker::updateStatus()
{
    if (!m_haveProfiles)
        m_status->setText(QStringLiteral("No saved connections yet - pick a type above."));
    else if (!m_tree->filter().isEmpty() && m_tree->shownConnections() == 0)
        m_status->setText(QStringLiteral("No saved connection matches \"%1\".").arg(m_tree->filter()));
    else if (!m_tree->filter().isEmpty())
        m_status->setText(QStringLiteral("%1 found - Enter connects to the selected one.").arg(m_tree->shownConnections()));
    else
        m_status->setText(QStringLiteral("Type to search - Up/Down select - Enter connects - Esc cancels."));
}

bool SplitPicker::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() != QEvent::KeyPress)
        return QWidget::eventFilter(watched, event);
    auto *key = static_cast<QKeyEvent *>(event);

    if (watched == m_search) {
        // The search box keeps the focus; these keys act on the list below it.
        switch (key->key()) {
        case Qt::Key_Down:
            m_tree->moveSelection(1);
            return true;
        case Qt::Key_Up:
            m_tree->moveSelection(-1);
            return true;
        case Qt::Key_PageDown:
            m_tree->moveSelection(8);
            return true;
        case Qt::Key_PageUp:
            m_tree->moveSelection(-8);
            return true;
        case Qt::Key_Return:
        case Qt::Key_Enter:
            m_tree->activateCurrent();
            return true;
        case Qt::Key_Escape:
            emit cancelled();
            return true;
        default:
            break;
        }
    } else if (watched == m_tree) {
        // Typing while the list has the focus (after a click in it) searches too.
        const QString text = key->text();
        const bool plainKey = (key->modifiers() & ~(Qt::ShiftModifier | Qt::KeypadModifier)) == Qt::NoModifier;
        if (plainKey && text.size() == 1 && text.at(0).isPrint() && text.at(0) != QLatin1Char(' ')) {
            m_search->setFocus();
            m_search->insert(text);
            return true;
        }
        if (key->key() == Qt::Key_Backspace && !m_search->text().isEmpty()) {
            m_search->setFocus();
            m_search->backspace();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void SplitPicker::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape) {
        emit cancelled();
        return;
    }
    QWidget::keyPressEvent(event);
}
