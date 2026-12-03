#include "updatechecker.h"

#include <QDateTime>
#ifdef QV_TEST_IDENTITY
#  include <QTimer>
#endif

UpdateChecker::UpdateChecker(QObject *parent) : QObject(parent)
{
    latestVersion = errorVersion();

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
                emit checkedUpdates();
            });
            return;
        }
    }
#endif

    if (isStartupCheck) {
        QDateTime lastCheckTime = getLastCheckTime();
        if (lastCheckTime.isValid()
            && QDateTime::currentDateTimeUtc()
                    < lastCheckTime.addSecs(STARTUP_CHECK_INTERVAL_HOURS * 3600))
            return;
    }

    sendRequest(UPDATE_URL + "/latest");
}

void UpdateChecker::sendRequest(const QUrl &url)
{
    checking = true;
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");

    netAccessManager.get(request);
}

void UpdateChecker::fail(const char *reason)
{
    qWarning() << "Error checking for updates:" << reason;
    state = State::Failed;
    latestVersion = errorVersion();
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

    setLastCheckTime(QDateTime::currentDateTimeUtc());

    emit checkedUpdates();
}

QDateTime UpdateChecker::getLastCheckTime() const
{
    qint64 secsSinceEpoch = QSettings().value("lastupdatecheck").toLongLong();
    return secsSinceEpoch == 0 ? QDateTime()
                               : QDateTime::fromSecsSinceEpoch(secsSinceEpoch, Qt::UTC);
}

void UpdateChecker::setLastCheckTime(QDateTime value)
{
    QSettings().setValue("lastupdatecheck", value.toSecsSinceEpoch());
}
