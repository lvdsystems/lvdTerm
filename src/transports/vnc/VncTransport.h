#pragma once

#include <memory>

#include "core/Transport.h"
#include "VncConnectionSettings.h"

class VncClient;

// Gives a VNC session the same lifecycle every other pane has (state,
// connect/disconnect, errors - so auto-reconnect, the status strip and tab
// icon all work unchanged). There is no byte stream to speak of: the
// pixels travel from client() straight to the pane's VncWidget, and
// write()/resize() have nothing to do.
class VncTransport : public Transport
{
    Q_OBJECT

public:
    // What the user typed at a prompt, kept for as long as the pane lives so
    // that its reconnects don't ask again. Shared by the transports one pane
    // goes through (see MainWindow's factories); never saved.
    struct Remembered
    {
        QString password;      // VNC authentication
        QString plainUser;     // VeNCrypt *Plain
        QString plainPassword;
        bool havePlain = false;
    };

    explicit VncTransport(VncConnectionSettings settings, QObject *parent = nullptr);
    VncTransport(VncConnectionSettings settings, std::shared_ptr<Remembered> remembered, QObject *parent = nullptr);

    void connectToHost() override;
    void disconnectFromHost() override;
    void resize(int, int) override {}

    VncClient *client() const { return m_client; }

public slots:
    void write(const QByteArray &) override {}

private:
    VncConnectionSettings m_settings;
    VncClient *m_client = nullptr;
    std::shared_ptr<Remembered> m_remembered;
    Remembered m_typed;          // typed during this attempt; remembered once it got us in
    bool m_usedRemembered = false; // this attempt answered a prompt from m_remembered
};
