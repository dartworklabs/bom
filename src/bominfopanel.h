#ifndef BOMINFOPANEL_H
#define BOMINFOPANEL_H

#include "photometadata.h"

#include <QByteArray>
#include <QDateTime>
#include <QHash>
#include <QKeySequence>
#include <QList>
#include <QPointer>
#include <QSet>
#include <QSize>
#include <QStringList>
#include <QTimer>
#include <QUrl>
#include <QWidget>

#include <functional>

class BomInfoLine;
class BomInfoLink;
class BomInfoCloseButton;
class BomPillButton;
class QAbstractButton;
class QScreen;
class QWindow;

// The info panel on the right of the photo (spec §6.3), in place of the old file info dialog: the
// file's name, then when it was taken (or modified), its size in pixels, its format and size, the
// camera and the place where the photo says, and its folder, with Show in Finder and Share… below.
//
// 300 wide, on the canvas with a hairline down its left edge, 24 inside. It reads the photo's
// metadata off the GUI thread (macOS; elsewhere there is none) and keeps what it shows until the
// new photo's metadata is in, for a moment at most, so paging and opening don't flicker. With a
// place in the photo it shows the coordinates at once and looks up the place's name while it is
// open. Dates and numbers are in the app's language, like the words around them.
class BomInfoPanel : public QWidget
{
    Q_OBJECT

public:
    // The photo shown, as far as the window knows it
    struct Photo
    {
        // Absolute path; empty when there is no photo
        QString path;
        // Bytes on disk, negative when unknown
        qint64 size = -1;
        QDateTime modified;
        // In pixels as the photo shows (after its own orientation); invalid when unknown
        QSize dimensions;
        // The image reader's name for the format ("jpeg")
        QByteArray format;
        // It couldn't be opened: only what the file system says shows
        bool failed = false;

        bool operator==(const Photo &other) const;
        bool operator!=(const Photo &other) const { return !(*this == other); }
    };

    // A line of the panel as it shows: its label, its value, and whether "Show in Maps" sits on
    // its label's line
    struct Row
    {
        QString label;
        QString value;
        bool hasMapsLink = false;
    };

    // Reads a photo's metadata; runs on a worker thread
    using MetadataReader = std::function<PhotoMetadata(const QString &path)>;
    // Looks up a place's name in a language and calls done with it (empty when there is none) on
    // the GUI thread; returns what cancels the lookup
    using Geocoder = std::function<std::function<void()>(
            double latitude, double longitude, const QString &language,
            const std::function<void(const QString &place)> &done)>;

    // The parent is what it lies over, on the right (the graphics view's frame)
    explicit BomInfoPanel(QWidget *parent);
    ~BomInfoPanel() override;

    void setPhoto(const Photo &photo);
    const Photo &photo() const { return currentPhoto; }

    // Wanted open (by the bar's Info, the menu or its shortcut). It shows once there is a photo
    // and its metadata is in, or a moment has passed.
    void setOpen(bool open);
    bool isOpen() const { return open; }
    // On the screen: open, with a photo, with room, and past the moment it waits for the metadata
    bool isShown() const { return shown; }

    // Whether the window has room for it beside a usable photo (see MinimumViewWidth); without, it
    // stays off the screen, open or not, and comes back when there is room again
    void setHasRoom(bool hasRoom);
    bool hasRoom() const { return room; }

    // How far down the window's titlebar reaches over it; what it shows starts below that
    void setTopInset(int inset);
    int topInset() const { return insetTop; }

    // The language its dates and numbers are written in: the app's (the loaded translation's) by
    // default
    void setLanguage(const QString &language);
    QString language() const { return uiLanguage; }

    // What reads the metadata and looks up places: on macOS, ImageIO and MapKit or Core Location;
    // elsewhere nothing (no metadata rows). For tests.
    void setMetadataReader(MetadataReader reader);
    void setGeocoder(Geocoder geocoder);
    // How long it keeps showing the last photo while the new one's metadata is read, and how long
    // a photo stays before its place is looked up; for tests
    void setTimings(int holdMsec, int geocodeDelayMsec);

    // The shortcut that opens and closes it, for the close button's tooltip
    void setCloseShortcut(const QKeySequence &shortcut);

    // What it shows now: the title as drawn (shortened in the middle if it had to be), the rows,
    // and where their text sits, in the panel's coordinates
    QString titleText() const;
    QList<Row> rows() const { return shownRows; }
    int titleBaseline() const { return titleBaselineY; }
    QList<int> labelBaselines() const { return labelBaselineYs; }
    QList<int> valueBaselines() const { return valueBaselineYs; }
    // Where its first text and its buttons start on the left, and the room they have
    int contentLeft() const { return Padding; }
    int contentWidth() const { return Width - 2 * Padding; }

    // The photo its title names, which its buttons act on: during the moment it waits for the
    // next photo's metadata, still the last one
    QString shownPath() const { return shownFor.path; }

    QAbstractButton *closeButton() const;
    QAbstractButton *mapsLink() const;
    QAbstractButton *folderButton() const;
    QAbstractButton *shareButton() const;

    // Waiting for the photo's metadata before showing it
    bool isWaitingForMetadata() const { return waiting; }
    // A place lookup is due (its debounce is running); for tests
    bool isPlaceLookupDue() const { return geocodeTimer.isActive(); }

    // Sizes (spec §6.1, the approved PoC): 300 wide, 24 inside; the title's capitals start 24 below
    // the top; from the title's baseline 44 to the first label's, then a value 20 below each label
    // and the rows 50 apart; the pills 26 below the last value, 32 high, 15 inside, 8 apart; the
    // close button 28 round. The waits: 100 ms at most for the metadata, 400 ms before a place is
    // looked up. Up to 3 reads at a time, so one stuck on a cloud drive doesn't hold up the next.
    // Pill words too wide for the panel's 252 get down to 10 inside, then down to 10pt, and only
    // then are shortened.
    // It shows only in a view at least MinimumViewWidth wide (beside a photo area that holds PR 3's
    // icons-only bar: 292 and 16 on each side) and tall enough for its title and close button.
    enum : int {
        Width = 300,
        Padding = 24,
        TitleToFirstLabel = 44,
        LabelToValue = 20,
        RowPitch = 50,
        ValueToPills = 26,
        PillHeight = 32,
        PillPadding = 15,
        PillGap = 8,
        MinimumPillPadding = 10,
        MinimumPillPointSize = 10,
        CloseSize = 28,
        HoldMsec = 100,
        GeocodeDelayMsec = 400,
        MaxReads = 3,
        MinimumPhotoWidth = 324,
        MinimumViewWidth = Width + MinimumPhotoWidth,
        MinimumHeight = 2 * Padding + CloseSize
    };

    // Its Show in Finder pill's words: the menus' own for it on this system (File > Show in Finder,
    // Show in Explorer, Open Containing Folder), without the menu's keyboard mnemonic
    static QString showInFolderText();
    // A menu item's words without its mnemonic: "Show in &Finder" → "Show in Finder",
    // "Finder에서 보기(&F)" → "Finder에서 보기"; "&&" stays a "&"
    static QString withoutMnemonic(const QString &text);

    // A date and time, long date and short time, in a language: "December 2, 2026 at 7:39 PM",
    // "2026년 12월 2일 오후 7:39". The clock time it holds, whatever the system's region and zone.
    static QString formatDateTime(const QDateTime &dateTime, const QString &language);
    // "2976 × 1600 · 4.8 MP"; in Korean, Japanese and Chinese, which count in ten thousands,
    // "2976 × 1600 · 476만 화소"
    static QString dimensionsText(const QSize &size, const QString &language);
    // "JPEG · 1.0 MB", in SI units
    static QString fileText(const QByteArray &format, qint64 bytes, const QString &language);
    // How a format is called: "jpeg" → "JPEG", "webp" → "WebP"
    static QString formatName(const QByteArray &format);
    // "37.5665° N, 126.9780° E"
    static QString coordinatesText(double latitude, double longitude);
    // Opens the Maps app at the point
    static QUrl mapsUrl(double latitude, double longitude);

signals:
    // It came onto the screen or left it: the photo makes room for it, or takes the room back
    void shownChanged(bool shown);
    void closeRequested();
    // Show in Finder and Share… for the photo the panel shows (shownPath), pointing at its button
    void showInFolderRequested(const QString &path);
    void shareRequested(const QString &path, QWidget *anchor);
    void showInMapsRequested(const QUrl &url);
    // What it shows changed
    void contentChanged();

protected:
    bool event(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void changeEvent(QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;

private:
    struct Known
    {
        qint64 size = -1;
        QDateTime modified;
        PhotoMetadata metadata;
    };

    // Shows what there is to show now, or waits for the metadata
    void refresh();
    bool needsMetadata() const;
    const PhotoMetadata *knownMetadata() const;
    void startRead();
    void readFinished(const QString &path, qint64 size, const QDateTime &modified,
                      const PhotoMetadata &metadata);
    // The rows for the photo and what is known of it
    QList<Row> rowsNow() const;
    // Puts what is known on the panel
    void rebuild();
    void layoutContent();
    // Measures every text again (another font, another DPI): the rows and the pills
    void refitText();
    void watchScreen(QScreen *screen);
    // Sets a pill's words, smaller or shortened where they are wider than room
    void fitPill(BomPillButton *pill, const QString &words, int room);
    void setShown(bool shown);
    void scheduleGeocode();
    void geocodeNow();
    void placeFound(const QString &key, quint64 token, const QString &place);
    // Open, shown, and its window on the screen: not hidden, not minimized, not covered (exposed)
    bool isOnScreen() const;
    // Stops every lookup under way; what they still answer is ignored
    void cancelLookups();
    QString placeKey() const;
    void retranslate();
    void repaintAll();

    Photo currentPhoto;
    bool open = false;
    bool shown = false;
    bool room = true;
    bool waiting = false;
    int insetTop = 0;
    QString uiLanguage;
    MetadataReader metadataReader;
    Geocoder geocoder;
    QKeySequence closeShortcut;

    // Metadata read, by path, with the size and time of the file it was read from (oldest first in
    // knownOrder, to keep only the latest few)
    QHash<QString, Known> known;
    QStringList knownOrder;
    // The paths being read
    QSet<QString> reading;

    // Place names found, by place key, and the lookups under way: each with its own token, which
    // only its own answer carries, and what cancels it. Closing, hiding, minimizing or another
    // photo drops them all, so an answer to a dropped lookup matches nothing, also when the same
    // photo is looked up again.
    struct Lookup
    {
        quint64 token = 0;
        std::function<void()> cancel;
    };
    QHash<QString, QString> places;
    QHash<QString, Lookup> lookingUp;
    quint64 lastLookupToken = 0;
    // The window whose minimizing (and its native window, whose exposure) it watches: coming back
    // on the screen schedules the lookup, leaving it drops what is under way
    QPointer<QWidget> watchedWindow;
    QPointer<QWindow> watchedHandle;
    // Its window's screen, whose logical DPI it follows
    QPointer<QScreen> watchedScreen;

    QTimer holdTimer;
    QTimer geocodeTimer;

    BomInfoLine *title;
    BomInfoCloseButton *close;
    QList<BomInfoLine *> labelLines;
    QList<BomInfoLine *> valueLines;
    BomInfoLink *link;
    BomPillButton *folderPill;
    BomPillButton *sharePill;
    // The pills' whole words, which a pill shows smaller, or shortened, where they don't fit
    QString folderWords;
    QString shareWords;

    // The photo what shows is about, its rows, and the place "Show in Maps" opens
    Photo shownFor;
    QList<Row> shownRows;
    bool shownHasLocation = false;
    double shownLatitude = 0;
    double shownLongitude = 0;
    int titleBaselineY = 0;
    QList<int> labelBaselineYs;
    QList<int> valueBaselineYs;
};

#endif // BOMINFOPANEL_H
