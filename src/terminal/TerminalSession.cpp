#include "TerminalSession.h"

#include "History.h"
#include "ScreenWindow.h"
#include "TerminalDisplay.h"
#include "core/Transport.h"

using Konsole::Emulation;
using Konsole::HistoryTypeBuffer;
using Konsole::TerminalDisplay;
using Konsole::Vt102Emulation;

TerminalSession::TerminalSession(QObject *parent)
    : QObject(parent)
    , m_emulation(new Vt102Emulation())
{
    m_emulation->setParent(this);
    m_emulation->setHistory(HistoryTypeBuffer(static_cast<unsigned int>(m_scrollbackLines)));
    m_emulation->setKeyBindings(QString()); // falls back to the built-in default translator

    connect(m_emulation, &Emulation::sendData, this, &TerminalSession::onEmulationSendData);
    connect(m_emulation, &Emulation::imageSizeChanged, this, [this](int, int) { updateTerminalSize(); });
    connect(m_emulation, &Emulation::titleChanged, this, &TerminalSession::titleChanged);
}

TerminalSession::~TerminalSession() = default;

void TerminalSession::setScrollbackLines(int lines)
{
    if (lines < 1 || lines == m_scrollbackLines)
        return;
    m_scrollbackLines = lines;
    m_emulation->setHistory(HistoryTypeBuffer(static_cast<unsigned int>(lines)));
}

void TerminalSession::setTransport(Transport *transport)
{
    if (m_transport == transport)
        return;

    if (m_transport)
        disconnect(m_transport, nullptr, this, nullptr);

    m_transport = transport;

    if (m_transport) {
        connect(m_transport, &Transport::readyRead, this, &TerminalSession::onTransportReadyRead);
        // A new transport (reconnect, respawn, changed settings) starts out
        // with its own default size (80x24): the view's size only reaches a
        // transport when it changes, so without this the remote side kept
        // the default until the window was next resized.
        updateTerminalSize();
    }
}

void TerminalSession::attachView(TerminalDisplay *view)
{
    m_view = view;

    // Emulation <-> view wiring, mirroring upstream Session::addView().
    connect(view, &TerminalDisplay::keyPressedSignal, this, [this](QKeyEvent *event, bool fromPaste) {
        m_handlingKey = true; // what it sends is the user's input - see userInput()
        m_emulation->sendKeyEvent(event, fromPaste);
        m_handlingKey = false;
    });
    connect(view, SIGNAL(mouseSignal(int, int, int, int)), m_emulation, SLOT(sendMouseEvent(int, int, int, int)));
    connect(view, SIGNAL(sendStringToEmu(const char *)), m_emulation, SLOT(sendString(const char *)));

    connect(m_emulation, &Emulation::programUsesMouseChanged, view, &TerminalDisplay::setUsesMouse);
    view->setUsesMouse(m_emulation->programUsesMouse());

    connect(m_emulation, &Emulation::programBracketedPasteModeChanged, view, &TerminalDisplay::setBracketedPasteMode);
    view->setBracketedPasteMode(m_emulation->programBracketedPasteMode());

    connect(m_emulation, &Emulation::stateSet, this, [this](int state) {
        if (state == Konsole::NOTIFYBELL)
            emit bellRequest(QString());
    });

    view->setScreenWindow(m_emulation->createWindow());

    // Also part of upstream's Session::addView() wiring - without it,
    // TerminalDisplay::selectionChanged() (which re-emits copyAvailable(),
    // see TerminalView's auto-copy-on-select hookup) never fires, since
    // it's a plain public slot rather than something the display connects
    // to its own screen window internally.
    connect(view->screenWindow(), &Konsole::ScreenWindow::selectionChanged, view, &TerminalDisplay::selectionChanged);

    connect(view, SIGNAL(changedContentSizeSignal(int, int)), this, SLOT(onViewSizeChanged(int, int)));

    updateTerminalSize();
}

void TerminalSession::onTransportReadyRead(const QByteArray &data)
{
    m_emulation->receiveData(data.constData(), data.size());
}

void TerminalSession::onEmulationSendData(const char *data, int len)
{
    const QByteArray bytes(data, len);
    if (m_transport)
        m_transport->write(bytes);
    if (m_handlingKey)
        emit userInput(bytes);
}

void TerminalSession::onViewSizeChanged(int /*height*/, int /*width*/)
{
    updateTerminalSize();
}

void TerminalSession::updateTerminalSize()
{
    if (!m_view)
        return;

    const int lines = m_view->lines();
    const int columns = m_view->columns();

    if (lines < 1 || columns < 1)
        return;

    m_emulation->setImageSize(lines, columns);

    if (m_transport)
        m_transport->resize(columns, lines);
}
