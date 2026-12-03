#ifndef BOMUPDATENOTICE_H
#define BOMUPDATENOTICE_H

#include "bomnoticerow.h"

#include <QObject>
#include <QVersionNumber>

// Whether a newer version is out, for the empty windows to say (spec §6.14): one for the whole app.
// It starts from the newest release the last successful update check found, on this launch or an
// earlier one (kept in the settings by UpdateChecker), and the checks that come back tell it more.
// It offers word of one newer than this app while update notifications are on, unless the user
// said Not Now to that release or a newer one. Not Now is kept in the settings, outside the
// options Restore Defaults puts back.
class UpdateNotice : public QObject
{
    Q_OBJECT

public:
    static UpdateNotice *instance();

    explicit UpdateNotice(QObject *parent = nullptr);

    // The newest release an update check found; one no newer than this app means nothing to say
    void setLatestVersion(const QVersionNumber &version);

    // The newer release to tell of, or a null version
    QVersionNumber availableVersion() const { return available; }

    // Whether the empty window tells of it: a newer release, notifications on and no Not Now to
    // it (or to a newer one)
    bool offersNotice() const;

    // Not Now: no word of this release, nor of an older one, again; a newer one is told
    void dismiss();
    QVersionNumber dismissedVersion() const { return dismissed; }

    // Starts again from the settings, as at launch: Not Now and the last release found (tests)
    void reset();

    // Where Not Now is kept
    static QString dismissedKey();

    // The words: the line, the pill for a version and the link
    static QString messageText();
    static QString actionText(const QVersionNumber &version);
    static QString notNowText();

signals:
    // What the empty windows say may be different
    void changed();

private:
    static bool notificationsOn();
    // The release the settings keep from the last successful check, if newer than this app
    static QVersionNumber savedNewerRelease();

    QVersionNumber available;
    QVersionNumber dismissed;
    bool wasOn = true;
};

// The empty window's word of a newer version (spec §6.14): the row under the guide (BomNoticeRow)
// with "A new version is out.", a "Get Version 1.1" pill that opens the releases page (the About
// window's link) and "Not Now". It takes the row only when the offer to open photos with Bom
// doesn't hold it.
class BomUpdateNotice : public BomNoticeRow
{
    Q_OBJECT

public:
    // The parent is the guide's, which holds the buttons too
    BomUpdateNotice(BomEmptyView *guide, QWidget *parent);

    // Places the notice under the guide's block (in the parent's coordinates) within the free area,
    // and shows it if the row is free, a newer version is to be told and it fits
    void place(bool rowFree, const QRect &freeArea, const QRect &block);

protected:
    void changeEvent(QEvent *event) override;

private:
    void sync();
};

#endif // BOMUPDATENOTICE_H
