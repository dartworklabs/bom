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
    // An action's only: the title Qt 5 gives its item where that is another (Qt 5.15 leaves a
    // full-width mnemonic's "（O）" in), else empty
    QString qt5Title;
    bool separator = false;
    bool visible = true;
};

// The title Qt gives an action's native item: the text up to a tab, without its mnemonic ("&O",
// "(&O)" or "（&O）")
QString nativeTitle(const QString &text);

// The same in Qt 5.15, which drops a full-width mnemonic's "&" only: "開く（&O）…" is "開く（O）…"
QString qt5NativeTitle(const QString &text);

// An action as pairing sees it, from its text
Entry titled(const QString &text);

// An action as pairing sees it
Entry describe(const QAction *action);

// For each native item, the index of the action it was made for, or -1 for an item no action made
// or whose action can't be told. Items pair in order with the next action of the same kind,
// visibility and title (as Qt 6 or Qt 5 titles that action's item), so each of two items with one
// title gets its own action.
QVector<int> match(const QVector<Entry> &actions, const QVector<Entry> &items);

// Who put the image a native item has, as far as Bom knows
enum class ImageOwner {
    // Nobody Bom knows of: it hasn't looked at the item yet, or found it without an image and
    // hasn't written one
    Unknown,
    // Not Bom: the item had an image before Bom's first write
    System,
    // Bom wrote its symbol on the item
    Bom,
};

// Whether Bom puts its SF Symbol on a native item now, one rule for every row on every macOS and
// SDK: only on an item that had no image when Bom first saw it. An item with an image before Bom's
// first write keeps it for good, and owner becomes System: Qt's or an app's image, or the default
// AppKit gives a standard command (Hide, Quit, Minimize…) from macOS 26, which NSMenuItem.image
// hands out (on macOS 26.7 in an app linked against the 15.4 SDK too) and which assigning any image
// would end: assigning one clears AppKit's default-image state
// (https://developer.apple.com/forums/thread/800414). So Qt's About, Settings and Quit get Bom's
// symbols when they have no image, AppKit's rows keep AppKit's art where AppKit gives some. owner
// is what earlier passes found (Unknown at first); the caller makes it Bom once it has written, and
// Bom writes again when Qt has cleared its symbol.
bool writesSymbol(bool hasImage, ImageOwner &owner);

} // namespace MenuSymbols

#endif // MENUSYMBOLS_H
