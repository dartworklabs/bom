#include "bomrename.h"

#ifdef COCOA_LOADED
#  include "qvcocoafunctions.h"
#endif

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QRandomGenerator>
#include <QSet>
#include <QVector>

#include <QCoreApplication>

#ifdef Q_OS_WIN
#  include <qt_windows.h>
#else
#  include <cerrno>
#  include <cstdio>
#  include <fcntl.h>
#  include <sys/stat.h>
#  include <unistd.h>
#  ifdef Q_OS_DARWIN
#    include <sys/mount.h>
#    include <sys/param.h>
#  endif
#  ifdef Q_OS_LINUX
#    include <sys/syscall.h>
#    include <sys/vfs.h>
#    ifndef RENAME_NOREPLACE
#      define RENAME_NOREPLACE (1 << 0)
#    endif
#  endif
#endif

namespace BomRename {

namespace {

DateReader &dateReaderForTests()
{
    static DateReader reader;
    return reader;
}

QDateTime readDateTaken(const QString &path)
{
    if (const DateReader &reader = dateReaderForTests())
        return reader(path);
#ifdef COCOA_LOADED
    return QVCocoaFunctions::readPhotoMetadata(path).taken;
#else
    Q_UNUSED(path)
    return {};
#endif
}

#ifdef QV_BUILDING_TESTS
RenameFunction &renameForTests()
{
    static RenameFunction rename;
    return rename;
}

RenameMethod &methodForTests()
{
    static RenameMethod method = RenameMethod::Native;
    return method;
}

std::function<void(RenameStep)> &stepForTests()
{
    static std::function<void(RenameStep)> hook;
    return hook;
}

int &stableIdsForTests()
{
    static int stable = -1;
    return stable;
}
#endif

RenameMethod renameMethod()
{
#ifdef QV_BUILDING_TESTS
    return methodForTests();
#else
    return RenameMethod::Native;
#endif
}

void renameStep(RenameStep step)
{
#ifdef QV_BUILDING_TESTS
    if (const auto &hook = stepForTests())
        hook(step);
#else
    Q_UNUSED(step)
#endif
}

bool isEntry(const QString &path)
{
    const QFileInfo info(path);
    return info.exists() || info.isSymLink();
}

// What a rename did: nothing (the file is still at from), moved it (it is at to), or moved it
// where what is at to afterwards isn't seen to be it (so it is at neither, as far as is known)
enum class Moved { No, Yes, Unverified };

Moved renameFile(const QString &from, const QString &to, QString *error)
{
    bool moved = false;
    const bool done = [&]() {
#ifdef QV_BUILDING_TESTS
        if (const RenameFunction &rename = renameForTests())
            return rename(from, to, error);
#endif
        return renameWithoutReplacing(from, to, error, &moved);
    }();
    if (done)
        return Moved::Yes;
    if (moved)
        return Moved::Unverified;
    // Said not to have moved, but gone from its name all the same (another app moved it, or a
    // network volume did the rename and still said it failed): looked for at to, as if moved
    return isEntry(from) ? Moved::No : Moved::Unverified;
}

QString numberText(int number, int digits)
{
    return QStringLiteral("%1").arg(number, qBound(1, digits, 9), 10, QLatin1Char('0'));
}

// A name in folder that nothing has, hidden, so no folder list shows it while the photo passes
// through it. It keeps the photo's extension: one left there is still a photo of its kind.
QString temporaryPath(const QDir &folder, int index, const QString &original)
{
    const QString suffix = QFileInfo(original).suffix();
    for (;;) {
        const QString name =
                QStringLiteral(".bom-rename-%1-%2")
                        .arg(QRandomGenerator::global()->generate(), 8, 16, QLatin1Char('0'))
                        .arg(index)
                + (suffix.isEmpty() ? QString() : QLatin1Char('.') + suffix);
        const QString path = folder.filePath(name);
        if (!isEntry(path))
            return path;
    }
}

QStringList folderEntries(const QString &folder)
{
    return QDir(folder).entryList(QDir::AllEntries | QDir::Hidden | QDir::System
                                  | QDir::NoDotAndDotDot);
}

void takeEntry(QStringList &entries, const QString &name)
{
    int index = entries.indexOf(name);
    if (index < 0) {
        const QString composed = name.normalized(QString::NormalizationForm_C);
        for (int i = 0; i < entries.size() && index < 0; ++i) {
            if (entries.at(i).normalized(QString::NormalizationForm_C) == composed)
                index = i;
        }
    }
    if (index < 0) {
        const QString key = nameKey(name);
        for (int i = 0; i < entries.size() && index < 0; ++i) {
            if (nameKey(entries.at(i)) == key)
                index = i;
        }
    }
    if (index >= 0)
        entries.removeAt(index);
}

// Visible names in folder for a photo that can't have its own back: "IMG_4203 2.jpg" and on, as
// Finder names a copy. Whether one is free is for the rename to find, which never replaces.
QStringList visibleNamesFor(const QDir &folder, const QString &original)
{
    const QFileInfo info(original);
    const QString base = info.completeBaseName();
    const QString suffix = info.suffix();
    QStringList names;
    for (int i = 2; i < 100; ++i) {
        names << folder.filePath(QStringLiteral("%1 %2").arg(base).arg(i)
                                 + (suffix.isEmpty() ? QString() : QLatin1Char('.') + suffix));
    }
    return names;
}

bool isSameFolder(const QString &first, const QString &second)
{
    return QDir::cleanPath(QFileInfo(first).absolutePath())
            == QDir::cleanPath(QFileInfo(second).absolutePath());
}

} // namespace

bool Rule::usesDate() const
{
    return preset != Preset::WordsNumber;
}

bool Rule::usesNumber() const
{
    return preset == Preset::DateNumber || preset == Preset::WordsNumber;
}

bool Rule::usesWords() const
{
    return preset == Preset::WordsNumber;
}

Photo photoAt(const QString &path)
{
    const QFileInfo info(path);
    Photo photo;
    photo.path = info.absoluteFilePath();
    photo.fileName = info.fileName();
    photo.baseName = info.completeBaseName();
    photo.suffix = info.suffix();
    return photo;
}

QString versionKey(const QVImageCore::FileVersion &version)
{
    if (version.size < 0)
        return {};
    return QStringLiteral("%1:%2.%3:%4:%5")
            .arg(version.device)
            .arg(version.inodeHigh)
            .arg(version.inode)
            .arg(version.size)
            .arg(version.modified);
}

void readPhoto(Photo &photo, bool dates)
{
    photo.version = QVImageCore::getFileVersion(photo.path);
    photo.read = true;
    if (!dates || photo.dateRead)
        return;
    const QDateTime taken = readDateTaken(photo.path);
    if (taken.isValid()) {
        photo.taken = taken;
        photo.takenIsModified = false;
    } else {
        photo.taken = QFileInfo(photo.path).lastModified();
        photo.takenIsModified = true;
    }
    photo.dateRead = true;
}

#ifdef QV_BUILDING_TESTS
void setRenameMethodForTests(RenameMethod method)
{
    methodForTests() = method;
}

void setRenameStepForTests(std::function<void(RenameStep)> hook)
{
    stepForTests() = std::move(hook);
}

void setStableFileIdsForTests(int stable)
{
    stableIdsForTests() = stable;
}

void setDateReaderForTests(DateReader reader)
{
    dateReaderForTests() = std::move(reader);
}

void setRenameFunctionForTests(RenameFunction rename)
{
    renameForTests() = std::move(rename);
}
#endif

QString dateText(const QDateTime &dateTime, DateStyle style)
{
    const QDate date = dateTime.date();
    switch (style) {
    case DateStyle::Dashes:
        return date.toString(QStringLiteral("yyyy-MM-dd"));
    case DateStyle::Compact:
        return date.toString(QStringLiteral("yyyyMMdd"));
    case DateStyle::WithTime:
        // Dots in the time: a colon can't be in a name
        return date.toString(QStringLiteral("yyyy-MM-dd")) + QLatin1Char(' ')
                + dateTime.time().toString(QStringLiteral("HH.mm.ss"));
    case DateStyle::Short:
        return date.toString(QStringLiteral("yyMMdd"));
    }
    return {};
}

QString sanitized(const QString &text)
{
    // The same on every system, so a name made on one is a name on the others
    QString made;
    made.reserve(text.size());
    for (const QChar c : text) {
        if (c.unicode() < 0x20 || c.unicode() == 0x7f)
            continue;
        static const QString unfit = QStringLiteral("/\\:*?\"<>|");
        made += unfit.contains(c) ? QLatin1Char('-') : c;
    }
    made = made.trimmed();
    while (made.startsWith(QLatin1Char('.')))
        made = made.mid(1).trimmed();
#ifdef Q_OS_WIN
    // Windows drops dots and spaces at the end of a name
    while (made.endsWith(QLatin1Char('.')) || made.endsWith(QLatin1Char(' ')))
        made.chop(1);
#endif
    return made;
}

bool renameWithoutReplacing(const QString &from, const QString &to, QString *error, bool *moved)
{
    if (moved)
        *moved = false;
#ifdef Q_OS_WIN
    // MoveFileEx without MOVEFILE_REPLACE_EXISTING fails when the target exists. Extended-length
    // paths, as the image core uses, so long ones work too.
    const auto nativePath = [](const QString &path) {
        QString native =
                QDir::toNativeSeparators(QDir::cleanPath(QFileInfo(path).absoluteFilePath()));
        if (native.startsWith(QLatin1String("\\\\?\\"))
            || native.startsWith(QLatin1String("\\\\.\\")))
            return native.toStdWString();
        if (native.startsWith(QLatin1String("\\\\")))
            return (QLatin1String("\\\\?\\UNC\\") + native.mid(2)).toStdWString();
        return (QLatin1String("\\\\?\\") + native).toStdWString();
    };
    const std::wstring source = nativePath(from);
    const std::wstring target = nativePath(to);
    if (::MoveFileExW(source.c_str(), target.c_str(), 0)) {
        if (moved)
            *moved = true;
        return true;
    }
    if (error)
        *error = qt_error_string(int(::GetLastError()));
    return false;
#else
    const QByteArray source = QFile::encodeName(from);
    const QByteArray target = QFile::encodeName(to);
    const auto failed = [error]() {
        if (error)
            *error = qt_error_string(errno);
        return false;
    };

    if (renameMethod() == RenameMethod::Native) {
#  if defined(Q_OS_DARWIN)
        // One step that fails when the target exists (APFS, HFS+, most volumes)
        if (__builtin_available(macOS 10.12, *)) {
            if (::renamex_np(source.constData(), target.constData(), RENAME_EXCL) == 0) {
                if (moved)
                    *moved = true;
                return true;
            }
            if (errno != ENOTSUP && errno != EINVAL)
                return failed();
        }
#  elif defined(Q_OS_LINUX) && defined(SYS_renameat2)
        if (::syscall(SYS_renameat2, AT_FDCWD, source.constData(), AT_FDCWD, target.constData(),
                      RENAME_NOREPLACE)
            == 0) {
            if (moved)
                *moved = true;
            return true;
        }
        if (errno != EINVAL && errno != ENOSYS && errno != ENOTSUP)
            return failed();
#  endif
    }

    // A volume without it (FAT, exFAT, some network volumes), where refusing would leave no way
    // to rename at all: a look right before the rename and another right after. Only a file
    // appearing at the new name between the two could be replaced; one there after is seen. No
    // hard link and unlink instead: an unlink can't be made to remove only the photo's name, so
    // between a look and it another app's file, or the photo's last name, could go.
    struct stat photo;
    if (::lstat(source.constData(), &photo) != 0)
        return failed();
    struct stat st;
    if (::lstat(target.constData(), &st) == 0) {
        errno = EEXIST;
        return failed();
    }
    renameStep(RenameStep::Looked);
    if (::rename(source.constData(), target.constData()) != 0)
        return failed();
    if (moved)
        *moved = true;
    renameStep(RenameStep::Renamed);
    // The photo by its size and time (FAT gives a file another number when it is renamed)
#  ifdef Q_OS_DARWIN
    const auto sameTime = [&photo](const struct stat &other) {
        return other.st_mtimespec.tv_sec == photo.st_mtimespec.tv_sec
                && other.st_mtimespec.tv_nsec == photo.st_mtimespec.tv_nsec;
    };
#  else
    const auto sameTime = [&photo](const struct stat &other) {
        return other.st_mtim.tv_sec == photo.st_mtim.tv_sec
                && other.st_mtim.tv_nsec == photo.st_mtim.tv_nsec;
    };
#  endif
    if (::lstat(target.constData(), &st) == 0 && st.st_dev == photo.st_dev
        && st.st_size == photo.st_size && sameTime(st))
        return true;
    if (error)
        *error = changedWhileRenamingText();
    return false;
#endif
}

QString changedWhileRenamingText()
{
    //: Why a photo couldn't be renamed: another app moved or replaced it, or put a file at its
    //: new name, while Bom was renaming it
    return QCoreApplication::translate("BomRenameWindow", "It changed while it was being renamed");
}

bool hasStableFileIds(const QString &folder)
{
#ifdef QV_BUILDING_TESTS
    if (stableIdsForTests() >= 0)
        return stableIdsForTests() == 1;
#endif
#if defined(Q_OS_DARWIN) || defined(Q_OS_LINUX)
    struct statfs volume;
    if (::statfs(QFile::encodeName(folder).constData(), &volume) != 0)
        return true;
#  ifdef Q_OS_DARWIN
    const QByteArray type(volume.f_fstypename);
    return type != "msdos" && type != "exfat";
#  else
    // MSDOS_SUPER_MAGIC (vfat, msdos) and EXFAT_SUPER_MAGIC
    return volume.f_type != 0x4d44 && volume.f_type != 0x2011BAB0;
#  endif
#elif defined(Q_OS_WIN)
    const std::wstring path =
            QDir::toNativeSeparators(QFileInfo(folder).absoluteFilePath()).toStdWString();
    wchar_t root[MAX_PATH + 1] = {};
    wchar_t type[MAX_PATH + 1] = {};
    if (!::GetVolumePathNameW(path.c_str(), root, MAX_PATH + 1)
        || !::GetVolumeInformationW(root, nullptr, 0, nullptr, nullptr, nullptr, type,
                                    MAX_PATH + 1))
        return true;
    const QString name = QString::fromWCharArray(type);
    return !name.startsWith(QLatin1String("FAT"), Qt::CaseInsensitive)
            && name.compare(QLatin1String("exFAT"), Qt::CaseInsensitive) != 0;
#else
    Q_UNUSED(folder)
    return true;
#endif
}

bool isUnchanged(const QString &path, const QVImageCore::FileVersion &expected, bool stableIds)
{
    const QVImageCore::FileVersion now = QVImageCore::getFileVersion(path);
    if (stableIds)
        return now == expected;
    return now.size >= 0 && expected.size >= 0 && now.size == expected.size
            && now.modified == expected.modified;
}

bool isSameFile(const QString &path, const QVImageCore::FileVersion &expected, bool stableIds)
{
    const QVImageCore::FileVersion now = QVImageCore::getFileVersion(path);
    if (now.size < 0 || expected.size < 0)
        return false;
    if (stableIds && (expected.inode != 0 || expected.inodeHigh != 0 || expected.device != 0))
        return now.device == expected.device && now.inode == expected.inode
                && now.inodeHigh == expected.inodeHigh;
    return now.size == expected.size && now.modified == expected.modified;
}

bool isFileName(const QString &name)
{
    if (name.isEmpty() || name == QLatin1String(".") || name == QLatin1String(".."))
        return false;
    if (name.contains(QLatin1Char('/')) || name.contains(QChar(0)))
        return false;
#ifdef Q_OS_WIN
    if (name.contains(QLatin1Char('\\')) || name.contains(QLatin1Char(':')))
        return false;
#endif
    return true;
}

QString nameKey(const QString &name)
{
    return name.normalized(QString::NormalizationForm_C).toCaseFolded();
}

Preview preview(const Rule &rule, const QList<Photo> &photos, const QStringList &otherNames)
{
    Preview result;
    result.numbered = (rule.usesNumber() && photos.size() > 1) || rule.addNumber;
    const QString words = sanitized(rule.words);
    int number = rule.start;
    for (const Photo &photo : photos) {
        Row row;
        row.path = photo.path;
        row.oldName = photo.fileName;
        if (!photo.read || (rule.usesDate() && !photo.dateRead)) {
            row.pending = true;
            result.pending = true;
            result.rows << row;
            ++number;
            continue;
        }
        QStringList parts;
        switch (rule.preset) {
        case Preset::DateNumber:
        case Preset::Date:
            parts << dateText(photo.taken, rule.dateStyle);
            break;
        case Preset::WordsNumber:
            parts << words;
            break;
        case Preset::DateName:
            // A name can be anything its folder allowed (a ":" on macOS): made fit like words
            parts << dateText(photo.taken, rule.dateStyle) << sanitized(photo.baseName);
            break;
        }
        // The number last, in the rule's place or, added, after everything else
        if (result.numbered)
            parts << numberText(number, rule.digits);
        ++number;
        parts.removeAll(QString());
        const QString base = parts.join(rule.separator);
        if (base.isEmpty())
            row.newName = photo.fileName;
        else
            row.newName = photo.suffix.isEmpty() ? base : base + QLatin1Char('.') + photo.suffix;
        // A name the same but for its Unicode form is the same name
        row.changes = row.newName.normalized(QString::NormalizationForm_C)
                != row.oldName.normalized(QString::NormalizationForm_C);
        row.usesModified = rule.usesDate() && photo.takenIsModified;
        result.usesModified = result.usesModified || row.usesModified;
        result.rows << row;
    }

    // Each new name against the others (also those of photos keeping theirs) and against what
    // stays in the folder
    QHash<QString, int> counts;
    const QList<Row> &rows = result.rows;
    for (const Row &row : rows) {
        if (!row.pending)
            counts[nameKey(row.newName)] += 1;
    }
    QSet<QString> others;
    for (const QString &name : otherNames)
        others.insert(nameKey(name));
    for (Row &row : result.rows) {
        if (row.pending)
            continue;
        const QString key = nameKey(row.newName);
        row.clashes = counts.value(key) > 1 || (row.changes && others.contains(key));
        if (row.clashes)
            ++result.clashes;
        if (row.changes)
            ++result.changes;
    }
    return result;
}

QStringList withoutEntries(QStringList entries, const QStringList &names)
{
    for (const QString &name : names)
        takeEntry(entries, name);
    return entries;
}

QStringList otherNames(const QString &folder, const QList<Photo> &photos)
{
    // Each photo's own entry out, and nothing else
    QStringList names;
    for (const Photo &photo : photos)
        names << photo.fileName;
    return withoutEntries(folderEntries(folder), names);
}

QList<Change> changes(const Preview &preview, const QList<Photo> &photos)
{
    QList<Change> list;
    for (int i = 0; i < preview.rows.size() && i < photos.size(); ++i) {
        const Row &row = preview.rows.at(i);
        if (!row.changes || row.pending)
            continue;
        const QFileInfo from(row.path);
        list << Change{ from.absoluteFilePath(), from.absoluteDir().filePath(row.newName),
                        photos.at(i).version };
    }
    return list;
}

QList<Change> unchanged(const Preview &preview, const QList<Photo> &photos)
{
    QList<Change> list;
    for (int i = 0; i < preview.rows.size() && i < photos.size(); ++i) {
        const Row &row = preview.rows.at(i);
        if (row.changes || row.pending)
            continue;
        const QString path = QFileInfo(row.path).absoluteFilePath();
        list << Change{ path, path, photos.at(i).version };
    }
    return list;
}

QList<Change> reversed(const QList<Change> &changes)
{
    QList<Change> list;
    for (const Change &change : changes)
        list << Change{ change.to, change.from, change.version };
    return list;
}

Result apply(const QList<Change> &changes, const QList<Change> &unchanged)
{
    Result result;
    if (changes.isEmpty()) {
        result.success = true;
        return result;
    }
    const QDir folder = QFileInfo(changes.first().from).absoluteDir();

    // Each new name one file name, in the folder its photo is in, all in one folder
    for (const Change &change : changes) {
        if (!isFileName(QFileInfo(change.to).fileName()) || !isSameFolder(change.from, change.to)
            || !isSameFolder(change.from, changes.first().from)) {
            result.invalidName = true;
            result.path = change.to;
            return result;
        }
    }
    // Each photo the preview showed still the one it was, unchanged, whether it is renamed or not
    // (by its size and time where the volume renumbers renamed files: an Undo on FAT)
    const bool stableIds = hasStableFileIds(folder.absolutePath());
    for (const QList<Change> *list : { &changes, &unchanged }) {
        for (const Change &change : *list) {
            if (!isUnchanged(change.from, change.version, stableIds)) {
                result.changedSince = true;
                result.path = change.from;
                return result;
            }
        }
    }
    // Each new name free, but for those the batch gives up, and no two alike. Only the photos'
    // own entries are given up: on a volume that tells case apart, another entry whose name
    // differs only in case stays and takes that name.
    QStringList sources;
    for (const Change &change : changes)
        sources << QFileInfo(change.from).fileName();
    const QStringList staying = withoutEntries(folderEntries(folder.absolutePath()), sources);
    QSet<QString> taken;
    for (const QString &name : staying)
        taken.insert(nameKey(name));
    QSet<QString> wanted;
    for (const Change &change : changes) {
        const QString key = nameKey(QFileInfo(change.to).fileName());
        if (taken.contains(key) || wanted.contains(key)) {
            result.changedSince = true;
            result.path = change.to;
            return result;
        }
        wanted.insert(key);
    }

    // Where each photo is while it moves: the name it was last moved to (also by a rename that
    // went through without the photo being seen there after), or listed in result.left
    enum class Where { Original, Temporary, New, Listed };
    QVector<Where> where(int(changes.size()), Where::Original);
    QStringList temporary;
    // Whether what is at path is the photo of change i, as it was
    const auto holds = [&](int i, const QString &path) {
        return isUnchanged(path, changes.at(i).version, stableIds);
    };
    // A photo that can't go back, listed with where it is: a place only when it is seen to hold
    // the photo right then (after a failed move too: another app may have moved it on and put
    // its own file there meanwhile), else no place, as it changed while it was being renamed
    const auto list = [&](int i, const QString &place, const QString &error) {
        if (!place.isEmpty() && holds(i, place))
            result.left << Result::Left{ changes.at(i).from, place, error };
        else
            result.left << Result::Left{ changes.at(i).from, QString(),
                                         changedWhileRenamingText() };
        where[i] = Where::Listed;
    };
    const auto putBack = [&]() {
        // The new names taken back to the temporary ones, which frees them for photos whose
        // original names they are. A photo that can't let go of its new name stays there.
        // Whatever is at a new name that isn't the photo any more isn't ours to move, and where
        // the photo went can't be told: no place is given for it.
        for (int i = int(changes.size()) - 1; i >= 0; --i) {
            if (where.at(i) != Where::New)
                continue;
            if (!holds(i, changes.at(i).to)) {
                list(i, QString(), QString());
                continue;
            }
            QString error;
            switch (renameFile(changes.at(i).to, temporary.at(i), &error)) {
            case Moved::Yes:
            case Moved::Unverified: // Looked at again before it moves on
                where[i] = Where::Temporary;
                break;
            case Moved::No:
                list(i, changes.at(i).to, error);
                break;
            }
        }
        // Then every photo that can have its original name back, before any takes another name;
        // only from a place that still holds it, never another app's file put there meanwhile
        QVector<QString> errors(int(changes.size()));
        for (int i = int(changes.size()) - 1; i >= 0; --i) {
            if (where.at(i) != Where::Temporary)
                continue;
            if (!holds(i, temporary.at(i))) {
                list(i, QString(), QString());
                continue;
            }
            switch (renameFile(temporary.at(i), changes.at(i).from, &errors[i])) {
            case Moved::Yes:
                where[i] = Where::Original;
                break;
            case Moved::Unverified:
                // Left its temporary name, and isn't seen under its own: back only if it is there
                if (holds(i, changes.at(i).from))
                    where[i] = Where::Original;
                else
                    list(i, QString(), QString());
                break;
            case Moved::No:
                break;
            }
        }
        // Those that can't, under a visible name instead: their new one, or "name 2" and on.
        // Never the original name of a photo still away from it, and never over another file
        // (each rename fails where a name is taken, and the next is tried). Only where no name
        // can be had does a photo stay under its hidden temporary name.
        QSet<QString> reserved;
        for (int i = 0; i < changes.size(); ++i) {
            if (where.at(i) != Where::Original)
                reserved.insert(nameKey(QFileInfo(changes.at(i).from).fileName()));
        }
        for (int i = int(changes.size()) - 1; i >= 0; --i) {
            if (where.at(i) != Where::Temporary)
                continue;
            if (!holds(i, temporary.at(i))) {
                list(i, QString(), QString());
                continue;
            }
            const QStringList candidates =
                    QStringList(changes.at(i).to) + visibleNamesFor(folder, changes.at(i).from);
            QString now = temporary.at(i);
            for (const QString &candidate : candidates) {
                if (reserved.contains(nameKey(QFileInfo(candidate).fileName())))
                    continue;
                const Moved moved = renameFile(temporary.at(i), candidate, nullptr);
                if (moved != Moved::No) {
                    now = candidate;
                    break;
                }
            }
            list(i, now, errors.at(i));
        }
        result.incomplete = !result.left.isEmpty();
    };

    // Each out of the way, under a name of its own. A rename that went through without the
    // photo being seen at its new name still moved it: putting back starts from there.
    for (int i = 0; i < changes.size(); ++i) {
        const QString path = temporaryPath(folder, i, changes.at(i).from);
        const Moved moved = renameFile(changes.at(i).from, path, &result.error);
        if (moved != Moved::No) {
            temporary << path;
            where[i] = Where::Temporary;
        }
        if (moved != Moved::Yes) {
            result.path = changes.at(i).from;
            putBack();
            return result;
        }
    }
    // Then each to its new name
    for (int i = 0; i < changes.size(); ++i) {
        const Moved moved = renameFile(temporary.at(i), changes.at(i).to, &result.error);
        if (moved != Moved::No)
            where[i] = Where::New;
        if (moved != Moved::Yes) {
            result.path = changes.at(i).from;
            putBack();
            return result;
        }
    }
    result.success = true;
    return result;
}

} // namespace BomRename
