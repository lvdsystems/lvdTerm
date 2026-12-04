#pragma once

#include <QStringList>
#include <QVector>

#include "ConnectionProfile.h"

// What the command line asks lvdterm to open when it starts:
//
//   lvdterm --profile NAME            a saved connection ("Folder/Name" too)
//   lvdterm ssh [user@]host[:port]    also ssh://user@host:port, -p PORT
//   lvdterm telnet host[:port]
//   lvdterm serial PORT [BAUD]        e.g. serial COM3 115200
//   lvdterm vnc host[:port]           a port below 100 is a display number
//   lvdterm rdp [user@]host[:port]
//
// Several can be given; each opens in its own tab. Passwords are never
// taken from the command line (other programs can read it): they are
// asked for.
namespace CommandLine
{
struct Request
{
    QStringList profileNames;               // --profile, in order
    QVector<ConnectionProfile> connections; // ssh/telnet/..., in order
    QStringList errors;                     // what could not be understood
    bool help = false;
    bool version = false;

    bool isEmpty() const { return profileNames.isEmpty() && connections.isEmpty(); }
};

// `arguments` without the program's name.
Request parse(const QStringList &arguments);

QString helpText();

// The saved connection --profile NAME means: its name, or its
// "folder/name", compared without regard to case. Null when there is
// none; *ambiguous is set when several have that name (the first is
// returned).
const ConnectionProfile *findProfile(const QVector<ConnectionProfile> &profiles, const QString &name, bool *ambiguous = nullptr);
} // namespace CommandLine
