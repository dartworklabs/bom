#include "defaultapp.h"
#include "mainwindow.h"
#include "qvapplication.h"
#include "qvwin32functions.h"
#include "legacysettings.h"

#include <QCommandLineParser>
#include <QThreadPool>

int main(int argc, char *argv[])
{
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    QCoreApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
#endif
#ifdef QV_TEST_IDENTITY
    // A build for manual testing keeps its settings apart from the installed app's
    // (com.dartworklabs-test.Bom on macOS) and leaves qView's alone
    QCoreApplication::setOrganizationName("dartworklabs-test");
#else
    QCoreApplication::setOrganizationName("dartworklabs");
#endif
    QCoreApplication::setApplicationName("Bom");
    QCoreApplication::setApplicationVersion(QStringLiteral(QV_VERSION_STRING));
#ifndef QV_TEST_IDENTITY
    // Bring over the settings of qView, which this app was forked from, before anything reads them
    LegacySettings::importFromQView();
#endif
    QVApplication app(argc, argv);

    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(QObject::tr("file"), QObject::tr("The file to open."));
#if defined Q_OS_WIN && WIN32_LOADED && QT_VERSION < QT_VERSION_CHECK(6, 7, 2)
    // Workaround for unicode characters getting mangled in certain cases. To support unicode
    // arguments on Windows, QCoreApplication normally ignores argv and gets them from the Windows
    // API instead. But this only happens if it thinks argv hasn't been modified prior to being
    // passed into QCoreApplication's constructor. Certain characters like U+2033 (double prime) get
    // converted differently in argv versus the value Qt is comparing with (__argv). This makes Qt
    // incorrectly think the data was changed, and it skips fetching unicode arguments from the API.
    // https://bugreports.qt.io/browse/QTBUG-125380
    parser.process(QVWin32Functions::getCommandLineArgs());
#else
    parser.process(app);
#endif

    auto *window = QVApplication::newWindow();
    if (!parser.positionalArguments().isEmpty())
        QVApplication::openFile(window, parser.positionalArguments().constFirst(), true);
    // Whether Bom opens photos, asked in the background once the first window is up, so Settings
    // opens knowing
    DefaultAppController::checkAfterFirstPaint(window);

    const int ret = QApplication::exec();
    // Background tasks create QPixmaps; they must finish while the application object still exists.
    QThreadPool::globalInstance()->waitForDone();
    return ret;
}
