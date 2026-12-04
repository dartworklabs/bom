#include "bomrenamewindow.h"

#include "bomcontrols.h"
#include "bomtheme.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QClipboard>
#include <QGuiApplication>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QScreen>
#include <QSpinBox>
#include <QThreadPool>
#include <QVBoxLayout>

using BomRename::DateStyle;
using BomRename::Photo;
using BomRename::Preset;

namespace {

// What the separator popup's items put between the parts
const char *const SeparatorTexts[] = { "_", "-", " ", "" };

// Lines the list shows before it scrolls, and those of the list of photos a failed rename
// couldn't put back
constexpr int VisibleRows = 6;
constexpr int RecoveryLines = 8;

} // namespace

BomRenameWindow::BomRenameWindow(QWidget *parent, const QString &path, FolderLister folder,
                                 Renamer renamer)
    : BomEdit::Window(parent),
      renamer(std::move(renamer)),
      lister(std::move(folder)),
      photo(BomRename::photoAt(path)),
      cancelled(std::make_shared<QAtomicInt>(0))
{
    setObjectName(QStringLiteral("renameWindow"));
    //: The Rename… window's title, and its main button when it renames one photo
    setWindowTitle(tr("Rename"));

    listFolder();
    currentRule.words = folderName();

    title = new QLabel(tr("Rename"));
    title->setFont(BomTheme::font(17, 600, -0.02));
    // File and folder names are shown as they are, never as rich text
    subtitle = new QLabel;
    subtitle->setTextFormat(Qt::PlainText);
    subtitle->setFont(BomTheme::font(12, 400));
    subtitle->setProperty("bomMuted", true);

    //: The Rename… window's choice of what to rename: the photo showing
    scope = new BomEdit::Segmented({ tr("This Photo"),
                                     //: The Rename… window's choice of what to rename: every
                                     //: photo in the photo's folder
                                     tr("All %n in Folder", nullptr, int(folderPhotos.size())) });
    scope->setObjectName(QStringLiteral("scope"));
    scope->onChanged = [this](int index) { setFolderScope(index == 1); };
    // Only where the folder has other photos; with its room below it
    scopeBox = new QWidget;
    auto *scopeLayout = new QVBoxLayout(scopeBox);
    scopeLayout->setContentsMargins(0, 0, 0, 18);
    scopeLayout->addWidget(scope);
    scopeBox->setVisible(offersFolder());

    presetBox = BomEdit::popup({
            //: A rule of the Rename… window: the date the photo was taken, then a number
            tr("Date Taken + Number"),
            //: A rule of the Rename… window: the date (and time) the photo was taken
            tr("Date Taken"),
            //: A rule of the Rename… window: words the user types, then a number
            tr("Words + Number"),
            //: A rule of the Rename… window: the date the photo was taken, then its name now
            tr("Date Taken + Original Name"),
    });
    presetBox->setObjectName(QStringLiteral("preset"));
    connect(presetBox, QOverload<int>::of(&QComboBox::activated), this,
            [this](int index) { choosePreset(static_cast<Preset>(index)); });

    words = new BomEdit::TextField;
    words->setObjectName(QStringLiteral("words"));
    words->setFixedWidth(200);
    words->edit()->setMaxLength(120);
    words->edit()->setText(currentRule.words);
    connect(words->edit(), &QLineEdit::textChanged, this, [this](const QString &text) {
        currentRule.words = text;
        clearFailure();
        refresh();
    });

    dateBox = BomEdit::popup(dateStyleItems());
    dateBox->setObjectName(QStringLiteral("dateStyle"));
    connect(dateBox, QOverload<int>::of(&QComboBox::activated), this, [this](int index) {
        currentRule.dateStyle = static_cast<DateStyle>(index);
        clearFailure();
        refresh();
    });

    startBox = BomEdit::spinBox(0, 99999, currentRule.start);
    startBox->setObjectName(QStringLiteral("start"));
    startBox->setFixedWidth(84);
    connect(startBox, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int value) {
        currentRule.start = value;
        clearFailure();
        refresh();
    });

    digitsBox = BomEdit::popup({ QStringLiteral("1"), QStringLiteral("01"), QStringLiteral("001"),
                                 QStringLiteral("0001") });
    digitsBox->setObjectName(QStringLiteral("digits"));
    digitsBox->setCurrentIndex(currentRule.digits - 1);
    connect(digitsBox, QOverload<int>::of(&QComboBox::activated), this, [this](int index) {
        currentRule.digits = index + 1;
        clearFailure();
        refresh();
    });

    separatorBox = BomEdit::popup({
            //: What the Rename… window puts between the parts of a name: "_"
            QStringLiteral("_  ") + tr("Underscore"),
            //: What the Rename… window puts between the parts of a name: "-"
            QStringLiteral("-  ") + tr("Hyphen"),
            //: What the Rename… window puts between the parts of a name: " "
            tr("Space"),
            //: What the Rename… window puts between the parts of a name: nothing
            tr("None"),
    });
    separatorBox->setObjectName(QStringLiteral("separator"));
    connect(separatorBox, QOverload<int>::of(&QComboBox::activated), this, [this](int index) {
        currentRule.separator = QString::fromLatin1(SeparatorTexts[qBound(0, index, 3)]);
        clearFailure();
        refresh();
    });

    QVBoxLayout *ruleRows = nullptr;
    ruleCard = BomEdit::card(&ruleRows);
    //: The Rename… window's row that picks the rule
    ruleRows->addWidget(BomEdit::controlRow(tr("Rule"), presetBox));
    //: The Rename… window's row for the words that start each name
    ruleRows->addWidget(wordsRow = BomEdit::controlRow(tr("Words"), words));
    //: The Rename… window's row for how the date is written, each choice shown with the photo's
    //: own date
    ruleRows->addWidget(dateRow = BomEdit::controlRow(tr("Date Style"), dateBox));
    //: The Rename… window's row for the first photo's number
    ruleRows->addWidget(startRow = BomEdit::controlRow(tr("Start At"), startBox));
    //: The Rename… window's row for how many digits a number has (001)
    ruleRows->addWidget(digitsRow = BomEdit::controlRow(tr("Digits"), digitsBox));
    //: The Rename… window's row for what goes between the parts of a name
    ruleRows->addWidget(separatorRow = BomEdit::controlRow(tr("Between"), separatorBox));

    countLabel = new QLabel;
    countLabel->setObjectName(QStringLiteral("count"));
    countLabel->setFont(BomTheme::font(12, 400));
    countLabel->setProperty("bomMuted", true);
    auto *previewHeading = new QHBoxLayout;
    previewHeading->setContentsMargins(0, 0, BomControls::RowInset, 0);
    //: The heading over the Rename… window's list of names now and after
    previewHeading->addWidget(BomEdit::heading(tr("Preview")));
    previewHeading->addStretch(1);
    previewHeading->addWidget(countLabel, 0, Qt::AlignTop);

    list = new BomEdit::PreviewList;
    list->setObjectName(QStringLiteral("previewList"));
    list->setThumbnails(true);
    //: A tag on a line of the Rename… window's list whose new name another photo would get too
    list->setClashTag(tr("Same name"));
    //: In place of a new name in the Rename… window's list, when the name stays as it is
    list->setSameText(tr("Unchanged"));
    QVBoxLayout *listRows = nullptr;
    listCard = BomEdit::card(&listRows);
    listRows->setContentsMargins(0, 2, 0, 2);
    listRows->addWidget(list);

    // Right under the list: what stops the rename, in ink, and for a clash a fix
    problemLine = new QWidget;
    auto *problemLayout = new QHBoxLayout(problemLine);
    problemLayout->setContentsMargins(BomControls::RowInset, 8, 0, 0);
    problemLayout->setSpacing(4);
    problemLabel = new QLabel;
    problemLabel->setObjectName(QStringLiteral("problem"));
    problemLabel->setTextFormat(Qt::PlainText);
    problemLabel->setFont(BomTheme::font(13, 500, -0.005));
    problemLabel->setWordWrap(true);
    //: The fix offered when names would clash in the Rename… window: a number after each name
    fixButton = new QPushButton(tr("Add a Number"));
    fixButton->setObjectName(QStringLiteral("addNumber"));
    fixButton->setProperty("bomKind", QStringLiteral("text"));
    fixButton->setFont(BomTheme::font(13, 600, -0.005));
    fixButton->setAutoDefault(false);
    BomControls::applyStyle(fixButton);
    connect(fixButton, &QPushButton::clicked, this, [this]() { addNumber(); });
    // The fix right after the words; words alone (a longer reason) take the whole line
    fixColumn = new QVBoxLayout;
    fixColumn->setContentsMargins(0, 0, 0, 0);
    fixColumn->setSpacing(0);
    fixColumn->addWidget(fixButton);
    fixColumn->addStretch(1);
    problemLayout->addWidget(problemLabel);
    problemLayout->addLayout(fixColumn);
    problemLayout->addStretch(1);

    // Under the reason, after a rename that couldn't put every photo back: where each one is, a
    // line per photo, in a box of a few lines that scrolls, its text selectable and copied whole
    // by a text button, so the list can be kept
    recoveryText = new QPlainTextEdit;
    recoveryText->setObjectName(QStringLiteral("recovery"));
    recoveryText->setReadOnly(true);
    recoveryText->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    recoveryText->setFrameShape(QFrame::NoFrame);
    // Long names wrap rather than scroll sideways
    recoveryText->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    recoveryText->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    recoveryText->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    recoveryText->setFont(BomTheme::font(12, 400, 0, true));
    recoveryText->setAttribute(Qt::WA_MacShowFocusRect, false);
    BomControls::applyStyle(recoveryText);
    QVBoxLayout *recoveryRows = nullptr;
    BomCard *recoveryCard = BomEdit::card(&recoveryRows);
    recoveryRows->setContentsMargins(BomControls::RowInset - 4, 4, 4, 4);
    recoveryRows->addWidget(recoveryText);
    //: Copies the list of photos a failed rename couldn't put back, and where each one is now
    copyButton = new QPushButton(tr("Copy List"));
    copyButton->setObjectName(QStringLiteral("copyList"));
    copyButton->setProperty("bomKind", QStringLiteral("text"));
    copyButton->setFont(BomTheme::font(13, 600, -0.005));
    copyButton->setAutoDefault(false);
    BomControls::applyStyle(copyButton);
    connect(copyButton, &QPushButton::clicked, this,
            [this]() { QGuiApplication::clipboard()->setText(recovery.join(QLatin1Char('\n'))); });
    recoveryBox = new QWidget;
    auto *recoveryLayout = new QVBoxLayout(recoveryBox);
    recoveryLayout->setContentsMargins(0, 8, 0, 0);
    recoveryLayout->setSpacing(4);
    recoveryLayout->addWidget(recoveryCard);
    recoveryLayout->addWidget(copyButton, 0, Qt::AlignLeft);
    recoveryBox->hide();

    notesLabel = BomEdit::caption(QString());
    notesLabel->setObjectName(QStringLiteral("notes"));

    //: The Rename… window's button that closes it without renaming anything
    QHBoxLayout *buttons =
            BomEdit::footerButtons(&cancelButton, &mainButton, tr("Cancel"), QString());
    mainButton->setObjectName(QStringLiteral("renameButton"));
    cancelButton->setObjectName(QStringLiteral("cancelButton"));
    connect(cancelButton, &QPushButton::clicked, this, &QDialog::reject);
    connect(mainButton, &QPushButton::clicked, this, [this]() { rename(); });

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 20, 20, 16);
    layout->setSpacing(0);
    layout->addWidget(title);
    layout->addSpacing(2);
    layout->addWidget(subtitle);
    layout->addSpacing(16);
    layout->addWidget(scopeBox);
    //: The heading over the Rename… window's rule and its fields
    layout->addWidget(BomEdit::heading(tr("Name Pattern")));
    layout->addWidget(ruleCard);
    layout->addSpacing(16);
    layout->addLayout(previewHeading);
    layout->addWidget(listCard);
    layout->addWidget(problemLine);
    layout->addWidget(recoveryBox);
    layout->addSpacing(6);
    layout->addWidget(notesLabel);
    layout->addSpacing(16);
    layout->addWidget(BomEdit::hairline());
    layout->addSpacing(14);
    layout->addLayout(buttons);

    setFixedWidth(520);
    applyTheme();
}

BomRenameWindow::~BomRenameWindow()
{
    // Reads still under way hand nothing back
    cancelled->storeRelaxed(1);
}

bool BomRenameWindow::offersFolder() const
{
    // Others than the photo, or (once it is gone, or a link, which the folder's photos leave out)
    // any
    const bool photoAmongThem = !photoGone && folderIndex.contains(photo.path);
    return folderPhotos.size() > (photoAmongThem ? 1 : 0);
}

void BomRenameWindow::listFolder()
{
    // The photo showing is on screen, so its file is here: read at once. Gone, it keeps the date
    // its styles are shown with.
    const Photo before = photo;
    photo = BomRename::photoAt(before.path);
    photoGone = QVImageCore::isFileGone(photo.path);
    if (!photoGone) {
        BomRename::readPhoto(photo, true);
        // Still the file the window was opened for, not another one that took its name since
        // (another app's, or one a failed rename left there): else this photo is gone too. By its
        // number where the volume keeps it across renames, else by its size and time.
        if (subject.size < 0) {
            subject = photo.version;
        } else if (!BomRename::isSameFile(
                           photo.path, subject,
                           BomRename::hasStableFileIds(QFileInfo(photo.path).absolutePath()))) {
            photoGone = true;
        }
    }
    if (photoGone) {
        photo.taken = before.taken;
        photo.takenIsModified = before.takenIsModified;
    }
    photoOnly.clear();
    if (!photoGone)
        photoOnly << photo;

    // Reads on their way back hand in nothing more
    cancelled->storeRelaxed(1);
    cancelled = std::make_shared<QAtomicInt>(0);
    ++readGeneration;
    readRunning = false;
    photoOthersListed = false;
    folderOthersListed = false;

    // The folder as it is now, in the app's order: photos added since it was last listed too.
    // Files only: a symbolic link isn't renamed with the folder (renaming moves the link, not
    // what it points to, which may be among them); it keeps its name, which stays taken. This
    // photo, a link itself, is renamed alone.
    folderPhotos.clear();
    folderIndex.clear();
    const QStringList paths = lister ? lister() : QStringList();
    bool listed = false;
    for (const QString &each : paths) {
        Photo other = BomRename::photoAt(each);
        const bool isPhoto =
                !listed && !photoGone && QVImageCore::isSameFilePath(other.path, photo.path);
        listed = listed || isPhoto;
        if (QFileInfo(other.path).isSymLink())
            continue;
        if (isPhoto)
            other = photo;
        folderIndex.insert(other.path, int(folderPhotos.size()));
        folderPhotos << other;
    }
    // Only the folder the photo is (or was) in
    if (!listed && !photoGone) {
        folderPhotos.clear();
        folderIndex.clear();
    }
    if (!offersFolder())
        folderScope = false;
    if (scope) {
        scope->setItems(
                { tr("This Photo"), tr("All %n in Folder", nullptr, int(folderPhotos.size())) });
        scope->setCurrent(folderScope ? 1 : 0);
        scopeBox->setVisible(offersFolder());
    }
}

void BomRenameWindow::setFolderScope(bool folder)
{
    folder = folder && offersFolder();
    if (scope->current() != (folder ? 1 : 0))
        scope->setCurrent(folder ? 1 : 0);
    if (folderScope == folder)
        return;
    folderScope = folder;
    clearFailure();
    refresh();
}

void BomRenameWindow::choosePreset(Preset preset)
{
    if (presetBox->currentIndex() != int(preset))
        presetBox->setCurrentIndex(int(preset));
    currentRule.preset = preset;
    // A new choice starts without the clash fix's number
    currentRule.addNumber = false;
    // The date alone goes down to the second, so photos of one day don't clash
    if (preset == Preset::Date && currentRule.dateStyle == DateStyle::Dashes)
        currentRule.dateStyle = DateStyle::WithTime;
    else if (preset != Preset::Date && currentRule.dateStyle == DateStyle::WithTime)
        currentRule.dateStyle = DateStyle::Dashes;
    clearFailure();
    refresh();
}

void BomRenameWindow::addNumber()
{
    // A number after the names, and nothing else changed: the rule, its parts and date style stay
    currentRule.addNumber = true;
    clearFailure();
    refresh();
}

QList<Photo> &BomRenameWindow::scopePhotos()
{
    return folderScope ? folderPhotos : photoOnly;
}

QString BomRenameWindow::folderName() const
{
    return QFileInfo(photo.path).absoluteDir().dirName();
}

QStringList BomRenameWindow::dateStyleItems() const
{
    // Each style with the photo's own date
    QStringList items;
    for (const DateStyle style :
         { DateStyle::Dashes, DateStyle::Compact, DateStyle::WithTime, DateStyle::Short })
        items << BomRename::dateText(photo.taken, style);
    return items;
}

void BomRenameWindow::applyTheme()
{
    BomEdit::Window::applyTheme();
    // The recovery list lets its card show through, and shows what is selected in it
    const BomTheme::Palette t = BomTheme::palette();
    QPalette palette = recoveryText->palette();
    QColor selected = t.ink;
    selected.setAlphaF(0.14);
    for (const auto group : { QPalette::Active, QPalette::Inactive, QPalette::Disabled }) {
        palette.setColor(group, QPalette::Base, Qt::transparent);
        palette.setColor(group, QPalette::Text, t.ink);
        palette.setColor(group, QPalette::Highlight, selected);
        palette.setColor(group, QPalette::HighlightedText, t.ink);
    }
    recoveryText->setPalette(palette);
    recoveryText->viewport()->setAutoFillBackground(false);
    refresh();
}

void BomRenameWindow::refresh()
{
    if (!mainButton)
        return;
    QList<Photo> &photos = scopePhotos();
    const bool single = photos.size() < 2;
    if (folderScope) {
        //: Under the Rename… window's title: how many photos, and their folder's name
        subtitle->setText(tr("%n photos in “%1”", nullptr, int(photos.size())).arg(folderName()));
    } else {
        subtitle->setText(photo.fileName);
    }

    // Only the rule's fields: a number only where names get one, what goes between parts only
    // where a name has more than one
    const bool numbered = (currentRule.usesNumber() && !single) || currentRule.addNumber;
    wordsRow->setVisible(currentRule.usesWords());
    dateRow->setVisible(currentRule.usesDate());
    startRow->setVisible(numbered);
    digitsRow->setVisible(numbered);
    const int parts = (currentRule.usesDate() ? 1 : 0) + (currentRule.usesWords() ? 1 : 0)
            + (numbered ? 1 : 0) + (currentRule.preset == Preset::DateName ? 1 : 0);
    separatorRow->setVisible(parts > 1);
    const QStringList dates = dateStyleItems();
    for (int i = 0; i < dates.size() && i < dateBox->count(); ++i)
        dateBox->setItemText(i, dates.at(i));
    dateBox->setCurrentIndex(int(currentRule.dateStyle));

    startReading();
    // What else is in the folder, listed once per scope (a rename checks again)
    QStringList &others = folderScope ? folderOthers : photoOthers;
    bool &othersListed = folderScope ? folderOthersListed : photoOthersListed;
    if (!othersListed) {
        others = BomRename::otherNames(QFileInfo(photo.path).absolutePath(), photos);
        othersListed = true;
    }
    shown = BomRename::preview(currentRule, photos, others);

    QList<BomEdit::PreviewList::Row> rows;
    for (int i = 0; i < shown.rows.size() && i < photos.size(); ++i) {
        const BomRename::Row &row = shown.rows.at(i);
        BomEdit::PreviewList::Row line;
        line.path = row.path;
        // The thumbnail of the file as read: read again when the file changes
        const QString version = BomRename::versionKey(photos.at(i).version);
        if (photos.at(i).read && !version.isEmpty())
            line.thumbnailKey = row.path + QLatin1Char('|') + version;
        line.oldText = row.oldName;
        line.newText = row.newName;
        line.state = row.pending ? BomEdit::PreviewList::State::Pending
                : row.clashes    ? BomEdit::PreviewList::State::Clashes
                : row.changes    ? BomEdit::PreviewList::State::Changes
                                 : BomEdit::PreviewList::State::Same;
        rows << line;
    }
    list->setRows(rows);

    if (shown.pending) {
        //: Over the Rename… window's list while the photos' dates are being read
        countLabel->setText(tr("Reading photos…"));
    } else if (shown.changes > 0) {
        //: Over the Rename… window's list: how many photos get a new name
        countLabel->setText(tr("%n will change", nullptr, shown.changes));
    } else {
        //: Over the Rename… window's list when no photo would get a new name
        countLabel->setText(tr("No change"));
    }

    QStringList notes;
    if (shown.usesModified) {
        //: A note under the Rename… window's list
        notes << tr("Photos without a date taken use the date they were changed.");
    }
    if (numbered && !single) {
        //: A note under the Rename… window's list: numbers go in the order the photos show in
        notes << tr("Numbers follow the photo order.");
    }
    notesLabel->setText(notes.join(QLatin1Char(' ')));
    notesLabel->setVisible(!notes.isEmpty());

    if (!failure.isEmpty()) {
        problemLabel->setText(failure);
        fixButton->hide();
    } else if (shown.clashes > 0) {
        //: Under the Rename… window's list when new names would clash
        problemLabel->setText(tr("%n photos would get the same name.", nullptr, shown.clashes));
        fixButton->setVisible(!shown.numbered);
    } else {
        problemLabel->clear();
    }
    problemLine->setVisible(!problemLabel->text().isEmpty());
    // With the fix after it, the words on one line where both fit; alone (a longer reason), or
    // where they don't (wider type: Linux's DejaVu Sans, 96 dpi), the words wrap in the room the
    // line has, the fix after them
    auto *line = qobject_cast<QHBoxLayout *>(problemLine->layout());
    bool oneLine = false;
    if (fixButton->isVisibleTo(problemLine) && line && layout()) {
        const QMargins outer = layout()->contentsMargins();
        const QMargins inner = line->contentsMargins();
        const int room = width() - outer.left() - outer.right() - inner.left() - inner.right()
                - line->spacing() - fixButton->sizeHint().width();
        problemLabel->setWordWrap(false);
        oneLine = problemLabel->sizeHint().width() <= room;
    }
    problemLabel->setWordWrap(!oneLine);
    if (line) {
        // The words, the fix, then the room left over
        line->setStretch(0, oneLine ? 0 : 1);
        line->setStretch(2, oneLine ? 1 : 0);
    }
    // Wrapping beside the fix: the words from the top, and the fix level with their first line
    // (the same centre). On one line the words are centred on the fix already.
    int wordsTop = 0;
    int fixTop = 0;
    const bool besideFix = !oneLine && fixButton->isVisibleTo(problemLine);
    if (besideFix) {
        const int gap =
                fixButton->sizeHint().height() - QFontMetrics(problemLabel->font()).height();
        wordsTop = qMax(0, gap / 2);
        fixTop = qMax(0, -gap / 2);
    }
    problemLabel->setAlignment(Qt::AlignLeft | (besideFix ? Qt::AlignTop : Qt::AlignVCenter));
    problemLabel->setContentsMargins(0, wordsTop, 0, 0);
    fixColumn->setContentsMargins(0, fixTop, 0, 0);
    if (recoveryText->toPlainText() != recovery.join(QLatin1Char('\n')))
        recoveryText->setPlainText(recovery.join(QLatin1Char('\n')));
    recoveryBox->setVisible(!recovery.isEmpty());

    if (folderScope) {
        //: The Rename… window's main button for the folder's photos
        mainButton->setText(
                tr("Rename %n", nullptr, shown.pending ? int(shown.rows.size()) : shown.changes));
    } else {
        mainButton->setText(tr("Rename"));
    }
    mainButton->setEnabled(!shown.pending && shown.changes > 0 && shown.clashes == 0);

    fitHeight();
}

void BomRenameWindow::fitHeight()
{
    const int rowsShown = qBound(1, int(list->rows().size()), VisibleRows);
    const auto contentHeight = [this]() {
        // The cards' rows came and went, the list's height changed, the reason under it took one
        // line or wrapped: their layouts know at once, not when their posted requests arrive
        for (QWidget *box :
             { static_cast<QWidget *>(ruleCard), static_cast<QWidget *>(listCard), problemLine }) {
            box->layout()->invalidate();
            box->updateGeometry();
        }
        layout()->invalidate();
        layout()->activate();
        return layout()->hasHeightForWidth() ? layout()->totalHeightForWidth(width())
                                             : layout()->totalSizeHint().height();
    };
    // The recovery list's box: up to eight of its lines, the rest scrolled to
    const int lineHeight = recoveryText->fontMetrics().lineSpacing();
    const int recoveryMargins = 2 * int(recoveryText->document()->documentMargin()) + 2;
    const int linesShown = qBound(1, int(recovery.size()), RecoveryLines);
    recoveryText->setFixedHeight(linesShown * lineHeight + recoveryMargins);
    // As high as its rows and wrapped notes need (adjustSize would stop at two thirds of the
    // screen), with fewer lines of the list, and then of the recovery list, down to three each,
    // where the screen is short: always on the screen, its buttons in reach
    list->setFixedHeight(rowsShown * list->rowHeight());
    int height = contentHeight();
    const QScreen *screen = parentWidget() ? parentWidget()->screen() : this->screen();
    const int room = screen ? screen->availableGeometry().height() - 80 : height;
    if (height > room && rowsShown > 3) {
        const int fewer =
                qMin(rowsShown - 3, (height - room + list->rowHeight() - 1) / list->rowHeight());
        list->setFixedHeight((rowsShown - fewer) * list->rowHeight());
        height = contentHeight();
    }
    if (height > room && linesShown > 3) {
        const int fewer = qMin(linesShown - 3, (height - room + lineHeight - 1) / lineHeight);
        recoveryText->setFixedHeight((linesShown - fewer) * lineHeight + recoveryMargins);
        height = contentHeight();
    }
    setFixedHeight(height);
}

void BomRenameWindow::showEvent(QShowEvent *event)
{
    BomEdit::Window::showEvent(event);
    // Polished now: measured again
    fitHeight();
}

void BomRenameWindow::startReading()
{
    if (readRunning || !folderScope)
        return;
    const bool dates = currentRule.usesDate();
    QList<Photo> todo;
    const QList<Photo> &all = folderPhotos;
    for (const Photo &each : all) {
        if (!each.read || (dates && !each.dateRead))
            todo << each;
    }
    if (todo.isEmpty())
        return;
    readRunning = true;
    const QPointer<BomRenameWindow> guard(this);
    const std::shared_ptr<QAtomicInt> stop = cancelled;
    const int generation = readGeneration;
    BomEdit::workerPool()->start([guard, stop, todo, dates, generation]() mutable {
        const auto send = [guard, generation](const QList<Photo> &batch, bool last) {
            QMetaObject::invokeMethod(
                    BomEdit::receiver(),
                    [guard, generation, batch, last]() {
                        if (guard && guard->readGeneration == generation)
                            guard->photosRead(batch, last);
                    },
                    Qt::QueuedConnection);
        };
        QList<Photo> batch;
        QElapsedTimer sinceSent;
        sinceSent.start();
        for (int i = 0; i < todo.size(); ++i) {
            if (stop->loadRelaxed() || BomEdit::isQuitting())
                return;
            BomRename::readPhoto(todo[i], dates);
            batch << todo.at(i);
            const bool last = i == todo.size() - 1;
            // In handfuls, so the list fills in as it goes without a refresh per photo
            if (last || batch.size() >= 64 || sinceSent.elapsed() >= 120) {
                send(batch, last);
                batch.clear();
                sinceSent.restart();
            }
        }
    });
}

void BomRenameWindow::photosRead(const QList<Photo> &photos, bool last)
{
    for (const Photo &read : photos) {
        const auto found = folderIndex.constFind(read.path);
        if (found == folderIndex.constEnd())
            continue;
        Photo &each = folderPhotos[found.value()];
        each.version = read.version;
        each.read = read.read;
        if (read.dateRead && !each.dateRead) {
            each.taken = read.taken;
            each.takenIsModified = read.takenIsModified;
            each.dateRead = true;
        }
    }
    if (last)
        readRunning = false;
    refresh();
}

void BomRenameWindow::rename()
{
    if (shown.pending || shown.changes == 0 || shown.clashes > 0 || !renamer)
        return;
    // Every photo the list shows is checked, those keeping their names too
    const QList<Photo> &photos = scopePhotos();
    const BomRename::Result result =
            renamer(BomRename::changes(shown, photos), BomRename::unchanged(shown, photos));
    if (result.success) {
        accept();
        return;
    }
    showFailure(result);
}

void BomRenameWindow::showFailure(const BomRename::Result &result)
{
    const QString name = QFileInfo(result.path).fileName();
    recovery.clear();
    if (result.changedSince) {
        //: Under the Rename… window's list when a photo was moved, changed or replaced, or a new
        //: name was taken, after the list was made
        failure = tr("Some photos changed while this window was open, so nothing was renamed. "
                     "Check the list and try again.");
    } else if (result.invalidName) {
        //: Under the Rename… window's list when a new name isn't a file name in the photo's folder
        failure = tr("“%1” can't be a file name here, so nothing was renamed.").arg(name);
    } else if (result.incomplete) {
        //: Under the Rename… window's list: %1 is the photo's name, %2 the system's reason. A
        //: list of each such photo follows: its own name → where it is now.
        failure = tr("Couldn't rename “%1” (%2), and some photos couldn't get their names back. "
                     "Check the folder.")
                          .arg(name, result.error);
        // Where each of those is, so none is lost (a hidden name included), in the box under it
        for (const BomRename::Result::Left &left : result.left) {
            recovery << recoveryLine(left);
            // The photo the window is for goes where it was left, where that is known: "This
            // Photo" stays that photo (else it is gone: the file at its name isn't it)
            if (!left.now.isEmpty() && QVImageCore::isSameFilePath(left.original, photo.path))
                photo.path = QFileInfo(left.now).absoluteFilePath();
        }
    } else {
        //: Under the Rename… window's list: %1 is the photo's name, %2 the system's reason
        failure = tr("Couldn't rename “%1” (%2). Every photo keeps its name.")
                          .arg(name, result.error);
    }
    readAgain();
}

QString BomRenameWindow::locationUnknownText()
{
    //: In the list of photos a failed rename couldn't put back, in place of where a photo is
    //: when that can't be told
    return tr("Location unknown");
}

QString BomRenameWindow::recoveryLine(const BomRename::Result::Left &left)
{
    QString line = QStringLiteral("%1 → %2").arg(
            QFileInfo(left.original).fileName(),
            left.now.isEmpty() ? locationUnknownText() : QFileInfo(left.now).fileName());
    if (!left.error.isEmpty())
        line += QStringLiteral(" (%1)").arg(left.error);
    return line;
}

void BomRenameWindow::clearFailure()
{
    failure.clear();
    recovery.clear();
}

void BomRenameWindow::readAgain()
{
    // The folder as it is now, every photo read again, the reason staying under the list. The
    // window stays open, even when the photo it was opened for is gone, so the reason is seen.
    listFolder();
    refresh();
}
