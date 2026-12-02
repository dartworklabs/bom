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

    // The newest release found: null while checking, errorVersion() if the check failed
    QVersionNumber getLatestVersion() const { return latestVersion; }

    // The running app's version, e.g. 1.10 (not the VERSION double, which would read 1.1)
    static QVersionNumber currentVersion() { return QVersionNumber::fromString(QV_VERSION_STRING); }

    // Marks a failed check; no release tag reads as a negative version
    static QVersionNumber errorVersion() { return QVersionNumber(-1); }

    // A release tag as a version number: "1.9", "v1.9" and "v1.10" read as 1.9, 1.9 and 1.10
    // (1.10 is after 1.9); a tag that is not a version gives a null QVersionNumber
    static QVersionNumber versionFromTag(QString tag)
    {
        if (tag.startsWith('v', Qt::CaseInsensitive))
            tag.remove(0, 1);
        int suffixIndex = 0;
        QVersionNumber version = QVersionNumber::fromString(tag, &suffixIndex);
        // "1.0-beta" is not a release version
        return suffixIndex == tag.size() ? version : QVersionNumber();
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

    QVersionNumber latestVersion;

    QString changelog;

    QDateTime releaseDate;

    QNetworkAccessManager netAccessManager;
};

#endif // UPDATECHECKER_H
