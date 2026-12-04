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

bool renameFile(const QString &from, const QString &to, Temporary temporary, QString *error)
{
#ifdef QV_BUILDING_TESTS
    if (const RenameFunction &rename = renameForTests())
        return rename(from, to, error);
#endif
    return renameWithoutReplacing(from, to, temporary, error);
}

#ifndef Q_OS_WIN
// The errors link() gives where a volume has no hard links (vfat and exFAT on Linux, msdos,
// exFAT and SMB shares on macOS)
bool hasNoHardLinks(int error)
{
    return error == EPERM || error == ENOTSUP || error == EOPNOTSUPP || error == ENOSYS;
}
#endif

// Removes hidden, a temporary name a move out of it couldn't remove, while it is still a second
// name of the file at visible (never that file's last name). Whether nothing is left there.
bool removeSecondName(const QString &hidden, const QString &visible)
{
#ifdef Q_OS_WIN
    // MoveFileEx leaves no second name behind
    Q_UNUSED(visible)
    return !isEntry(hidden);
#else
    const QByteArray hiddenPath = QFile::encodeName(hidden);
    struct stat second;
    if (::lstat(hiddenPath.constData(), &second) != 0)
        return errno == ENOENT;
    struct stat first;
    if (::lstat(QFile::encodeName(visible).constData(), &first) != 0
        || first.st_dev != second.st_dev || first.st_ino != second.st_ino || second.st_nlink < 2)
        return false;
    return ::unlink(hiddenPath.constData()) == 0;
#endif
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

#ifdef Q_OS_WIN
// The extended-length form of path's absolute path, as the image core uses, so long ones work too
std::wstring nativeLongPath(const QString &path)
{
    QString native = QDir::toNativeSeparators(QDir::cleanPath(QFileInfo(path).absoluteFilePath()));
    if (native.startsWith(QLatin1String("\\\\?\\")) || native.startsWith(QLatin1String("\\\\.\\")))
        return native.toStdWString();
    if (native.startsWith(QLatin1String("\\\\")))
        return (QLatin1String("\\\\?\\UNC\\") + native.mid(2)).toStdWString();
    return (QLatin1String("\\\\?\\") + native).toStdWString();
}
#endif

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

QVImageCore::FileVersion entryVersion(const QString &path)
{
    QVImageCore::FileVersion version;
#ifdef Q_OS_UNIX
    // The entry itself (lstat): for a regular file what QVImageCore::getFileVersion gives, for a
    // symbolic link the link's own number, size and time
    struct stat st;
    if (::lstat(QFile::encodeName(path).constData(), &st) != 0
        || (!S_ISREG(st.st_mode) && !S_ISLNK(st.st_mode)))
        return version;
    version.size = st.st_size;
    version.inode = st.st_ino;
    version.device = static_cast<quint64>(st.st_dev);
#  ifdef Q_OS_DARWIN
    version.modified = qint64(st.st_mtimespec.tv_sec) * 1000000000 + st.st_mtimespec.tv_nsec;
#  else
    version.modified = qint64(st.st_mtim.tv_sec) * 1000000000 + st.st_mtim.tv_nsec;
#  endif
#elif defined(Q_OS_WIN)
    if (!QFileInfo(path).isSymLink())
        return QVImageCore::getFileVersion(path);
    // The link itself, opened as the reparse point it is rather than what it points to
    const std::wstring native = nativeLongPath(path);
    const HANDLE handle = ::CreateFileW(
            native.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
            OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return version;
    BY_HANDLE_FILE_INFORMATION info;
    if (::GetFileInformationByHandle(handle, &info)) {
        version.size = (qint64(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
        version.inode = (quint64(info.nFileIndexHigh) << 32) | info.nFileIndexLow;
        version.device = info.dwVolumeSerialNumber;
        version.modified = (qint64(info.ftLastWriteTime.dwHighDateTime) << 32)
                | info.ftLastWriteTime.dwLowDateTime;
    }
    ::CloseHandle(handle);
#else
    version = QVImageCore::getFileVersion(path);
#endif
    return version;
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
    photo.version = entryVersion(photo.path);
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

bool renameWithoutReplacing(const QString &from, const QString &to, Temporary temporary,
                            QString *error)
{
#ifdef Q_OS_WIN
    Q_UNUSED(temporary)
    // MoveFileEx without MOVEFILE_REPLACE_EXISTING fails when the target exists
    const std::wstring source = nativeLongPath(from);
    const std::wstring target = nativeLongPath(to);
    if (::MoveFileExW(source.c_str(), target.c_str(), 0))
        return true;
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
            if (::renamex_np(source.constData(), target.constData(), RENAME_EXCL) == 0)
                return true;
            if (errno != ENOTSUP && errno != EINVAL)
                return failed();
        }
#  elif defined(Q_OS_LINUX) && defined(SYS_renameat2)
        if (::syscall(SYS_renameat2, AT_FDCWD, source.constData(), AT_FDCWD, target.constData(),
                      RENAME_NOREPLACE)
            == 0)
            return true;
        if (errno != EINVAL && errno != ENOSYS && errno != ENOTSUP)
            return failed();
#  endif
    }

    // A volume without it (NFS, FAT, exFAT, SMB): the photo as it is before it moves, to know it
    // by right after
    struct stat photo;
    if (::lstat(source.constData(), &photo) != 0)
        return failed();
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
    // Whether the photo is at the new name: by its device, size and time, and its number where
    // the volume keeps it (FAT gives a renamed file another one)
    const auto arrived = [&](bool byNumber) {
        struct stat st;
        if (::lstat(target.constData(), &st) == 0 && st.st_dev == photo.st_dev
            && (!byNumber || st.st_ino == photo.st_ino) && st.st_size == photo.st_size
            && sameTime(st))
            return true;
        if (error)
            *error = changedWhileRenamingText();
        return false;
    };

    // Out of the hidden temporary name to one people see: a second name, which the system
    // refuses where anything is, then the temporary name away. The only name ever removed is the
    // renaming's own, never the new one, another app's file there or the photo's last name.
    if (temporary == Temporary::Source && renameMethod() != RenameMethod::Look) {
        renameStep(RenameStep::Looked);
        // linkat without AT_SYMLINK_FOLLOW: a symbolic link gets a second name of its own, not of
        // what it points to (macOS's link() follows it)
        if (::linkat(AT_FDCWD, source.constData(), AT_FDCWD, target.constData(), 0) == 0) {
            renameStep(RenameStep::Linked);
            // Only while the new name is the photo, a second name of it: else (another app
            // removed or replaced it meanwhile) nothing is removed, and the photo stays under its
            // temporary name
            struct stat st;
            if (::lstat(target.constData(), &st) != 0 || st.st_dev != photo.st_dev
                || st.st_ino != photo.st_ino || st.st_nlink < 2) {
                if (error)
                    *error = changedWhileRenamingText();
                return false;
            }
            // Where the temporary name can't be removed, the photo is at the new name all the
            // same: the move is done, and the temporary name stays as a second name of it, for
            // renaming to remove at its end (removeTemporaryName)
            ::unlink(source.constData());
            renameStep(RenameStep::Renamed);
            return arrived(true);
        }
        if (!hasNoHardLinks(errno))
            return failed();
    }

    // Into the hidden temporary name (only the renaming's own unique name could be taken in
    // between), or, on a volume without hard links either, out of it: a look right before the
    // rename and another right after. Refusing would leave no way to rename at all there; only a
    // file appearing at the new name between the two could be replaced, and one there after is
    // seen.
    struct stat st;
    if (::lstat(target.constData(), &st) == 0) {
        errno = EEXIST;
        return failed();
    }
    renameStep(RenameStep::Looked);
    if (::rename(source.constData(), target.constData()) != 0)
        return failed();
    renameStep(RenameStep::Renamed);
    return arrived(false);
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
    const QVImageCore::FileVersion now = entryVersion(path);
    if (stableIds)
        return now == expected;
    return now.size >= 0 && expected.size >= 0 && now.size == expected.size
            && now.modified == expected.modified;
}

bool isSameFile(const QString &path, const QVImageCore::FileVersion &expected, bool stableIds)
{
    const QVImageCore::FileVersion now = entryVersion(path);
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

Result apply(const QList<Change> &changes, const QList<Change> &unchanged, bool bySizeAndTime)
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
    bool stableIds = !bySizeAndTime && hasStableFileIds(folder.absolutePath());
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

    // Where each photo is while it moves: the name it was last seen at after a move, or listed in
    // result.left
    enum class Where { Original, Temporary, New, Listed };
    const int count = int(changes.size());
    QVector<Where> where(count, Where::Original);
    QVector<QString> temporary(count);
    QVector<QPair<QString, QString>> secondNames;
    // Whether what is at path is the photo of change i: the same file, changed or not (by its
    // device and number; by its size and time where the volume renumbers renamed files)
    const auto holds = [&](int i, const QString &path) {
        return isSameFile(path, changes.at(i).version, stableIds);
    };
    // A photo that can't go back, listed with where it is: a place only when it is seen to hold
    // the photo right then, else no place, as it changed while it was being renamed
    const auto list = [&](int i, const QString &place, const QString &error) {
        if (!place.isEmpty() && holds(i, place))
            result.left << Result::Left{ changes.at(i).from, place, error };
        else
            result.left << Result::Left{ changes.at(i).from, QString(),
                                         changedWhileRenamingText() };
        where[i] = Where::Listed;
    };
    // Where a move left a photo: under the name it left, the one it went to, or neither seen
    enum class Landed { Source, Target, Unknown };
    // Moves the photo of change i between a name people see and a hidden temporary one (temporary
    // says which is that), only from a name seen to hold it right before: the photo as it was,
    // for a move forward (it may not have changed since), or the same file, for one back. Where
    // it is afterwards is what is seen there, whatever the move said: at to if that holds it, at
    // from if that does, else not known.
    const auto move = [&](int i, const QString &from, const QString &to, Temporary temporary,
                          QString *error, bool forward) {
        if (forward ? !isUnchanged(from, changes.at(i).version, stableIds) : !holds(i, from)) {
            if (error)
                *error = changedWhileRenamingText();
            return holds(i, from) ? Landed::Source : Landed::Unknown;
        }
        QString message;
        const bool done = renameFile(from, to, temporary, &message);
        // A volume that gives a renamed file another number without saying so (one that isn't
        // FAT or exFAT): the photo is in the hidden name just made, with its device, size and
        // time, under another number. Nothing else touches that name (§6.8), so from here on
        // files are told by their size and time, as on FAT.
        if (done && temporary == Temporary::Target && stableIds && !holds(i, to)) {
            const QVImageCore::FileVersion there = entryVersion(to);
            const QVImageCore::FileVersion &photo = changes.at(i).version;
            if (there.size >= 0 && there.device == photo.device && there.size == photo.size
                && there.modified == photo.modified)
                stableIds = false;
        }
        // At to only if the move went through or the photo isn't at from any more: where it said
        // it failed and the photo is still at from, a look-alike at to (the same size and time,
        // all a volume without stable file numbers tells by) isn't taken for it
        if (holds(i, to) && (done || !holds(i, from))) {
            // Out of its temporary name, which couldn't be removed and is still there beside it
            if (temporary == Temporary::Source && isEntry(from))
                secondNames << qMakePair(from, to);
            return Landed::Target;
        }
        if (error)
            *error = done ? changedWhileRenamingText() : message;
        return holds(i, from) ? Landed::Source : Landed::Unknown;
    };
    // Temporary names left as a second name of a photo moved out of them, tried once more as
    // renaming ends; one that still can't go is only logged
    const auto removeSecondNames = [&]() {
        for (const QPair<QString, QString> &names : secondNames) {
            if (!removeSecondName(names.first, names.second))
                qWarning("Rename: couldn't remove the temporary name %s beside %s",
                         qUtf8Printable(names.first), qUtf8Printable(names.second));
        }
    };
    const auto putBack = [&]() {
        // The new names taken back to the temporary ones, which frees them for photos whose
        // original names they are. A photo that can't let go of its new name stays there.
        // Whatever is at a new name that isn't the photo any more isn't ours to move, and where
        // the photo went can't be told: no place is given for it.
        for (int i = count - 1; i >= 0; --i) {
            if (where.at(i) != Where::New)
                continue;
            QString error;
            switch (move(i, changes.at(i).to, temporary.at(i), Temporary::Target, &error, false)) {
            case Landed::Target:
                where[i] = Where::Temporary;
                break;
            case Landed::Source:
                list(i, changes.at(i).to, error);
                break;
            case Landed::Unknown:
                list(i, QString(), QString());
                break;
            }
        }
        // Then every photo that can have its original name back, before any takes another name;
        // only from a place that still holds it, never another app's file put there meanwhile
        QVector<QString> errors(count);
        for (int i = count - 1; i >= 0; --i) {
            if (where.at(i) != Where::Temporary)
                continue;
            switch (move(i, temporary.at(i), changes.at(i).from, Temporary::Source, &errors[i],
                         false)) {
            case Landed::Target:
                where[i] = Where::Original;
                break;
            case Landed::Source:
                break;
            case Landed::Unknown:
                list(i, QString(), QString());
                break;
            }
        }
        // Those that can't, under a visible name instead: their new one, or "name 2" and on.
        // Never the original name of a photo still away from it, and never over another file
        // (each rename fails where a name is taken, and the next is tried). Only where no name
        // can be had does a photo stay under its hidden temporary name.
        QSet<QString> reserved;
        for (int i = 0; i < count; ++i) {
            if (where.at(i) != Where::Original)
                reserved.insert(nameKey(QFileInfo(changes.at(i).from).fileName()));
        }
        for (int i = count - 1; i >= 0; --i) {
            if (where.at(i) != Where::Temporary)
                continue;
            const QStringList candidates =
                    QStringList(changes.at(i).to) + visibleNamesFor(folder, changes.at(i).from);
            QString now = temporary.at(i);
            for (const QString &candidate : candidates) {
                if (reserved.contains(nameKey(QFileInfo(candidate).fileName())))
                    continue;
                const Landed landed =
                        move(i, temporary.at(i), candidate, Temporary::Source, nullptr, false);
                if (landed == Landed::Target)
                    now = candidate;
                else if (landed == Landed::Unknown)
                    now.clear();
                if (landed != Landed::Source)
                    break;
            }
            list(i, now, errors.at(i));
        }
        result.incomplete = !result.left.isEmpty();
    };

    // Each out of the way, under a name of its own
    for (int i = 0; i < count; ++i) {
        // Still as it was right before its move: one that another app changed, replaced or took
        // away after the checks above (while the photos before it moved) stops the renaming as
        // those checks do, with the others put back and it untouched
        if (!isUnchanged(changes.at(i).from, changes.at(i).version, stableIds)) {
            result.path = changes.at(i).from;
            result.error = changedWhileRenamingText();
            putBack();
            removeSecondNames();
            result.changedSince = !result.incomplete;
            return result;
        }
        temporary[i] = temporaryPath(folder, i, changes.at(i).from);
        const Landed landed = move(i, changes.at(i).from, temporary.at(i), Temporary::Target,
                                   &result.error, true);
        if (landed == Landed::Target) {
            where[i] = Where::Temporary;
            continue;
        }
        if (landed == Landed::Unknown)
            list(i, QString(), QString());
        result.path = changes.at(i).from;
        putBack();
        removeSecondNames();
        return result;
    }
    // Then each to its new name, and the file as it is seen there kept for an Undo to check
    QList<QVImageCore::FileVersion> renamed;
    for (int i = 0; i < count; ++i) {
        const Landed landed =
                move(i, temporary.at(i), changes.at(i).to, Temporary::Source, &result.error, true);
        if (landed == Landed::Target) {
            where[i] = Where::New;
            renamed << entryVersion(changes.at(i).to);
            continue;
        }
        if (landed == Landed::Unknown)
            list(i, QString(), QString());
        result.path = changes.at(i).from;
        putBack();
        removeSecondNames();
        return result;
    }
    removeSecondNames();
    result.success = true;
    result.renamed = renamed;
    result.bySizeAndTime = !stableIds;
    return result;
}

} // namespace BomRename
