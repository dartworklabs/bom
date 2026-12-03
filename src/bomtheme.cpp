#include "bomtheme.h"
#include "qvapplication.h"
#include "qvcocoafunctions.h"

#include <QGuiApplication>
#include <QPaintDevice>
#include <QPalette>
#include <QPointer>
#include <QScreen>
#include <QStyleHints>
#include <QtMath>

namespace {

// 0 follows the system, 1 is light, 2 is dark; anything else follows the system
int appearance()
{
    if (!qvApp)
        return 0;
    const int value = qvApp->getSettingsManager().getInt(SettingsManager::Setting::Appearance);
    return value == 1 || value == 2 ? value : 0;
}

bool systemIsDark()
{
#ifdef COCOA_LOADED
    // Ask AppKit directly: right after the appearance setting goes back to 0 it already has the
    // system's look, while Qt may still report the forced one for a moment
    static const bool isCocoa = QGuiApplication::platformName() == QLatin1String("cocoa");
    if (isCocoa)
        return QVCocoaFunctions::isEffectiveAppearanceDark();
#endif
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    const Qt::ColorScheme scheme = QGuiApplication::styleHints()->colorScheme();
    if (scheme != Qt::ColorScheme::Unknown)
        return scheme == Qt::ColorScheme::Dark;
#endif
    return QGuiApplication::palette().window().color().lightness() < 128;
}

} // namespace

BomThemeNotifier::BomThemeNotifier(QObject *parent)
    : QObject(parent), lastAppearance(appearance()), lastDark(BomTheme::isDark())
{
    if (qvApp) {
        // Queued, so on macOS QVApplication has handed the new appearance to AppKit by then
        connect(&qvApp->getSettingsManager(), &SettingsManager::settingsUpdated, this,
                &BomThemeNotifier::recheck, Qt::QueuedConnection);
    }
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this,
            &BomThemeNotifier::recheck);
#endif
    // Palette changes matter when the platform reports no colour scheme. Qt 6 has no signal for
    // them, so QVApplication passes on QEvent::ApplicationPaletteChange there.
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    if (qGuiApp)
        connect(qGuiApp, &QGuiApplication::paletteChanged, this, &BomThemeNotifier::recheck);
#endif
}

void BomThemeNotifier::recheck()
{
    // Settings reload for many reasons, and one switch on macOS also changes the scheme and the
    // palette Qt reports, so only a real difference counts
    const int currentAppearance = appearance();
    const bool dark = BomTheme::isDark();
    if (currentAppearance == lastAppearance && dark == lastDark)
        return;

    lastAppearance = currentAppearance;
    lastDark = dark;
    emit changed();
}

bool BomTheme::isDark()
{
    switch (appearance()) {
    case 1:
        return false;
    case 2:
        return true;
    default:
        return systemIsDark();
    }
}

BomTheme::Palette BomTheme::palette()
{
    return paletteFor(isDark());
}

BomTheme::Palette BomTheme::paletteFor(bool dark)
{
    // Spec §6.1. Percentages there are alpha: 5% = 13, 6% = 15, 8% = 20, 10% = 26, 14% = 36,
    // 18% = 46, 25% = 64, 28% = 72, 96% = 245, 97% = 247.
    Palette p;
    if (dark) {
        p.canvas = QColor(0x16, 0x16, 0x16);
        p.ink = QColor(0xF2, 0xF2, 0xF0);
        p.muted = QColor(0x9A, 0x9A, 0x96);
        p.faint = QColor(0x6B, 0x6B, 0x68);
        p.soft = QColor(0x23, 0x23, 0x23);
        p.softHover = QColor(0x2E, 0x2E, 0x2E);
        p.hover = QColor(255, 255, 255, 26);
        p.hairline = QColor(255, 255, 255, 26);
        p.bar = QColor(0x22, 0x22, 0x22, 245);
        p.well = QColor(0x1E, 0x1E, 0x1E);
        p.wellEdge = QColor(255, 255, 255, 15);
        p.track = QColor(255, 255, 255, 46);
        p.edge = QColor(255, 255, 255, 72);
        p.chip = QColor(0x3A, 0x3A, 0x3A);
    } else {
        p.canvas = QColor(0xFF, 0xFF, 0xFF);
        p.ink = QColor(0x15, 0x15, 0x15);
        p.muted = QColor(0x85, 0x85, 0x82);
        p.faint = QColor(0xA6, 0xA6, 0xA3);
        p.soft = QColor(0xF4, 0xF4, 0xF3);
        p.softHover = QColor(0xEC, 0xEC, 0xEA);
        p.hover = QColor(0, 0, 0, 13);
        p.hairline = QColor(0, 0, 0, 20);
        p.bar = QColor(255, 255, 255, 247);
        p.well = QColor(0xF7, 0xF7, 0xF6);
        p.wellEdge = QColor(0, 0, 0, 13);
        p.track = QColor(0, 0, 0, 36);
        p.edge = QColor(0, 0, 0, 64);
        p.chip = QColor(0xFF, 0xFF, 0xFF);
    }
    // Only for the logo's petals, never for controls
    p.accent = QColor(0xEC, 0x6E, 0x5A);
    return p;
}

QFont BomTheme::font(qreal pointSize, int weight, qreal trackingEm, bool tabularDigits)
{
    QFont font = QGuiApplication::font();
    font.setPointSizeF(pointSize);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    // Qt 6 uses the same 100-900 scale
    font.setWeight(static_cast<QFont::Weight>(weight));
#else
    // Qt 5 has its own scale: 400 Normal, 500 Medium, 600 DemiBold, 700 Bold
    if (weight >= 700)
        font.setWeight(QFont::Bold);
    else if (weight >= 600)
        font.setWeight(QFont::DemiBold);
    else if (weight >= 500)
        font.setWeight(QFont::Medium);
    else
        font.setWeight(QFont::Normal);
#endif
    // Absolute spacing is in pixels, and a point is 1/72 inch at the screen's logical DPI (72 on
    // macOS, so there 1pt = 1px)
    const QScreen *screen = QGuiApplication::primaryScreen();
    const qreal pixelSize = pointSize * (screen ? screen->logicalDotsPerInchY() : 72.0) / 72.0;
    font.setLetterSpacing(QFont::AbsoluteSpacing, trackingEm * pixelSize);
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
    if (tabularDigits)
        font.setFeature(QFont::Tag("tnum"), 1);
#else
    Q_UNUSED(tabularDigits)
#endif
    return font;
}

QFont BomTheme::font(const QPaintDevice *device, qreal pointSize, int weight, qreal trackingEm,
                     bool tabularDigits)
{
    QFont deviceFont = font(pointSize, weight, trackingEm, tabularDigits);
    if (device) {
        deviceFont.setLetterSpacing(QFont::AbsoluteSpacing,
                                    trackingEm * pointSize * device->logicalDpiY() / 72.0);
    }
    return deviceFont;
}

BomThemeNotifier *BomTheme::notifier()
{
    static QPointer<BomThemeNotifier> instance;
    if (!instance)
        instance = new BomThemeNotifier(QCoreApplication::instance());
    return instance;
}

qreal BomTheme::contrastRatio(const QColor &first, const QColor &second)
{
    // WCAG 2 relative luminance of an opaque colour
    const auto luminance = [](const QColor &color) {
        const auto linear = [](qreal channel) {
            return channel <= 0.04045 ? channel / 12.92 : qPow((channel + 0.055) / 1.055, 2.4);
        };
        return 0.2126 * linear(color.redF()) + 0.7152 * linear(color.greenF())
                + 0.0722 * linear(color.blueF());
    };
    const qreal a = luminance(first);
    const qreal b = luminance(second);
    return (qMax(a, b) + 0.05) / (qMin(a, b) + 0.05);
}

QColor BomTheme::firstReadable(std::initializer_list<QColor> colors, const QColor &background)
{
    QColor chosen;
    for (const QColor &color : colors) {
        chosen = color;
        if (contrastRatio(color, background) >= MinimumContrast)
            break;
    }
    return chosen;
}

bool BomTheme::usesDarkPaletteOn(const QColor &background)
{
    if (!background.isValid())
        return isDark();
    const bool dark = QVApplication::getPerceivedBrightness(background) < 0.5;
    if (contrastRatio(paletteFor(dark).ink, background) < MinimumContrast)
        return !dark;
    return dark;
}

QColor BomTheme::quietColorOn(const QColor &background)
{
    const Palette colors = paletteFor(usesDarkPaletteOn(background));
    if (!background.isValid())
        return colors.muted;
    return firstReadable({ colors.muted, colors.ink }, background);
}
