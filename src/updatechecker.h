#ifndef UPDATECHECKER_H
#define UPDATECHECKER_H

#include <QtNetwork>

class UpdateChecker : public QObject
{
    Q_OBJECT
public:
    // What the last check that came back found. A check that is still running leaves it as it
    // was, so a failure stays known until a later check succeeds.
    enum class State { NotChecked, Failed, Checked };

    // It starts knowing what the last successful check found, while that is as recent as the
    // startup check's interval and newer than this app: the next launch shows it without asking
    // again at startup. A release no newer than this app is forgotten.
    explicit UpdateChecker(QObject *parent = nullptr);

    // Asks GitHub for the newest release, unless a request is already on its way (or, for the
    // startup check, one was sent less than STARTUP_CHECK_INTERVAL_HOURS ago, whether or not it
    // came back; one sent "later" than now, the clock having been set back, doesn't count). What it
    // finds shows quietly (spec §6.14): in the About window and the empty window, never in a
    // dialog.
    //
    // Builds for manual testing only (QV_TEST_IDENTITY), for screenshots of the real app:
    // BOM_TEST_UPDATE=available:<version> answers every check at once with that release, without
    // going online or recording the check.
    void check(bool isStartupCheck);

    State getState() const { return state; }

    // Whether the state is what a check on an earlier launch found (kept in the settings) rather
    // than an answer this run: the About window asks again then
    bool isFromEarlierLaunch() const { return fromEarlierLaunch; }

    // Whether a request is on its way
    bool isChecking() const { return checking; }

    // The newest release the last check found, or errorVersion() when none has come back or the
    // last one failed
    QVersionNumber getLatestVersion() const { return latestVersion; }

    // The newest release the last successful check found, as kept in the settings (null if none
    // did), and when it was found
    static QVersionNumber savedRelease(QDateTime *found = nullptr);

    // The running app's version, e.g. 1.10 (not the VERSION double, which would read 1.1)
    static QVersionNumber currentVersion() { return QVersionNumber::fromString(QV_VERSION_STRING); }

    // Whether a release is newer than the running app; "1.0.0" is the same as "1.0"
    static bool isNewer(const QVersionNumber &latest, const QVersionNumber &current)
    {
        return latest.normalized() > current.normalized();
    }
    static bool isNewerThanCurrent(const QVersionNumber &latest)
    {
        return isNewer(latest, currentVersion());
    }

    // Marks a failed check; no release tag reads as a negative version
    static QVersionNumber errorVersion() { return QVersionNumber(-1); }

    // A release tag as a version number: "1.9", "v1.9" and "v1.10" read as 1.9, 1.9 and 1.10
    // (1.10 is after 1.9); a tag that is not a version gives a null QVersionNumber
    static QVersionNumber versionFromTag(QString tag)
    {
        if (tag.startsWith('v', Qt::CaseInsensitive))
            tag.remove(0, 1);
        // Only digits and dots; QVersionNumber alone would also take "1.+10" and "1. 10"
        static const QRegularExpression releaseTagRegEx(
                QRegularExpression::anchoredPattern("[0-9]+(?:\\.[0-9]+)*"));
        if (!releaseTagRegEx.match(tag).hasMatch())
            return QVersionNumber();
#if QT_VERSION >= QT_VERSION_CHECK(6, 4, 0)
        qsizetype suffixIndex = 0;
#else
        int suffixIndex = 0;
#endif
        QVersionNumber version = QVersionNumber::fromString(tag, &suffixIndex);
        // A segment too large for an int stops the parse early
        return suffixIndex == tag.size() ? version : QVersionNumber();
    }

signals:
    void checkedUpdates();

protected:
    void sendRequest(const QUrl &url);

    void readReply(QNetworkReply *reply);

    // The check came back without a release: the state, the version and the signal
    void fail(const char *reason);

    // Whether a time was less than STARTUP_CHECK_INTERVAL_HOURS ago, and not ahead of now
    bool isWithinInterval(const QDateTime &time) const;

    // When a request was last sent, the startup check's or another's
    QDateTime getLastCheckTime() const;

    void setLastCheckTime(QDateTime value);

private:
    // QV_GITHUB_REPO ("owner/repo") comes from CMake, so releases are checked where this app is
    // published
    const QString UPDATE_URL = "https://api.github.com/repos/" QV_GITHUB_REPO "/releases";
    // If update checking is enabled, this rate limits the auto-check that happens at startup
    const int STARTUP_CHECK_INTERVAL_HOURS = 4;

    State state = State::NotChecked;
    bool fromEarlierLaunch = false;
    bool checking = false;
    QVersionNumber latestVersion;

    QNetworkAccessManager netAccessManager;
};

#endif // UPDATECHECKER_H
