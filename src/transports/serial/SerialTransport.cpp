#include "SerialTransport.h"

#include <QTimer>

SerialTransport::SerialTransport(SerialPortSettings settings, QObject *parent)
    : Transport(parent)
    , m_settings(std::move(settings))
    , m_port(new QSerialPort(this))
{
    connect(m_port, &QSerialPort::readyRead, this, &SerialTransport::onReadyRead);
    connect(m_port, &QSerialPort::errorOccurred, this, &SerialTransport::onError);
}

void SerialTransport::connectToHost()
{
    if (m_port->isOpen())
        return;

    setState(State::Connecting);

    m_port->setPortName(m_settings.portName);
    m_port->setBaudRate(m_settings.baudRate);
    m_port->setDataBits(m_settings.dataBits);
    m_port->setParity(m_settings.parity);
    m_port->setStopBits(m_settings.stopBits);
    m_port->setFlowControl(m_settings.flowControl);

    if (!m_port->open(QIODevice::ReadWrite)) {
        emit errorOccurred(m_port->errorString());
        setState(State::Error);
        return;
    }

    m_port->setDataTerminalReady(m_settings.dtr);
    if (rtsIsOurs())
        m_port->setRequestToSend(m_settings.rts);

    setState(State::Connected);
}

bool SerialTransport::dtr() const
{
    return m_port->isOpen() && m_port->isDataTerminalReady();
}

void SerialTransport::setDtr(bool on)
{
    if (m_port->isOpen())
        m_port->setDataTerminalReady(on);
}

bool SerialTransport::rts() const
{
    return m_port->isOpen() && m_port->isRequestToSend();
}

void SerialTransport::setRts(bool on)
{
    if (m_port->isOpen() && rtsIsOurs())
        m_port->setRequestToSend(on);
}

void SerialTransport::sendBreak()
{
    if (!m_port->isOpen())
        return;
    m_port->setBreakEnabled(true);
    QTimer::singleShot(250, m_port, [port = m_port] {
        if (port->isOpen())
            port->setBreakEnabled(false);
    });
}

QByteArray SerialTransport::outgoing(const QByteArray &data, SerialPortSettings::LineEnding lineEnding)
{
    if (lineEnding == SerialPortSettings::LineEnding::Cr || !data.contains('\r'))
        return data;
    QByteArray result = data;
    result.replace('\r', lineEnding == SerialPortSettings::LineEnding::Lf ? QByteArray("\n") : QByteArray("\r\n"));
    return result;
}

void SerialTransport::disconnectFromHost()
{
    if (m_port->isOpen())
        m_port->close();
    setState(State::Disconnected);
}

void SerialTransport::resize(int /*cols*/, int /*rows*/)
{
    // No window-size concept on a serial line.
}

void SerialTransport::write(const QByteArray &data)
{
    if (!m_port->isOpen())
        return;
    m_port->write(outgoing(data, m_settings.lineEnding));
    if (m_settings.localEcho) {
        // As the device would echo it: Enter also goes to the next line.
        QByteArray echo = data;
        echo.replace('\r', QByteArray("\r\n"));
        emit readyRead(echo);
    }
}

void SerialTransport::onReadyRead()
{
    emit readyRead(m_port->readAll());
}

void SerialTransport::onError(QSerialPort::SerialPortError error)
{
    if (error == QSerialPort::NoError)
        return;

    emit errorOccurred(m_port->errorString());

    // ResourceError typically means the device went away (unplugged, other
    // end of a virtual pair closed, etc.) — treat that as a disconnect
    // rather than leaving the transport stuck in a broken "connected" state.
    if (error == QSerialPort::ResourceError) {
        m_port->close();
        setState(State::Disconnected);
    } else {
        setState(State::Error);
    }
}
