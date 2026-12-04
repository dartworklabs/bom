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
    // A number after the name whatever the rule, even for a single photo, which otherwise gets
    // none ("2026-11-28.jpg", not "2026-11-28_001.jpg"): what "Add a Number" does when names
    // would clash. The rule's other parts and its date style stay as they are.
    bool addNumber = false;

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
// The version as text, to tell a file's versions apart (empty for an unknown one)
QString versionKey(const QVImageCore::FileVersion &version);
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

// Words (or an original name) made fit to be part of a file name on every system: "/", "\" and
// ":" become "-" (separators of folders; Finder shows ":" as "/"), as do the other characters
// Windows doesn't allow there; control characters go; no spaces at the ends, no dots at the start
// (a hidden file) and, on Windows, none at the end
QString sanitized(const QString &text);

// Whether name is one file name in a folder, as this system takes it: not empty, not "." or "..",
// with no folder separator in it
bool isFileName(const QString &name);

// Moves the file at from to to only if nothing is at to, never replacing another file, also one
// that appears meanwhile: in one step where the system has it (renamex_np RENAME_EXCL on macOS,
// renameat2 RENAME_NOREPLACE on Linux, MoveFileEx on Windows). On a volume without that (FAT,
// exFAT, some network volumes), a look right before the rename and right after: only a file
// appearing at to between the two could be replaced. Returns whether the file is at to, seen to
// be it. moved says whether it left from: also true when the rename went through but what is at
// to afterwards isn't the file (another app moved it on and put its own there), which then is
// neither at from nor known to be at to. error gets the system's words, or
// changedWhileRenamingText(). What renaming does.
bool renameWithoutReplacing(const QString &from, const QString &to, QString *error = nullptr,
                            bool *moved = nullptr);

// "It changed while it was being renamed"
QString changedWhileRenamingText();

// Whether the volume of folder keeps a file's number (inode, file ID) when the file is renamed.
// FAT and exFAT don't (on macOS, Linux and Windows); there a file is told by its size and time.
bool hasStableFileIds(const QString &folder);
// Whether the file at path is still that version: the same file, unchanged (on a volume without
// stable file numbers: the same size and modification time)
bool isUnchanged(const QString &path, const QVImageCore::FileVersion &expected, bool stableIds);
// Whether the file at path is the same file, changed or not (its device and number; on a volume
// without stable ones, the same size and modification time)
bool isSameFile(const QString &path, const QVImageCore::FileVersion &expected, bool stableIds);

// How renameWithoutReplacing goes about it, and where in the look before and after another app
// could step in (Unix: Windows has MoveFileEx alone)
enum class RenameMethod { Native, Look };
enum class RenameStep { Looked, Renamed };
#ifdef QV_BUILDING_TESTS
// For tests: the way to rename (Look: as on a volume without the native one), something to do
// between its steps (another app's move), and whether volumes keep file numbers (-1: as they say)
void setRenameMethodForTests(RenameMethod method);
void setRenameStepForTests(std::function<void(RenameStep)> hook);
void setStableFileIdsForTests(int stable);
#endif

// What two names are compared by: case and Unicode normalization ignored, as macOS's file systems
// (and Windows') ignore them
QString nameKey(const QString &name);

// The new names the rule gives the photos, in their order (numbers count in it), and which clash
// with each other or with otherNames, the folder's other names
Preview preview(const Rule &rule, const QList<Photo> &photos, const QStringList &otherNames);

// The names in folder other than the photos' own entries: files, folders and hidden ones, also
// those whose names differ from a photo's only in case (on a volume that tells case apart)
QStringList otherNames(const QString &folder, const QList<Photo> &photos);

// entries without each name's own entry: the one spelt the same, else (a volume that ignores
// them) one that differs only in its Unicode form or case. Only that one: where a volume tells
// case apart, "TRIP.JPG" stays beside a photo "trip.jpg".
QStringList withoutEntries(QStringList entries, const QStringList &names);

// One file to rename, and the version it had when its new name was worked out. A file the preview
// showed keeping its name is one with from and to the same.
struct Change
{
    QString from;
    QString to;
    QVImageCore::FileVersion version;
};

// What preview's changing rows ask for
QList<Change> changes(const Preview &preview, const QList<Photo> &photos);
// Preview's other rows: the photos that keep their names
QList<Change> unchanged(const Preview &preview, const QList<Photo> &photos);

// The same renames the other way, to put names back
QList<Change> reversed(const QList<Change> &changes);

struct Result
{
    // A photo a failed rename couldn't put back under its own name, and where it is now: its new
    // name, another visible name, or (where no name was free) a hidden temporary one, each seen
    // to hold the photo right before it is given; empty when where it is can't be told (what is
    // at the name it went to isn't it any more), error then changedWhileRenamingText()
    struct Left
    {
        QString original;
        QString now;
        QString error;
    };

    bool success = false;
    // Nothing was renamed: a file was gone, or another file, or changed, or a new name was taken
    // by then
    bool changedSince = false;
    // Nothing was renamed: a new name isn't one file name in the photo's own folder
    bool invalidName = false;
    // A rename failed and putting the names back failed too: left says where those photos are
    bool incomplete = false;
    QList<Left> left;
    // The file it was about and the system's words, when it failed
    QString path;
    QString error;
};

// Renames every change (all in one folder) after checking that each new name is a file name in
// its photo's folder, that each file, and each one in unchanged (the photos the preview showed
// keeping their names), is still the version it was, and that each new name is free (but for
// names the others give up): first each to a temporary name of its own, then each to its new
// name, so names can swap or go round. Any failure puts back every name changed so far, also
// one whose rename went through but couldn't be seen to have, or said it failed while the file
// left its name all the same (looked for at the new name); a photo is moved back only from a
// place seen to hold it, and one that can't go back is left under its new name or another
// visible one rather than a hidden temporary name, and is listed in the result.
Result apply(const QList<Change> &changes, const QList<Change> &unchanged = {});

#ifdef QV_BUILDING_TESTS
// For tests: what renaming a file does instead of renameWithoutReplacing (null for that again).
// It says only whether it worked; when it says not, the file is taken to have moved if nothing
// is at from any more, as for a real rename.
using RenameFunction = std::function<bool(const QString &from, const QString &to, QString *error)>;
void setRenameFunctionForTests(RenameFunction rename);
#endif

} // namespace BomRename

#endif // BOMRENAME_H
