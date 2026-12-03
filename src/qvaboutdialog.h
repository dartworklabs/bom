#ifndef QVABOUTDIALOG_H
#define QVABOUTDIALOG_H

#include "updatechecker.h"

#include <QDialog>
#include <QList>
#include <QPointer>
#include <QUrl>
#include <QVersionNumber>

class BomPillButton;
class QAbstractButton;
class QLabel;
class QSvgRenderer;

// The About window (spec §6.5): the flower on its shadow, the "bom" wordmark, the version with what
// the update check found, grey pills for the GitHub repository and the open source notices, and
// the credits at the bottom. It is 360 wide, 430 tall unless its words need more, and follows
// Bom's light or dark palette.
class QVAboutDialog : public QDialog
{
    Q_OBJECT

public:
    // It shows the version alone until told what an update check found. Asking for a check is
    // QVApplication's (openAboutDialog), so the window never goes online by itself.
    explicit QVAboutDialog(QWidget *parent = nullptr);
    ~QVAboutDialog() override;

    // What the last update check that came back found, and the newest release it saw
    void setUpdateState(UpdateChecker::State state,
                        const QVersionNumber &latestVersion = QVersionNumber());

    // The version line as plain text, e.g. "Version 1.0 · You're up to date"
    QString versionText() const;

    // Where the flower and the wordmark are drawn
    QRect iconRect() const;
    QRectF wordmarkRect() const;

    QLabel *versionLabel() const;
    QAbstractButton *repositoryButton() const;
    QAbstractButton *noticesButton() const;
    // The credits, one label per line as shown
    QList<QLabel *> creditLabels() const;
    // The open source notices window, once the pill has opened it
    QDialog *noticesWindow() const;

    static QUrl repositoryUrl();
    static QUrl releasesUrl();

    // The window's size (spec §6.5): always this wide, and this tall unless its words need more
    // (a long translation, or text at a higher DPI)
    enum : int { Width = 360, Height = 430 };

protected:
    void paintEvent(QPaintEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    void retranslate();
    void applyTheme();
    void updateText();
    void relayout();
    void openNotices();
    void setCredits(const QStringList &paragraphs);

    UpdateChecker::State updateState = UpdateChecker::State::NotChecked;
    QVersionNumber latestRelease;

    QSvgRenderer *iconRenderer;
    QSvgRenderer *inkWordmark;
    QSvgRenderer *lightWordmark;

    QLabel *versionLine;
    BomPillButton *repositoryPill;
    BomPillButton *noticesPill;
    QList<QLabel *> credits;

    QPointer<QDialog> notices;
};

#endif // QVABOUTDIALOG_H
