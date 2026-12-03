#include "menusymbols.h"

#include <QAction>

namespace {

bool isOpening(QChar c)
{
    return c == u'(' || c == QChar(0xFF08);
}

bool isClosing(QChar c)
{
    return c == u')' || c == QChar(0xFF09);
}

// A title as pairing compares it: without a full-width "（X）", which Qt 6 takes out with its
// mnemonic and Qt 5 leaves in without the "&"
QString comparable(const QString &title)
{
    QString result;
    result.reserve(title.size());
    for (int i = 0; i < title.size(); ++i) {
        const QChar c = title.at(i);
        if (c == QChar(0xFF08) && i + 2 < title.size() && title.at(i + 2) == QChar(0xFF09)) {
            while (!result.isEmpty() && result.at(result.size() - 1).isSpace())
                result.chop(1);
            i += 2;
            continue;
        }
        result += c;
    }
    return result;
}

// Qt shows a key sequence of several strokes after the title, in parentheses
bool titleMatches(const QString &actionTitle, const QString &itemTitle)
{
    const QString action = comparable(actionTitle);
    const QString item = comparable(itemTitle);
    return item == action || item.startsWith(action + QLatin1String(" ("));
}

} // namespace

QString MenuSymbols::nativeTitle(const QString &text)
{
    // As QPlatformTheme::removeMnemonics, after Qt drops what follows a tab
    const QString original = text.section(u'\t', 0, 0);
    QString title;
    title.reserve(original.size());
    for (int i = 0; i < original.size(); ++i) {
        const QChar c = original.at(i);
        if (c == u'&') {
            // Drop it, and keep what it marks (so "&&" is "&")
            if (++i < original.size())
                title += original.at(i);
            continue;
        }
        if (isOpening(c) && i + 3 < original.size() && original.at(i + 1) == u'&'
            && original.at(i + 2) != u'&' && isClosing(original.at(i + 3))) {
            // "(&X)" as CJK translations write it, with the spaces before it
            while (!title.isEmpty() && title.at(title.size() - 1).isSpace())
                title.chop(1);
            i += 3;
            continue;
        }
        title += c;
    }
    return title;
}

MenuSymbols::Entry MenuSymbols::describe(const QAction *action)
{
    Entry entry;
    entry.separator = action->isSeparator();
    entry.visible = action->isVisible();
    if (!entry.separator)
        entry.title = nativeTitle(action->text());
    return entry;
}

bool MenuSymbols::appKitHasImage(const QString &selector)
{
    static const QStringList selectors = {
        // The application menu
        QStringLiteral("orderFrontStandardAboutPanel:"),
        QStringLiteral("orderFrontPreferencesPanel:"),
        QStringLiteral("hide:"),
        QStringLiteral("hideOtherApplications:"),
        QStringLiteral("unhideAllApplications:"),
        QStringLiteral("terminate:"),
        // Edit
        QStringLiteral("undo:"),
        QStringLiteral("redo:"),
        QStringLiteral("cut:"),
        QStringLiteral("copy:"),
        QStringLiteral("paste:"),
        QStringLiteral("pasteAndMatchStyle:"),
        QStringLiteral("delete:"),
        QStringLiteral("startDictation:"),
        QStringLiteral("orderFrontCharacterPalette:"),
        // View and Window
        QStringLiteral("toggleFullScreen:"),
        QStringLiteral("performMiniaturize:"),
        QStringLiteral("performZoom:"),
        QStringLiteral("arrangeInFront:"),
    };
    return selectors.contains(selector);
}

bool MenuSymbols::appKitDrawsImage(const QString &selector, const Versions &versions)
{
    // From macOS 26, for apps linked against its SDK
    return versions.system >= 26 && versions.sdk >= 26 && appKitHasImage(selector);
}

bool MenuSymbols::writesSymbol(const QString &selector, bool hasImage, ImageOwner &owner,
                               const Versions &versions)
{
    // AppKit's own image for a standard command isn't one somebody put there
    if (owner == ImageOwner::Unknown)
        owner = hasImage && !appKitHasImage(selector) ? ImageOwner::System : ImageOwner::Bom;
    return owner == ImageOwner::Bom && !appKitDrawsImage(selector, versions);
}

QVector<int> MenuSymbols::match(const QVector<Entry> &actions, const QVector<Entry> &items)
{
    QVector<int> matches(items.size(), -1);
    int next = 0;
    for (int item = 0; item < items.size(); ++item) {
        const Entry &native = items.at(item);
        for (int action = next; action < actions.size(); ++action) {
            const Entry &candidate = actions.at(action);
            if (candidate.separator != native.separator)
                continue;
            // Qt hides separators it collapses, whatever their actions say
            if (!native.separator
                && (candidate.visible != native.visible
                    || !titleMatches(candidate.title, native.title)))
                continue;
            matches[item] = action;
            next = action + 1;
            break;
        }
    }
    return matches;
}
