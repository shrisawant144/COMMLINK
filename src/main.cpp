#include "commlink/ui/mainwindow.h"
#include "startupenvironment.h"
#include <QApplication>
#include <QCommandLineParser>

int main(int argc, char* argv[]) {
#ifdef Q_OS_ANDROID
    qputenv("ANDROID_OPENSSL_SUFFIX", "_3");
#endif
    StartupEnvironment::prepareDesktopEnvironment();

    // Enable High DPI scaling for better display on 4K/5K monitors
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    QApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
    QApplication::setAttribute(Qt::AA_UseHighDpiPixmaps);
#endif
    
    QApplication app(argc, argv);
    
    // Set application metadata for better system integration
    QApplication::setApplicationName("CommLink");
    QApplication::setApplicationVersion("1.0.0");
    QApplication::setOrganizationName("CommLink");
    QApplication::setOrganizationDomain("commlink.app");
    
    QCommandLineParser parser;
    parser.setApplicationDescription("CommLink - Network Communication Tool");
    parser.addHelpOption();
    parser.addVersionOption();
    parser.process(app);

    MainWindow mainWindow;
    mainWindow.show();
    return QApplication::exec();
}
