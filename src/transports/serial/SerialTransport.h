#pragma once

#include <QSerialPort>

#include "SerialPortSettings.h"
#include "core/Transport.h"

// A COM port as a Transport. There is no remote "window size" concept for
// a serial line, so resize() is a no-op — unlike Telnet/SSH there is
// nothing to negotiate with the device on the other end.
class SerialTransport : public Transport
{
    Q_OBJECT

public:
    explicit SerialTransport(SerialPortSettings settings, QObject *parent = nullptr);

    void connectToHost() override;
    void disconnectFromHost() override;
    void resize(int cols, int rows) override;

    // The modem control lines, while the port is open.
    bool dtr() const;
    void setDtr(bool on);
    bool rts() const;
    void setRts(bool on);
    bool rtsIsOurs() const { return m_settings.flowControl != QSerialPort::HardwareControl; }
    // A break condition (the line held low) for a quarter of a second -
    // what many boot loaders and consoles take as "attention".
    void sendBreak();

    // What goes on the wire for what the terminal wants to send: each
    // carriage return (the Enter key) as the chosen line ending.
    static QByteArray outgoing(const QByteArray &data, SerialPortSettings::LineEnding lineEnding);

public slots:
    void write(const QByteArray &data) override;

private slots:
    void onReadyRead();
    void onError(QSerialPort::SerialPortError error);

private:
    SerialPortSettings m_settings;
    QSerialPort *m_port = nullptr;
};
