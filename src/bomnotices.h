#ifndef BOMNOTICES_H
#define BOMNOTICES_H

#include <QDialog>
#include <QList>
#include <QMap>
#include <QString>
#include <QStringList>

class QTextBrowser;

// The open source notices bundled with Bom (resources/notices/notices.json and the license texts
// next to it): every component the app carries, under which licenses, the license and notice
// texts as upstream wrote them, and where each copyleft component's source is.
namespace BomNotices {

// A license or notice text
struct Text
{
    QString id;
    // Short, for links ("LGPL-3.0", "libjxl LICENSE"), and the heading of its page
    QString label;
    QString title;
    // Its file under :/notices/licenses/, and where upstream has it
    QString file;
    QString from;
};

struct Component
{
    QString name;
    QString version;
    QString about;
    // The SPDX license expression it is used under
    QString license;
    QString copyright;
    // Ids of the texts that go with it
    QStringList texts;
    // Its exact source, for the copyleft ones (and Bom)
    QString source;
    // Files of the macOS app (under Bom.app/Contents) it is in, as wildcard patterns
    QStringList bundle;
};

struct Group
{
    QString title;
    QString about;
    QList<Component> components;
};

struct Notices
{
    QStringList intro;
    QString sourceNote;
    QList<Group> groups;
    QMap<QString, Text> texts;
};

// The notices, with {bomVersion}, {repo}, {qtVersion} and {qtSeries} filled in for this build
Notices load();

// A text's words, as its file has them (with Windows line ends read as plain ones)
QString textContent(const Text &text);

} // namespace BomNotices

// The notices in a small read-only window, on the canvas, in Bom's type scale: a list of the
// components and their source code first, each license or notice text on a page of its own.
// The words are English, like the licenses they name; the title is the window's.
class BomNoticesWindow : public QDialog
{
public:
    explicit BomNoticesWindow(QWidget *parent = nullptr);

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
