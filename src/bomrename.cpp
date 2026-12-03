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
#endif

bool renameFile(const QString &from, const QString &to, QString *error)
{
#ifdef QV_BUILDING_TESTS
    if (const RenameFunction &rename = renameForTests())
        return rename(from, to, error);
#endif
    // Never over another file: QFile refuses a name that is taken
    QFile file(from);
    if (file.rename(to))
        return true;
    if (error)
        *error = file.errorString();
    return false;
}

QString numberText(int number, int digits)
{
    return QStringLiteral("%1").arg(number, qBound(1, digits, 9), 10, QLatin1Char('0'));
}

// A name in folder that nothing has: hidden, and not a photo, so no folder list shows it
QString temporaryPath(const QDir &folder, int index)
{
    for (;;) {
        const QString name =
                QStringLiteral(".bom-rename-%1-%2")
                        .arg(QRandomGenerator::global()->generate(), 8, 16, QLatin1Char('0'))
                        .arg(index);
        const QString path = folder.filePath(name);
        const QFileInfo info(path);
        if (!info.exists() && !info.isSymLink())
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

// A visible name in folder for a photo that can't have its own back: "IMG_4203 2.jpg" and on
// (as Finder names a copy), or empty when none of those is free
QString visibleNameFor(const QDir &folder, const QString &original)
{
    const QFileInfo info(original);
    const QString base = info.completeBaseName();
    const QString suffix = info.suffix();
    for (int i = 2; i < 100; ++i) {
        const QString name = QStringLiteral("%1 %2").arg(base).arg(i)
                + (suffix.isEmpty() ? QString() : QLatin1Char('.') + suffix);
        const QFileInfo candidate(folder.filePath(name));
        if (!candidate.exists() && !candidate.isSymLink())
            return candidate.filePath();
    }
    return {};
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
    for (const QList<Change> *list : { &changes, &unchanged }) {
        for (const Change &change : *list) {
            if (QVImageCore::getFileVersion(change.from) != change.version) {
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

    // Where each photo is while it moves
    enum class Where { Original, Temporary, New };
    QVector<Where> where(int(changes.size()), Where::Original);
    QStringList temporary;
    const auto putBack = [&]() {
        // The new names taken back to the temporary ones, which frees them for photos whose
        // original names they are; a photo that can't let go of its new name stays there
        for (int i = int(changes.size()) - 1; i >= 0; --i) {
            if (where.at(i) != Where::New)
                continue;
            QString error;
            if (renameFile(changes.at(i).to, temporary.at(i), &error))
                where[i] = Where::Temporary;
            else
                result.left << Result::Left{ changes.at(i).from, changes.at(i).to, error };
        }
        // Then each back to its original name, or, where that is taken now, to a visible name:
        // its new one, or "name 2" and on. Only where none is free does it stay hidden.
        for (int i = int(changes.size()) - 1; i >= 0; --i) {
            if (where.at(i) != Where::Temporary)
                continue;
            QString error;
            if (renameFile(temporary.at(i), changes.at(i).from, &error)) {
                where[i] = Where::Original;
                continue;
            }
            QString now = temporary.at(i);
            if (renameFile(temporary.at(i), changes.at(i).to, nullptr)) {
                now = changes.at(i).to;
            } else {
                const QString visible = visibleNameFor(folder, changes.at(i).from);
                if (!visible.isEmpty() && renameFile(temporary.at(i), visible, nullptr))
                    now = visible;
            }
            result.left << Result::Left{ changes.at(i).from, now, error };
        }
        result.incomplete = !result.left.isEmpty();
    };

    // Each out of the way, under a name of its own
    for (int i = 0; i < changes.size(); ++i) {
        const QString path = temporaryPath(folder, i);
        if (!renameFile(changes.at(i).from, path, &result.error)) {
            result.path = changes.at(i).from;
            putBack();
            return result;
        }
        temporary << path;
        where[i] = Where::Temporary;
    }
    // Then each to its new name
    for (int i = 0; i < changes.size(); ++i) {
        if (!renameFile(temporary.at(i), changes.at(i).to, &result.error)) {
            result.path = changes.at(i).from;
            putBack();
            return result;
        }
        where[i] = Where::New;
    }
    result.success = true;
    return result;
}

} // namespace BomRename
