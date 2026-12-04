#pragma once

#include <QSerialPort>
#include <QString>

// Plain value type describing how to open a COM port. Kept separate from
// SerialTransport so the connect dialog (and, later, saved connection
// profiles) can build/store one without depending on QSerialPort directly
// beyond its enums.
struct SerialPortSettings
{
    QString portName;
    qint32 baudRate = QSerialPort::Baud115200;
    QSerialPort::DataBits dataBits = QSerialPort::Data8;
    QSerialPort::Parity parity = QSerialPort::NoParity;
    QSerialPort::StopBits stopBits = QSerialPort::OneStop;
    QSerialPort::FlowControl flowControl = QSerialPort::NoFlowControl;

    // What the Enter key sends. Most devices take a carriage return; some
    // want a line feed, or both.
    enum class LineEnding
    {
        Cr,
        Lf,
        CrLf,
    };
    LineEnding lineEnding = LineEnding::Cr;
    // Show what is typed, for devices that don't echo it back.
    bool localEcho = false;
    // The modem control lines right after the port is opened (they can be
    // changed from the pane menu afterwards). RTS is the driver's business
    // with RTS/CTS flow control.
    bool dtr = true;
    bool rts = true;
};
