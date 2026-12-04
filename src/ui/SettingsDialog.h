#pragma once

#include <QDialog>

class QColor;
class QComboBox;
class QFontComboBox;
class QLabel;
class QPushButton;
class QSpinBox;

// Appearance and mouse settings - applies live via AppSettings as the user changes
// each control, so open terminal panes update immediately rather than
// needing an OK/Apply step.
class SettingsDialog : public QDialog
{
    Q_OBJECT

public:
    explicit SettingsDialog(QWidget *parent = nullptr);

private:
    void applyTheme();
    void applyKeyboardProfile();
    void applyPaneAppearance();
    void applyRightClickAction();
    void pickPaneColor(bool active); // opens a colour chooser, then applies it live
    void setPaneColorChoice(bool active, const QColor &value); // invalid = Auto, AppSettings::noColor() = None
    QWidget *makeColorRow(QPushButton *colorButton, bool active);
    void refreshColorButtons();

    QComboBox *m_themeCombo = nullptr;
    QComboBox *m_colorSchemeCombo = nullptr;
    QFontComboBox *m_fontCombo = nullptr;
    QSpinBox *m_fontSizeSpin = nullptr;
    QLabel *m_fontNote = nullptr; // shown while the saved font is one that isn't installed
    QComboBox *m_ligaturesCombo = nullptr;
    QSpinBox *m_lineSpacingSpin = nullptr;
    QComboBox *m_keyboardProfileCombo = nullptr;

    QPushButton *m_activeColorButton = nullptr;
    QPushButton *m_inactiveColorButton = nullptr;
    QSpinBox *m_paddingSpin = nullptr;
    QSpinBox *m_gapSpin = nullptr;
    QComboBox *m_rightClickCombo = nullptr;
    QComboBox *m_copyOnSelectCombo = nullptr;
    QComboBox *m_tabActivityCombo = nullptr;
    QComboBox *m_tabTitleCombo = nullptr;
    QSpinBox *m_scrollbackSpin = nullptr;
    QComboBox *m_confirmPasteCombo = nullptr;
    QComboBox *m_bellCombo = nullptr;
};
