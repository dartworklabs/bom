#ifndef QVABOUTDIALOG_H
#define QVABOUTDIALOG_H

#include <QDialog>
#include <QtNetwork>
#include <QVersionNumber>

namespace Ui {
class QVAboutDialog;
}

class QVAboutDialog : public QDialog
{
    Q_OBJECT

public:
    explicit QVAboutDialog(const QVersionNumber &latestVersion = QVersionNumber(-1),
                           QWidget *parent = nullptr);
    ~QVAboutDialog() override;

    void updateText();

    QVersionNumber getLatestVersion() const;
    void setLatestVersion(const QVersionNumber &value);

private:
    Ui::QVAboutDialog *ui;

    QVersionNumber latestVersion;
};

#endif // QVABOUTDIALOG_H
