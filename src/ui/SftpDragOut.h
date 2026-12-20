#pragma once

#include <functional>
#include <memory>

#include <QPixmap>
#include <QStringList>
#include <QWidget>

#include "sftp/SftpFileSource.h"

struct IDataObject;

// Dragging remote files out to Windows Explorer (Windows only).
//
// The drag starts at once, with nothing downloaded: Explorer is offered
// "virtual files" (CFSTR_FILEDESCRIPTOR / CFSTR_FILECONTENTS) and, after the
// drop, reads them itself while it copies, with its own progress window.
// That copy runs in the background (IDataObjectAsyncCapability), and the
// reads don't pass through the GUI thread, so lvdterm stays usable.
//
// Only programs that take virtual files accept the drop - Explorer, the
// desktop, most mail programs - not those that want a file already on disk.
namespace SftpDragOut
{
// Runs the drag from a mouse move with the left button down; returns when the
// button is released. `window` is the top-level window the drag starts in.
// `report` gets a line for the status bar, also later on, when a copy in the
// background ends; always on the GUI thread.
void exec(WId window, const std::shared_ptr<SftpFileSource> &source, const QStringList &remotePaths, const QPixmap &image,
          const std::function<void(const QString &)> &report);

// What exec() drags, with one reference for the caller. Apart for the tests.
IDataObject *createDataObject(const std::shared_ptr<SftpFileSource> &source, const QStringList &remotePaths,
                              const std::function<void(const QString &)> &report);
} // namespace SftpDragOut
