#include "legacysettings.h"

#include <QStringList>

int LegacySettings::importOnce(QSettings &legacy, QSettings &current)
{
    if (current.contains(markerKey))
        return 0;

    int copied = 0;
    const QStringList keys = legacy.allKeys();
    for (const QString &key : keys) {
        // A macOS settings domain can also hold keys AppKit wrote for itself; they describe the
        // old app, not qView's choices.
        if (key.startsWith(QLatin1String("NS")) || key.startsWith(QLatin1String("Apple")))
            continue;
        if (current.contains(key))
            continue;
        current.setValue(key, legacy.value(key));
        ++copied;
    }

    current.setValue(markerKey, true);
    current.sync();
    return copied;
}

int LegacySettings::importFromQView()
{
    QSettings legacy(QSettings::NativeFormat, QSettings::UserScope, QStringLiteral("qView"),
                     QStringLiteral("qView"));
    QSettings current;
    // Without this, macOS also lists keys from the system-wide domain (AppleLanguages and the
    // like), and copying those into the app's own domain would pin them.
    legacy.setFallbacksEnabled(false);
    current.setFallbacksEnabled(false);
    return importOnce(legacy, current);
}
