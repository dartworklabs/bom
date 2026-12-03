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

// Qt shows a key sequence of several strokes after the title, in parentheses
bool titleMatches(const QString &actionTitle, const QString &itemTitle)
{
    return itemTitle == actionTitle || itemTitle.startsWith(actionTitle + QLatin1String(" ("));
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
