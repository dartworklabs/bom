#ifndef SHORTCUTMANAGER_H
#define SHORTCUTMANAGER_H

#include <QObject>
#include <QHash>
#include <QKeySequence>

#include <functional>

class ShortcutManager : public QObject
{
    Q_OBJECT
public:
    struct SShortcut
    {
        QString readableName;
        QString name;
        QStringList defaultShortcuts;
        QStringList shortcuts;
        // False for a shortcut the platform fixes: it always has its default, which no other
        // shortcut may take
        bool editable = true;
        // What the settings hold (or the default): shortcuts in use can leave out a fixed key
        QStringList savedShortcuts;
    };

    // The platform's keys for a standard key, which many defaults come from
    static QStringList keyBindingsToStringList(QKeySequence::StandardKey sequence);

    // What gives the platform's keys for a standard key (QKeySequence::keyBindings); tests stand
    // in another platform's. Returns the one it replaces; an empty function puts the platform's
    // back.
    using KeyBindings = std::function<QList<QKeySequence>(QKeySequence::StandardKey)>;
    static KeyBindings setKeyBindings(const KeyBindings &bindings);

    // The settings key that records which defaults the saved shortcuts were last checked against
    // (see forgetKeptFormerDefaults), and the version of the defaults now
    static const char *const defaultsVersionKey;
    static const int defaultsVersion;

    static QList<QKeySequence> stringListToKeySequenceList(const QStringList &stringList)
    {

        QList<QKeySequence> keySequences;
        for (const auto &string : stringList) {
            keySequences << QKeySequence::fromString(string);
        }
        return keySequences;
    }

    static QString stringListToReadableString(QStringList stringList)
    {
        return QKeySequence::fromString(stringList.join(", ")).toString(QKeySequence::NativeText);
    }

    static QStringList readableStringToStringList(QString shortcutString)
    {
        return QKeySequence::fromString(shortcutString, QKeySequence::NativeText)
                .toString()
                .split(", ");
    }

    explicit ShortcutManager(QObject *parent = nullptr);

    // Older versions saved every shortcut whenever their settings were confirmed, so a saved
    // shortcut that is what an older version had as its default is one the user kept. Once for each
    // change of the defaults (spec §6.10), such a saved shortcut is removed and follows the new
    // default; anything else saved is the user's and stays, a cleared one too (even where an
    // older default had no keys).
    void forgetKeptFormerDefaults();

    void updateShortcuts();

    void hideShortcuts();

    void setShortcutHidden(const QString &shortcut);

    void setShortcutsHidden(const QStringList &shortcuts);

    const QList<SShortcut> &getShortcutsList() const { return shortcutsList; }

signals:
    void shortcutsUpdated();

protected:
    void initializeShortcutsList();

    // The defaults older versions had for the shortcuts whose defaults have changed since, by name:
    // each list is one older version's default on this platform
    static QHash<QString, QList<QStringList>> formerDefaults();

private:
    QList<SShortcut> shortcutsList;

    QStringList hiddenShortcuts;
};

#endif // SHORTCUTMANAGER_H
