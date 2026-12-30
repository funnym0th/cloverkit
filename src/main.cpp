#include "ui/MainWindow.h"

#include <QApplication>
#include <QIcon>

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("cloverkit"));
    app.setApplicationDisplayName(QStringLiteral("CloverKit"));
    app.setOrganizationName(QStringLiteral("cloverkit"));
    app.setDesktopFileName(QStringLiteral("cloverkit"));
    app.setApplicationVersion(QStringLiteral("0.1.3"));
    app.setWindowIcon(QIcon::fromTheme(QStringLiteral("cloverkit"),
                                       QIcon(QStringLiteral(":/icons/cloverkit.svg"))));

    hakchi::ui::MainWindow window;
    window.startMonitoring();
    window.show();
    return app.exec();
}
