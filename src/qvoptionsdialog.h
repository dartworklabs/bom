#ifndef QVOPTIONSDIALOG_H
#define QVOPTIONSDIALOG_H

#include "qvshortcutdialog.h"
#include "settingsmanager.h"

#include <QDialog>
#include <QCheckBox>
#include <QRadioButton>
#include <QComboBox>
#include <QSpinBox>

namespace Ui {
class QVOptionsDialog;
}

class QVOptionsDialog : public QDialog
{
    Q_OBJECT

public:
    explicit QVOptionsDialog(QWidget *parent = nullptr);
    ~QVOptionsDialog() override;

protected:
    bool event(QEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    void done(int r) override;

    // Fonts, styles and texts of the approved screen that the form can't hold
    void setUpLook();
    void applyTheme();

    void modifySetting(QString key, QVariant value);
    void saveSettings();
    void syncSettings(bool defaults = false, bool makeConnections = false);
    // Shows a change saved elsewhere (the Settings window, another process) in this dialog
    void settingsUpdated();
    // Records the stored value a control is synced from; false if the dialog is catching up with a
    // change made elsewhere and this key's stored value didn't change, so its control stays
    bool takeSavedValue(const QString &key, const QVariant &savedValue);
    void syncCheckbox(QCheckBox *checkbox, const QString &key, bool defaults = false,
                      bool makeConnection = false);
    void syncRadioButtons(QList<QRadioButton *> buttons, const QString &key, bool defaults = false,
                          bool makeConnection = false);
    void syncComboBox(QComboBox *comboBox, const QString &key, bool defaults = false,
                      bool makeConnection = false);
    void syncComboBoxData(QComboBox *comboBox, const QString &key, bool defaults = false,
                          bool makeConnection = false);
    void syncSpinBox(QSpinBox *spinBox, const QString &key, bool defaults = false,
                     bool makeConnection = false);
    void syncDoubleSpinBox(QDoubleSpinBox *doubleSpinBox, const QString &key, bool defaults = false,
                           bool makeConnection = false);
    void syncShortcuts(bool defaults = false);
    void updateShortcutsTable();
    // Shows shortcuts saved elsewhere
    void shortcutsUpdated();
    // Sets the smallest width at which every page fits
    void fitMinimumSize();
    // The same, once the pages have a new font
    void fitMinimumSizeLater();
    void updateButtonBox();
    void bgColorButtonClicked();
    void updateBgColorButton();
    void populateCategories(int selectedRow);
    void populateLanguages();

private slots:
    void shortcutCellDoubleClicked(int row, int column);

    void buttonBoxClicked(QAbstractButton *button);

    void bgColorCheckboxStateChanged(int arg1);

    void scalingCheckboxStateChanged(int arg1);

    void windowResizeComboBoxCurrentIndexChanged(int index);

    void languageComboBoxCurrentIndexChanged(int index);

    void scrollZoomsComboBoxCurrentIndexChanged(int index);

private:
    Ui::QVOptionsDialog *ui;

    QHash<QString, QVariant> transientSettings;

    // The stored value each control was last synced from. Keys whose transient value differs were
    // changed in this dialog, and only those are saved.
    QHash<QString, QVariant> savedSettings;

    bool isCatchingUp = false;

    QList<QStringList> transientShortcuts;

    // The shortcuts in use as the list was last loaded or saved. One counts as edited when its
    // value here differs from that (confirming or reverting it doesn't), or after Restore
    // Defaults; only edited ones are saved.
    QList<QStringList> syncedShortcuts;
    bool shortcutsRestored = false;
    bool isShortcutEdited(int index) const;

    bool languageRestartMessageShown;

    // The form's own smallest width, which the pages' widths add to
    int formMinimumWidth = -1;
    bool fitPending = false;
};

#endif // QVOPTIONSDIALOG_H
