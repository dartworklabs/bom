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
// visibility and title, so each of two items with one title gets its own action. Titles compare
// the same way on both sides, so a full-width "（O）" Qt 5 leaves in an item's title is no
// difference.
QVector<int> match(const QVector<Entry> &actions, const QVector<Entry> &items);

// Who put the image a native item has, as far as Bom knows
enum class ImageOwner {
    // Bom hasn't looked at the item yet
    Unknown,
    // Qt or an app: the item had an image of its own before Bom's first write
    System,
    // Nobody: the item had none (or only AppKit's image for its command), so Bom's symbol goes on
    // (again after Qt clears it) unless AppKit draws one for its command
    Bom,
};

// The macOS the app runs on and the macOS SDK it was linked against (major versions)
struct Versions
{
    int system = 0;
    int sdk = 0;
};

// The standard commands AppKit has its own menu image for, by the item's action selector: the
// ones from macOS 26's table of action images (hide:, terminate:, copy: …) that Bom's menus can
// show. From macOS 26 NSMenuItem.image hands that image out for such an item whatever SDK the app
// was linked against, so an image there doesn't mean anyone put one on it.
bool appKitHasImage(const QString &selector);

// Whether AppKit draws its own image for the command: an appKitHasImage selector, on macOS 26 or
// later, in an app linked against the macOS 26 SDK or later. With the versions in this one place.
// Qt's items moved to the application menu (About, Settings, Quit) count by the selector they
// carry when Bom looks: once Qt has paired them with Bom's actions that is Qt's own dispatching
// selector, which AppKit has no image for, so they get Bom's symbols; Quit's terminate: before
// that is AppKit's.
bool appKitDrawsImage(const QString &selector, const Versions &versions);

// Whether Bom puts its SF Symbol on a native item now. hasImage is whether the item has an image;
// owner is what earlier passes found (Unknown the first time), and is updated: an item that had an
// image of its own before Bom's first write keeps it for good. A command AppKit draws an image
// for (judged by its selector now, as Qt can change it) gets none from Bom. Otherwise Bom's symbol
// goes on, again whenever Qt has cleared it.
bool writesSymbol(const QString &selector, bool hasImage, ImageOwner &owner,
                  const Versions &versions);

} // namespace MenuSymbols

#endif // MENUSYMBOLS_H
