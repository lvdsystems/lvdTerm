#pragma once

#include <QWidget>

#include "core/ConnectionProfile.h"

class QLabel;
class QLineEdit;
class ProfileStore;
class ProfileTreeWidget;

// Shown as a new pane's content the instant Split Right/Down fires, before
// any connection is chosen: a non-modal, in-pane picker.
//
// - A search box, which has the keyboard from the start: typing filters the
//   saved connections (every word must match the name, folder, host, user
//   or type), Up/Down move through what is shown, Enter connects, Esc
//   cancels the split.
// - The quick choices: the same connection as the pane being split, a local
//   shell, or a new connection of any type.
// - The saved connections as the same folder tree as the Saved Connections
//   dock (ProfileTreeWidget), with the ones used last in a "Recent" group.
//
// This class knows nothing about Transport/how a connection actually gets
// made - it only reports what the user picked. MainWindow (which already
// owns that construction logic) turns a signal into a real pane - see
// MainWindow::splitActivePane()/finishSplitWithResult().
class SplitPicker : public QWidget
{
    Q_OBJECT

public:
    explicit SplitPicker(ProfileStore *store, QWidget *parent = nullptr);

    QSize minimumSizeHint() const override { return QSize(60, 60); } // a small pane is still a pane

signals:
    void duplicateRequested();
    void profileChosen(const ConnectionProfile &profile);
    void newSerialRequested();
    void newTelnetRequested();
    void newSshRequested();
    void newVncRequested();
    void newRdpRequested();
    void newLocalRequested();
    void cancelled();

protected:
    void keyPressEvent(QKeyEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void updateStatus();

    QLineEdit *m_search = nullptr;
    ProfileTreeWidget *m_tree = nullptr;
    QLabel *m_status = nullptr;
    bool m_haveProfiles = false;
};
