#include "ui/MainWindow.h"

#include <QApplication>
#include <QDir>
#include <QIcon>
#include <QPalette>

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("cloverkit"));
    app.setApplicationDisplayName(QStringLiteral("CloverKit"));
    app.setOrganizationName(QStringLiteral("cloverkit"));
    app.setDesktopFileName(QStringLiteral("cloverkit"));
    app.setApplicationVersion(QStringLiteral("0.1.2"));

    // Inside an AppImage, expose bundled Breeze icon themes as fallback
    const QString appDir = qEnvironmentVariable("APPDIR");
    if (!appDir.isEmpty()) {
        QStringList searchPaths = QIcon::themeSearchPaths();
        const QString bundledIcons = QDir(appDir).filePath(QStringLiteral("usr/share/icons"));
        if (QDir(bundledIcons).exists() && !searchPaths.contains(bundledIcons)) {
            searchPaths.append(bundledIcons);
            QIcon::setThemeSearchPaths(searchPaths);
        }
        const bool isDark = app.palette().color(QPalette::Window).lightness() < 128;
        QIcon::setFallbackThemeName(isDark ? QStringLiteral("breeze-dark") : QStringLiteral("breeze"));
    }

    app.setWindowIcon(QIcon::fromTheme(QStringLiteral("cloverkit"),
                                       QIcon(QStringLiteral(":/icons/cloverkit.svg"))));

    hakchi::ui::MainWindow window;
    window.show();
    return app.exec();
}
