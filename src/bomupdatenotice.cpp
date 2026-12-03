#include "bomupdatenotice.h"
#include "qvaboutdialog.h"
#include "qvapplication.h"
#include "updatechecker.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QEvent>
#include <QPointer>
#include <QSettings>

UpdateNotice *UpdateNotice::instance()
{
    static QPointer<UpdateNotice> notice;
    if (!notice)
        notice = new UpdateNotice(QCoreApplication::instance());
    return notice;
}

UpdateNotice::UpdateNotice(QObject *parent) : QObject(parent)
{
    dismissed = QVersionNumber::fromString(QSettings().value(dismissedKey()).toString());
    available = savedNewerRelease();
    wasOn = notificationsOn();
    // Turning notifications off in Settings hides the word at once, and on brings it back
    if (qvApp) {
        connect(&qvApp->getSettingsManager(), &SettingsManager::settingsUpdated, this, [this]() {
            const bool on = notificationsOn();
            if (on == wasOn)
                return;
            wasOn = on;
            emit changed();
        });
    }
}

QVersionNumber UpdateNotice::savedNewerRelease()
{
#ifndef QV_DISABLE_ONLINE_VERSION_CHECK
    // Found on this launch or an earlier one and not installed since: still newer
    const QVersionNumber saved = UpdateChecker::savedRelease();
    if (UpdateChecker::isNewerThanCurrent(saved))
        return saved;
#endif
    return QVersionNumber();
}

bool UpdateNotice::notificationsOn()
{
    return !qvApp
            || qvApp->getSettingsManager().getBool(SettingsManager::Setting::UpdateNotifications);
}

void UpdateNotice::setLatestVersion(const QVersionNumber &version)
{
    const QVersionNumber newer =
            UpdateChecker::isNewerThanCurrent(version) ? version : QVersionNumber();
    if (newer == available)
        return;
    available = newer;
    emit changed();
}

bool UpdateNotice::offersNotice() const
{
    return !available.isNull() && notificationsOn()
            && (dismissed.isNull() || UpdateChecker::isNewer(available, dismissed));
}

void UpdateNotice::dismiss()
{
    if (available.isNull())
        return;
    dismissed = available;
    QSettings().setValue(dismissedKey(), dismissed.toString());
    emit changed();
}

void UpdateNotice::reset()
{
    available = savedNewerRelease();
    dismissed = QVersionNumber::fromString(QSettings().value(dismissedKey()).toString());
    wasOn = notificationsOn();
    emit changed();
}

QString UpdateNotice::dismissedKey()
{
    return QStringLiteral("updatenotice/dismissedversion");
}

QString UpdateNotice::messageText()
{
    //: The empty window's quiet line when a newer version of Bom is out
    return tr("A new version is out.");
}

QString UpdateNotice::actionText(const QVersionNumber &version)
{
    //: A button that opens the download page; %1 is the newer version, e.g. "Get Version 1.1"
    return tr("Get Version %1").arg(version.toString());
}

QString UpdateNotice::notNowText()
{
    //: Hides the word of a newer version until an even newer one is out
    return tr("Not Now");
}

BomUpdateNotice::BomUpdateNotice(BomEmptyView *guide, QWidget *parent) : BomNoticeRow(guide, parent)
{
    actionButton()->setObjectName("updateButton");
    // The releases page, as the About window's link
    connect(actionButton(), &QAbstractButton::clicked, this,
            []() { QDesktopServices::openUrl(QVAboutDialog::releasesUrl()); });

    notNowButton()->setObjectName("updateNotNowButton");
    connect(notNowButton(), &QAbstractButton::clicked, this,
            []() { UpdateNotice::instance()->dismiss(); });

    connect(UpdateNotice::instance(), &UpdateNotice::changed, this, &BomUpdateNotice::sync);
    sync();
}

void BomUpdateNotice::place(bool rowFree, const QRect &freeArea, const QRect &block)
{
    placeRow(rowFree && UpdateNotice::instance()->offersNotice(), freeArea, block);
}

void BomUpdateNotice::changeEvent(QEvent *event)
{
    if (event->type() == QEvent::LanguageChange)
        sync();
    BomNoticeRow::changeEvent(event);
}

void BomUpdateNotice::sync()
{
    setMessage(UpdateNotice::messageText());
    actionButton()->setText(UpdateNotice::actionText(UpdateNotice::instance()->availableVersion()));
    actionButton()->setAccessibleName(actionButton()->text());
    notNowButton()->setText(UpdateNotice::notNowText());
    notNowButton()->setAccessibleName(notNowButton()->text());
    emit relayoutRequested();
}
