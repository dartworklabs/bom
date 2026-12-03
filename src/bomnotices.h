#ifndef BOMNOTICES_H
#define BOMNOTICES_H

#include <QDialog>
#include <QList>
#include <QMap>
#include <QString>
#include <QStringList>

class QTextBrowser;

// The open source notices bundled with Bom (resources/notices/notices.json and the license texts
// next to it): for each macOS build, every component the app carries, under which licenses, the
// license and notice texts as upstream wrote them, and where each copyleft component's source is.
namespace BomNotices {

// A license or notice text
struct Text
{
    QString id;
    // Short, for links ("LGPL-3.0", "libjxl LICENSE"), and the heading of its page
    QString label;
    QString title;
    // Its file under :/notices/licenses/, and where upstream has it, at a fixed version (the
    // same text can be in more than one place)
    QString file;
    QStringList from;
    // The SPDX licenses it is the text of (none for a notice). The SHA-256 of each upstream file
    // is pinned in dist/notices-upstream.json, which the packaging check and the tests read.
    QStringList spdx;
};

struct Component
{
    QString name;
    QString version;
    QString about;
    // The SPDX license expression it is under, the one of its choices it is used under, and a
    // note on either
    QString license;
    QString usedUnder;
    QString note;
    QString copyright;
    // Ids of the texts that go with it
    QStringList texts;
    // Its exact source, for the copyleft ones (and Bom)
    QString source;
    // The files of the app (under Bom.app/Contents) that are it, and the ones it is compiled
    // into (without their extension)
    QStringList bundle;
    QStringList inside;
};

struct Group
{
    QString title;
    QString about;
    QList<Component> components;
};

// A plugin archive a build is made with, and its checksum (dist/scripts/download-plugins.ps1
// checks it)
struct Archive
{
    QString name;
    QString sha256;
};

// One build: the macOS release (qt6), the legacy Intel release (qt5), or a build for another
// system (other), which Bom doesn't release and which lists no files of its own
struct Profile
{
    QString id;
    QString title;
    // The Qt a macOS build is made with
    QString qt;
    bool inventory = true;
    QStringList intro;
    QList<Archive> plugins;
    // Where its plugins come from (or where the macOS builds' lists are), and how to replace its
    // libraries
    QString sourceNote;
    QStringList replacing;
};

struct Notices
{
    QStringList intro;
    Profile profile;
    // The build's components, and the texts they name
    QList<Group> groups;
    QMap<QString, Text> texts;
    // The name of the bundle the app runs from, for {appBundle} and {appBundleArgument} in
    // profile.replacing, which stay there until the page is written (withAppBundle())
    QString appBundle;
};

// The builds the notices describe, and the one this app is: on macOS by the Qt it was built
// with, elsewhere "other"
QStringList profiles();
QString currentProfile();

// The name of the app bundle a program in this folder runs from (Bom-nightly-….app for a
// nightly), or "Bom.app" when it runs from no bundle
QString appBundleName(const QString &applicationDirPath);
// A word as the shell reads it back: as it is when it has nothing the shell reads, else quoted
QString shellWord(const QString &word);
// The bundle as a command's path operand: ./<name>, so a name starting with "-" is no option,
// as one shell word
QString bundleArgument(const QString &bundle);
// Text with {appBundle} and {appBundleArgument} filled in for this bundle, in one pass (a token
// in the name stays as it is)
QString withAppBundle(const QString &text, const QString &bundle);

// For a macOS build's notices, the line saying this copy runs on another Qt than the build is
// made with (a development build, say with Homebrew's Qt) and what the list then describes;
// empty when the two are the same or the build lists no files
QString developmentNote(const Profile &profile, const QString &runtimeQt);

// A build's notices, with {bomVersion}, {repo}, {qtVersion} and {qtSeries} filled in for this
// app, and the bundle it runs from (that of a program in applicationDirPath, by default this
// one's)
Notices load(const QString &profile = currentProfile(),
             const QString &applicationDirPath = QString());

// A text's words, as its file has them (with Windows line ends read as plain ones)
QString textContent(const Text &text);

} // namespace BomNotices

// The notices in a small read-only window, on the canvas, in Bom's type scale: a list of the
// components and their source code first, each license or notice text on a page of its own.
// The words are English, like the licenses they name; the title is the window's.
class BomNoticesWindow : public QDialog
{
public:
    // A build's notices (by default this app's), for the app in applicationDirPath (by default
    // this one)
    explicit BomNoticesWindow(QWidget *parent = nullptr,
                              const QString &profile = BomNotices::currentProfile(),
                              const QString &applicationDirPath = QString());

    // The list of components
    void showIndex();
    // One text's page; false if there is no such text
    bool showText(const QString &id);
    // The id of the text shown, or an empty string on the list
    QString shownText() const { return currentText; }

    QTextBrowser *textBrowser() const { return browser; }

    // Links between the pages
    static QString indexLink();
    static QString textLink(const QString &id);

protected:
    void keyPressEvent(QKeyEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    void applyTheme();
    // Writes the page again, where it was and with the same link picked
    void refresh();
    void render();
    void openLink(const QUrl &url);
    QString indexHtml() const;
    QString textHtml(const BomNotices::Text &text) const;

    BomNotices::Notices notices;
    QTextBrowser *browser;
    QString currentText;
    int indexScroll = 0;
};

#endif // BOMNOTICES_H
