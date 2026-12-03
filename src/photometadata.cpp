#include "photometadata.h"

#include <QRegularExpression>
#include <QTimeZone>

QDateTime PhotoMetadataText::takenDateTime(const QString &dateTime, const QString &offset,
                                           bool *hasOffset)
{
    if (hasOffset)
        *hasOffset = false;

    // EXIF writes "YYYY:MM:DD HH:MM:SS"; some writers use dashes or leave out the seconds. Unknown
    // parts are blanks or zeros ("    :  :     :  :  ", "0000:00:00 00:00:00"), which aren't dates.
    static const QRegularExpression dateTimePattern(QStringLiteral(
            "^\\s*(\\d{4})[:\\-](\\d{2})[:\\-](\\d{2})[ T](\\d{2}):(\\d{2})(?::(\\d{2}))?"));
    const QRegularExpressionMatch match = dateTimePattern.match(dateTime);
    if (!match.hasMatch())
        return {};
    const QDate date(match.captured(1).toInt(), match.captured(2).toInt(),
                     match.captured(3).toInt());
    const QTime time(match.captured(4).toInt(), match.captured(5).toInt(),
                     match.captured(6).isEmpty() ? 0 : match.captured(6).toInt());
    if (!date.isValid() || !time.isValid())
        return {};

    // "+09:00" or "-05:30" (EXIF 2.31), at most 14 hours either way: that moment at that offset
    static const QRegularExpression offsetPattern(
            QStringLiteral("^\\s*([+\\-])(\\d{2}):?(\\d{2})\\s*$"));
    const QRegularExpressionMatch offsetMatch = offsetPattern.match(offset);
    if (offsetMatch.hasMatch()) {
        const int minutes = offsetMatch.captured(2).toInt() * 60 + offsetMatch.captured(3).toInt();
        if (offsetMatch.captured(3).toInt() < 60 && minutes <= 14 * 60) {
            if (hasOffset)
                *hasOffset = true;
            const int seconds =
                    minutes * 60 * (offsetMatch.captured(1) == QLatin1String("-") ? -1 : 1);
            return QDateTime(date, time, QTimeZone(seconds));
        }
    }
    // Without one no zone is known: the fields as recorded, in UTC, which has no daylight saving
    // to skip or repeat an hour (read as local time, 02:30 on a spring-forward night would become
    // 03:30)
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    return QDateTime(date, time, QTimeZone(QTimeZone::UTC));
#else
    return QDateTime(date, time, Qt::UTC);
#endif
}

QString PhotoMetadataText::cameraName(const QString &make, const QString &model)
{
    // EXIF strings are often padded with spaces or ended early with a NUL
    const auto clean = [](QString text) {
        const auto end = text.indexOf(QChar(0));
        if (end >= 0)
            text.truncate(end);
        return text.simplified();
    };
    const QString cleanMake = clean(make);
    const QString cleanModel = clean(model);
    if (cleanModel.isEmpty())
        return cleanMake;
    if (cleanMake.isEmpty())
        return cleanModel;

    // "Canon EOS R5" already says Canon; "NIKON D850" already says NIKON CORPORATION's brand
    const QString brand = cleanMake.section(QLatin1Char(' '), 0, 0);
    if (cleanModel.startsWith(cleanMake, Qt::CaseInsensitive)
        || cleanModel.startsWith(brand + QLatin1Char(' '), Qt::CaseInsensitive)
        || cleanModel.compare(brand, Qt::CaseInsensitive) == 0)
        return cleanModel;
    return cleanMake + QLatin1Char(' ') + cleanModel;
}
