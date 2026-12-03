#ifndef BOMSETTINGSWINDOW_H
#define BOMSETTINGSWINDOW_H

#include "settingsmanager.h"

#include <QDialog>

class BomPopup;
class BomRowButton;
class BomSwitch;
class QComboBox;
class QLabel;

// The Settings window (spec §6.6, the owner's candidate A): the few settings ordinary users change,
// as rows on grouped cards, each saved the moment it changes, and a row to the advanced dialog for
// everything else. It follows the settings as they change anywhere, and Bom's light or dark look.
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

    QLabel *appearanceLabel;
    QLabel *sortLabel;
    BomPopup *appearanceBox;
    BomPopup *sortBox;
    BomSwitch *loopCheckbox;
    BomSwitch *askDeleteCheckbox;
    // Not there in builds without the online version check
    BomSwitch *updateCheckbox;
    BomRowButton *advancedButton;
    QLabel *captionLabel;
};

#endif // BOMSETTINGSWINDOW_H
