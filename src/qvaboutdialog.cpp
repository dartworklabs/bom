#include "qvaboutdialog.h"
#include "ui_qvaboutdialog.h"

#include "qvapplication.h"
#include "updatechecker.h"

#include <QJsonDocument>

QVAboutDialog::QVAboutDialog(const QVersionNumber &givenLatestVersion, QWidget *parent)
    : QDialog(parent), ui(new Ui::QVAboutDialog)
{
    ui->setupUi(this);

    latestVersion = givenLatestVersion;

    setAttribute(Qt::WA_DeleteOnClose);
    setWindowFlags(windowFlags() & (~Qt::WindowContextHelpButtonHint | Qt::CustomizeWindowHint));

    // Application modal on mac, window modal everywhere else
#ifdef Q_OS_MACOS
    setWindowModality(Qt::ApplicationModal);
#else
    setWindowModality(Qt::WindowModal);
#endif

    // add fonts
    qvApp->ensureFontLoaded(":/fonts/Lato-Light.ttf");
    qvApp->ensureFontLoaded(":/fonts/Lato-Regular.ttf");

    int modifier = 0;
    // set main title font
#ifdef Q_OS_MACOS
    const QFont font1 = QFont("Lato", 96, QFont::Light);
    modifier = 4;
#else
    const QFont font1 = QFont("Lato", 72, QFont::Light);
#endif
    ui->logoLabel->setFont(font1);

    // set subtitle font & text
    QFont font2 = QFont("Lato", 18 + modifier);
    font2.setStyleName("Regular");
    QString subtitleText = tr("version %1").arg(QStringLiteral(QV_VERSION_STRING));
    // If this is a nightly build, display the build number
#ifdef NIGHTLY
    subtitleText = tr("Nightly %1").arg(QT_STRINGIFY(NIGHTLY));
#endif
    ui->subtitleLabel->setFont(font2);
    ui->subtitleLabel->setText(subtitleText);

    // set update font & text
    QFont font3 = QFont("Lato", 10 + modifier);
    font3.setStyleName("Regular");
    ui->updateLabel->setFont(font3);
    ui->updateLabel->setTextInteractionFlags(Qt::TextBrowserInteraction);
    ui->updateLabel->setOpenExternalLinks(true);

    // set infolabel2 font, text, and properties
    QFont font4 = QFont("Lato", 8 + modifier);
    font4.setStyleName("Regular");
    // %4 is the GitHub repository this build's source is published in
    const QString labelText2 =
            tr("Built with Qt %1 (%2)<br>"
               R"(Source code available under GPLv3 on <a style="color: #03A9F4; text-decoration:none;" href="https://github.com/%4">GitHub</a><br>)"
               "Copyright © %3 jurplel and qView contributors")
                    .arg(QT_VERSION_STR, QSysInfo::buildCpuArchitecture(), "2018-2025",
                         QV_GITHUB_REPO)
            + "<br>"
            + tr(R"(A fork of <a style="color: #03A9F4; text-decoration:none;" href="https://github.com/jurplel/qView">qView</a>, maintained by dartworklabs)");

    ui->infoLabel2->setFont(font4);
    ui->infoLabel2->setText(labelText2);

    ui->infoLabel2->setTextInteractionFlags(Qt::TextBrowserInteraction);
    ui->infoLabel2->setOpenExternalLinks(true);

#ifndef QV_DISABLE_ONLINE_VERSION_CHECK
    if (latestVersion == UpdateChecker::errorVersion()) {
        qvApp->checkUpdates(false);
        latestVersion = QVersionNumber();
    }
#endif // QV_DISABLE_ONLINE_VERSION_CHECK

    updateText();
}

QVAboutDialog::~QVAboutDialog()
{
    delete ui;
}

void QVAboutDialog::updateText()
{
#ifndef QV_DISABLE_ONLINE_VERSION_CHECK
    QString updateText = tr("Checking for updates...");
    if (UpdateChecker::isNewerThanCurrent(latestVersion)) {
        //: %1 is a version number e.g. "4.0 update available"
        updateText = tr("%1 update available").arg(latestVersion.toString());
    } else if (!latestVersion.isNull() && latestVersion != UpdateChecker::errorVersion()) {
        updateText = tr("No updates available");
    } else if (latestVersion == UpdateChecker::errorVersion()) {
        updateText = tr("Error checking for updates");
    }
    updateText += +"<br>";
#else
    QString updateText = "";
#endif // QV_DISABLE_ONLINE_VERSION_CHECK
    ui->updateLabel->setText(
            updateText
            + R"(<a style="color: #03A9F4; text-decoration:none;" href="https://github.com/)" QV_GITHUB_REPO
              R"(">github.com/)" QV_GITHUB_REPO "</a>");
}

QVersionNumber QVAboutDialog::getLatestVersion() const
{
    return latestVersion;
}

void QVAboutDialog::setLatestVersion(const QVersionNumber &value)
{
    latestVersion = value;
    updateText();
}
