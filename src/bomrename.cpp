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

QSet<QString> entryKeys(const QString &folder)
{
    QSet<QString> keys;
    const QStringList names = QDir(folder).entryList(QDir::AllEntries | QDir::Hidden | QDir::System
                                                     | QDir::NoDotAndDotDot);
    for (const QString &name : names)
        keys.insert(nameKey(name));
    return keys;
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

QString sanitized(QString text)
{
    text.replace(QLatin1Char('/'), QLatin1Char('-'));
    text.replace(QLatin1Char(':'), QLatin1Char('-'));
    text = text.trimmed();
    while (text.startsWith(QLatin1Char('.')))
        text = text.mid(1).trimmed();
    return text;
}

QString nameKey(const QString &name)
{
    return name.normalized(QString::NormalizationForm_C).toCaseFolded();
}

Preview preview(const Rule &rule, const QList<Photo> &photos, const QStringList &otherNames)
{
    Preview result;
    result.numbered = rule.usesNumber() && (photos.size() > 1 || rule.numberSinglePhoto);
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
            parts << dateText(photo.taken, rule.dateStyle);
            if (result.numbered)
                parts << numberText(number, rule.digits);
            break;
        case Preset::Date:
            parts << dateText(photo.taken, rule.dateStyle);
            break;
        case Preset::WordsNumber:
            parts << words;
            if (result.numbered)
                parts << numberText(number, rule.digits);
            break;
        case Preset::DateName:
            parts << dateText(photo.taken, rule.dateStyle) << photo.baseName;
            break;
        }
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

QStringList otherNames(const QString &folder, const QList<Photo> &photos)
{
    QSet<QString> photoKeys;
    for (const Photo &photo : photos)
        photoKeys.insert(nameKey(photo.fileName));
    QStringList names;
    const QStringList entries = QDir(folder).entryList(QDir::AllEntries | QDir::Hidden
                                                       | QDir::System | QDir::NoDotAndDotDot);
    for (const QString &name : entries) {
        if (!photoKeys.contains(nameKey(name)))
            names << name;
    }
    return names;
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

QList<Change> reversed(const QList<Change> &changes)
{
    QList<Change> list;
    for (const Change &change : changes)
        list << Change{ change.to, change.from, change.version };
    return list;
}

Result apply(const QList<Change> &changes)
{
    Result result;
    if (changes.isEmpty()) {
        result.success = true;
        return result;
    }
    const QDir folder = QFileInfo(changes.first().from).absoluteDir();

    // Each file still the one it was, unchanged
    for (const Change &change : changes) {
        if (QVImageCore::getFileVersion(change.from) != change.version) {
            result.changedSince = true;
            result.path = change.from;
            return result;
        }
    }
    // Each new name free, but for those the batch gives up, and no two alike
    QSet<QString> taken = entryKeys(folder.absolutePath());
    for (const Change &change : changes)
        taken.remove(nameKey(QFileInfo(change.from).fileName()));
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

    QStringList temporary;
    const auto putBack = [&](int placed) {
        // The new names taken so far back to the temporary ones, then all of those back
        bool all = true;
        for (int i = placed - 1; i >= 0; --i)
            all = renameFile(changes.at(i).to, temporary.at(i), nullptr) && all;
        for (int i = int(temporary.size()) - 1; i >= 0; --i)
            all = renameFile(temporary.at(i), changes.at(i).from, nullptr) && all;
        result.incomplete = !all;
    };

    // Each out of the way, under a name of its own
    for (int i = 0; i < changes.size(); ++i) {
        const QString path = temporaryPath(folder, i);
        if (!renameFile(changes.at(i).from, path, &result.error)) {
            result.path = changes.at(i).from;
            putBack(0);
            return result;
        }
        temporary << path;
    }
    // Then each to its new name
    for (int i = 0; i < changes.size(); ++i) {
        if (!renameFile(temporary.at(i), changes.at(i).to, &result.error)) {
            result.path = changes.at(i).from;
            putBack(i);
            return result;
        }
    }
    result.success = true;
    return result;
}

} // namespace BomRename
