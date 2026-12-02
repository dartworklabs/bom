#ifndef LEGACYSETTINGS_H
#define LEGACYSETTINGS_H

#include <QSettings>

// This app is a fork of qView and keeps its settings under its own name. On the first run it
// copies what qView saved (recent files, window position, options, shortcuts), so people who
// switch from qView keep them. qView's own settings are only read, never changed or removed.
namespace LegacySettings
{
    // Copies every key of `legacy` that `current` doesn't have yet, unless `current` records that
    // this was done before. Keys owned by macOS (NS*, Apple*) are skipped. Returns the number of
    // keys copied; 0 when the import already happened or there was nothing to copy.
    int importOnce(QSettings &legacy, QSettings &current);

    // importOnce() from qView's settings (organization and application "qView") into this app's.
    // Call it after the organization and application names are set and before anything reads
    // settings.
    int importFromQView();

    // The key in the current settings that records the import
    const char *const markerKey = "legacy/importedfromqview";
}

#endif // LEGACYSETTINGS_H
