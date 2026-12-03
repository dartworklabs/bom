#ifndef MENUSYMBOLS_H
#define MENUSYMBOLS_H

#include <QString>
#include <QVector>

class QAction;

// How a menu's native macOS items are paired with the menu's actions (spec §6.16), apart from
// AppKit so it can be tested anywhere. Qt makes one native item for each action, in the actions'
// order, and keeps the item of a hidden action, hidden; it moves some actions' items to the
// application menu (About, Settings, Quit), and AppKit adds items of its own (Minimize…). A title
// alone doesn't tell items apart: under Open With an app may be called "Other...", like the chooser
// after it.
namespace MenuSymbols {

// What pairing looks at, of an action or of a native item
struct Entry
{
    QString title;
    bool separator = false;
    bool visible = true;
};

// The title Qt gives an action's native item: the text up to a tab, without its mnemonic ("&O",
// "(&O)" or "（&O）")
QString nativeTitle(const QString &text);

// An action as pairing sees it
Entry describe(const QAction *action);

// For each native item, the index of the action it was made for, or -1 for an item no action made
// or whose action can't be told. Items pair in order with the next action of the same kind,
// visibility and title, so each of two items with one title gets its own action.
QVector<int> match(const QVector<Entry> &actions, const QVector<Entry> &items);

} // namespace MenuSymbols

#endif // MENUSYMBOLS_H
