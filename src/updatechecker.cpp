#include "updatechecker.h"

#include <QDateTime>
#ifdef QV_TEST_IDENTITY
#  include <QTimer>
#endif

namespace {

// When a request was last sent; the newest release the last successful check found, and when
const char *const LastCheckKey = "lastupdatecheck";
const char *const ReleaseKey = "lastupdaterelease";
const char *const ReleaseFoundKey = "lastupdatereleasefound";

} // namespace

UpdateChecker::UpdateChecker(QObject *parent) : QObject(parent)
{
    latestVersion = errorVersion();

    // What the last successful check found. A release this app has caught up with (it was updated)
    // says nothing any more and goes. A newer one, while the startup check wouldn't ask again, is
    // what the About window shows at first (it still asks, see isFromEarlierLaunch()), and the
    // empty windows tell of it.
    QDateTime found;
    const QVersionNumber saved = savedRelease(&found);
    if (!saved.isNull() && !isNewerThanCurrent(saved)) {
        QSettings settings;
        settings.remove(ReleaseKey);
        settings.remove(ReleaseFoundKey);
    } else if (!saved.isNull() && isWithinInterval(found)) {
        state = State::Checked;
        latestVersion = saved;
        fromEarlierLaunch = true;
    }

    connect(&netAccessManager, &QNetworkAccessManager::finished, this, &UpdateChecker::readReply);
}

void UpdateChecker::check(bool isStartupCheck)
{
    if (checking)
        return;

#ifdef QV_TEST_IDENTITY
    // A posed answer, for screenshots: that release, as if GitHub had said so
    const QString posed = qEnvironmentVariable("BOM_TEST_UPDATE");
    const QLatin1String available("available:");
    if (posed.startsWith(available)) {
        const QVersionNumber version = versionFromTag(posed.mid(available.size()));
        if (!version.isNull()) {
            checking = true;
            QTimer::singleShot(0, this, [this, version]() {
                checking = false;
                state = State::Checked;
                latestVersion = version;
                fromEarlierLaunch = false;
                emit checkedUpdates();
            });
            return;
        }
    }
#endif

    if (isStartupCheck && isWithinInterval(getLastCheckTime()))
        return;

    sendRequest(UPDATE_URL + "/latest");
}

void UpdateChecker::sendRequest(const QUrl &url)
{
    checking = true;
    // Counted from now, so a check that fails or never comes back (the app quit first) doesn't
    // send another at every launch
    setLastCheckTime(QDateTime::currentDateTimeUtc());
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");

    netAccessManager.get(request);
}

void UpdateChecker::fail(const char *reason)
{
    qWarning() << "Error checking for updates:" << reason;
    state = State::Failed;
    latestVersion = errorVersion();
    fromEarlierLaunch = false;
    emit checkedUpdates();
}

void UpdateChecker::readReply(QNetworkReply *reply)
{
    checking = false;

    if (reply->error() != QNetworkReply::NoError) {
        fail(qPrintable(reply->errorString()));
        return;
    }

    QByteArray byteArray = reply->readAll();
    QJsonDocument json = QJsonDocument::fromJson(byteArray);

    if (json.isNull()) {
        fail("Received null JSON");
        return;
    }

    QJsonObject object = json.object();

    const QVersionNumber version = versionFromTag(object.value("tag_name").toString());
    if (version.isNull()) {
        fail("Release tag is not a version");
        return;
    }
    state = State::Checked;
    latestVersion = version;
    fromEarlierLaunch = false;

    // Kept for the next launch, which may not ask again for a while
    QSettings settings;
    settings.setValue(ReleaseKey, version.toString());
    settings.setValue(ReleaseFoundKey, QDateTime::currentDateTimeUtc().toSecsSinceEpoch());

    emit checkedUpdates();
}

QVersionNumber UpdateChecker::savedRelease(QDateTime *found)
{
    const QSettings settings;
    const QVersionNumber version = versionFromTag(settings.value(ReleaseKey).toString());
    if (found) {
        const qint64 secsSinceEpoch = settings.value(ReleaseFoundKey).toLongLong();
        *found = secsSinceEpoch == 0 ? QDateTime()
                                     : QDateTime::fromSecsSinceEpoch(secsSinceEpoch, Qt::UTC);
    }
    return version;
}

bool UpdateChecker::isWithinInterval(const QDateTime &time) const
{
    if (!time.isValid())
        return false;
    // A time ahead of now (the clock was set back) is no help: as if long ago
    const qint64 age = time.secsTo(QDateTime::currentDateTimeUtc());
    return age >= 0 && age < qint64(STARTUP_CHECK_INTERVAL_HOURS) * 3600;
}

QDateTime UpdateChecker::getLastCheckTime() const
{
    qint64 secsSinceEpoch = QSettings().value(LastCheckKey).toLongLong();
    return secsSinceEpoch == 0 ? QDateTime()
                               : QDateTime::fromSecsSinceEpoch(secsSinceEpoch, Qt::UTC);
}

void UpdateChecker::setLastCheckTime(QDateTime value)
{
    QSettings().setValue(LastCheckKey, value.toSecsSinceEpoch());
}
