#ifndef BOMSETTINGSWINDOW_H
#define BOMSETTINGSWINDOW_H

#include "settingsmanager.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;

// The Settings window (spec §6.6): the few settings ordinary users change, each saved the moment
// it changes, and a button to the advanced dialog for everything else. It follows the settings
// as they change anywhere, and Bom's light or dark palette.
class BomSettingsWindow : public QDialog
{
    Q_OBJECT

public:
    explicit BomSettingsWindow(QWidget *parent = nullptr);

protected:
    bool event(QEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;

private:
    // Shows the stored values
    void syncFromSettings();

    void applyTheme();

    // Saves what the user picked in a combo box, unless it is what is stored already
    static void saveChoice(SettingsManager::Setting setting, const QComboBox *comboBox, int index);

    QLabel *titleLabel;
    QLabel *subtitleLabel;
    QComboBox *appearanceBox;
    QComboBox *sortBox;
    QCheckBox *loopCheckbox;
    QCheckBox *askDeleteCheckbox;
    // Not there in builds without the online version check
    QCheckBox *updateCheckbox;
    QPushButton *advancedButton;
};

#endif // BOMSETTINGSWINDOW_H
