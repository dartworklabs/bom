#ifndef QVABOUTDIALOG_H
#define QVABOUTDIALOG_H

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
// the credits at the bottom. It keeps one size and follows Bom's light or dark palette.
class QVAboutDialog : public QDialog
{
    Q_OBJECT

public:
    // A latest version of UpdateChecker::errorVersion() (nothing checked yet, or the last check
    // failed) starts a new check, which setLatestVersion() later reports
    explicit QVAboutDialog(const QVersionNumber &latestVersion = QVersionNumber(-1),
                           QWidget *parent = nullptr);
    ~QVAboutDialog() override;

    QVersionNumber getLatestVersion() const;
    // What the update check found: a null version while it runs, UpdateChecker::errorVersion()
    // when it failed, else the newest release
    void setLatestVersion(const QVersionNumber &value);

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

    // The window's fixed size (spec §6.5). Only a translation too long for it makes it taller.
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

    QVersionNumber latestVersion;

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
