#ifndef UPDATECHECKER_H
#define UPDATECHECKER_H

#include <QtNetwork>

class UpdateChecker : public QObject
{
    Q_OBJECT
public:
    explicit UpdateChecker(QObject *parent = nullptr);

    void check(bool isStartupCheck);

    void openDialog();

    double getLatestVersionNum() const { return latestVersionNum; }

    // A release tag as a version number: "1.0" and "v1.0" give 1.0, anything else 0.0
    static double versionFromTag(QString tag)
    {
        if (tag.startsWith('v', Qt::CaseInsensitive))
            tag.remove(0, 1);
        return tag.toDouble();
    }

signals:
    void checkedUpdates();

protected:
    void sendRequest(const QUrl &url);

    void readReply(QNetworkReply *reply);

    QDateTime getLastCheckTime() const;

    void setLastCheckTime(QDateTime value);

private:
    // QV_GITHUB_REPO ("owner/repo") comes from CMake, so releases are checked where this app is
    // published
    const QString UPDATE_URL = "https://api.github.com/repos/" QV_GITHUB_REPO "/releases";
    const QString DOWNLOAD_URL = "https://github.com/" QV_GITHUB_REPO "/releases/latest";
    // If update checking is enabled, this rate limits the auto-check that happens at startup
    const int STARTUP_CHECK_INTERVAL_HOURS = 4;

    double latestVersionNum;

    QString changelog;

    QDateTime releaseDate;

    QNetworkAccessManager netAccessManager;
};

#endif // UPDATECHECKER_H
