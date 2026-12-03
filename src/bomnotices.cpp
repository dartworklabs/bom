#include "bomnotices.h"
#include "bomtheme.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFontDatabase>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QRegularExpression>
#include <QScrollBar>
#include <QSet>
#include <QShortcut>
#include <QTextBlock>
#include <QTextBrowser>
#include <QUrl>
#include <QVBoxLayout>
#include <QVersionNumber>

namespace {

constexpr int WindowWidth = 600;
constexpr int WindowHeight = 600;
constexpr int TextMargin = 24;

// Links between the window's pages
const char *const LinkScheme = "bom-notice";

QString readFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QString::fromUtf8(file.readAll());
}

QJsonObject root()
{
    return QJsonDocument::fromJson(readFile(QStringLiteral(":/notices/notices.json")).toUtf8())
            .object();
}

// The values the notices leave open: this build's version and repository, and the Qt it runs on.
// The app's bundle name ({appBundle}) is put in only as the page is written, as text.
QString fillIn(QString text)
{
    const QVersionNumber qt = QVersionNumber::fromString(QString::fromLatin1(qVersion()));
    text.replace(QStringLiteral("{bomVersion}"), QStringLiteral(QV_VERSION_STRING));
    text.replace(QStringLiteral("{repo}"), QStringLiteral(QV_GITHUB_REPO));
    text.replace(QStringLiteral("{qtVersion}"), qt.toString());
    text.replace(QStringLiteral("{qtSeries}"),
                 QStringLiteral("%1.%2").arg(qt.majorVersion()).arg(qt.minorVersion()));
    return text;
}

QString string(const QJsonObject &object, const char *key)
{
    return fillIn(object.value(QLatin1String(key)).toString());
}

QStringList strings(const QJsonValue &value)
{
    QStringList list;
    const QJsonArray array = value.toArray();
    for (const QJsonValue &item : array)
        list.append(fillIn(item.toString()));
    return list;
}

// Text for HTML, with [words](address) turned into links
QString withLinks(const QString &text)
{
    static const QRegularExpression link(QStringLiteral("\\[([^\\]]+)\\]\\(([^)\\s]+)\\)"));
    QString html;
    int last = 0;
    QRegularExpressionMatchIterator matches = link.globalMatch(text);
    while (matches.hasNext()) {
        const QRegularExpressionMatch match = matches.next();
        html += text.mid(last, match.capturedStart() - last).toHtmlEscaped();
        html += QStringLiteral("<a href=\"%1\">%2</a>")
                        .arg(match.captured(2).toHtmlEscaped(), match.captured(1).toHtmlEscaped());
        last = match.capturedEnd();
    }
    html += text.mid(last).toHtmlEscaped();
    return html;
}

// The fixed-width font, for CSS: the system's, then ones every Mac has, should the system's not
// be a real font (offscreen it is only the "monospace" alias)
QString fixedFamilies()
{
    return QStringLiteral("'%1', Menlo, Monaco, 'Courier New', monospace")
            .arg(QFontDatabase::systemFont(QFontDatabase::FixedFont).family());
}

// The text with the bundle's name for each {appBundle} and its path operand for each
// {appBundleArgument}, put in by one pass over the text, so a token in a name stays text
QString replaceAppTokens(const QString &text, const QString &name, const QString &argument)
{
    static const QRegularExpression token(QStringLiteral("\\{(appBundle|appBundleArgument)\\}"));
    QString result;
    int last = 0;
    QRegularExpressionMatchIterator matches = token.globalMatch(text);
    while (matches.hasNext()) {
        const QRegularExpressionMatch match = matches.next();
        result += text.mid(last, match.capturedStart() - last);
        result += match.captured(1) == QLatin1String("appBundle") ? name : argument;
        last = match.capturedEnd();
    }
    result += text.mid(last);
    return result;
}

// A paragraph for HTML: `words` alone are a command, on a line of its own in the fixed-width font,
// unbroken so it can be copied whole; anything else is text with links. The bundle's name goes
// in last, escaped, so whatever its characters (a backtick, brackets) it is only text.
QString paragraphHtml(const QString &words, const QString &paragraph, const QString &bundle)
{
    static const QRegularExpression command(QStringLiteral("^`([^`]+)`$"));
    const QRegularExpressionMatch match = command.match(words);
    const QString html = !match.hasMatch()
            ? paragraph.arg(withLinks(words))
            : QStringLiteral("<pre style=\"font-family: %1; font-size: 13pt; margin-bottom: 10px; "
                             "white-space: pre;\">%2</pre>")
                      .arg(fixedFamilies(), match.captured(1).toHtmlEscaped());
    return replaceAppTokens(html, bundle.toHtmlEscaped(),
                            BomNotices::bundleArgument(bundle).toHtmlEscaped());
}

// An address as people read it: without the scheme
QString shownAddress(const QString &address)
{
    QString shown = address;
    shown.remove(QRegularExpression(QStringLiteral("^https?://(www\\.)?")));
    return shown;
}

// Where each link to href starts, in the order of the page (a link split over formats is one)
QList<int> linkStarts(const QTextDocument *document, const QString &href)
{
    QList<int> starts;
    for (QTextBlock block = document->begin(); block.isValid(); block = block.next()) {
        bool inLink = false;
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextCharFormat format = it.fragment().charFormat();
            const bool here = format.isAnchor() && format.anchorHref() == href;
            if (here && !inLink)
                starts.append(it.fragment().position());
            inLink = here;
        }
    }
    return starts;
}

// The text browser, which can put the keyboard back on a link after the page is written again
class NoticesBrowser : public QTextBrowser
{
public:
    using QTextBrowser::QTextBrowser;

    // The link the keyboard is on (Tab picks one, Return opens it): its address and which of the
    // links to that address it is. An empty address when there is none.
    QPair<QString, int> pickedLink() const
    {
        const QTextCursor cursor = textCursor();
        if (!cursor.hasSelection())
            return {};
        QTextCursor start(document());
        start.setPosition(cursor.selectionStart() + 1);
        const QString href = start.charFormat().anchorHref();
        if (href.isEmpty())
            return {};
        return { href,
                 static_cast<int>(linkStarts(document(), href).indexOf(cursor.selectionStart())) };
    }

    // Puts the keyboard back on that link, as Tab would from just before it
    void pickLink(const QPair<QString, int> &link)
    {
        if (link.first.isEmpty() || link.second < 0)
            return;
        const QList<int> starts = linkStarts(document(), link.first);
        if (link.second >= starts.size())
            return;
        const int start = starts.at(link.second);
        QTextCursor before(document());
        if (start > 0) {
            before.setPosition(start - 1);
            before.setPosition(start, QTextCursor::KeepAnchor);
        }
        setTextCursor(before);
        // The link is there, so this picks it and keeps the focus
        focusNextPrevChild(true);
    }
};

} // namespace

QStringList BomNotices::profiles()
{
    return root().value(QLatin1String("profiles")).toObject().keys();
}

QString BomNotices::currentProfile()
{
#if !defined(Q_OS_MACOS)
    // Bom releases only the macOS builds; their lists of files aren't this build's
    return QStringLiteral("other");
#elif QT_VERSION_MAJOR == 5
    return QStringLiteral("qt5");
#else
    return QStringLiteral("qt6");
#endif
}

QString BomNotices::appBundleName(const QString &applicationDirPath)
{
    // Inside a bundle, the program is in <name>.app/Contents/MacOS
    const QStringList parts = QDir::cleanPath(QDir::fromNativeSeparators(applicationDirPath))
                                      .split(QLatin1Char('/'), Qt::SkipEmptyParts);
    const int count = static_cast<int>(parts.size());
    if (count >= 3 && parts.at(count - 1) == QLatin1String("MacOS")
        && parts.at(count - 2) == QLatin1String("Contents")
        && parts.at(count - 3).endsWith(QLatin1String(".app"))) {
        return parts.at(count - 3);
    }
    return QStringLiteral("Bom.app");
}

QString BomNotices::shellWord(const QString &word)
{
    static const QRegularExpression plain(QStringLiteral("^[A-Za-z0-9._+@%,:/=-]+$"));
    if (plain.match(word).hasMatch())
        return word;
    // In single quotes everything is itself, but a single quote, which closes and reopens them
    QString quoted = word;
    quoted.replace(QLatin1Char('\''), QStringLiteral("'\\''"));
    return QLatin1Char('\'') + quoted + QLatin1Char('\'');
}

QString BomNotices::bundleArgument(const QString &bundle)
{
    return shellWord(QStringLiteral("./") + bundle);
}

QString BomNotices::withAppBundle(const QString &text, const QString &bundle)
{
    return replaceAppTokens(text, bundle, bundleArgument(bundle));
}

QString BomNotices::developmentNote(const Profile &profile, const QString &runtimeQt)
{
    if (!profile.inventory || profile.qt.isEmpty() || profile.qt == runtimeQt)
        return {};
    return QStringLiteral("This copy of Bom runs on Qt %1, not the Qt %2 the release is built "
                          "with, so it is a development build: the list below is the release's, "
                          "but Qt's version and source in it are those of Qt %1.")
            .arg(runtimeQt, profile.qt);
}

BomNotices::Notices BomNotices::load(const QString &profile, const QString &applicationDirPath)
{
    Notices notices;
    const QJsonObject json = root();
    notices.appBundle =
            appBundleName(applicationDirPath.isEmpty() ? QCoreApplication::applicationDirPath()
                                                       : applicationDirPath);

    const QJsonObject profileObject =
            json.value(QLatin1String("profiles")).toObject().value(profile).toObject();
    notices.profile.id = profile;
    notices.profile.title = string(profileObject, "title");
    notices.profile.qt = string(profileObject, "qt");
    notices.profile.inventory = profileObject.value(QLatin1String("inventory")).toBool(true);
    notices.profile.intro = strings(profileObject.value(QLatin1String("intro")));
    notices.profile.sourceNote = string(profileObject, "sourceNote");
    notices.profile.replacing = strings(profileObject.value(QLatin1String("replacing")));
    const QJsonArray archives = profileObject.value(QLatin1String("plugins")).toArray();
    for (const QJsonValue &archive : archives) {
        notices.profile.plugins.append(
                { string(archive.toObject(), "name"), string(archive.toObject(), "sha256") });
    }

    // What Bom is, then what this build's list holds, and whether this copy is that build
    notices.intro = strings(json.value(QLatin1String("intro"))) + notices.profile.intro;
    const QString note = developmentNote(notices.profile, QString::fromLatin1(qVersion()));
    if (!note.isEmpty())
        notices.intro.append(note);

    // The build's components
    QSet<QString> used;
    const QJsonArray groups = json.value(QLatin1String("groups")).toArray();
    for (const QJsonValue &groupValue : groups) {
        const QJsonObject groupObject = groupValue.toObject();
        Group group;
        group.title = string(groupObject, "title");
        group.about = string(groupObject, "about");
        const QJsonArray components = groupObject.value(QLatin1String("components")).toArray();
        for (const QJsonValue &componentValue : components) {
            const QJsonObject object = componentValue.toObject();
            const QStringList builds = strings(object.value(QLatin1String("builds")));
            if (!builds.isEmpty() && !builds.contains(profile))
                continue;
            Component component;
            component.name = string(object, "name");
            component.version = string(object, "version");
            component.about = string(object, "about");
            component.license = string(object, "license");
            component.usedUnder = string(object, "usedUnder");
            component.note = string(object, "note");
            component.copyright = string(object, "copyright");
            component.texts = strings(object.value(QLatin1String("texts")));
            component.source = string(object, "source");
            component.bundle = strings(object.value(QLatin1String("bundle")));
            component.inside = strings(object.value(QLatin1String("inside")));
            const QStringList &ids = component.texts;
            for (const QString &id : ids)
                used.insert(id);
            group.components.append(component);
        }
        if (!group.components.isEmpty())
            notices.groups.append(group);
    }

    // And the texts they name
    const QJsonObject texts = json.value(QLatin1String("texts")).toObject();
    for (auto it = texts.begin(); it != texts.end(); ++it) {
        if (!used.contains(it.key()))
            continue;
        const QJsonObject object = it.value().toObject();
        Text text;
        text.id = it.key();
        text.label = string(object, "label");
        text.title = string(object, "title");
        text.file = string(object, "file");
        text.from = strings(object.value(QLatin1String("from")));
        text.spdx = strings(object.value(QLatin1String("spdx")));
        notices.texts.insert(text.id, text);
    }
    return notices;
}

QString BomNotices::textContent(const Text &text)
{
    QString content = readFile(QStringLiteral(":/notices/licenses/") + text.file);
    content.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    // A byte order mark is not part of the words
    if (content.startsWith(QChar(0xFEFF)))
        content.remove(0, 1);
    return content;
}

BomNoticesWindow::BomNoticesWindow(QWidget *parent, const QString &profile,
                                   const QString &applicationDirPath)
    : QDialog(parent), notices(BomNotices::load(profile, applicationDirPath))
{
    setObjectName(QStringLiteral("openSourceNotices"));
    setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    resize(WindowWidth, WindowHeight);
    setMinimumSize(360, 320);

    browser = new NoticesBrowser(this);
    browser->setObjectName(QStringLiteral("noticesText"));
    browser->setFrameShape(QFrame::NoFrame);
    browser->setOpenLinks(false);
    // Checksums and addresses are long words; they break rather than run off the side
    browser->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    connect(browser, &QTextBrowser::anchorClicked, this, &BomNoticesWindow::openLink);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(browser);

    // Escape closes it like any dialog (from a text, it goes back to the list first); Command-W
    // (Ctrl+W) closes it too
    auto *closeShortcut = new QShortcut(QKeySequence::Close, this);
    connect(closeShortcut, &QShortcut::activated, this, &QWidget::close);

    connect(BomTheme::notifier(), &BomThemeNotifier::changed, this, &BomNoticesWindow::applyTheme);
    applyTheme();
}

QString BomNoticesWindow::indexLink()
{
    return QStringLiteral("%1:index").arg(QLatin1String(LinkScheme));
}

QString BomNoticesWindow::textLink(const QString &id)
{
    return QStringLiteral("%1:text/%2").arg(QLatin1String(LinkScheme), id);
}

void BomNoticesWindow::showIndex()
{
    currentText.clear();
    render();
    browser->verticalScrollBar()->setValue(indexScroll);
}

bool BomNoticesWindow::showText(const QString &id)
{
    if (!notices.texts.contains(id))
        return false;
    if (currentText.isEmpty())
        indexScroll = browser->verticalScrollBar()->value();
    currentText = id;
    render();
    browser->verticalScrollBar()->setValue(0);
    return true;
}

void BomNoticesWindow::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape && !currentText.isEmpty()) {
        showIndex();
        event->accept();
        return;
    }
    QDialog::keyPressEvent(event);
}

void BomNoticesWindow::changeEvent(QEvent *event)
{
    // The list starts with the window's title
    if (event->type() == QEvent::WindowTitleChange && currentText.isEmpty())
        refresh();
    QDialog::changeEvent(event);
}

void BomNoticesWindow::applyTheme()
{
    const BomTheme::Palette colors = BomTheme::palette();
    QPalette palette = this->palette();
    palette.setColor(QPalette::Window, colors.canvas);
    palette.setColor(QPalette::WindowText, colors.ink);
    palette.setColor(QPalette::Base, colors.canvas);
    palette.setColor(QPalette::Text, colors.ink);
    palette.setColor(QPalette::Link, colors.ink);
    palette.setColor(QPalette::LinkVisited, colors.ink);
    setPalette(palette);

    // The page keeps its place, and the keyboard its link, when the colours change
    refresh();
}

void BomNoticesWindow::refresh()
{
    auto *noticesBrowser = static_cast<NoticesBrowser *>(browser);
    const QPair<QString, int> picked = noticesBrowser->pickedLink();
    const int scroll = browser->verticalScrollBar()->value();
    render();
    noticesBrowser->pickLink(picked);
    browser->verticalScrollBar()->setValue(scroll);
}

void BomNoticesWindow::render()
{
    const BomTheme::Palette colors = BomTheme::palette();
    QTextDocument *document = browser->document();
    document->setDefaultFont(BomTheme::font(this, 13, 400));
    document->setDocumentMargin(TextMargin);
    document->setIndentWidth(18);
    // One type scale (spec §6.1) in ink; links underlined instead of coloured
    document->setDefaultStyleSheet(
            QStringLiteral("a { color: %1; text-decoration: underline; }").arg(colors.ink.name()));
    const auto texts = notices.texts;
    const auto text = texts.find(currentText);
    browser->setHtml(text == texts.end() ? indexHtml() : textHtml(*text));
    // Laid out now, so the scroll bar knows the page's length before it is set
    browser->document()->size();
}

void BomNoticesWindow::openLink(const QUrl &url)
{
    if (url.scheme() == QLatin1String(LinkScheme)) {
        const QString path = url.path();
        if (path.startsWith(QLatin1String("text/")))
            showText(path.mid(5));
        else
            showIndex();
        return;
    }
    QDesktopServices::openUrl(url);
}

QString BomNoticesWindow::indexHtml() const
{
    const QString heading =
            QStringLiteral("<p style=\"font-size: 17pt; font-weight: 600; margin-bottom: 12px;\">"
                           "%1</p>");
    const QString section = QStringLiteral(
            "<p style=\"font-weight: 600; margin-top: 20px; margin-bottom: 6px;\">%1</p>");
    const QString paragraph =
            QStringLiteral("<p style=\"line-height: 135%; margin-bottom: 10px;\">%1</p>");
    const QString item =
            QStringLiteral("<li style=\"line-height: 135%; margin-bottom: 8px;\">%1</li>");

    QString html = heading.arg(windowTitle().toHtmlEscaped());
    for (const QString &intro : notices.intro)
        html += paragraph.arg(withLinks(intro));

    // Where the source of Bom and of each copyleft component is, at the version shipped
    html += section.arg(QStringLiteral("Source code"));
    html += QStringLiteral("<ul>");
    for (const BomNotices::Group &group : notices.groups) {
        for (const BomNotices::Component &component : group.components) {
            if (component.source.isEmpty())
                continue;
            html += item.arg(QStringLiteral("<b>%1</b> %2<br/><a href=\"%3\">%4</a>")
                                     .arg(component.name.toHtmlEscaped(),
                                          component.version.toHtmlEscaped(),
                                          component.source.toHtmlEscaped(),
                                          shownAddress(component.source).toHtmlEscaped()));
        }
    }
    html += QStringLiteral("</ul>");
    if (!notices.profile.sourceNote.isEmpty())
        html += paragraph.arg(withLinks(notices.profile.sourceNote));

    // How to use the app with libraries of one's own (LGPL-3.0, section 4)
    if (!notices.profile.replacing.isEmpty()) {
        html += section.arg(QStringLiteral("Replacing the bundled libraries"));
        for (const QString &words : notices.profile.replacing)
            html += paragraphHtml(words, paragraph, notices.appBundle);
    }

    for (const BomNotices::Group &group : notices.groups) {
        html += section.arg(group.title.toHtmlEscaped());
        if (!group.about.isEmpty())
            html += paragraph.arg(withLinks(group.about));
        html += QStringLiteral("<ul>");
        for (const BomNotices::Component &component : group.components) {
            QString entry = QStringLiteral("<b>%1</b>").arg(component.name.toHtmlEscaped());
            if (!component.version.isEmpty())
                entry += QLatin1Char(' ') + component.version.toHtmlEscaped();
            if (!component.about.isEmpty())
                entry += QStringLiteral(" \u00B7 ") + withLinks(component.about);
            QString license = component.license;
            if (!component.usedUnder.isEmpty())
                license += QStringLiteral(", used under ") + component.usedUnder;
            if (!component.note.isEmpty())
                license += QStringLiteral("; ") + component.note;
            entry += QStringLiteral("<br/>") + license.toHtmlEscaped();
            if (!component.copyright.isEmpty())
                entry += QStringLiteral(" \u00B7 ") + component.copyright.toHtmlEscaped();
            QStringList links;
            for (const QString &id : component.texts) {
                const auto text = notices.texts.find(id);
                if (text != notices.texts.end()) {
                    links.append(QStringLiteral("<a href=\"%1\">%2</a>")
                                         .arg(textLink(id), text->label.toHtmlEscaped()));
                }
            }
            if (!links.isEmpty())
                entry += QStringLiteral("<br/>") + links.join(QStringLiteral(" \u00B7 "));
            html += item.arg(entry);
        }
        html += QStringLiteral("</ul>");
    }
    return html;
}

QString BomNoticesWindow::textHtml(const BomNotices::Text &text) const
{
    // The text as its file has it, in the system's fixed-width font, its lines kept. Where upstream
    // has it, at the version shipped:
    QStringList from;
    for (const QString &address : text.from) {
        from.append(QStringLiteral("<a href=\"%1\">%2</a>")
                            .arg(address.toHtmlEscaped(), shownAddress(address).toHtmlEscaped()));
    }
    return QStringLiteral("<p style=\"margin-bottom: 12px;\"><a href=\"%1\">\u2190 %2</a></p>"
                          "<p style=\"font-size: 17pt; font-weight: 600; margin-bottom: 4px;\">"
                          "%3</p>"
                          "<p style=\"line-height: 135%; margin-bottom: 14px;\">%4</p>"
                          "<pre style=\"font-family: %5; font-size: 11pt; "
                          "white-space: pre-wrap;\">%6</pre>")
            .arg(indexLink(), windowTitle().toHtmlEscaped(), text.title.toHtmlEscaped(),
                 from.join(QStringLiteral("<br/>")), fixedFamilies(),
                 BomNotices::textContent(text).toHtmlEscaped());
}
