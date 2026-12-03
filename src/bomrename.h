#ifndef BOMRENAME_H
#define BOMRENAME_H

#include "qvimagecore.h"

#include <QDateTime>
#include <QList>
#include <QString>
#include <QStringList>

#include <functional>

// Renaming photos by a rule (spec §6.15): each photo's new name, whether two would get the same
// one, and the renaming itself, done so that every photo gets its new name or none does, and
// undone the same way. No windows here; BomRenameWindow shows it.
namespace BomRename {

// The rules the window offers: the date taken and a number, the date alone, words and a number,
// the date and the original name
enum class Preset { DateNumber, Date, WordsNumber, DateName };

// 2026-11-28, 20261128, 2026-11-28 15.42.10, 261128
enum class DateStyle { Dashes, Compact, WithTime, Short };

struct Rule
{
    Preset preset = Preset::DateNumber;
    QString words;
    DateStyle dateStyle = DateStyle::Dashes;
    int start = 1;
    int digits = 3;
    QString separator = QStringLiteral("_");
    // A single photo gets no number ("2026-11-28.jpg", not "2026-11-28_001.jpg") unless this is
    // set, as "Add a Number" does when its name would clash
    bool numberSinglePhoto = false;

    bool usesDate() const;
    bool usesNumber() const;
    bool usesWords() const;
};

// A photo as the rule sees it
struct Photo
{
    QString path;
    QString fileName;
    // The name without its extension, and the extension ("IMG_4203", "jpg"; "a.b", "png")
    QString baseName;
    QString suffix;
    // When it was taken, or when it was last modified if it doesn't say (takenIsModified)
    QDateTime taken;
    bool takenIsModified = false;
    // Which file it was when read: renaming checks it is still that file
    QVImageCore::FileVersion version;
    // Whether the version, and taken, have been read yet; a folder's are read in the background
    bool read = false;
    bool dateRead = false;
};

// The photo at path, its names only
Photo photoAt(const QString &path);
// Reads its version, and with dates its date taken (or modification date) unless already read.
// Any thread.
void readPhoto(Photo &photo, bool dates);

// Where dates taken come from: ImageIO on macOS (QVCocoaFunctions::readPhotoMetadata), nothing
// elsewhere, so there every photo goes by its modification date
using DateReader = std::function<QDateTime(const QString &path)>;
#ifdef QV_BUILDING_TESTS
// For tests: a reader of their own (none for the default)
void setDateReaderForTests(DateReader reader);
#endif

// One photo's line in the preview
struct Row
{
    QString path;
    QString oldName;
    QString newName;
    bool changes = false;
    // Its new name is another photo's new name, or the name of something staying in the folder
    bool clashes = false;
    // Dated by its modification date
    bool usesModified = false;
    // It (or its date) isn't read yet, so its new name isn't known
    bool pending = false;
};

struct Preview
{
    QList<Row> rows;
    int changes = 0;
    int clashes = 0;
    bool usesModified = false;
    bool pending = false;
    // Whether the names have numbers (a rule with a number left out for a single photo has none)
    bool numbered = false;
};

// The date as the style writes it, from the clock time recorded (date() and time())
QString dateText(const QDateTime &dateTime, DateStyle style);

// Words made fit for a file name: "/" and ":" become "-" (one separates folders, Finder shows the
// other as "/"), no spaces at the ends and no dots at the start (a hidden file)
QString sanitized(QString text);

// What two names are compared by: case and Unicode normalization ignored, as macOS's file systems
// (and Windows') ignore them
QString nameKey(const QString &name);

// The new names the rule gives the photos, in their order (numbers count in it), and which clash
// with each other or with otherNames, the folder's other names
Preview preview(const Rule &rule, const QList<Photo> &photos, const QStringList &otherNames);

// The names in folder other than the photos': files, folders and hidden ones
QStringList otherNames(const QString &folder, const QList<Photo> &photos);

// One file to rename, and the version it had when its new name was worked out
struct Change
{
    QString from;
    QString to;
    QVImageCore::FileVersion version;
};

// What preview's changing rows ask for
QList<Change> changes(const Preview &preview, const QList<Photo> &photos);

// The same renames the other way, to put names back
QList<Change> reversed(const QList<Change> &changes);

struct Result
{
    bool success = false;
    // Nothing was renamed: a file was gone, or another file, or changed, or a new name was taken
    // by then
    bool changedSince = false;
    // A rename failed and putting the names back failed too, so some keep their new or their
    // temporary names
    bool incomplete = false;
    // The file it was about and the system's words, when it failed
    QString path;
    QString error;
};

// Renames every change (all in one folder) after checking each file is still the version it was
// and each new name is free (but for names the others give up): first each to a temporary name of
// its own, then each to its new name, so names can swap or go round. Any failure puts back every
// name changed so far.
Result apply(const QList<Change> &changes);

#ifdef QV_BUILDING_TESTS
// For tests: what renaming a file does instead of QFile::rename (null for that again)
using RenameFunction = std::function<bool(const QString &from, const QString &to, QString *error)>;
void setRenameFunctionForTests(RenameFunction rename);
#endif

} // namespace BomRename

#endif // BOMRENAME_H
