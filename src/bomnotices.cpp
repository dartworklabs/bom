#include "bomnotices.h"
#include "bomtheme.h"

#include <QDesktopServices>
#include <QFile>
#include <QFontDatabase>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QRegularExpression>
#include <QScrollBar>
#include <QShortcut>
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

// The values the notices leave open: this build's version and repository, and the Qt it runs on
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

// An address as people read it: without the scheme
QString shownAddress(const QString &address)
{
    QString shown = address;
    shown.remove(QRegularExpression(QStringLiteral("^https?://(www\\.)?")));
    return shown;
}

} // namespace

BomNotices::Notices BomNotices::load()
{
    Notices notices;
    const QJsonObject root =
            QJsonDocument::fromJson(readFile(QStringLiteral(":/notices/notices.json")).toUtf8())
                    .object();
    notices.intro = strings(root.value(QLatin1String("intro")));
    notices.sourceNote = string(root, "sourceNote");

    const QJsonObject texts = root.value(QLatin1String("texts")).toObject();
    for (auto it = texts.begin(); it != texts.end(); ++it) {
        const QJsonObject object = it.value().toObject();
        Text text;
        text.id = it.key();
        text.label = string(object, "label");
        text.title = string(object, "title");
        text.file = string(object, "file");
        text.from = string(object, "from");
        notices.texts.insert(text.id, text);
    }

    const QJsonArray groups = root.value(QLatin1String("groups")).toArray();
    for (const QJsonValue &groupValue : groups) {
        const QJsonObject groupObject = groupValue.toObject();
        Group group;
        group.title = string(groupObject, "title");
        group.about = string(groupObject, "about");
        const QJsonArray components = groupObject.value(QLatin1String("components")).toArray();
        for (const QJsonValue &componentValue : components) {
            const QJsonObject object = componentValue.toObject();
            Component component;
            component.name = string(object, "name");
            component.version = string(object, "version");
            component.about = string(object, "about");
            component.license = string(object, "license");
            component.copyright = string(object, "copyright");
            component.texts = strings(object.value(QLatin1String("texts")));
            component.source = string(object, "source");
            component.bundle = strings(object.value(QLatin1String("bundle")));
            group.components.append(component);
        }
        notices.groups.append(group);
    }
    return notices;
}

QString BomNotices::textContent(const Text &text)
{
    QString content = readFile(QStringLiteral(":/notices/licenses/") + text.file);
    content.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    return content;
}

BomNoticesWindow::BomNoticesWindow(QWidget *parent) : QDialog(parent), notices(BomNotices::load())
{
    setObjectName(QStringLiteral("openSourceNotices"));
    setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    resize(WindowWidth, WindowHeight);
    setMinimumSize(360, 320);

    browser = new QTextBrowser(this);
    browser->setObjectName(QStringLiteral("noticesText"));
    browser->setFrameShape(QFrame::NoFrame);
    browser->setOpenLinks(false);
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
    if (event->type() == QEvent::WindowTitleChange && currentText.isEmpty()) {
        const int scroll = browser->verticalScrollBar()->value();
        render();
        browser->verticalScrollBar()->setValue(scroll);
    }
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

    // The page keeps its place when the colours change
    const int scroll = browser->verticalScrollBar()->value();
    render();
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
    if (!notices.sourceNote.isEmpty())
        html += paragraph.arg(withLinks(notices.sourceNote));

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
            entry += QStringLiteral("<br/>") + component.license.toHtmlEscaped();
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
    // The text as its file has it, in the system's fixed-width font, its lines kept
    const QFont fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    // Where upstream has it: an address, or a file of Qt's or Bom's source
    const QString from = text.from.startsWith(QLatin1String("https://"))
            ? QStringLiteral("<a href=\"%1\">%2</a>")
                      .arg(text.from.toHtmlEscaped(), shownAddress(text.from).toHtmlEscaped())
            : text.from.toHtmlEscaped();
    return QStringLiteral("<p style=\"margin-bottom: 12px;\"><a href=\"%1\">\u2190 %2</a></p>"
                          "<p style=\"font-size: 17pt; font-weight: 600; margin-bottom: 4px;\">"
                          "%3</p>"
                          "<p style=\"margin-bottom: 14px;\">%4</p>"
                          "<pre style=\"font-family: '%5'; font-size: 11pt; "
                          "white-space: pre-wrap;\">%6</pre>")
            .arg(indexLink(), windowTitle().toHtmlEscaped(), text.title.toHtmlEscaped(), from,
                 fixed.family(), BomNotices::textContent(text).toHtmlEscaped());
}
