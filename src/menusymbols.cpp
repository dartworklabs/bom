#include "menusymbols.h"

#include <QAction>

namespace {

// The parentheses of a "(&X)" mnemonic: ASCII ones, and full-width ones where fullWidth
bool isOpening(QChar c, bool fullWidth)
{
    return c == u'(' || (fullWidth && c == QChar(0xFF08));
}

bool isClosing(QChar c, bool fullWidth)
{
    return c == u')' || (fullWidth && c == QChar(0xFF09));
}

// Qt shows a key sequence of several strokes after the title, in parentheses
bool titleMatches(const QString &actionTitle, const QString &itemTitle)
{
    return itemTitle == actionTitle || itemTitle.startsWith(actionTitle + QLatin1String(" ("));
}

// The title Qt gives an action's native item: the text up to a tab, without "&" and without a
// "(&X)" mnemonic, also a full-width one where fullWidth (Qt 6's QPlatformTheme::removeMnemonics;
// Qt 5.15's handles only "(&X)")
QString withoutMnemonics(const QString &text, bool fullWidth)
{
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
        if (isOpening(c, fullWidth) && i + 3 < original.size() && original.at(i + 1) == u'&'
            && original.at(i + 2) != u'&' && isClosing(original.at(i + 3), fullWidth)) {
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

} // namespace

QString MenuSymbols::nativeTitle(const QString &text)
{
    return withoutMnemonics(text, true);
}

QString MenuSymbols::qt5NativeTitle(const QString &text)
{
    return withoutMnemonics(text, false);
}

MenuSymbols::Entry MenuSymbols::titled(const QString &text)
{
    Entry entry;
    entry.title = nativeTitle(text);
    const QString qt5Title = qt5NativeTitle(text);
    if (qt5Title != entry.title)
        entry.qt5Title = qt5Title;
    return entry;
}

MenuSymbols::Entry MenuSymbols::describe(const QAction *action)
{
    Entry entry = action->isSeparator() ? Entry() : titled(action->text());
    entry.separator = action->isSeparator();
    entry.visible = action->isVisible();
    return entry;
}

bool MenuSymbols::writesSymbol(bool hasImage, ImageOwner &owner)
{
    if (owner == ImageOwner::Unknown && hasImage)
        owner = ImageOwner::System;
    return owner != ImageOwner::System;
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
                    || !(titleMatches(candidate.title, native.title)
                         || (!candidate.qt5Title.isEmpty()
                             && titleMatches(candidate.qt5Title, native.title)))))
                continue;
            matches[item] = action;
            next = action + 1;
            break;
        }
    }
    return matches;
}
