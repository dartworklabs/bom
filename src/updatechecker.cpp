#include "updatechecker.h"

#include "qvapplication.h"

#include <QMessageBox>
#include <QPushButton>
#include <QDateTime>
#include <QDesktopServices>

UpdateChecker::UpdateChecker(QObject *parent) : QObject(parent)
{
    latestVersion = errorVersion();

    connect(&netAccessManager, &QNetworkAccessManager::finished, this, &UpdateChecker::readReply);
}

void UpdateChecker::check(bool isStartupCheck)
{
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
    latestVersion = QVersionNumber();
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");

    netAccessManager.get(request);
}

void UpdateChecker::readReply(QNetworkReply *reply)
{
    if (reply->error() != QNetworkReply::NoError) {
        qWarning() << "Error checking for updates: " + reply->errorString();
        latestVersion = errorVersion();
        emit checkedUpdates();
        return;
    }

    QByteArray byteArray = reply->readAll();
    QJsonDocument json = QJsonDocument::fromJson(byteArray);

    if (json.isNull()) {
        qWarning() << "Error checking for updates: Received null JSON";
        latestVersion = errorVersion();
        emit checkedUpdates();
        return;
    }

    QJsonObject object = json.object();

    latestVersion = versionFromTag(object.value("tag_name").toString());
    if (latestVersion.isNull()) {
        qWarning() << "Error checking for updates: Release tag is not a version";
        latestVersion = errorVersion();
        emit checkedUpdates();
        return;
    }

    static const QRegularExpression newLineRegEx("\r?\n");
    QStringList changelogList = object.value("body").toString().split(newLineRegEx);
    // remove "changelog" heading
    changelogList.removeFirst();
    // remove additional newline if present
    if (!changelogList.isEmpty() && changelogList.first().isEmpty())
        changelogList.removeFirst();
    changelog = changelogList.join("\n");

    releaseDate = QDateTime::fromString(object.value("published_at").toString(), Qt::ISODate);
    releaseDate = releaseDate.toTimeSpec(Qt::LocalTime);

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

void UpdateChecker::openDialog()
{
    QLocale locale;
    auto *downloadButton = new QPushButton(
            QIcon::fromTheme("edit-download", QIcon::fromTheme("document-save")), tr("Download"));

    auto *msgBox = new QMessageBox();
    msgBox->setWindowTitle(tr("Bom Update Available"));
    msgBox->setText(tr("Bom %1 is available to download.").arg(latestVersion.toString()) + "\n\n"
                    + releaseDate.toString(locale.dateFormat()) + "\n\n" + changelog);
    msgBox->setWindowModality(Qt::ApplicationModal);
    msgBox->setStandardButtons(QMessageBox::Close | QMessageBox::Reset);
    msgBox->button(QMessageBox::Reset)->setText(tr("&Disable Update Checking"));
    msgBox->addButton(downloadButton, QMessageBox::ActionRole);
    connect(downloadButton, &QAbstractButton::clicked, this,
            [this] { QDesktopServices::openUrl(DOWNLOAD_URL); });
    connect(msgBox->button(QMessageBox::Reset), &QAbstractButton::clicked, qvApp, [] {
        QSettings settings;
        settings.beginGroup("options");
        settings.setValue("updatenotifications", false);
        qvApp->getSettingsManager().loadSettings();
        QMessageBox::information(nullptr, tr("Bom Update Checking Disabled"),
                                 tr("Update notifications on startup have been disabled.\nYou can "
                                    "reenable them in the options dialog."),
                                 QMessageBox::Ok);
    });
    msgBox->open();
    msgBox->setDefaultButton(QMessageBox::Close);
}
