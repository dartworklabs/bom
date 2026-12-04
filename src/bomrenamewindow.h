#ifndef BOMRENAMEWINDOW_H
#define BOMRENAMEWINDOW_H

#include "bomeditcontrols.h"
#include "bomrename.h"

#include <QAtomicInt>

#include <functional>
#include <memory>

class BomCard;
class BomPopup;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
class QVBoxLayout;

// Rename… (spec §6.15, the owner's candidate A with B's thumbnails, 2026-12-03): this photo or
// the folder's photos renamed by a rule picked from a popup, with only that rule's fields, over a
// "now → new name" list with each photo's thumbnail. Names that would clash are marked and stop
// the rename. A sheet on the photo window on macOS, a window-modal dialog elsewhere; it deletes
// itself when closed.
class BomRenameWindow : public BomEdit::Window
{
    Q_OBJECT

public:
    // Does the renaming of changes after checking them and the photos the preview showed keeping
    // their names (unchanged): MainWindow's, which also follows the photo shown and offers Undo
    using Renamer = std::function<BomRename::Result(const QList<BomRename::Change> &changes,
                                                    const QList<BomRename::Change> &unchanged)>;
    // The photos in the folder as it is now, in the app's order: asked when the window opens
    // and whenever the list is made again after a rename that didn't happen
    using FolderLister = std::function<QStringList()>;

    // For the photo at path
    BomRenameWindow(QWidget *parent, const QString &path, FolderLister folder, Renamer renamer);
    ~BomRenameWindow() override;

    // This photo, or all in the folder (when there are others)
    bool isFolderScope() const { return folderScope; }
    void setFolderScope(bool folder);
    bool offersFolder() const;
    // The photo the window was opened for is gone (renamed or deleted by something else)
    bool isPhotoGone() const { return photoGone; }

    void choosePreset(BomRename::Preset preset);
    const BomRename::Rule &rule() const { return currentRule; }

    // What the list shows now
    const BomRename::Preview &preview() const { return shown; }

    // A line of the list of photos a failed rename couldn't put back: "IMG_1.jpg → IMG_1 2.jpg
    // (reason)", or "Location unknown" where that can't be told
    static QString recoveryLine(const BomRename::Result::Left &left);
    static QString locationUnknownText();
    // Whether photos' dates (or which file each is) are still being read
    bool isReading() const { return readRunning; }

    void applyTheme() override;

#ifdef QV_TEST_IDENTITY
    // Builds for manual testing only: what the window shows after a rename that failed with
    // result, the way rename() shows it, with nothing renamed (BOM_TEST_RENAME_RESULT)
    void showFailureForTests(const BomRename::Result &result) { showFailure(result); }
#endif

protected:
    void showEvent(QShowEvent *event) override;

private:
    QList<BomRename::Photo> &scopePhotos();
    void refresh();
    // As high as what shows needs, the list shortened where the screen is short
    void fitHeight();
    // Reads, off the GUI thread, what the folder's photos still lack for the rule
    void startReading();
    void photosRead(const QList<BomRename::Photo> &photos, bool last);
    void rename();
    // Why a rename didn't happen, and where the photos it couldn't put back are, under the list
    void showFailure(const BomRename::Result &result);
    // The folder's photos as the lister says now, each to be read; the photo showing read at once
    void listFolder();
    // After a rename that didn't happen: everything read again
    void readAgain();
    // The rule or the scope changed: what went wrong last goes
    void clearFailure();
    void addNumber();

    QString folderName() const;
    QStringList dateStyleItems() const;

    Renamer renamer;
    FolderLister lister;
    BomRename::Photo photo;
    // Which file the photo is (its device and inode where the system tells them), from when the
    // window opened: another file that takes its name isn't it
    QVImageCore::FileVersion subject;
    bool photoGone = false;
    QList<BomRename::Photo> photoOnly;
    QList<BomRename::Photo> folderPhotos;
    QHash<QString, int> folderIndex;
    bool folderScope = false;
    BomRename::Rule currentRule;
    BomRename::Preview shown;
    // Why the last rename didn't happen, until the rule or the scope changes, and where the
    // photos it couldn't put back are ("IMG_1.jpg → IMG_1 2.jpg (reason)")
    QString failure;
    QStringList recovery;
    // The folder's other names, for either scope
    QStringList photoOthers;
    QStringList folderOthers;
    bool photoOthersListed = false;
    bool folderOthersListed = false;

    bool readRunning = false;
    std::shared_ptr<QAtomicInt> cancelled;
    // Counts the times the photos were read again, so an older read's results are dropped
    int readGeneration = 0;

    QLabel *title = nullptr;
    QLabel *subtitle = nullptr;
    BomEdit::Segmented *scope = nullptr;
    QWidget *scopeBox = nullptr;
    BomPopup *presetBox = nullptr;
    BomEdit::TextField *words = nullptr;
    QWidget *wordsRow = nullptr;
    BomPopup *dateBox = nullptr;
    QWidget *dateRow = nullptr;
    QSpinBox *startBox = nullptr;
    QWidget *startRow = nullptr;
    BomPopup *digitsBox = nullptr;
    QWidget *digitsRow = nullptr;
    BomPopup *separatorBox = nullptr;
    QWidget *separatorRow = nullptr;
    BomCard *ruleCard = nullptr;
    QLabel *countLabel = nullptr;
    BomEdit::PreviewList *list = nullptr;
    BomCard *listCard = nullptr;
    QWidget *problemLine = nullptr;
    QLabel *problemLabel = nullptr;
    QPushButton *fixButton = nullptr;
    // The fix's column: its top margin sets it level with the words' first line
    QVBoxLayout *fixColumn = nullptr;
    QWidget *recoveryBox = nullptr;
    QPlainTextEdit *recoveryText = nullptr;
    QPushButton *copyButton = nullptr;
    QLabel *notesLabel = nullptr;
    QPushButton *cancelButton = nullptr;
    QPushButton *mainButton = nullptr;
};

#endif // BOMRENAMEWINDOW_H
