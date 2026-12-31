#include "ui/MainWindow.h"
#include "core/TargetConsole.h"
#include "games/CartDatabase.h"
#include "games/CoreRegistry.h"
#include "games/FolderStructure.h"
#include "tasks/BackupTasks.h"
#include "tasks/ConsoleToolsTasks.h"
#include "tasks/KernelTasks.h"
#include "tasks/ModTasks.h"
#include "tasks/SyncTasks.h"
#include "tasks/UsbExport.h"
#include "tasks/UsbImport.h"
#include "ui/AboutDialog.h"
#include "ui/ControllerBridgeDialog.h"
#include "ui/DesktopNotify.h"
#include "ui/FolderManagerDialog.h"
#include "ui/LinuxSetupDialog.h"
#include "ui/ConsoleNetwork.h"
#include "ui/ModHubDialog.h"
#include "ui/SaveStateDialog.h"
#include "ui/ScreenshotDialog.h"
#include "ui/WaitingConsoleDialog.h"

#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QEventLoop>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLocale>
#include <QMenuBar>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPainter>
#include <QPointer>
#include <QProcess>
#include <QScopedValueRollback>
#include <QScrollArea>
#include <QSettings>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStyle>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidget>
#include <stdexcept>

namespace hakchi::ui {

namespace {
QString formatBytes(int64_t bytes) {
    if (bytes < 0) return QStringLiteral("—");
    return QLocale::system().formattedDataSize(bytes, 1, QLocale::DataSizeTraditionalFormat);
}

QString formatTransferBytes(qint64 bytes) {
    if (bytes < 0) return QStringLiteral("—");
    const int precision = (bytes >= 1024 * 1024) ? 2 : 1;
    return QLocale::system().formattedDataSize(bytes, precision, QLocale::DataSizeTraditionalFormat);
}

QFrame* makeSeparator(QWidget* parent) {
    auto* line = new QFrame(parent);
    line->setFrameShape(QFrame::HLine);
    line->setFrameShadow(QFrame::Sunken);
    return line;
}

QPixmap makeStatusDot(const QColor& color, qreal dpr) {
    const int logicalSize = 10;
    QPixmap pm(qRound(logicalSize * dpr), qRound(logicalSize * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(QPen(color.darker(130), 1.0));
    p.setBrush(color);
    p.drawEllipse(QRectF(1.0, 1.0, logicalSize - 2.0, logicalSize - 2.0));
    return pm;
}
} // namespace

MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent),
      manager_(new core::HakchiManager(this)),
      taskRunner_(new core::TaskRunner(this)),
      settings_(AppSettings::load()) {
    library_ = new games::GameLibrary(games::LibraryRole::PcLibrary, QString(), this);
    library_->setConsoleType(settings_.targetConsole);
    library_->setCoverOptions({settings_.compressBoxArtPngs, settings_.centerBoxArtThumbnails});
    library_->setAutoPatchOnImport(settings_.autoPatchOnImport);
    setWindowTitle(QStringLiteral("CloverKit"));
    setWindowIcon(QIcon::fromTheme(QStringLiteral("cloverkit"),
                                   QIcon(QStringLiteral(":/icons/cloverkit.svg"))));
    resize(1140, 720);

    library_->reload();

    setupActions();
    setupMenus();
    setupToolBar();
    setupCentralUi();
    setupLogDock();
    setupStatusBar();

    connect(manager_, &core::HakchiManager::consoleInfoUpdated, this, &MainWindow::onConsoleInfoUpdated);
    connect(library_, &games::GameLibrary::logMessage, this, &MainWindow::onLogMessage);
    connect(manager_, &core::HakchiManager::logMessage, this, &MainWindow::onLogMessage);
    connect(taskRunner_, &core::TaskRunner::logMessage, this, &MainWindow::onLogMessage);
    connect(taskRunner_, &core::TaskRunner::started, this, &MainWindow::onTaskStarted);
    connect(taskRunner_, &core::TaskRunner::statusChanged, this, &MainWindow::onTaskStatusChanged);
    connect(taskRunner_, &core::TaskRunner::progressChanged, this, &MainWindow::onTaskProgressChanged);
    connect(taskRunner_, &core::TaskRunner::finished, this, &MainWindow::onTaskFinished);

    onConsoleInfoUpdated(manager_->info());

    if (library_->isDeletionStateBusy() || library_->isDeletionStateDamaged()) {
        QTimer::singleShot(0, this, [this]() { promptDamagedDeletionState(false); });
    }
}

void MainWindow::startMonitoring() {
    auto& usb = network::ConsoleNetwork::instance();
    connect(&usb, &network::ConsoleNetwork::logMessage, this, &MainWindow::onLogMessage, Qt::UniqueConnection);
    usb.start();
    manager_->startMonitoring();
}

MainWindow::~MainWindow() {
    if (taskRunner_) {
        taskRunner_->disconnect(this);
        taskRunner_->cancel();
        taskRunner_->wait();
    }
    if (manager_) {
        manager_->disconnect(this);
        manager_->stopMonitoring();
    }
}

void MainWindow::setupActions() {
    addGamesAction_ = new QAction(QIcon::fromTheme(QStringLiteral("list-add-symbolic"),
                                                   QIcon::fromTheme(QStringLiteral("list-add"))),
                                  QStringLiteral("Add More &Games..."), this);
    addGamesAction_->setShortcut(QKeySequence::Open);
    connect(addGamesAction_, &QAction::triggered, this, &MainWindow::onAddGamesClicked);

    addCustomAppAction_ = new QAction(QIcon::fromTheme(QStringLiteral("document-new-symbolic"),
                                                       QIcon::fromTheme(QStringLiteral("list-add"))),
                                      QStringLiteral("Add &Custom App..."), this);
    connect(addCustomAppAction_, &QAction::triggered, this, &MainWindow::onAddCustomAppClicked);

    syncGamesAction_ = new QAction(QIcon::fromTheme(QStringLiteral("folder-sync-symbolic"),
                                                    QIcon::fromTheme(QStringLiteral("view-refresh"))),
                                   QStringLiteral("S&ynchronize"), this);
    syncGamesAction_->setToolTip(QStringLiteral("Synchronize games to console"));
    connect(syncGamesAction_, &QAction::triggered, this, &MainWindow::onSyncGamesClicked);

    importUsbGamesAction_ = new QAction(QIcon::fromTheme(QStringLiteral("document-import")),
                                        QStringLiteral("&Import Games from USB..."), this);
    connect(importUsbGamesAction_, &QAction::triggered, this, &MainWindow::onImportUsbGamesClicked);

    exportGamesAction_ = new QAction(QIcon::fromTheme(QStringLiteral("document-export-symbolic"),
                                                      QIcon::fromTheme(QStringLiteral("document-export"))),
                                     QStringLiteral("E&xport to USB..."), this);
    connect(exportGamesAction_, &QAction::triggered, this, &MainWindow::onExportGamesClicked);

    quitAction_ = new QAction(QIcon::fromTheme(QStringLiteral("application-exit-symbolic"),
                                               QIcon::fromTheme(QStringLiteral("application-exit"))),
                              QStringLiteral("&Quit"), this);
    quitAction_->setShortcut(QKeySequence::Quit);
    connect(quitAction_, &QAction::triggered, this, &QWidget::close);

    refreshAction_ = new QAction(QIcon::fromTheme(QStringLiteral("view-refresh-symbolic"),
                                                  QIcon::fromTheme(QStringLiteral("view-refresh"))),
                                 QStringLiteral("&Refresh"), this);
    refreshAction_->setShortcut(QKeySequence::Refresh);
    connect(refreshAction_, &QAction::triggered, this, &MainWindow::onRefreshClicked);

    installKernelAction_ = new QAction(QIcon::fromTheme(QStringLiteral("download-symbolic"),
                                                        QIcon::fromTheme(QStringLiteral("download"))),
                                       QStringLiteral("&Install / Repair"), this);
    connect(installKernelAction_, &QAction::triggered, this, &MainWindow::onInstallKernelClicked);

    resetKernelAction_ = new QAction(QIcon::fromTheme(QStringLiteral("edit-undo-symbolic"),
                                                      QIcon::fromTheme(QStringLiteral("view-refresh"))),
                                     QStringLiteral("&Reset"), this);
    connect(resetKernelAction_, &QAction::triggered, this, &MainWindow::onResetKernelClicked);

    uninstallKernelAction_ = new QAction(QIcon::fromTheme(QStringLiteral("edit-delete-symbolic"),
                                                          QIcon::fromTheme(QStringLiteral("edit-delete"))),
                                         QStringLiteral("&Uninstall..."), this);
    connect(uninstallKernelAction_, &QAction::triggered, this, &MainWindow::onUninstallKernelClicked);

    factoryResetAction_ = new QAction(QIcon::fromTheme(QStringLiteral("data-warning"),
                                                       QIcon::fromTheme(QStringLiteral("dialog-warning"))),
                                      QStringLiteral("&Factory Reset..."), this);
    connect(factoryResetAction_, &QAction::triggered, this, &MainWindow::onFactoryResetClicked);

    flashNormalUbootAction_ = new QAction(QStringLiteral("Flash U-Boot (&Normal Mode)"), this);
    connect(flashNormalUbootAction_, &QAction::triggered, this, &MainWindow::onFlashNormalUbootClicked);

    flashSdUbootAction_ = new QAction(QStringLiteral("Flash U-Boot (&SD Mode)"), this);
    connect(flashSdUbootAction_, &QAction::triggered, this, &MainWindow::onFlashSdUbootClicked);

    membootFelAction_ = new QAction(QIcon::fromTheme(QStringLiteral("system-reboot-symbolic"),
                                                     QIcon::fromTheme(QStringLiteral("system-reboot"))),
                                    QStringLiteral("Boot &Recovery Kernel from RAM"), this);
    connect(membootFelAction_, &QAction::triggered, this, &MainWindow::onMembootFelClicked);

    dumpKernelAction_ = new QAction(QIcon::fromTheme(QStringLiteral("drive-harddisk-symbolic")),
                                    QStringLiteral("Dump &Original Kernel..."), this);
    connect(dumpKernelAction_, &QAction::triggered, this, &MainWindow::onDumpStockKernelClicked);

    saveStateManagerAction_ = new QAction(QIcon::fromTheme(QStringLiteral("document-save-as-symbolic"),
                                                           QIcon::fromTheme(QStringLiteral("document-save"))),
                                          QStringLiteral("&Save-State Manager..."), this);
    connect(saveStateManagerAction_, &QAction::triggered, this, &MainWindow::onOpenSaveStateManagerClicked);

    folderManagerAction_ = new QAction(QIcon::fromTheme(QStringLiteral("folder-symbolic"),
                                                        QIcon::fromTheme(QStringLiteral("folder"))),
                                       QStringLiteral("Custom &Folder Manager..."), this);
    connect(folderManagerAction_, &QAction::triggered, this, &MainWindow::onOpenFolderManagerClicked);

    screenshotAction_ = new QAction(QIcon::fromTheme(QStringLiteral("camera-photo-symbolic"),
                                                     QIcon::fromTheme(QStringLiteral("camera-photo"))),
                                    QStringLiteral("Take &Screenshot..."), this);
    connect(screenshotAction_, &QAction::triggered, this, &MainWindow::onTakeScreenshotClicked);

    controllerBridgeAction_ = new QAction(QIcon::fromTheme(QStringLiteral("input-gamepad-symbolic"),
                                                           QIcon::fromTheme(QStringLiteral("input-gamepad"))),
                                          QStringLiteral("Controller &Bridge..."), this);
    connect(controllerBridgeAction_, &QAction::triggered, this, &MainWindow::onOpenControllerBridgeClicked);

    openShellAction_ = new QAction(QIcon::fromTheme(QStringLiteral("utilities-terminal-symbolic"),
                                                    QIcon::fromTheme(QStringLiteral("utilities-terminal"))),
                                   QStringLiteral("Open Console &Shell"), this);
    connect(openShellAction_, &QAction::triggered, this, &MainWindow::onOpenConsoleShellClicked);

    openFilesAction_ = new QAction(QIcon::fromTheme(QStringLiteral("folder-open-symbolic"),
                                                    QIcon::fromTheme(QStringLiteral("folder-open"))),
                                   QStringLiteral("Open Console &Files (SFTP)"), this);
    connect(openFilesAction_, &QAction::triggered, this, &MainWindow::onOpenConsoleFilesClicked);

    changeSplashAction_ = new QAction(QStringLiteral("&Change Boot Splash..."), this);
    connect(changeSplashAction_, &QAction::triggered, this, &MainWindow::onChangeBootSplashClicked);

    saveSplashAction_ = new QAction(QStringLiteral("&Save Current Boot Splash..."), this);
    connect(saveSplashAction_, &QAction::triggered, this, &MainWindow::onSaveBootSplashClicked);

    disableSplashAction_ = new QAction(QStringLiteral("&Disable Boot Splash"), this);
    connect(disableSplashAction_, &QAction::triggered, this, &MainWindow::onDisableBootSplashClicked);

    resetSplashAction_ = new QAction(QStringLiteral("&Reset Default Boot Splash"), this);
    connect(resetSplashAction_, &QAction::triggered, this, &MainWindow::onResetBootSplashClicked);

    flashUserAction_ = new QAction(QIcon::fromTheme(QStringLiteral("document-revert-symbolic"),
                                                    QIcon::fromTheme(QStringLiteral("drive-harddisk-symbolic"))),
                                   QStringLiteral("Flash / Restore &User Data Partition..."), this);
    connect(flashUserAction_, &QAction::triggered, this, &MainWindow::onFlashUserPartitionClicked);

    flashKernelAction_ = new QAction(QIcon::fromTheme(QStringLiteral("drive-harddisk-symbolic")),
                                     QStringLiteral("Flash &Kernel Image..."), this);
    connect(flashKernelAction_, &QAction::triggered, this, &MainWindow::onFlashKernelImageClicked);

    dumpSystemAction_ = new QAction(QIcon::fromTheme(QStringLiteral("drive-harddisk-symbolic")),
                                    QStringLiteral("Dump &System Partition (.hsqs)..."), this);
    connect(dumpSystemAction_, &QAction::triggered, this, &MainWindow::onDumpSystemPartitionClicked);

    flashSystemAction_ = new QAction(QIcon::fromTheme(QStringLiteral("drive-harddisk-symbolic")),
                                     QStringLiteral("Flash S&ystem Partition (.hsqs)..."), this);
    connect(flashSystemAction_, &QAction::triggered, this, &MainWindow::onFlashSystemPartitionClicked);

    formatUserDataAction_ = new QAction(QIcon::fromTheme(QStringLiteral("data-warning"),
                                                         QIcon::fromTheme(QStringLiteral("dialog-warning"))),
                                        QStringLiteral("Format User &Data Partition..."), this);
    connect(formatUserDataAction_, &QAction::triggered, this, &MainWindow::onFormatUserDataClicked);

    rebootConsoleAction_ = new QAction(QIcon::fromTheme(QStringLiteral("system-reboot-symbolic"),
                                                        QIcon::fromTheme(QStringLiteral("system-reboot"))),
                                       QStringLiteral("&Reboot Console"), this);
    connect(rebootConsoleAction_, &QAction::triggered, this, &MainWindow::onRebootConsoleClicked);

    saveDmesgAction_ = new QAction(QIcon::fromTheme(QStringLiteral("view-list-text-symbolic"),
                                                    QIcon::fromTheme(QStringLiteral("view-list-text"))),
                                   QStringLiteral("Save Console Kernel &Log (dmesg)..."), this);
    connect(saveDmesgAction_, &QAction::triggered, this, &MainWindow::onSaveKernelLogClicked);

    switchFirmwareAction_ = new QAction(QIcon::fromTheme(QStringLiteral("drive-multipartition-symbolic"),
                                                         QIcon::fromTheme(QStringLiteral("drive-multipartition"))),
                                        QStringLiteral("Switch Running &Firmware..."), this);
    connect(switchFirmwareAction_, &QAction::triggered, this, &MainWindow::onSwitchFirmwareClicked);

    techInfoAction_ = new QAction(QIcon::fromTheme(QStringLiteral("help-about-symbolic"),
                                                   QIcon::fromTheme(QStringLiteral("help-about"))),
                                  QStringLiteral("Technical &Information..."), this);
    connect(techInfoAction_, &QAction::triggered, this, &MainWindow::onTechnicalInfoClicked);

    fetchMissingArtAction_ = new QAction(QIcon::fromTheme(QStringLiteral("folder-pictures-symbolic"),
                                                          QIcon::fromTheme(QStringLiteral("folder-pictures"))),
                                         QStringLiteral("Fetch Missing &Box Art"), this);
    connect(fetchMissingArtAction_, &QAction::triggered, this, &MainWindow::onFetchMissingArtClicked);

    dumpUserAction_ = new QAction(QIcon::fromTheme(QStringLiteral("archive-extract-symbolic")),
                                  QStringLiteral("Dump &User Data Partition..."), this);
    connect(dumpUserAction_, &QAction::triggered, this, &MainWindow::onDumpUserPartitionClicked);

    dumpNandAction_ = new QAction(QIcon::fromTheme(QStringLiteral("drive-harddisk-symbolic")),
                                  QStringLiteral("Dump the Whole &NAND Flash..."), this);
    connect(dumpNandAction_, &QAction::triggered, this, &MainWindow::onDumpFullNandClicked);

    checkKernelUpdateAction_ = new QAction(QIcon::fromTheme(QStringLiteral("view-refresh-symbolic"),
                                                            QIcon::fromTheme(QStringLiteral("download-symbolic"))),
                                           QStringLiteral("&Check for Kernel Package Updates"), this);
    connect(checkKernelUpdateAction_, &QAction::triggered, this, &MainWindow::onCheckKernelUpdatesClicked);

    modHubAction_ = new QAction(QIcon::fromTheme(QStringLiteral("extension-symbolic")),
                                QStringLiteral("KMFD &Mod Hub..."), this);
    connect(modHubAction_, &QAction::triggered, this, &MainWindow::onOpenModHubClicked);

    settingsAction_ = new QAction(QIcon::fromTheme(QStringLiteral("configure-symbolic"),
                                                   QIcon::fromTheme(QStringLiteral("configure"))),
                                  QStringLiteral("&Configure CloverKit..."), this);
    settingsAction_->setShortcut(QKeySequence::Preferences);
    connect(settingsAction_, &QAction::triggered, this, &MainWindow::onOpenSettings);

    settingsToolbarAction_ = new QAction(QIcon::fromTheme(QStringLiteral("configure-symbolic"),
                                                         QIcon::fromTheme(QStringLiteral("configure"))),
                                         QStringLiteral("Settings"), this);
    settingsToolbarAction_->setObjectName(QStringLiteral("settingsToolbarAction"));
    settingsToolbarAction_->setToolTip(QStringLiteral("Configure CloverKit"));
    connect(settingsToolbarAction_, &QAction::triggered, this, &MainWindow::onOpenSettings);

    linuxSetupAction_ = new QAction(QIcon::fromTheme(QStringLiteral("preferences-system-symbolic"),
                                                     QIcon::fromTheme(QStringLiteral("configure-symbolic"))),
                                    QStringLiteral("&Connection Troubleshooting"), this);
    connect(linuxSetupAction_, &QAction::triggered, this, &MainWindow::onOpenLinuxSetup);

    reportIssueAction_ = new QAction(QIcon::fromTheme(QStringLiteral("tools-report-bug-symbolic"),
                                                      QIcon::fromTheme(QStringLiteral("tools-report-bug"))),
                                     QStringLiteral("Report an &Issue..."), this);
    connect(reportIssueAction_, &QAction::triggered, this, []() {
        QDesktopServices::openUrl(QUrl(QStringLiteral("https://github.com/funnym0th/cloverkit/issues")));
    });

    aboutAction_ = new QAction(QIcon::fromTheme(QStringLiteral("help-about-symbolic"),
                                                QIcon::fromTheme(QStringLiteral("help-about"))),
                               QStringLiteral("&About CloverKit"), this);
    connect(aboutAction_, &QAction::triggered, this, &MainWindow::onAboutClicked);
}

void MainWindow::setupMenus() {
    auto registerMenuGroup = [](QMenu* menu, QVector<QMenu*>& menuList, QVector<QAction*>& actionList) {
        QVector<QMenu*> pending;
        pending.append(menu);
        while (!pending.isEmpty()) {
            QMenu* current = pending.takeLast();
            menuList.push_back(current);
            for (QAction* act : current->actions()) {
                if (act->isSeparator()) continue;
                if (QMenu* submenu = act->menu()) {
                    pending.append(submenu);
                } else {
                    actionList.push_back(act);
                }
            }
        }
    };

    auto* fileMenu = menuBar()->addMenu(QStringLiteral("&File"));
    fileMenu->addAction(addGamesAction_);
    fileMenu->addAction(addCustomAppAction_);
    fileMenu->addAction(syncGamesAction_);
    fileMenu->addAction(importUsbGamesAction_);
    fileMenu->addAction(exportGamesAction_);
    fileMenu->addSeparator();
    fileMenu->addAction(quitAction_);
    sshOnlineActions_ << syncGamesAction_;

    auto* kernelMenu = menuBar()->addMenu(QStringLiteral("&Kernel"));
    kernelMenu->addAction(installKernelAction_);
    kernelMenu->addAction(resetKernelAction_);
    kernelMenu->addAction(uninstallKernelAction_);
    kernelMenu->addSeparator();
    kernelMenu->addAction(checkKernelUpdateAction_);
    kernelMenu->addSeparator();
    auto* advancedMenu = kernelMenu->addMenu(QStringLiteral("&Advanced"));
    advancedMenu->addAction(membootFelAction_);
    advancedMenu->addAction(flashNormalUbootAction_);
    advancedMenu->addAction(flashSdUbootAction_);
    advancedMenu->addSeparator();
    advancedMenu->addAction(dumpKernelAction_);
    advancedMenu->addAction(dumpSystemAction_);
    advancedMenu->addAction(dumpUserAction_);
    advancedMenu->addAction(dumpNandAction_);
    advancedMenu->addSeparator();
    advancedMenu->addAction(flashKernelAction_);
    advancedMenu->addAction(flashSystemAction_);
    advancedMenu->addAction(flashUserAction_);
    advancedMenu->addSeparator();
    advancedMenu->addAction(formatUserDataAction_);
    advancedMenu->addAction(factoryResetAction_);
    sshAnyActions_ << flashNormalUbootAction_ << flashSdUbootAction_
                   << dumpKernelAction_ << dumpSystemAction_ << dumpUserAction_ << dumpNandAction_
                   << flashKernelAction_ << flashSystemAction_ << flashUserAction_
                   << formatUserDataAction_;

    auto* modulesMenu = menuBar()->addMenu(QStringLiteral("&Modules"));
    modulesMenu->addAction(modHubAction_);
    auto* installExtraModulesAction = modulesMenu->addAction(
        QIcon::fromTheme(QStringLiteral("list-add-symbolic")),
        QStringLiteral("&Install Extra Modules..."), this, &MainWindow::onInstallModsClicked);
    Q_UNUSED(installExtraModulesAction);
    registerMenuGroup(modulesMenu, sshAnyMenus_, sshAnyActions_);

    auto* viewMenu = menuBar()->addMenu(QStringLiteral("&View"));
    viewMenu->setObjectName(QStringLiteral("viewMenu"));
    viewMenu->addAction(refreshAction_);
    viewMenu->addSeparator();
    sshOnlineActions_ << refreshAction_;

    QSettings qs;
    const int savedOrigMode = qs.value(QStringLiteral("view/originalGamesMode"), 0).toInt();
    const int savedSortMode = qs.value(QStringLiteral("view/sortMode"), 0).toInt();

    auto* origMenu = viewMenu->addMenu(QStringLiteral("&Original Games"));
    auto* origGroup = new QActionGroup(this);
    origGroup->setExclusive(true);
    const QVector<QPair<QString, GamesPage::OriginalGamesMode>> origOptions = {
        {QStringLiteral("&Top"), GamesPage::OriginalGamesMode::Top},
        {QStringLiteral("&Bottom"), GamesPage::OriginalGamesMode::Bottom},
        {QStringLiteral("&Mixed"), GamesPage::OriginalGamesMode::Mixed},
        {QStringLiteral("&Hidden"), GamesPage::OriginalGamesMode::Hidden},
    };
    for (const auto& opt : origOptions) {
        auto* act = origMenu->addAction(opt.first);
        act->setCheckable(true);
        act->setChecked(static_cast<int>(opt.second) == savedOrigMode);
        origGroup->addAction(act);
        connect(act, &QAction::triggered, this, [this, mode = opt.second]() {
            QSettings s;
            s.setValue(QStringLiteral("view/originalGamesMode"), static_cast<int>(mode));
            if (gamesPage_) gamesPage_->setOriginalGamesMode(mode);
        });
    }
    registerMenuGroup(origMenu, sshOnlineMenus_, sshOnlineActions_);

    auto* sortMenu = viewMenu->addMenu(
        QIcon::fromTheme(QStringLiteral("view-sort-ascending-symbolic"),
                         QIcon::fromTheme(QStringLiteral("view-sort-ascending"))),
        QStringLiteral("&Sort By"));
    auto* sortGroup = new QActionGroup(this);
    sortGroup->setExclusive(true);
    const QVector<QPair<QString, GamesPage::GameSortMode>> sortOptions = {
        {QStringLiteral("&Name"), GamesPage::GameSortMode::Name},
        {QStringLiteral("&Core"), GamesPage::GameSortMode::Core},
        {QStringLiteral("&System"), GamesPage::GameSortMode::System},
        {QStringLiteral("&Region"), GamesPage::GameSortMode::Region},
    };
    for (const auto& opt : sortOptions) {
        auto* act = sortMenu->addAction(opt.first);
        act->setCheckable(true);
        act->setChecked(static_cast<int>(opt.second) == savedSortMode);
        sortGroup->addAction(act);
        connect(act, &QAction::triggered, this, [this, mode = opt.second]() {
            QSettings s;
            s.setValue(QStringLiteral("view/sortMode"), static_cast<int>(mode));
            if (gamesPage_) gamesPage_->setSortMode(mode);
        });
    }
    viewMenu->addSeparator();

    auto* toolsMenu = menuBar()->addMenu(QStringLiteral("&Tools"));
    toolsMenu->addAction(folderManagerAction_);
    toolsMenu->addAction(saveStateManagerAction_);
    toolsMenu->addAction(fetchMissingArtAction_);
    auto* importFromConsoleAct = toolsMenu->addAction(
        QIcon::fromTheme(QStringLiteral("download-symbolic"),
                         QIcon::fromTheme(QStringLiteral("download"))),
        QStringLiteral("&Import Games from Console"), this, &MainWindow::onImportFromConsoleClicked);
    toolsMenu->addSeparator();
    toolsMenu->addAction(screenshotAction_);
    toolsMenu->addAction(controllerBridgeAction_);
    toolsMenu->addAction(openShellAction_);
    toolsMenu->addAction(openFilesAction_);
    toolsMenu->addAction(saveDmesgAction_);
    toolsMenu->addAction(switchFirmwareAction_);
    toolsMenu->addAction(techInfoAction_);
    toolsMenu->addAction(rebootConsoleAction_);
    auto* splashMenu = toolsMenu->addMenu(QIcon::fromTheme(QStringLiteral("computer-symbolic"),
                                                           QIcon::fromTheme(QStringLiteral("computer"))),
                                          QStringLiteral("&Boot Splash"));
    splashMenu->addAction(changeSplashAction_);
    splashMenu->addAction(saveSplashAction_);
    splashMenu->addAction(disableSplashAction_);
    splashMenu->addAction(resetSplashAction_);
    registerMenuGroup(splashMenu, sshOnlineMenus_, sshOnlineActions_);
    toolsMenu->addSeparator();
    toolsMenu->addAction(linuxSetupAction_);
    toolsMenu->addSeparator();
    toolsMenu->addAction(settingsAction_);

    sshOnlineActions_ << saveStateManagerAction_
                      << importFromConsoleAct << screenshotAction_
                      << controllerBridgeAction_ << switchFirmwareAction_;
    sshAnyActions_ << openShellAction_ << openFilesAction_ << saveDmesgAction_
                   << techInfoAction_ << rebootConsoleAction_;

    auto* helpMenu = menuBar()->addMenu(QStringLiteral("&Help"));
    helpMenu->addAction(reportIssueAction_);
    helpMenu->addSeparator();
    helpMenu->addAction(aboutAction_);
}

void MainWindow::setupToolBar() {
    mainToolbar_ = addToolBar(QStringLiteral("Main Toolbar"));
    mainToolbar_->setObjectName(QStringLiteral("mainToolbar"));
    mainToolbar_->setMovable(false);
    mainToolbar_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);

    mainToolbar_->addAction(addGamesAction_);
    mainToolbar_->addAction(syncGamesAction_);
    mainToolbar_->addAction(exportGamesAction_);
    mainToolbar_->addSeparator();
    mainToolbar_->addAction(refreshAction_);

    auto* spacer = new QWidget(mainToolbar_);
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    mainToolbar_->addWidget(spacer);
}

void MainWindow::setupCentralUi() {
    auto* container = new QWidget(this);
    auto* rootLayout = new QVBoxLayout(container);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    tabs_ = new QTabWidget(container);
    tabs_->setDocumentMode(true);
    tabs_->setIconSize(QSize(16, 16));
    tabs_->addTab(createGamesPage(), QIcon::fromTheme(QStringLiteral("input-gamepad-symbolic")), QStringLiteral("Games"));
    tabs_->addTab(createConsolePage(), QIcon::fromTheme(QStringLiteral("computer-symbolic")), QStringLiteral("Console"));
    tabs_->addTab(createModsPage(), QIcon::fromTheme(QStringLiteral("extension-symbolic")), QStringLiteral("Mods"));
    tabs_->setCurrentIndex(0);

    rootLayout->addWidget(tabs_, 1);
    setCentralWidget(container);
}

QWidget* MainWindow::createConsolePage() {
    auto* scroll = new QScrollArea(this);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    auto* page = new QWidget(scroll);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(24, 20, 24, 20);
    layout->setSpacing(16);

    // Hero connection banner
    auto* headerRow = new QHBoxLayout();
    headerRow->setSpacing(14);
    statusIcon_ = new QLabel(page);
    statusIcon_->setFixedSize(40, 40);
    statusIcon_->setAlignment(Qt::AlignCenter);

    auto* headerText = new QVBoxLayout();
    headerText->setSpacing(2);
    statusHeading_ = new QLabel(QStringLiteral("No console connected"), page);
    QFont hf = statusHeading_->font();
    hf.setBold(true);
    hf.setPointSize(hf.pointSize() + 3);
    statusHeading_->setFont(hf);

    statusSubheading_ = new QLabel(
        QStringLiteral("Power on via USB, or hold Reset + Power for FEL mode."), page);
    statusSubheading_->setEnabled(false);

    headerText->addWidget(statusHeading_);
    headerText->addWidget(statusSubheading_);
    headerRow->addWidget(statusIcon_);
    headerRow->addLayout(headerText, 1);
    layout->addLayout(headerRow);
    layout->addWidget(makeSeparator(page));

    // Hardware details form
    auto* form = new QFormLayout();
    form->setHorizontalSpacing(20);
    form->setVerticalSpacing(8);
    form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);

    systemCodeValue_ = new QLabel(QStringLiteral("—"), page);
    uniqueIdValue_ = new QLabel(QStringLiteral("—"), page);
    uniqueIdValue_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    versionsValue_ = new QLabel(QStringLiteral("—"), page);

    auto* storageCol = new QVBoxLayout();
    storageCol->setSpacing(4);
    storageBar_ = new QProgressBar(page);
    storageBar_->setRange(0, 100);
    storageBar_->setValue(0);
    storageBar_->setMaximumWidth(360);
    storageDetail_ = new QLabel(QStringLiteral("—"), page);
    storageDetail_->setEnabled(false);
    storageCol->addWidget(storageBar_);
    storageCol->addWidget(storageDetail_);

    gamesSizeValue_ = new QLabel(QStringLiteral("—"), page);
    savesSizeValue_ = new QLabel(QStringLiteral("—"), page);

    form->addRow(QStringLiteral("System code:"), systemCodeValue_);
    form->addRow(QStringLiteral("Hardware ID:"), uniqueIdValue_);
    form->addRow(QStringLiteral("Firmware:"), versionsValue_);
    form->addRow(QStringLiteral("Storage:"), storageCol);
    form->addRow(QStringLiteral("Games:"), gamesSizeValue_);
    form->addRow(QStringLiteral("Save states:"), savesSizeValue_);
    layout->addLayout(form);

    layout->addStretch(1);
    scroll->setWidget(page);
    return scroll;
}

QWidget* MainWindow::createGamesPage() {
    gamesPage_ = new GamesPage(library_, this);
    {
        QSettings qs;
        gamesPage_->setOriginalGamesMode(
            static_cast<GamesPage::OriginalGamesMode>(qs.value(QStringLiteral("view/originalGamesMode"), 0).toInt()));
        gamesPage_->setSortMode(
            static_cast<GamesPage::GameSortMode>(qs.value(QStringLiteral("view/sortMode"), 0).toInt()));
        gamesPage_->setShowAllCores(settings_.showAllCores);
        gamesPage_->setAlwaysShowCommandLine(settings_.alwaysShowCommandLine);
    }
    connect(gamesPage_, &GamesPage::addGamesRequested, this, &MainWindow::onAddGamesClicked);
    connect(gamesPage_, &GamesPage::filesDropped, this, [this](const QStringList& paths) {
        importRomFiles(paths);
    });
    connect(gamesPage_, &GamesPage::fetchMissingArtRequested, this, &MainWindow::fetchMissingArtForCodes);
    connect(gamesPage_, &GamesPage::compressGamesRequested, this, &MainWindow::onCompressGamesRequested);
    connect(gamesPage_, &GamesPage::syncStateChanged, this, &MainWindow::updateSyncActionBadge);
    connect(gamesPage_, &GamesPage::logMessage, this, &MainWindow::onLogMessage);
    updateSyncActionBadge();
    return gamesPage_;
}

QWidget* MainWindow::createModsPage() {
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(24, 20, 24, 20);
    layout->setSpacing(10);

    modsHintLabel_ = new QLabel(QStringLiteral("Connect a console to view and manage modules."), page);
    modsHintLabel_->setEnabled(false);
    layout->addWidget(modsHintLabel_);

    modsList_ = new QListWidget(page);
    modsList_->setAlternatingRowColors(true);
    modsList_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    layout->addWidget(modsList_, 1);

    auto* modBtns = new QHBoxLayout();
    modHubBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("extension-symbolic")),
                                 QStringLiteral("Browse Mod Hub..."), page);
    connect(modHubBtn_, &QPushButton::clicked, this, &MainWindow::onOpenModHubClicked);

    installModBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("list-add-symbolic"),
                                                      QIcon::fromTheme(QStringLiteral("list-add"))),
                                     QStringLiteral("Install Module..."), page);
    uninstallModBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("edit-delete-symbolic"),
                                                        QIcon::fromTheme(QStringLiteral("edit-delete"))),
                                       QStringLiteral("Uninstall Selected"), page);
    uninstallModBtn_->setEnabled(false);

    connect(installModBtn_, &QPushButton::clicked, this, &MainWindow::onInstallModsClicked);
    connect(uninstallModBtn_, &QPushButton::clicked, this, &MainWindow::onUninstallModClicked);
    connect(modsList_, &QListWidget::itemSelectionChanged, this, [this]() {
        const auto st = manager_->info().state;
        const bool sshConnected = (st == core::ConnectionState::Online
                                   || st == core::ConnectionState::RecoveryMemboot);
        uninstallModBtn_->setEnabled(!taskRunner_->isRunning() && sshConnected
                                     && !modsList_->selectedItems().isEmpty());
    });

    modBtns->addWidget(modHubBtn_);
    modBtns->addWidget(installModBtn_);
    modBtns->addWidget(uninstallModBtn_);
    modBtns->addStretch(1);
    layout->addLayout(modBtns);

    return page;
}

void MainWindow::setupLogDock() {
    logDock_ = new QDockWidget(QStringLiteral("Activity Log"), this);
    logDock_->setObjectName(QStringLiteral("activityLogDock"));
    logDock_->setAllowedAreas(Qt::BottomDockWidgetArea);

    auto* dockBody = new QWidget(logDock_);
    auto* dockLayout = new QVBoxLayout(dockBody);
    dockLayout->setContentsMargins(6, 4, 6, 6);
    dockLayout->setSpacing(4);

    logView_ = new QPlainTextEdit(dockBody);
    logView_->setReadOnly(true);
    logView_->setMaximumBlockCount(2000);
    QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    logView_->setFont(mono);
    dockLayout->addWidget(logView_);

    logDock_->setWidget(dockBody);
    addDockWidget(Qt::BottomDockWidgetArea, logDock_);
    logDock_->hide(); // Hidden by default per KDE HIG; toggleable from View menu or toolbar

    toggleLogAction_ = logDock_->toggleViewAction();
    toggleLogAction_->setIcon(QIcon::fromTheme(QStringLiteral("utilities-terminal-symbolic"),
                                               QIcon::fromTheme(QStringLiteral("utilities-terminal"))));
    toggleLogAction_->setText(QStringLiteral("Activity &Log"));
    toggleLogAction_->setShortcut(QKeySequence(Qt::Key_F12));

    if (auto* viewMenu = menuBar()->findChild<QMenu*>(QStringLiteral("viewMenu"))) {
        viewMenu->addAction(toggleLogAction_);
    }
    if (mainToolbar_) {
        mainToolbar_->addAction(toggleLogAction_);
        mainToolbar_->addAction(settingsToolbarAction_);
    }
}

void MainWindow::setupStatusBar() {
    statusDotLabel_ = new QLabel(this);
    statusDotLabel_->setFixedSize(14, 14);
    statusDotLabel_->setAlignment(Qt::AlignCenter);
    statusDotLabel_->setPixmap(makeStatusDot(QColor(QStringLiteral("#da4453")), devicePixelRatioF()));

    statusTextLabel_ = new QLabel(this);
    connectionStatusText_ = QStringLiteral("Waiting for console");
    statusTextLabel_->setText(connectionStatusText_);

    taskProgressBar_ = new QProgressBar(this);
    taskProgressBar_->setFixedWidth(160);
    taskProgressBar_->setFixedHeight(14);
    taskProgressBar_->setTextVisible(false);

    taskCancelBtn_ = new QToolButton(this);
    taskCancelBtn_->setAutoRaise(true);
    taskCancelBtn_->setIcon(QIcon::fromTheme(QStringLiteral("process-stop-symbolic"),
                                             QIcon::fromTheme(QStringLiteral("process-stop"),
                                                              style()->standardIcon(QStyle::SP_BrowserStop))));
    taskCancelBtn_->setIconSize(QSize(14, 14));
    taskCancelBtn_->setToolTip(QStringLiteral("Cancel"));
    connect(taskCancelBtn_, &QToolButton::clicked, this, [this]() {
        if (!taskRunner_->isRunning() || confirmingCancel_ || currentTaskPolicy_ == TaskCancelPolicy::FirmwareWrite) {
            return;
        }
        if (currentTaskPolicy_ == TaskCancelPolicy::FileOperation) {
            QScopedValueRollback<bool> guard(confirmingCancel_, true);
            const QString warn = currentTaskCancelWarning_.isEmpty()
                ? QStringLiteral("Stopping now may leave the operation incomplete.")
                : currentTaskCancelWarning_;
            const auto reply = QMessageBox::question(
                this,
                QStringLiteral("Cancel Operation"),
                QStringLiteral("\"%1\" is currently in progress.\n\n%2\n\nAre you sure you want to cancel it?")
                    .arg(currentTaskTitle_, warn),
                QMessageBox::Yes | QMessageBox::No,
                QMessageBox::No);
            if (reply != QMessageBox::Yes || !taskRunner_->isRunning()) {
                return;
            }
        }
        taskCancelBtn_->setEnabled(false);
        statusTextLabel_->setText(QStringLiteral("Cancelling..."));
        taskRunner_->cancel();
    });

    statusBar()->addWidget(statusDotLabel_);
    statusBar()->addWidget(statusTextLabel_, 1);
    statusBar()->addPermanentWidget(taskProgressBar_);
    statusBar()->addPermanentWidget(taskCancelBtn_);

    taskProgressBar_->hide();
    taskCancelBtn_->hide();
}

void MainWindow::updateSyncActionBadge() {
    if (!syncGamesAction_) return;
    if (!gamesPage_ || !gamesPage_->isConsoleOnline() || !library_) {
        syncGamesAction_->setText(QStringLiteral("S&ynchronize"));
        syncGamesAction_->setToolTip(QStringLiteral("Synchronize games to console"));
        return;
    }

    const auto& remoteCodes = gamesPage_->remoteSyncedCodes();
    int toAdd = 0;
    int toUpdate = 0;
    int toRemove = 0;
    int pendingDeleteCount = 0;
    QSet<QString> libraryCustomCodes;
    for (const auto& g : library_->games()) {
        if (g.isOriginal) continue;
        libraryCustomCodes.insert(g.code);
        const bool onConsole = remoteCodes.contains(g.code);
        if (library_->isPendingDelete(g.code)) {
            if (onConsole) {
                ++toRemove;
                ++pendingDeleteCount;
            }
        } else if (g.selected && !onConsole) {
            ++toAdd;
        } else if (g.selected && onConsole && gamesPage_->isRemoteModified(g.code)) {
            ++toUpdate;
        } else if (!g.selected && onConsole) {
            ++toRemove;
        }
    }
    const int tombstonedOnConsoleCount = games::countTombstonedGamesOnConsole(
        remoteCodes, library_->tombstonedCodes(), libraryCustomCodes);
    toRemove += tombstonedOnConsoleCount;
    pendingDeleteCount += tombstonedOnConsoleCount;

    const int total = toAdd + toUpdate + toRemove;
    if (total > 0) {
        syncGamesAction_->setText(QStringLiteral("S&ynchronize (%1)").arg(total));
        QStringList parts;
        if (toAdd > 0) {
            parts << QStringLiteral("%1 to add").arg(toAdd);
        }
        if (toUpdate > 0) {
            parts << QStringLiteral("%1 to update").arg(toUpdate);
        }
        if (toRemove > 0) {
            if (pendingDeleteCount > 0 && pendingDeleteCount == toRemove) {
                parts << QStringLiteral("%1 to delete").arg(toRemove);
            } else if (pendingDeleteCount > 0) {
                parts << QStringLiteral("%1 to remove (%2 to delete)").arg(toRemove).arg(pendingDeleteCount);
            } else {
                parts << QStringLiteral("%1 to remove").arg(toRemove);
            }
        }
        syncGamesAction_->setToolTip(parts.join(QStringLiteral(", ")));
    } else {
        syncGamesAction_->setText(QStringLiteral("S&ynchronize"));
        syncGamesAction_->setToolTip(QStringLiteral("Synchronize games to console"));
    }
}

void MainWindow::updateActionStates() {
    const auto& info = manager_->info();
    const bool busy = taskRunner_->isRunning();
    const bool online = info.state == core::ConnectionState::Online
        && (info.detectedConsole == core::ConsoleType::Unknown || core::isTargetConsole(info.detectedConsole));
    const bool recovery = (info.state == core::ConnectionState::RecoveryMemboot);
    const bool sshConnected = (online || recovery);

    // Tier 1: Always enabled when idle (offline / FEL-capable / local tools)
    addGamesAction_->setEnabled(!busy);
    importUsbGamesAction_->setEnabled(!busy);
    exportGamesAction_->setEnabled(!busy);
    addCustomAppAction_->setEnabled(!busy);
    fetchMissingArtAction_->setEnabled(!busy);
    quitAction_->setEnabled(!busy);
    linuxSetupAction_->setEnabled(!busy);
    settingsAction_->setEnabled(!busy);
    folderManagerAction_->setEnabled(!busy);
    if (settingsToolbarAction_) {
        settingsToolbarAction_->setEnabled(!busy);
    }
    reportIssueAction_->setEnabled(!busy);
    aboutAction_->setEnabled(!busy);
    if (toggleLogAction_) {
        toggleLogAction_->setEnabled(true);
    }
    installKernelAction_->setEnabled(!busy);
    resetKernelAction_->setEnabled(!busy);
    uninstallKernelAction_->setEnabled(!busy);
    checkKernelUpdateAction_->setEnabled(!busy);
    membootFelAction_->setEnabled(!busy);
    factoryResetAction_->setEnabled(!busy);

    // Tier 2: SSH Recovery or Online
    for (QAction* act : sshAnyActions_) {
        act->setEnabled(!busy && sshConnected);
    }
    for (QMenu* menu : sshAnyMenus_) {
        menu->setEnabled(sshConnected);
        menu->menuAction()->setEnabled(sshConnected);
    }

    // Tier 3: Normal SSH Online only
    for (QAction* act : sshOnlineActions_) {
        act->setEnabled(!busy && online);
    }
    const core::ConsoleSession session{info.sshSessionId, info.detectedConsole};
    syncGamesAction_->setEnabled(!busy && session.matches(info, manager_->shell()->sessionId()));
    for (QMenu* menu : sshOnlineMenus_) {
        menu->setEnabled(online);
        menu->menuAction()->setEnabled(online);
    }

    if (gamesPage_) {
        gamesPage_->setBusy(busy);
    }
    if (modHubBtn_) {
        modHubBtn_->setEnabled(!busy && sshConnected);
    }
    if (installModBtn_) {
        installModBtn_->setEnabled(!busy && sshConnected);
    }
    if (uninstallModBtn_ && modsList_) {
        uninstallModBtn_->setEnabled(!busy && sshConnected && !modsList_->selectedItems().isEmpty());
    }
}

void MainWindow::closeEvent(QCloseEvent* event) {
    if (!taskRunner_->isRunning()) {
        event->accept();
        return;
    }
    if (closingAfterCancel_ || confirmingCancel_) {
        event->ignore();
        return;
    }

    if (currentTaskPolicy_ == TaskCancelPolicy::FirmwareWrite) {
        event->ignore();
        QScopedValueRollback<bool> guard(confirmingCancel_, true);
        QMessageBox::warning(
            this,
            QStringLiteral("Firmware Operation in Progress"),
            QStringLiteral("\"%1\" is currently writing to or rebooting the console.\n\n"
                           "Closing CloverKit now could leave the console unable to boot normally until recovered via FEL mode. "
                           "Please wait for the operation to finish.")
                .arg(currentTaskTitle_),
            QMessageBox::Ok);
        return;
    }

    if (currentTaskPolicy_ == TaskCancelPolicy::FileOperation || !currentTaskCancelWarning_.isEmpty()) {
        QScopedValueRollback<bool> guard(confirmingCancel_, true);
        const QString warn = currentTaskCancelWarning_.isEmpty()
            ? QStringLiteral("Stopping now may leave the operation incomplete.")
            : currentTaskCancelWarning_;
        const auto reply = QMessageBox::question(
            this,
            QStringLiteral("Operation in Progress"),
            QStringLiteral("\"%1\" is currently in progress.\n\n%2\n\nCancel this operation and exit CloverKit?")
                .arg(currentTaskTitle_, warn),
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No);
        if (reply != QMessageBox::Yes) {
            event->ignore();
            return;
        }
        if (!taskRunner_->isRunning()) {
            event->accept();
            return;
        }
    }

    closingAfterCancel_ = true;
    taskCancelBtn_->setEnabled(false);
    statusTextLabel_->setText(QStringLiteral("Cancelling..."));
    taskRunner_->cancel();
    event->ignore();
}

void MainWindow::runAsyncTask(const QString& title,
                              core::TaskRunner::WorkFunc work,
                              TaskCancelPolicy policy,
                              QString cancelWarning) {
    if (taskRunner_->isRunning()) {
        QMessageBox::information(this, QStringLiteral("Operation in Progress"),
                                 QStringLiteral("Please wait for the current operation to finish."));
        return;
    }
    currentTaskPolicy_ = policy;
    currentTaskTitle_ = title;
    currentTaskCancelWarning_ = std::move(cancelWarning);
    taskRunner_->start(title, std::move(work));
}

void MainWindow::onTaskStarted(const QString& title) {
    pendingUsbExport_.reset();
    currentTaskStatus_ = title;
    statusTextLabel_->setText(title);
    taskProgressBar_->setRange(0, 0);
    taskProgressBar_->setValue(0);
    taskCancelBtn_->setEnabled(currentTaskPolicy_ != TaskCancelPolicy::FirmwareWrite);

    taskProgressBar_->show();
    taskCancelBtn_->setVisible(currentTaskPolicy_ != TaskCancelPolicy::FirmwareWrite);
    updateActionStates();
    updateStatusDot();
}

void MainWindow::onTaskStatusChanged(const QString& status) {
    currentTaskStatus_ = status;
    statusTextLabel_->setText(status);
}

void MainWindow::onTaskProgressChanged(qint64 current, qint64 total) {
    if (total > 0) {
        taskProgressBar_->setRange(0, 1000);
        int val = static_cast<int>(std::min<qint64>(1000, (current * 1000) / total));
        taskProgressBar_->setValue(val);
        statusTextLabel_->setText(
            QStringLiteral("%1 (%2 / %3)")
                .arg(currentTaskStatus_, formatTransferBytes(current), formatTransferBytes(total)));
    } else {
        taskProgressBar_->setRange(0, 0);
        if (current > 0) {
            statusTextLabel_->setText(
                QStringLiteral("%1 (%2)").arg(currentTaskStatus_, formatTransferBytes(current)));
        } else {
            statusTextLabel_->setText(currentTaskStatus_);
        }
    }
}

void MainWindow::onTaskFinished(bool success, const QString& summary, quint64 taskId) {
    // A worker can finish before the GUI processes its completion. Never
    // consume a newer task's preview or reset its progress controls.
    if (taskId != taskRunner_->currentTaskId()) return;
    auto preview = std::move(pendingUsbExport_);
    taskProgressBar_->hide();
    taskCancelBtn_->hide();
    updateActionStates();
    updateStatusDot();

    if (closingAfterCancel_) {
        closingAfterCancel_ = false;
        pendingRomFiles_.clear();
        needsInitialSyncRefresh_ = false;
        pendingKernelPrompt_.reset();
        pendingManualKernelCheck_.reset();
        pendingConsoleImportPrompt_.reset();
        pendingRemoteConfigSync_.reset();
        pendingKernelFlashIsReset_.reset();
        QTimer::singleShot(0, this, &QWidget::close);
        return;
    }

    statusTextLabel_->setText(
        success ? QStringLiteral("Done: %1").arg(summary) : QStringLiteral("Failed: %1").arg(summary));
    if (!success) {
        onLogMessage(QStringLiteral("Task failed: %1").arg(summary));
    }

    QTimer::singleShot(4000, this, [this]() {
        if (!taskRunner_->isRunning()) {
            statusTextLabel_->setText(connectionStatusText_);
        }
    });

    if (preview && success && !taskRunner_->isCancelled()) {
        QTimer::singleShot(0, this, [this, taskId, preview] {
            showUsbExportPreview(taskId, preview);
        });
    }

    if (pendingKernelFlashIsReset_.has_value() && !taskRunner_->isRunning()) {
        const bool isReset = *pendingKernelFlashIsReset_;
        pendingKernelFlashIsReset_.reset();
        if (success) {
            QTimer::singleShot(0, this, [this, isReset]() {
                launchKernelFlashTask(isReset);
            });
            return;
        }
    }

    if (pendingConsoleImportPrompt_.has_value() && !taskRunner_->isRunning()) {
        const auto prompt = *pendingConsoleImportPrompt_;
        pendingConsoleImportPrompt_.reset();
        if (success) {
            QTimer::singleShot(0, this, [this, prompt]() {
                promptConsoleImportAndContinue(prompt);
            });
            return;
        }
    }

    if (pendingKernelPrompt_.has_value() && !taskRunner_->isRunning()) {
        const auto prompt = *pendingKernelPrompt_;
        pendingKernelPrompt_.reset();
        QTimer::singleShot(0, this, [this, prompt]() {
            promptKernelUpdateAndContinue(prompt.isReset, prompt.check);
        });
        return;
    }

    if (currentTaskPolicy_ != TaskCancelPolicy::ReadOnly) {
        sendDesktopNotification(
            success ? currentTaskTitle_ : QStringLiteral("%1 failed").arg(currentTaskTitle_),
            summary,
            !success,
            this);
    }

    if (pendingManualKernelCheck_.has_value() && !taskRunner_->isRunning()) {
        const auto check = *pendingManualKernelCheck_;
        pendingManualKernelCheck_.reset();
        QTimer::singleShot(0, this, [this, check]() {
            finishManualKernelUpdateCheck(check.parentGuard, check.check);
        });
        return;
    }

    if (pendingRemoteConfigSync_ && !taskRunner_->isRunning()) {
        const auto update = *pendingRemoteConfigSync_;
        pendingRemoteConfigSync_.reset();
        QTimer::singleShot(0, this, [this, update]() { submitRemoteConfig(update); });
        return;
    }

    if (pendingRomFiles_.isEmpty() && !needsInitialSyncRefresh_) return;

    // Import validation can open a modal dialog. Leave the completion handler
    // first and keep the queue intact if another task starts in the meantime.
    QTimer::singleShot(0, this, [this]() {
        if (closingAfterCancel_ || taskRunner_->isRunning()) return;
        if (!pendingRomFiles_.isEmpty()) {
            QStringList files;
            files.swap(pendingRomFiles_);
            importRomFiles(files);
        }

        // An import takes priority. Its completion will resume the refresh.
        if (!needsInitialSyncRefresh_ || taskRunner_->isRunning()) return;
        const auto info = manager_->info();
        if (info.state == core::ConnectionState::Online && core::isTargetConsole(info.detectedConsole)) {
            needsInitialSyncRefresh_ = false;
            startInitialConsoleLoad();
        }
    });
}

void MainWindow::updateStatusDot() {
    if (taskRunner_->isRunning()) {
        statusDotLabel_->setPixmap(makeStatusDot(QColor(QStringLiteral("#f67400")), devicePixelRatioF()));
        statusDotLabel_->setToolTip(QStringLiteral("Operation in progress"));
        return;
    }

    const auto state = manager_->info().state;
    if (state == core::ConnectionState::Disconnected) {
        statusDotLabel_->setPixmap(makeStatusDot(QColor(QStringLiteral("#da4453")), devicePixelRatioF()));
        statusDotLabel_->setToolTip(QStringLiteral("Offline"));
    } else {
        statusDotLabel_->setPixmap(makeStatusDot(QColor(QStringLiteral("#27ae60")), devicePixelRatioF()));
        statusDotLabel_->setToolTip(QStringLiteral("Connected"));
    }
}

void MainWindow::updateConsoleMetricsUi(const core::ConsoleInfo& info) {
    if (info.state == core::ConnectionState::Disconnected) {
        systemCodeValue_->setText(QStringLiteral("—"));
        uniqueIdValue_->setText(QStringLiteral("—"));
        versionsValue_->setText(QStringLiteral("—"));
        storageBar_->setValue(0);
        storageDetail_->setText(QStringLiteral("—"));
        gamesSizeValue_->setText(QStringLiteral("—"));
        savesSizeValue_->setText(QStringLiteral("—"));
        return;
    }

    systemCodeValue_->setText(info.systemCode.isEmpty() ? QStringLiteral("—") : info.systemCode);
    uniqueIdValue_->setText(info.uniqueId.isEmpty() ? QStringLiteral("—") : info.uniqueId);

    if (info.rawBootVersion.isEmpty() && info.rawKernelVersion.isEmpty()) {
        versionsValue_->setText(QStringLiteral("—"));
    } else {
        versionsValue_->setText(QStringLiteral("Boot %1 · Kernel %2 · Script %3")
                                    .arg(info.rawBootVersion, info.rawKernelVersion, info.rawScriptVersion));
    }

    if (info.memoryStats.storageTotal > 0) {
        int pct = static_cast<int>((info.memoryStats.storageUsed * 100) / info.memoryStats.storageTotal);
        storageBar_->setValue(pct);
        storageDetail_->setText(QStringLiteral("%1 / %2 (%3 free)")
                                    .arg(formatBytes(info.memoryStats.storageUsed),
                                         formatBytes(info.memoryStats.storageTotal),
                                         formatBytes(info.memoryStats.storageFree)));
        gamesSizeValue_->setText(formatBytes(info.memoryStats.allGamesSize));
        savesSizeValue_->setText(formatBytes(info.memoryStats.saveStatesSize));
    } else {
        storageBar_->setValue(0);
        storageDetail_->setText(QStringLiteral("—"));
        gamesSizeValue_->setText(QStringLiteral("—"));
        savesSizeValue_->setText(QStringLiteral("—"));
    }
}

namespace {
QSet<QString> queryRemoteBinaries(core::HakchiManager* manager) {
    QSet<QString> bins;
    if (!manager || !manager->shell() || !manager->shell()->isOnline() || manager->info().minimalMemboot) {
        return bins;
    }
    QByteArray outBytes;
    try {
        if (manager->shell()->execute(core::remoteBinaryProbeCommand(), {}, &outBytes) != 0) return {};
    } catch (const shell::ShellException&) {
        return {};
    }
    const QString out = QString::fromUtf8(outBytes);
    for (const QString& line : out.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        const QString trimmed = line.trimmed();
        if (!trimmed.isEmpty()) bins.insert(trimmed);
    }
    return bins;
}
} // namespace

bool MainWindow::promptBusyDeletionState() {
    if (!library_) return true;
    while (library_->isDeletionStateBusy()) {
        QMessageBox box(this);
        box.setWindowTitle(QStringLiteral("Library Busy"));
        box.setIcon(QMessageBox::Warning);
        box.setText(QStringLiteral("Library state is currently locked by another process."));
        box.setInformativeText(QStringLiteral(
            "Close any other CloverKit instance or wait for it to finish, then retry."));
        auto* retryBtn = box.addButton(QStringLiteral("Retry"), QMessageBox::AcceptRole);
        auto* cancelBtn = box.addButton(QMessageBox::Cancel);
        box.setDefaultButton(cancelBtn);
        box.exec();
        if (box.clickedButton() != retryBtn) {
            return false;
        }
        library_->reload();
    }
    busyStatePrompted_ = false;
    updateSyncActionBadge();
    return true;
}

bool MainWindow::promptDamagedDeletionState(bool forcePrompt) {
    if (!library_) return true;
    if (library_->isDeletionStateBusy()) {
        if (!forcePrompt && busyStatePrompted_) {
            return false;
        }
        busyStatePrompted_ = true;
        if (!promptBusyDeletionState()) {
            return false;
        }
    } else {
        busyStatePrompted_ = false;
    }

    const bool tombstonesDamaged = library_->isTombstoneStateDamaged();
    const bool seenDamaged = library_->isSeenCodesStateDamaged();
    const bool pendingDamaged = library_->isPendingDeleteStateDamaged();
    if (!tombstonesDamaged && !seenDamaged && !pendingDamaged) {
        damagedStatePrompted_ = false;
        return true;
    }
    if (!forcePrompt && damagedStatePrompted_) {
        return !tombstonesDamaged && !pendingDamaged;
    }
    damagedStatePrompted_ = true;

    if (tombstonesDamaged) {
        QMessageBox box(this);
        box.setWindowTitle(QStringLiteral("Unreadable Deletion History"));
        box.setIcon(QMessageBox::Warning);
        box.setText(QStringLiteral("The deletion history file (.deleted.json) could not be read."));
        box.setInformativeText(QStringLiteral(
            "Automatic imports from consoles are paused until this is resolved so deleted games are not restored."));
        QPushButton* restoreBtn = nullptr;
        if (library_->hasTombstoneBackup()) {
            restoreBtn = box.addButton(QStringLiteral("Restore Backup"), QMessageBox::AcceptRole);
        }
        auto* resetBtn = box.addButton(QStringLiteral("Reset"), QMessageBox::DestructiveRole);
        auto* leaveBtn = box.addButton(QStringLiteral("Leave As Is"), QMessageBox::RejectRole);
        box.setDefaultButton(leaveBtn);
        box.exec();

        if (restoreBtn && box.clickedButton() == restoreBtn) {
            if (!library_->restoreTombstoneBackup()) {
                QMessageBox::warning(this, QStringLiteral("Restore Failed"),
                                     QStringLiteral("Could not restore .deleted.json from backup."));
            } else {
                onLogMessage(QStringLiteral("Restored deletion history from backup."));
            }
        } else if (box.clickedButton() == resetBtn) {
            if (!library_->resetTombstoneState()) {
                QMessageBox::warning(this, QStringLiteral("Reset Failed"),
                                     QStringLiteral("Could not reset .deleted.json."));
            } else {
                onLogMessage(QStringLiteral("Reset deletion history."));
            }
        }
    }

    if (library_->isPendingDeleteStateDamaged()) {
        QMessageBox box(this);
        box.setWindowTitle(QStringLiteral("Unreadable Pending Deletions"));
        box.setIcon(QMessageBox::Warning);
        box.setText(QStringLiteral("The pending-deletions file (.pending_delete.json) could not be read."));
        box.setInformativeText(QStringLiteral(
            "Pending deletions cannot be finalized until this is resolved."));
        QPushButton* restoreBtn = nullptr;
        if (library_->hasPendingDeleteBackup()) {
            restoreBtn = box.addButton(QStringLiteral("Restore Backup"), QMessageBox::AcceptRole);
        }
        auto* resetBtn = box.addButton(QStringLiteral("Reset"), QMessageBox::DestructiveRole);
        auto* leaveBtn = box.addButton(QStringLiteral("Leave As Is"), QMessageBox::RejectRole);
        box.setDefaultButton(leaveBtn);
        box.exec();

        if (restoreBtn && box.clickedButton() == restoreBtn) {
            if (!library_->restorePendingDeleteBackup()) {
                QMessageBox::warning(this, QStringLiteral("Restore Failed"),
                                     QStringLiteral("Could not restore .pending_delete.json from backup."));
            } else {
                onLogMessage(QStringLiteral("Restored pending deletions from backup."));
            }
        } else if (box.clickedButton() == resetBtn) {
            if (!library_->resetPendingDeleteState()) {
                QMessageBox::warning(this, QStringLiteral("Reset Failed"),
                                     QStringLiteral("Could not reset .pending_delete.json."));
            } else {
                onLogMessage(QStringLiteral("Reset pending deletions."));
            }
        }
    }

    if (library_->isSeenCodesStateDamaged()) {
        QMessageBox box(this);
        box.setWindowTitle(QStringLiteral("Unreadable Console History"));
        box.setIcon(QMessageBox::Warning);
        box.setText(QStringLiteral("The seen-games history file (.seen_codes.json) could not be read."));
        box.setInformativeText(QStringLiteral(
            "Deleted games will stay marked as pending deletion until this is resolved."));
        QPushButton* restoreBtn = nullptr;
        if (library_->hasSeenCodesBackup()) {
            restoreBtn = box.addButton(QStringLiteral("Restore Backup"), QMessageBox::AcceptRole);
        }
        auto* resetBtn = box.addButton(QStringLiteral("Reset"), QMessageBox::DestructiveRole);
        auto* leaveBtn = box.addButton(QStringLiteral("Leave As Is"), QMessageBox::RejectRole);
        box.setDefaultButton(leaveBtn);
        box.exec();

        if (restoreBtn && box.clickedButton() == restoreBtn) {
            if (!library_->restoreSeenCodesBackup()) {
                QMessageBox::warning(this, QStringLiteral("Restore Failed"),
                                     QStringLiteral("Could not restore .seen_codes.json from backup."));
            } else {
                onLogMessage(QStringLiteral("Restored seen-games history from backup."));
            }
        } else if (box.clickedButton() == resetBtn) {
            if (!library_->resetSeenCodesState()) {
                QMessageBox::warning(this, QStringLiteral("Reset Failed"),
                                     QStringLiteral("Could not reset .seen_codes.json."));
            } else {
                onLogMessage(QStringLiteral("Reset seen-games history."));
            }
        }
    }

    updateSyncActionBadge();
    return !library_->isTombstoneStateDamaged() && !library_->isPendingDeleteStateDamaged();
}

bool MainWindow::ensureTargetConsoleSelected(const QString& actionLabel) {
    const auto info = manager_->info();
    const core::ConsoleType active = core::effectiveWorkspaceConsole(
        info.state == core::ConnectionState::Online, info.detectedConsole, settings_.targetConsole);
    if (info.state == core::ConnectionState::Online && info.detectedConsole != core::ConsoleType::Unknown
        && !core::isTargetConsole(info.detectedConsole)) {
        QMessageBox::warning(this, QStringLiteral("Unsupported Console"),
                             QStringLiteral("Connect a supported Nintendo Classic console."));
        return false;
    }
    if (active != core::ConsoleType::Unknown) {
        if (library_->consoleType() != active) {
            if (gamesPage_) {
                gamesPage_->setConsoleType(active);
            } else {
                library_->setConsoleType(active);
            }
        }
        return true;
    }

    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("Select Target Console"));
    dlg.setMinimumWidth(360);

    auto* layout = new QVBoxLayout(&dlg);
    layout->setContentsMargins(16, 14, 16, 14);
    layout->setSpacing(12);

    auto* prompt = new QLabel(
        QStringLiteral("Select the target console for %1.").arg(actionLabel), &dlg);
    prompt->setWordWrap(true);
    layout->addWidget(prompt);

    auto* combo = new QComboBox(&dlg);
    for (core::ConsoleType c : core::selectableTargetConsoles()) {
        combo->addItem(core::consoleTypeDisplayName(c), static_cast<int>(c));
    }
    combo->setPlaceholderText(QStringLiteral("Select a console"));
    combo->setCurrentIndex(-1);
    layout->addWidget(combo);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    auto* ok = buttons->button(QDialogButtonBox::Ok);
    ok->setEnabled(false);
    connect(combo, &QComboBox::currentIndexChanged, ok, [ok](int index) { ok->setEnabled(index >= 0); });
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    layout->addWidget(buttons);

    if (dlg.exec() != QDialog::Accepted) {
        return false;
    }

    // Detection may have completed while the modal dialog was open.
    const auto current = manager_->info();
    const auto chosen = core::effectiveWorkspaceConsole(
        current.state == core::ConnectionState::Online, current.detectedConsole,
        static_cast<core::ConsoleType>(combo->currentData().toInt()));
    if (chosen == core::ConsoleType::Unknown) {
        return false;
    }

    settings_.targetConsole = chosen;
    core::saveTargetConsole(chosen);
    if (gamesPage_) {
        gamesPage_->setConsoleType(chosen);
    } else {
        library_->setConsoleType(chosen);
    }
    return true;
}

bool MainWindow::sessionCurrent(const core::ConsoleSession& session) const {
    const auto* shell = manager_->shell();
    return session.matches(manager_->info(), shell->isOnline() ? shell->sessionId() : 0);
}

void MainWindow::startInitialConsoleLoad() {
    if (taskRunner_->isRunning() || manager_->info().state != core::ConnectionState::Online) {
        return;
    }

    const auto info = manager_->info();
    const core::ConsoleSession session{info.sshSessionId, info.detectedConsole};
    if (!sessionCurrent(session)) return;
    bool missingOriginalArt = false;
    for (const auto& g : library_->games()) {
        if (g.isOriginal && g.coverPath.isEmpty()) {
            missingOriginalArt = true;
            break;
        }
    }

    QString modelKey = core::consoleTypeToSystemCode(manager_->info().detectedConsole);
    if (modelKey.isEmpty()) {
        modelKey = manager_->info().systemCode.trimmed();
    }
    QSettings qs;
    const QStringList importedModels = qs.value(QStringLiteral("sync/initialImportedModels")).toStringList();
    const bool modelAlreadyImported = modelKey.isEmpty() || importedModels.contains(modelKey);
    const bool canAutoImport = games::canRunAutomaticImport(
        library_->isTombstoneStateDamaged(),
        library_->isDeletionStateBusy(),
        library_->isPendingDeleteStateDamaged());
    const bool shouldCheckInitialImport = !modelAlreadyImported && canAutoImport;
    const QSet<QString> skipCodes = games::computeAutoImportSkipCodes(
        library_->tombstonedCodes(), library_->pendingDeleteCodeSet());
    const QString libDir = library_->libraryDir();

    runAsyncTask(QStringLiteral("Loading games from console..."),
                 [this, session, missingOriginalArt, shouldCheckInitialImport, canAutoImport, modelAlreadyImported,
                  modelKey, skipCodes, libDir](core::TaskContext& ctx) {
                     const auto pin = manager_->shell()->pinSession(session.sessionId);
                     if (!sessionCurrent(session)) return false;
                     bool ok = true;
                     if (missingOriginalArt) {
                         ok = tasks::SyncTasks::cacheOriginalBoxArt(manager_, library_, ctx) && ok;
                     }
                     bool listedCodesOk = false;
                     const auto codes = tasks::SyncTasks::listRemoteGameCodes(manager_, &listedCodesOk);
                     bool didInitialImport = false;
                     bool markModelImported = false;
                     if (listedCodesOk && shouldCheckInitialImport) {
                         bool hasMissing = false;
                         for (const QString& code : codes) {
                             if (!games::isDeletionTrackableCode(code) || skipCodes.contains(code)) {
                                 continue;
                             }
                             if (!QFileInfo::exists(QDir(libDir).filePath(
                                     code + QLatin1Char('/') + code + QStringLiteral(".desktop")))) {
                                 hasMissing = true;
                                 break;
                             }
                         }
                         if (hasMissing) {
                             tasks::StagedImportResult importRes;
                             const bool importOk = tasks::SyncTasks::importGamesFromConsole(
                                 manager_, libDir, ctx, true, skipCodes, {}, &importRes);
                             if (importRes.importedCount > 0) {
                                 didInitialImport = true;
                             }
                             if (tasks::SyncTasks::shouldMarkInitialImportComplete(
                                     true, importOk, ctx.isCancelled(), importRes)) {
                                 markModelImported = true;
                             }
                         } else {
                             markModelImported = true;
                         }
                     }
                     const auto remoteFiles = tasks::SyncTasks::listRemoteGameFiles(manager_);
                     const QStringList mods = manager_->getInstalledHmods();
                     const QSet<QString> remoteBins = queryRemoteBinaries(manager_);
                     const bool online = manager_->shell()->isOnline();
                     QMetaObject::invokeMethod(
                         this,
                         [this, session, codes, listedCodesOk, remoteFiles, mods, remoteBins, online,
                          missingOriginalArt, didInitialImport, markModelImported, modelKey,
                          canAutoImport, modelAlreadyImported]() {
                             if (!sessionCurrent(session)) {
                                 if (didInitialImport) library_->reload();
                                 return;
                             }
                             if (listedCodesOk) {
                                 library_->recordSeenCodes(codes);
                             }
                             if (markModelImported && !modelKey.isEmpty()) {
                                 QSettings s;
                                 QStringList done = s.value(QStringLiteral("sync/initialImportedModels")).toStringList();
                                 if (!done.contains(modelKey)) {
                                     done.append(modelKey);
                                     s.setValue(QStringLiteral("sync/initialImportedModels"), done);
                                 }
                             }
                             if (missingOriginalArt || didInitialImport) {
                                 library_->reload();
                             }
                             modsList_->clear();
                             for (const QString& m : mods) {
                                 auto* item = new QListWidgetItem(
                                     QIcon::fromTheme(QStringLiteral("extension-symbolic")), m, modsList_);
                                 Q_UNUSED(item);
                             }
                             modsHintLabel_->setText(
                                 mods.isEmpty()
                                     ? QStringLiteral("No additional modules installed.")
                                     : QStringLiteral("%1 installed module(s).").arg(mods.size()));
                             library_->setRemoteBinaries(online ? remoteBins : QSet<QString>{});
                             if (gamesPage_) {
                                 gamesPage_->setRemoteSyncedCodes(codes, online);
                                 gamesPage_->setRemoteGameFiles(online ? remoteFiles : tasks::RemoteGameFiles{});
                                 gamesPage_->setRemoteCoreEnvironment(online, remoteBins, mods);
                             }
                             updateSyncActionBadge();
                             if (!canAutoImport && !modelAlreadyImported) {
                                 promptDamagedDeletionState(false);
                             }
                         },
                         Qt::QueuedConnection);
                     return ok;
                 },
                 shouldCheckInitialImport ? TaskCancelPolicy::FileOperation : TaskCancelPolicy::ReadOnly,
                 shouldCheckInitialImport
                     ? QStringLiteral("Stopping now may leave an incomplete local copy of your console's games until you import again.")
                     : QString());
}

void MainWindow::onConsoleInfoUpdated(const core::ConsoleInfo& info) {
    const bool enteredOnline =
        (info.state == core::ConnectionState::Online && lastConsoleState_ != core::ConnectionState::Online);
    const bool consoleChanged =
        (info.state == core::ConnectionState::Online
         && core::isTargetConsole(info.detectedConsole)
         && lastDetectedConsole_ != core::ConsoleType::Unknown
         && info.detectedConsole != lastDetectedConsole_);
    lastConsoleState_ = info.state;

    switch (info.state) {
        case core::ConnectionState::Disconnected:
            needsInitialSyncRefresh_ = false;
            lastDetectedConsole_ = core::ConsoleType::Unknown;
            pendingConsoleImportPrompt_.reset();
            pendingRemoteConfigSync_.reset();
            statusIcon_->setPixmap(QIcon::fromTheme(QStringLiteral("network-disconnect-symbolic")).pixmap(32, 32));
            statusHeading_->setText(QStringLiteral("No console connected"));
            statusSubheading_->setText(QStringLiteral("Power on via USB, or hold Reset + Power for FEL mode."));
            statusSubheading_->show();
            connectionStatusText_ = QStringLiteral("Waiting for console");
            modsList_->clear();
            modsHintLabel_->setText(QStringLiteral("Connect a console to view and manage modules."));
            library_->setRemoteBinaries({});
            if (gamesPage_) {
                gamesPage_->setConsoleType(settings_.targetConsole);
                gamesPage_->setRemoteSyncedCodes({}, false);
                gamesPage_->setRemoteCoreEnvironment(false, {}, {});
            } else {
                library_->setConsoleType(settings_.targetConsole);
            }
            break;
        case core::ConnectionState::FelDetected:
            needsInitialSyncRefresh_ = false;
            statusIcon_->setPixmap(QIcon::fromTheme(QStringLiteral("drive-removable-media-usb-symbolic"),
                                                    QIcon::fromTheme(QStringLiteral("drive-harddisk-symbolic")))
                                       .pixmap(32, 32));
            statusHeading_->setText(QStringLiteral("FEL mode"));
            statusSubheading_->hide();
            connectionStatusText_ = QStringLiteral("FEL device connected");
            modsList_->clear();
            modsHintLabel_->setText(QStringLiteral("Connect a console to view and manage modules."));
            library_->setRemoteBinaries({});
            if (gamesPage_) {
                gamesPage_->setConsoleType(settings_.targetConsole);
                gamesPage_->setRemoteSyncedCodes({}, false);
                gamesPage_->setRemoteCoreEnvironment(false, {}, {});
            }
            break;
        case core::ConnectionState::RecoveryMemboot:
            needsInitialSyncRefresh_ = false;
            statusIcon_->setPixmap(QIcon::fromTheme(QStringLiteral("configure-symbolic"),
                                                    QIcon::fromTheme(QStringLiteral("configure")))
                                       .pixmap(32, 32));
            statusHeading_->setText(QStringLiteral("Recovery mode"));
            statusSubheading_->setText(info.ipAddress);
            statusSubheading_->show();
            connectionStatusText_ = QStringLiteral("Recovery mode (%1)").arg(info.ipAddress);
            if (modsList_->count() == 0) {
                modsHintLabel_->setText(QStringLiteral("Start the console normally to refresh the module list."));
            }
            library_->setRemoteBinaries({});
            if (gamesPage_) {
                gamesPage_->setConsoleType(settings_.targetConsole);
                gamesPage_->setRemoteSyncedCodes({}, false);
                gamesPage_->setRemoteCoreEnvironment(false, {}, {});
            }
            break;
        case core::ConnectionState::Online:
            if (info.detectedConsole != core::ConsoleType::Unknown && !core::isTargetConsole(info.detectedConsole)) {
                needsInitialSyncRefresh_ = false;
                lastDetectedConsole_ = core::ConsoleType::Unknown;
                pendingConsoleImportPrompt_.reset();
                pendingRemoteConfigSync_.reset();
                connectionStatusText_ = QStringLiteral("Unsupported console");
                statusHeading_->setText(connectionStatusText_);
                statusSubheading_->hide();
                modsList_->clear();
                modsHintLabel_->setText(QStringLiteral("Connect a supported console to view and manage modules."));
                library_->setRemoteBinaries({});
                if (gamesPage_) {
                    gamesPage_->setConsoleType(settings_.targetConsole);
                    gamesPage_->setRemoteSyncedCodes({}, false);
                    gamesPage_->setRemoteCoreEnvironment(false, {}, {});
                }
                break;
            }
            statusIcon_->setPixmap(QIcon::fromTheme(QStringLiteral("network-connect-symbolic")).pixmap(32, 32));
            statusHeading_->setText(core::consoleTypeDisplayName(info.detectedConsole));
            statusSubheading_->setText(info.ipAddress);
            statusSubheading_->show();
            connectionStatusText_ = QStringLiteral("Connected to %1 (%2)")
                                        .arg(core::consoleTypeDisplayName(info.detectedConsole), info.ipAddress);
            if (core::isTargetConsole(info.detectedConsole)
                && (enteredOnline || info.detectedConsole != lastDetectedConsole_)) {
                lastDetectedConsole_ = info.detectedConsole;
                settings_.targetConsole = info.detectedConsole;
                core::saveTargetConsole(info.detectedConsole);
            }
            if (gamesPage_) {
                if (consoleChanged) {
                    gamesPage_->setRemoteSyncedCodes({}, false);
                    gamesPage_->setRemoteCoreEnvironment(false, {}, {});
                }
                const auto activeConsole = core::effectiveWorkspaceConsole(
                    true, info.detectedConsole, settings_.targetConsole);
                if (activeConsole != core::ConsoleType::Unknown) {
                    gamesPage_->setConsoleType(activeConsole);
                }
                gamesPage_->setConsoleOnline(true);
            }
            // Fetch remote synced codes & auto-cache original art / pull installed games asynchronously
            if (enteredOnline || consoleChanged) {
                if (taskRunner_->isRunning()) {
                    needsInitialSyncRefresh_ = true;
                } else {
                    startInitialConsoleLoad();
                }
            }
            break;
    }

    updateStatusDot();

    if (!taskRunner_->isRunning()) {
        statusTextLabel_->setText(connectionStatusText_);
    }

    updateConsoleMetricsUi(info);
    updateActionStates();
}

void MainWindow::onLogMessage(const QString& msg) {
    const QString ts = QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss"));
    logView_->appendPlainText(QStringLiteral("[%1] %2").arg(ts, msg));
}

void MainWindow::onRefreshClicked() {
    library_->reload();
    if (!manager_->shell()->isOnline() || taskRunner_->isRunning()) {
        updateConsoleMetricsUi(manager_->info());
        return;
    }

    const auto info = manager_->info();
    const core::ConsoleSession session{info.sshSessionId, info.detectedConsole};
    if (!sessionCurrent(session)) return;
    runAsyncTask(QStringLiteral("Refreshing console status..."), [this, session](core::TaskContext& ctx) {
        const auto pin = manager_->shell()->pinSession(session.sessionId);
        if (!sessionCurrent(session)) return false;
        ctx.setStatus(QStringLiteral("Refreshing console storage and games..."));
        manager_->refreshMemoryStats();
        bool listedCodesOk = false;
        const auto codes = tasks::SyncTasks::listRemoteGameCodes(manager_, &listedCodesOk);
        const auto remoteFiles = tasks::SyncTasks::listRemoteGameFiles(manager_);
        ctx.setStatus(QStringLiteral("Reading installed modules..."));
        const QStringList mods = manager_->getInstalledHmods();
        const QSet<QString> remoteBins = queryRemoteBinaries(manager_);
        const auto snap = manager_->info();
        const bool online = manager_->shell()->isOnline();
        QMetaObject::invokeMethod(this, [this, session, snap, codes, listedCodesOk, remoteFiles, online, mods, remoteBins]() {
            if (!sessionCurrent(session)) return;
            updateConsoleMetricsUi(snap);
            if (listedCodesOk) {
                library_->recordSeenCodes(codes);
            }
            library_->setRemoteBinaries(online ? remoteBins : QSet<QString>{});
            if (gamesPage_) {
                gamesPage_->setRemoteSyncedCodes(codes, online);
                gamesPage_->setRemoteGameFiles(online ? remoteFiles : tasks::RemoteGameFiles{});
                gamesPage_->setRemoteCoreEnvironment(online, remoteBins, mods);
            }
            updateSyncActionBadge();
            modsList_->clear();
            for (const QString& m : mods) {
                auto* item = new QListWidgetItem(QIcon::fromTheme(QStringLiteral("extension-symbolic")), m, modsList_);
                Q_UNUSED(item);
            }
            modsHintLabel_->setText(
                mods.isEmpty()
                    ? QStringLiteral("No additional modules installed.")
                    : QStringLiteral("%1 installed module(s).").arg(mods.size()));
        }, Qt::QueuedConnection);
        return true;
    }, TaskCancelPolicy::ReadOnly);
}

void MainWindow::onOpenModHubClicked() {
    const bool online = (manager_->info().state == core::ConnectionState::Online
                         || manager_->info().state == core::ConnectionState::RecoveryMemboot);
    ModHubDialog dlg(online, this);
    if (dlg.exec() == QDialog::Accepted && !dlg.downloadedHmodToInstall().isEmpty()) {
        const QString hmodPath = dlg.downloadedHmodToInstall();
        if (!WaitingConsoleDialog::waitForConsole(manager_, WaitingConsoleDialog::Mode::SshAny, this)) {
            return;
        }
        runAsyncTask(QStringLiteral("Installing module..."), [this, hmodPath](core::TaskContext& ctx) {
            bool ok = tasks::ModTasks::installHmods(manager_, {hmodPath}, ctx);
            if (ok) {
                ctx.setStatus(QStringLiteral("Refreshing installed modules..."));
                const QStringList mods = manager_->getInstalledHmods();
                const QSet<QString> remoteBins = queryRemoteBinaries(manager_);
                const bool online = manager_->shell()->isOnline();
                QMetaObject::invokeMethod(this, [this, mods, remoteBins, online]() {
                    modsList_->clear();
                    for (const QString& m : mods) {
                        auto* item = new QListWidgetItem(
                            QIcon::fromTheme(QStringLiteral("extension-symbolic")), m, modsList_);
                        Q_UNUSED(item);
                    }
                    modsHintLabel_->setText(
                        mods.isEmpty()
                            ? QStringLiteral("No additional modules installed.")
                            : QStringLiteral("%1 installed module(s).").arg(mods.size()));
                    library_->setRemoteBinaries(online ? remoteBins : QSet<QString>{});
                    if (gamesPage_) {
                        gamesPage_->setRemoteCoreEnvironment(online, remoteBins, mods);
                    }
                }, Qt::QueuedConnection);
            }
            return ok;
        },
        TaskCancelPolicy::FileOperation,
        QStringLiteral("Stopping module changes mid-transfer may leave modules partially installed or removed on the console."));
    }
}

void MainWindow::onInstallModsClicked() {
    const QStringList files = QFileDialog::getOpenFileNames(
        this, QStringLiteral("Install Modules"), QDir::homePath(),
        QStringLiteral("Hakchi Modules (*.hmod);;All Files (*)"));
    if (files.isEmpty()) return;

    if (!WaitingConsoleDialog::waitForConsole(manager_, WaitingConsoleDialog::Mode::SshAny, this)) {
        return;
    }
    runAsyncTask(QStringLiteral("Installing modules..."), [this, files](core::TaskContext& ctx) {
        bool ok = tasks::ModTasks::installHmods(manager_, files, ctx);
        if (ok) {
            ctx.setStatus(QStringLiteral("Refreshing installed modules..."));
            const QStringList mods = manager_->getInstalledHmods();
            const QSet<QString> remoteBins = queryRemoteBinaries(manager_);
            const bool online = manager_->shell()->isOnline();
            QMetaObject::invokeMethod(this, [this, mods, remoteBins, online]() {
                modsList_->clear();
                for (const QString& m : mods) {
                    auto* item = new QListWidgetItem(
                        QIcon::fromTheme(QStringLiteral("extension-symbolic")), m, modsList_);
                    Q_UNUSED(item);
                }
                modsHintLabel_->setText(
                    mods.isEmpty()
                        ? QStringLiteral("No additional modules installed.")
                        : QStringLiteral("%1 installed module(s).").arg(mods.size()));
                library_->setRemoteBinaries(online ? remoteBins : QSet<QString>{});
                if (gamesPage_) {
                    gamesPage_->setRemoteCoreEnvironment(online, remoteBins, mods);
                }
            }, Qt::QueuedConnection);
        }
        return ok;
    },
    TaskCancelPolicy::FileOperation,
    QStringLiteral("Stopping module changes mid-transfer may leave modules partially installed or removed on the console."));
}

void MainWindow::onUninstallModClicked() {
    QStringList mods;
    for (auto* item : modsList_->selectedItems()) {
        mods << item->text();
    }
    if (mods.isEmpty()) return;

    auto reply = QMessageBox::question(
        this, QStringLiteral("Uninstall Modules"),
        QStringLiteral("Uninstall %1 selected module(s) from the console?").arg(mods.size()),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
    if (reply != QMessageBox::Yes) return;

    if (!WaitingConsoleDialog::waitForConsole(manager_, WaitingConsoleDialog::Mode::SshAny, this)) {
        return;
    }
    runAsyncTask(QStringLiteral("Uninstalling modules..."), [this, mods](core::TaskContext& ctx) {
        bool ok = tasks::ModTasks::uninstallHmods(manager_, mods, ctx);
        if (ok) {
            ctx.setStatus(QStringLiteral("Refreshing installed modules..."));
            const QStringList updatedMods = manager_->getInstalledHmods();
            const QSet<QString> remoteBins = queryRemoteBinaries(manager_);
            const bool online = manager_->shell()->isOnline();
            QMetaObject::invokeMethod(this, [this, updatedMods, remoteBins, online]() {
                modsList_->clear();
                for (const QString& m : updatedMods) {
                    auto* item = new QListWidgetItem(
                        QIcon::fromTheme(QStringLiteral("extension-symbolic")), m, modsList_);
                    Q_UNUSED(item);
                }
                modsHintLabel_->setText(
                    updatedMods.isEmpty()
                        ? QStringLiteral("No additional modules installed.")
                        : QStringLiteral("%1 installed module(s).").arg(updatedMods.size()));
                library_->setRemoteBinaries(online ? remoteBins : QSet<QString>{});
                if (gamesPage_) {
                    gamesPage_->setRemoteCoreEnvironment(online, remoteBins, updatedMods);
                }
            }, Qt::QueuedConnection);
        }
        return ok;
    },
    TaskCancelPolicy::FileOperation,
    QStringLiteral("Stopping module changes mid-transfer may leave modules partially installed or removed on the console."));
}

void MainWindow::onAddGamesClicked() {
    if (taskRunner_->isRunning()) {
        return;
    }
    if (library_->isDeletionStateBusy() && !promptBusyDeletionState()) {
        return;
    }
    if ((library_->isTombstoneStateDamaged() || library_->isPendingDeleteStateDamaged())
        && !promptDamagedDeletionState(true)) {
        return;
    }
    if (!ensureTargetConsoleSelected(QStringLiteral("importing games"))) {
        return;
    }
    const QStringList files = QFileDialog::getOpenFileNames(
        this, QStringLiteral("Add Games"), QDir::homePath(), games::CoreRegistry::fileDialogFilter());
    if (files.isEmpty()) return;

    importRomFiles(files, true);
}

void MainWindow::importRomFiles(const QStringList& files, bool prevalidated) {
    if (files.isEmpty()) return;
    if (!prevalidated) {
        if (library_->isDeletionStateBusy() && !promptBusyDeletionState()) {
            return;
        }
        if ((library_->isTombstoneStateDamaged() || library_->isPendingDeleteStateDamaged())
            && !promptDamagedDeletionState(true)) {
            return;
        }
        if (!ensureTargetConsoleSelected(QStringLiteral("importing games"))) {
            return;
        }
    }

    // A connection can start a background load inside a modal picker or prompt.
    if (taskRunner_->isRunning()) {
        pendingRomFiles_.append(files);
        onLogMessage(QStringLiteral("Queued %1 file(s) for import after the current operation.").arg(files.size()));
        return;
    }

    library_->saveSelectionState();
    const QString libDir = library_->libraryDir();
    const bool online = (manager_->info().state == core::ConnectionState::Online);
    const auto consoleType = core::effectiveWorkspaceConsole(
        online, manager_->info().detectedConsole, settings_.targetConsole);
    const auto remoteBins = library_->remoteBinaries();
    const auto coverOpts = library_->coverOptions();
    const bool autoPatch = settings_.autoPatchOnImport;
    const bool compressRoms = settings_.compressRomsOnImport;

    runAsyncTask(QStringLiteral("Importing games..."),
                 [this, files, libDir, consoleType, remoteBins, coverOpts, autoPatch, compressRoms](
                     core::TaskContext& ctx) {
                     games::GameLibrary workerLib(games::LibraryRole::PcLibrary, libDir);
                     workerLib.setIncludeOriginalGames(false);
                     workerLib.setConsoleType(consoleType);
                     workerLib.setRemoteBinaries(remoteBins);
                     workerLib.setCoverOptions(coverOpts);
                     workerLib.setAutoPatchOnImport(autoPatch);

                     int imported = 0;
                     QStringList errors;
                     const int total = files.size();
                     for (int i = 0; i < total; ++i) {
                         if (ctx.isCancelled()) break;
                         const QString& f = files[i];
                         ctx.setStatus(QStringLiteral("Importing (%1/%2): %3...")
                                           .arg(i + 1)
                                           .arg(total)
                                           .arg(QFileInfo(f).fileName()));
                         ctx.setProgress(i, total);
                         try {
                             if (!QFileInfo(f).isFile()) {
                                 throw std::runtime_error("Expected a regular file.");
                             }
                             const auto entries = workerLib.importRomOrArchive(
                                 f, true, compressRoms, [&ctx] { return ctx.isCancelled(); });
                             for (const auto& entry : entries) {
                                 ctx.log(QStringLiteral("Added %1 (%2)").arg(entry.desktop.name, entry.code));
                                 ++imported;
                             }
                         } catch (const std::exception& ex) {
                             if (ctx.isCancelled()) break;
                             const QString msg = QStringLiteral("%1: %2")
                                                     .arg(QFileInfo(f).fileName(), QString::fromUtf8(ex.what()));
                             errors.append(msg);
                             ctx.log(QStringLiteral("Failed to import %1").arg(msg));
                         }
                     }
                     ctx.setProgress(total, total);

                     QMetaObject::invokeMethod(
                         this,
                         [this, imported, errors]() {
                             library_->reload();
                             if (imported > 0) {
                                 tabs_->setCurrentIndex(0);
                             }
                             if (!errors.isEmpty()) {
                                 QMessageBox::warning(this, QStringLiteral("Import Issues"),
                                                      errors.join(QLatin1Char('\n')));
                             }
                         },
                         Qt::QueuedConnection);
                     return !ctx.isCancelled() && (imported > 0 || errors.isEmpty());
                 },
                 TaskCancelPolicy::FileOperation,
                 QStringLiteral("Games already imported will remain in the library, and the remaining files in this batch will be skipped."));
}

void MainWindow::onCompressGamesRequested(const QStringList& codes, bool compress) {
    if (codes.isEmpty()) return;

    library_->saveSelectionState();
    const QString libDir = library_->libraryDir();
    const auto consoleType = library_->consoleType();
    const auto remoteBins = library_->remoteBinaries();
    const auto coverOpts = library_->coverOptions();
    const bool autoPatch = settings_.autoPatchOnImport;

    const QString title = compress ? QStringLiteral("Compressing ROMs...") : QStringLiteral("Decompressing ROMs...");
    runAsyncTask(title,
                 [this, codes, compress, libDir, consoleType, remoteBins, coverOpts, autoPatch](
                     core::TaskContext& ctx) {
                     games::GameLibrary workerLib(games::LibraryRole::PcLibrary, libDir);
                     workerLib.setIncludeOriginalGames(false);
                     workerLib.setConsoleType(consoleType);
                     workerLib.setRemoteBinaries(remoteBins);
                     workerLib.setCoverOptions(coverOpts);
                     workerLib.setAutoPatchOnImport(autoPatch);
                     workerLib.reload();

                     int okCount = 0;
                     QStringList errors;
                     const int total = codes.size();
                     for (int i = 0; i < total; ++i) {
                         if (ctx.isCancelled()) break;
                         const QString& code = codes[i];
                         ctx.setStatus(QStringLiteral("%1 (%2/%3): %4...")
                                           .arg(compress ? QStringLiteral("Compressing") : QStringLiteral("Decompressing"))
                                           .arg(i + 1)
                                           .arg(total)
                                           .arg(code));
                         ctx.setProgress(i, total);
                         QString err;
                         const auto cancel = [&ctx] { return ctx.isCancelled(); };
                         const bool ok = compress ? workerLib.compressGame(code, &err, cancel)
                                                  : workerLib.decompressGame(code, &err, cancel);
                         if (!ok && ctx.isCancelled()) break;
                         if (ok) {
                             ++okCount;
                         } else {
                             const QString msg = QStringLiteral("%1: %2").arg(
                                 code, err.isEmpty() ? QStringLiteral("Operation failed.") : err);
                             errors.append(msg);
                             ctx.log(msg);
                         }
                     }
                     ctx.setProgress(total, total);
                     ctx.log(QStringLiteral("%1 %2 / %3 game(s).")
                                 .arg(compress ? QStringLiteral("Compressed") : QStringLiteral("Decompressed"))
                                 .arg(okCount)
                                 .arg(total));

                     QMetaObject::invokeMethod(
                         this,
                         [this, errors]() {
                             library_->reload();
                             if (!errors.isEmpty()) {
                                 QMessageBox::warning(this, QStringLiteral("Compression"),
                                                      errors.join(QLatin1Char('\n')));
                             }
                         },
                         Qt::QueuedConnection);
                     return !ctx.isCancelled() && errors.isEmpty();
                 },
                 TaskCancelPolicy::FileOperation,
                 QStringLiteral("Games already processed will keep their new state, and remaining selected games will stay unchanged."));
}

void MainWindow::onAddCustomAppClicked() {
    if (taskRunner_->isRunning()) {
        return;
    }
    bool ok = false;
    const QString name = QInputDialog::getText(
        this, QStringLiteral("Add Custom App"), QStringLiteral("App name:"),
        QLineEdit::Normal, QString(), &ok).trimmed();
    if (!ok || name.isEmpty()) return;

    const QString exec = QInputDialog::getText(
        this, QStringLiteral("Add Custom App"), QStringLiteral("Command line (optional):"),
        QLineEdit::Normal, QStringLiteral("/bin/sh"), &ok).trimmed();
    if (!ok) return;

    try {
        auto app = library_->createCustomApp(name, exec);
        onLogMessage(QStringLiteral("Created custom app %1 (%2).").arg(app.desktop.name, app.code));
        tabs_->setCurrentIndex(0);
    } catch (const std::exception& ex) {
        QMessageBox::warning(this, QStringLiteral("Add Custom App"), QString::fromUtf8(ex.what()));
    }
}

void MainWindow::onSyncGamesClicked() {
    if (library_->isDeletionStateBusy() && !promptBusyDeletionState()) {
        return;
    }
    if ((library_->isTombstoneStateDamaged() || library_->isPendingDeleteStateDamaged())
        && !promptDamagedDeletionState(true)) {
        return;
    }

    if (!WaitingConsoleDialog::waitForConsole(manager_, WaitingConsoleDialog::Mode::SshOnline, this)) {
        return;
    }
    const auto initial = manager_->info();
    const core::ConsoleSession confirmation{initial.sshSessionId, initial.detectedConsole};
    const auto stillConnected = [this, confirmation]() {
        const auto* shell = manager_->shell();
        return confirmation.matchesPreview(manager_->info(), shell->isOnline() ? shell->sessionId() : 0,
                                           library_->consoleType());
    };
    if (!stillConnected()) {
        QMessageBox::warning(this, QStringLiteral("Console Not Ready"),
                             QStringLiteral("Wait for CloverKit to detect the console, then try again."));
        return;
    }

    if (!library_->saveSelectionState()) {
        QMessageBox::warning(this, QStringLiteral("Synchronization Stopped"),
            QStringLiteral("Could not save the selection. Check library permissions and retry."));
        return;
    }
    const tasks::SyncApproval approved(*library_);
    int origCount = 0;
    int customCount = 0;
    int uncheckedOnConsoleCount = 0;
    int pendingDeleteCount = 0;
    int64_t customBytes = 0;
    QSet<QString> libraryCustomCodes;
    for (const auto& g : library_->games()) {
        if (g.isOriginal) {
            ++origCount;
        } else {
            libraryCustomCodes.insert(g.code);
            if (library_->isPendingDelete(g.code)) {
                ++pendingDeleteCount;
            } else if (g.selected) {
                ++customCount;
                customBytes += g.totalSize;
            } else if (gamesPage_ && gamesPage_->remoteSyncedCodes().contains(g.code)) {
                ++uncheckedOnConsoleCount;
            }
        }
    }
    const int tombstonedOnConsoleCount = gamesPage_
        ? games::countTombstonedGamesOnConsole(
              gamesPage_->remoteSyncedCodes(), library_->tombstonedCodes(), libraryCustomCodes)
        : 0;

    QString summary = QStringLiteral(
        "Synchronize %1 original and %2 custom game(s) (%3) to %4?")
        .arg(origCount)
        .arg(customCount)
        .arg(formatBytes(customBytes))
        .arg(core::consoleTypeDisplayName(confirmation.console));
    if (uncheckedOnConsoleCount > 0) {
        summary += QStringLiteral("\n\n%1 unchecked custom game(s) currently on the console will be removed.")
                       .arg(uncheckedOnConsoleCount);
    }
    if (pendingDeleteCount > 0) {
        summary += QStringLiteral("\n\n%1 game(s) marked for deletion will be removed from the console and deleted from your library.")
                       .arg(pendingDeleteCount);
    }
    if (tombstonedOnConsoleCount > 0) {
        summary += QStringLiteral("\n\n%1 previously deleted game(s) still on this console will be removed.")
                       .arg(tombstonedOnConsoleCount);
    }

    auto reply = QMessageBox::question(
        this, QStringLiteral("Confirm Synchronization"), summary,
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Yes);
    if (reply != QMessageBox::Yes) {
        return;
    }

    if (!stillConnected()) {
        QMessageBox::warning(this, QStringLiteral("Console Connection Changed"),
                             QStringLiteral("Nothing was synchronized. Review the connected console and synchronize again."));
        return;
    }
    const auto consoleType = confirmation.console;

    tasks::SyncOptions opts;
    opts.maxGamesPerFolder = settings_.maxGamesPerFolder;
    opts.separateGameStorage = true;
    opts.customFolders.load(
        games::FolderStructure::pathForLibrary(library_->libraryDir(), consoleType));

    if (!approved.matches(*library_)) {
        QMessageBox::warning(this, QStringLiteral("Synchronization Stopped"),
            QStringLiteral("The confirmed selection changed. Check the library and retry."));
        return;
    }
    const QString libDir = library_->libraryDir();
    const QStringList pendingDeletes = library_->pendingDeleteCodes();
    const bool canAutoImport = games::canRunAutomaticImport(
        library_->isTombstoneStateDamaged(),
        library_->isDeletionStateBusy(),
        library_->isPendingDeleteStateDamaged());
    const QSet<QString> skipCodes = games::computeAutoImportSkipCodes(
        library_->tombstonedCodes(), library_->pendingDeleteCodeSet());

    runAsyncTask(QStringLiteral("Synchronizing games..."), [this, confirmation, approved, opts, libDir, consoleType, pendingDeletes, canAutoImport, skipCodes](core::TaskContext& ctx) {
        if (!manager_->shell()->isOnline() || !confirmation.matches(manager_->info(), manager_->shell()->sessionId())) {
            ctx.log(QStringLiteral("Console connection changed. Please reconnect and retry."));
            return false;
        }
        const auto pin = manager_->shell()->pinSession(confirmation.sessionId);
        // Check quickly if the console has any custom games missing locally before pulling a full archive
        ctx.setStatus(QStringLiteral("Checking console for unimported games..."));
        bool preListOk = false;
        const QSet<QString> preRemoteCodes = tasks::SyncTasks::listRemoteGameCodes(manager_, &preListOk);
        if (!preListOk) {
            ctx.log(QStringLiteral("Failed to read games currently on console; aborting synchronization."));
            return false;
        }
        if (canAutoImport) {
            bool hasMissingRemoteGames = false;
            for (const QString& code : preRemoteCodes) {
                if (!games::isDeletionTrackableCode(code) || skipCodes.contains(code)) {
                    continue;
                }
                if (!QFileInfo::exists(QDir(libDir).filePath(code + QLatin1Char('/') + code + QStringLiteral(".desktop")))) {
                    hasMissingRemoteGames = true;
                    break;
                }
            }
            bool preImportOk = true;
            if (hasMissingRemoteGames) {
                tasks::StagedImportResult imported;
                preImportOk = tasks::SyncTasks::importGamesFromConsole(manager_, libDir, ctx, true, skipCodes, {}, &imported);
                preImportOk = tasks::SyncTasks::shouldMarkInitialImportComplete(
                    true, preImportOk, ctx.isCancelled(), imported);
            }
            if (!tasks::SyncTasks::shouldProceedWithSyncAfterPreImport(
                    hasMissingRemoteGames, preImportOk, ctx.isCancelled())) {
                if (!ctx.isCancelled()) {
                    ctx.log(QStringLiteral("Pre-sync import of missing console games failed; aborting synchronization."));
                }
                return false;
            }
            if (hasMissingRemoteGames) {
                QMetaObject::invokeMethod(library_, &games::GameLibrary::reload, Qt::QueuedConnection);
            }
        }

        games::GameLibrary syncLib(games::LibraryRole::PcLibrary, libDir);
        if (consoleType != syncLib.consoleType()) {
            syncLib.setConsoleType(consoleType);
        } else {
            syncLib.reload();
        }
        if (syncLib.isDeletionStateBusy()
            || syncLib.isTombstoneStateDamaged()
            || syncLib.isPendingDeleteStateDamaged()) {
            ctx.log(syncLib.isDeletionStateBusy()
                        ? QStringLiteral("Library state is busy (locked by another process); aborting sync.")
                        : QStringLiteral("Library deletion state is unreadable; aborting sync."));
            return false;
        }
        if (!approved.matches(syncLib)) {
            ctx.log(QStringLiteral("Selection or deletion state changed. Reload the library and retry synchronization."));
            return false;
        }
        for (const QString& code : pendingDeletes) {
            syncLib.setSelected(code, false, false);
        }

        tasks::SyncConsoleResult syncRes;
        bool ok = tasks::SyncTasks::syncToConsole(manager_, syncLib, ctx, opts, &syncRes);
        if (ok) {
            bool postListOk = false;
            auto codes = tasks::SyncTasks::listRemoteGameCodes(manager_, &postListOk);
            auto remoteFiles = tasks::SyncTasks::listRemoteGameFiles(manager_);
            const auto snap = manager_->info();

            // Intersect with UI-captured pendingDeletes so only codes verified absent BEFORE remount are finalized
            const QSet<QString> confirmedSet(syncRes.confirmedAbsentPendingCodes.begin(),
                                             syncRes.confirmedAbsentPendingCodes.end());
            QStringList toFinalize;
            QStringList unconfirmed;
            for (const QString& code : pendingDeletes) {
                if (confirmedSet.contains(code)) {
                    toFinalize.append(code);
                } else {
                    unconfirmed.append(code);
                }
            }
            const bool incompleteRemoval = !unconfirmed.isEmpty();
            if (incompleteRemoval) {
                ctx.log(QStringLiteral(
                    "Incomplete synchronization: %1 pending deletion(s) could not be confirmed removed from %2 and were kept in your library.")
                            .arg(unconfirmed.size())
                            .arg(syncRes.uploadPath));
            }

            QMetaObject::invokeMethod(
                this,
                [this, confirmation, preRemoteCodes, preListOk, codes, postListOk, remoteFiles, snap, toFinalize, unconfirmed, incompleteRemoval]() {
                    bool localFinalizeFailed = false;
                    int finalizedCount = 0;
                    if (!toFinalize.isEmpty()) {
                        finalizedCount = library_->finalizePendingDeletes(toFinalize);
                        localFinalizeFailed = (finalizedCount != toFinalize.size());
                    }
                    if (preListOk) {
                        library_->recordSeenCodes(preRemoteCodes);
                    }
                    if (postListOk) {
                        library_->recordSeenCodes(codes);
                    }
                    if (sessionCurrent(confirmation) && gamesPage_) {
                        gamesPage_->setRemoteSyncedCodes(codes, true);
                        gamesPage_->setRemoteGameFiles(remoteFiles);
                    }
                    updateSyncActionBadge();
                    if (sessionCurrent(confirmation)) updateConsoleMetricsUi(snap);
                    if (localFinalizeFailed) {
                        const QString msg = QStringLiteral(
                            "Games were removed from the console, but only %1 of %2 pending deletion(s) could be finalized locally. "
                            "Check disk permissions or locks and retry.")
                                                .arg(finalizedCount)
                                                .arg(toFinalize.size());
                        onLogMessage(msg);
                        QMessageBox::warning(this, QStringLiteral("Local Finalization Incomplete"), msg);
                    }
                    if (incompleteRemoval) {
                        QMessageBox::warning(
                            this,
                            QStringLiteral("Incomplete Synchronization"),
                            QStringLiteral(
                                "%1 game(s) marked for deletion could not be confirmed removed from the console. "
                                "Their local files and pending deletion status were preserved so you can retry or cancel.")
                                .arg(unconfirmed.size()));
                    }
                },
                Qt::QueuedConnection);
            return !incompleteRemoval;
        } else if (preListOk) {
            QMetaObject::invokeMethod(this, [this, preRemoteCodes]() {
                library_->recordSeenCodes(preRemoteCodes);
            }, Qt::QueuedConnection);
        }
        return ok;
    },
    TaskCancelPolicy::FileOperation,
    QStringLiteral("Stopping synchronization now may leave the console's game list or menus partially updated until you synchronize again."));
}

void MainWindow::onImportUsbGamesClicked() {
    if (taskRunner_->isRunning() || !ensureTargetConsoleSelected(QStringLiteral("importing USB games"))) return;
    const auto target = library_->consoleType();
    const auto libDir = library_->libraryDir();
    const auto taskId = taskRunner_->currentTaskId();
    const auto current = [&] {
        return !taskRunner_->isRunning() && taskRunner_->currentTaskId() == taskId
            && target == library_->consoleType() && libDir == library_->libraryDir();
    };
    const auto root = QFileDialog::getExistingDirectory(
        this, QStringLiteral("Select USB Drive Root Folder"), QDir::homePath());
    if (root.isEmpty() || !current()) return;

    QMessageBox confirm(QMessageBox::Question, QStringLiteral("Import Games from USB"),
        QStringLiteral("Import custom games for %1 from %2?").arg(core::consoleTypeDisplayName(target), root),
        QMessageBox::Yes | QMessageBox::Cancel, this);
    confirm.setTextFormat(Qt::PlainText);
    confirm.setInformativeText(QStringLiteral(
        "Only import games from a trusted drive. Existing PC copies will be kept. "
        "Matching deleted games will be restored and selected. The drive will stay unchanged."));
    confirm.setDefaultButton(QMessageBox::Cancel);
    if (confirm.exec() != QMessageBox::Yes || !current()) return;

    runAsyncTask(QStringLiteral("Importing USB games..."), [this, root, target, libDir](core::TaskContext& ctx) {
        const auto result = tasks::importUsbGames(root, target, libDir, ctx);
        QMetaObject::invokeMethod(this, [this, libDir, result] {
            if (library_->libraryDir() == libDir && (!result.added.isEmpty() || !result.restored.isEmpty()))
                library_->reload();
            if (closingAfterCancel_ || result.cancelled) return;
            if (!result.failed.isEmpty()) {
                QMessageBox::warning(this, QStringLiteral("USB Import Issues"),
                    result.summary() + QStringLiteral("\nSee the Activity Log for details."));
            } else if (result.added.isEmpty() && result.restored.isEmpty()) {
                QMessageBox::information(this, QStringLiteral("No New USB Games"), result.summary());
            }
        }, Qt::QueuedConnection);
        return result.ok();
    }, TaskCancelPolicy::FileOperation,
    QStringLiteral("Games already imported will remain in the PC library. The drive will stay unchanged."));
}

void MainWindow::onExportGamesClicked() {
    if (taskRunner_->isRunning() || !ensureTargetConsoleSelected(QStringLiteral("exporting games"))) return;
    const QString dir = QFileDialog::getExistingDirectory(
        this, QStringLiteral("Select USB Drive Root Folder"), QDir::homePath());
    if (dir.isEmpty() || taskRunner_->isRunning()) return;

    const auto target = library_->consoleType();
    const QString libDir = library_->libraryDir();
    tasks::SyncOptions opts;
    opts.maxGamesPerFolder = settings_.maxGamesPerFolder;
    const auto folders = games::FolderStructure::pathForLibrary(libDir, target);
    if (QFileInfo::exists(folders) && !opts.customFolders.load(folders)) {
        QMessageBox::warning(this, QStringLiteral("USB Export"), QStringLiteral("Cannot read the folder layout."));
        return;
    }
    QSet<QString> checked;
    for (const auto& game : library_->games()) {
        if (!game.isOriginal && game.selected && !library_->isPendingDelete(game.code)) checked.insert(game.code);
    }

    auto plan = std::make_shared<tasks::UsbExportPlan>();
    runAsyncTask(QStringLiteral("Checking USB export..."), [plan, dir, libDir, target, checked, opts](core::TaskContext& ctx) {
        *plan = tasks::previewLibraryExport(dir, target, libDir, checked, opts, ctx);
        return true;
    }, TaskCancelPolicy::ReadOnly, QString());
    // start() emits started synchronously, finished is queued to the GUI.
    pendingUsbExport_ = std::move(plan);
}

void MainWindow::showUsbExportPreview(quint64 taskId, std::shared_ptr<const tasks::UsbExportPlan> plan) {
    // Each modal dialog runs a nested event loop. A new task can start and
    // finish inside it, so recheck the sequence even when the runner is idle.
    const auto stillCurrent = [this, taskId, &plan] {
        if (closingAfterCancel_ || !isVisible() || taskRunner_->isCancelled()) return false;
        if (taskRunner_->currentTaskId() != taskId || taskRunner_->isRunning()
            || library_->consoleType() != plan->target) {
            onLogMessage(QStringLiteral("Workspace changed. Preview USB export again."));
            return false;
        }
        return true;
    };
    if (!stillCurrent()) return;
    QMessageBox box(QMessageBox::Question, QStringLiteral("Preview USB Export"),
        QStringLiteral("%1\n%2\n\nFiles to add: %3\nUpdate: %4\nRemove: %5\n"
                       "Adopt identical files: %6\nConflicts: %7\n\nCopy %8 with %9 available.")
            .arg(core::consoleTypeDisplayName(plan->target), plan->base)
            .arg(plan->additions.size()).arg(plan->updates.size()).arg(plan->removals.size())
            .arg(plan->adopted.size()).arg(plan->conflicts.size())
            .arg(formatTransferBytes(plan->bytesToCopy), formatTransferBytes(plan->available)),
        QMessageBox::Apply | QMessageBox::Cancel, this);
    box.setTextFormat(Qt::PlainText);
    box.setDefaultButton(QMessageBox::Cancel);
    QStringList details;
    for (const auto& path : plan->additions) details << QStringLiteral("Add %1").arg(path);
    for (const auto& path : plan->updates) details << QStringLiteral("Update %1").arg(path);
    for (const auto& path : plan->removals) details << QStringLiteral("Remove %1").arg(path);
    for (const auto& path : plan->adopted) details << QStringLiteral("Adopt %1").arg(path);
    if (!details.isEmpty()) box.setDetailedText(details.join('\n'));
    QStringList notes{QStringLiteral("Filesystem: %1").arg(plan->filesystem)};
    if (!plan->compatibilityWarning.isEmpty()) notes << plan->compatibilityWarning;
    if (!plan->journal.isEmpty()) notes << QStringLiteral("Resuming an interrupted export.");
    box.setInformativeText(notes.join('\n'));
    if (box.exec() != QMessageBox::Apply || !stillCurrent()) return;
    if (!plan->conflicts.isEmpty()) {
        QStringList conflicts;
        for (const auto& path : plan->conflicts) {
            conflicts << (plan->desired.contains(path) ? QStringLiteral("Replace %1")
                                                     : QStringLiteral("Delete %1")).arg(path);
        }
        QMessageBox warning(QMessageBox::Warning, QStringLiteral("USB File Conflicts"),
            QStringLiteral("%1 modified or unrecognized file(s) will be replaced or deleted. "
                           "Review the details before allowing these changes.").arg(conflicts.size()),
            QMessageBox::Yes | QMessageBox::Cancel, this);
        warning.setDetailedText(conflicts.join('\n'));
        warning.setTextFormat(Qt::PlainText);
        warning.setDefaultButton(QMessageBox::Cancel);
        if (warning.exec() != QMessageBox::Yes || !stillCurrent()) return;
    }
    runAsyncTask(QStringLiteral("Exporting games to USB..."), [plan](core::TaskContext& ctx) {
        tasks::applyUsbExport(*plan, true, ctx);
        return true;
    }, TaskCancelPolicy::FileOperation,
    QStringLiteral("Completed files will remain on the drive. Export again to finish."));
}

void MainWindow::promptConsoleImportAndContinue(const PendingConsoleImportPrompt& prompt) {
    const auto stillCurrent = [&] {
        const auto* shell = manager_->shell();
        if (prompt.matches(manager_->info(), shell->isOnline() ? shell->sessionId() : 0,
                           library_->libraryDir())) return true;
        QMessageBox::warning(this, QStringLiteral("Import Stopped"),
            QStringLiteral("The console connection or library changed. Scan the console again."));
        return false;
    };
    if (!stillCurrent()) return;
    const auto& remoteCodes = prompt.remoteCodes;
    if (library_->isDeletionStateBusy() && !promptBusyDeletionState()) {
        return;
    }
    if ((library_->isTombstoneStateDamaged() || library_->isPendingDeleteStateDamaged())
        && !promptDamagedDeletionState(true)) {
        return;
    }
    if (!stillCurrent()) return;
    library_->recordSeenCodes(remoteCodes);
    QSet<QString> deletedOnConsole = games::computeRestorableDeletedCodes(
        remoteCodes, library_->tombstonedCodes());
    for (const QString& code : library_->pendingDeleteCodes()) {
        if (remoteCodes.contains(code)) {
            deletedOnConsole.insert(code);
        }
    }

    QSet<QString> skipCodes;
    bool restoreDeleted = false;
    if (!deletedOnConsole.isEmpty()) {
        QMessageBox box(this);
        box.setWindowTitle(QStringLiteral("Restore Deleted Games?"));
        box.setIcon(QMessageBox::Question);
        box.setText(QStringLiteral(
            "%1 previously deleted game(s) are on this console. Restore them to your library?")
                        .arg(deletedOnConsole.size()));
        auto* restoreBtn = box.addButton(QStringLiteral("Restore All"), QMessageBox::AcceptRole);
        auto* skipBtn = box.addButton(QStringLiteral("Skip Deleted"), QMessageBox::ActionRole);
        auto* cancelBtn = box.addButton(QMessageBox::Cancel);
        box.setDefaultButton(cancelBtn);
        box.exec();

        if (box.clickedButton() == cancelBtn) {
            return;
        }
        if (box.clickedButton() == restoreBtn) {
            restoreDeleted = true;
        } else if (box.clickedButton() == skipBtn) {
            restoreDeleted = false;
        } else {
            return;
        }
    }
    if (!restoreDeleted) {
        skipCodes = games::computeAutoImportSkipCodes(
            library_->tombstonedCodes(), library_->pendingDeleteCodeSet());
    }

    if (!stillCurrent()) return;
    const QSet<QString> allowedRestoreCodes = restoreDeleted ? deletedOnConsole : QSet<QString>{};
    runAsyncTask(
        QStringLiteral("Importing games from console..."),
        [this, prompt, skipCodes, allowedRestoreCodes](core::TaskContext& importCtx) {
            const auto pin = manager_->shell()->pinSession(prompt.session.sessionId);
            if (!sessionCurrent(prompt.session)) {
                importCtx.log("Connection changed. Scan the console again.");
                return false;
            }
            tasks::StagedImportResult importRes;
            bool ok = tasks::SyncTasks::importGamesFromConsole(
                manager_, prompt.libDir, importCtx, false, skipCodes, allowedRestoreCodes, &importRes);
            const QSet<QString> publishedCodes = importRes.publishedCodes;
            if (ok || !publishedCodes.isEmpty()) {
                QMetaObject::invokeMethod(
                    this,
                    [this]() {
                        library_->reload();
                        updateSyncActionBadge();
                    },
                    Qt::QueuedConnection);
            }
            return ok;
        },
        TaskCancelPolicy::FileOperation,
        QStringLiteral("Stopping now may leave an incomplete local copy of your console's games until you import again."));
}

void MainWindow::onImportFromConsoleClicked() {
    if (!WaitingConsoleDialog::waitForConsole(manager_, WaitingConsoleDialog::Mode::SshOnline, this)) {
        return;
    }
    if (library_->isDeletionStateBusy() && !promptBusyDeletionState()) {
        return;
    }
    if ((library_->isTombstoneStateDamaged() || library_->isPendingDeleteStateDamaged())
        && !promptDamagedDeletionState(true)) {
        return;
    }

    const auto info = manager_->info();
    const core::ConsoleSession session{info.sshSessionId, info.detectedConsole};
    const QString libDir = library_->libraryDir();
    runAsyncTask(
        QStringLiteral("Checking console games..."),
        [this, session, libDir](core::TaskContext& ctx) {
            const auto pin = manager_->shell()->pinSession(session.sessionId);
            if (!sessionCurrent(session)) {
                ctx.log("Console not ready. Scan the console again.");
                return false;
            }
            ctx.setStatus(QStringLiteral("Reading games on console..."));
            bool listedOk = false;
            const QSet<QString> remoteCodes = tasks::SyncTasks::listRemoteGameCodes(manager_, &listedOk);
            if (ctx.isCancelled()) return false;
            if (!listedOk) {
                ctx.log(QStringLiteral("Failed to read games from console."));
                return false;
            }
            QMetaObject::invokeMethod(
                this,
                [this, session, libDir, remoteCodes]() {
                    pendingConsoleImportPrompt_ = PendingConsoleImportPrompt{session, libDir, remoteCodes};
                },
                Qt::QueuedConnection);
            return true;
        },
        TaskCancelPolicy::ReadOnly);
}

void MainWindow::onRefreshModsClicked() {
    runAsyncTask(QStringLiteral("Loading installed modules..."), [this](core::TaskContext& ctx) {
        ctx.setStatus(QStringLiteral("Reading installed modules..."));
        const QStringList mods = manager_->getInstalledHmods();
        const QSet<QString> remoteBins = queryRemoteBinaries(manager_);
        const bool online = manager_->shell()->isOnline();
        QMetaObject::invokeMethod(this, [this, mods, remoteBins, online]() {
            modsList_->clear();
            for (const QString& m : mods) {
                auto* item = new QListWidgetItem(QIcon::fromTheme(QStringLiteral("extension-symbolic")), m, modsList_);
                Q_UNUSED(item);
            }
            modsHintLabel_->setText(
                mods.isEmpty()
                    ? QStringLiteral("No additional modules installed.")
                    : QStringLiteral("%1 installed module(s).").arg(mods.size()));
            library_->setRemoteBinaries(online ? remoteBins : QSet<QString>{});
            if (gamesPage_) {
                gamesPage_->setRemoteCoreEnvironment(online, remoteBins, mods);
            }
        }, Qt::QueuedConnection);
        return true;
    }, TaskCancelPolicy::ReadOnly);
}

void MainWindow::onMembootFelClicked() {
    if (!WaitingConsoleDialog::waitForConsole(manager_, WaitingConsoleDialog::Mode::Fel, this)) {
        return;
    }
    runAsyncTask(QStringLiteral("Booting recovery kernel..."), [this](core::TaskContext& ctx) {
        ctx.setStatus(QStringLiteral("Booting recovery kernel into console RAM..."));
        return manager_->membootViaFel();
    }, TaskCancelPolicy::FirmwareWrite);
}

void MainWindow::launchKernelFlashTask(bool isReset) {
    const QString taskTitle =
        isReset ? QStringLiteral("Resetting Hakchi...") : QStringLiteral("Installing Hakchi kernel...");
    runAsyncTask(taskTitle, [this, isReset](core::TaskContext& ctx) {
        return tasks::KernelTasks::installOrResetHakchi(manager_, isReset, ctx);
    }, TaskCancelPolicy::FirmwareWrite);
}

void MainWindow::startKernelInstallOrReset(bool isReset) {
    if (manager_->info().state == core::ConnectionState::Disconnected) {
        if (!WaitingConsoleDialog::waitForConsole(manager_, WaitingConsoleDialog::Mode::Fel, this)) {
            return;
        }
    }

    if (!manager_->assets().hasHakchiHmod()) {
        runAsyncTask(
            QStringLiteral("Downloading Hakchi kernel package..."),
            [this, isReset](core::TaskContext& ctx) {
                ctx.setStatus(QStringLiteral("Downloading Hakchi kernel package..."));
                if (!manager_->assets().downloadLatestHakchiHmod(
                        [&ctx](const QString& m) { ctx.log(m); },
                        [&ctx]() { return ctx.isCancelled(); })) {
                    return false;
                }
                if (ctx.isCancelled()) {
                    return false;
                }
                const bool needsDetached = manager_->shell()->isOnline()
                                           && manager_->info().state != core::ConnectionState::RecoveryMemboot;
                if (needsDetached && !manager_->assets().hasDetachedFallback()) {
                    ctx.log(QStringLiteral("Required detached-fallback asset could not be downloaded for SSH recovery."));
                    return false;
                }
                QMetaObject::invokeMethod(
                    this,
                    [this, isReset]() { pendingKernelFlashIsReset_ = isReset; },
                    Qt::QueuedConnection);
                return true;
            },
            TaskCancelPolicy::FileOperation,
            QStringLiteral("Stopping now will abort the transfer and leave no output or an incomplete file."));
        return;
    }

    if (!settings_.checkKernelUpdates) {
        const bool needsDetached = manager_->shell()->isOnline()
                                   && manager_->info().state != core::ConnectionState::RecoveryMemboot;
        if (needsDetached && !manager_->assets().hasDetachedFallback()) {
            runAsyncTask(
                QStringLiteral("Downloading recovery assets..."),
                [this, isReset](core::TaskContext& ctx) {
                    const bool ok = manager_->assets().downloadMissingSupplementalAssets(
                        [&ctx](const QString& m) { ctx.log(m); },
                        [&ctx]() { return ctx.isCancelled(); });
                    if (ctx.isCancelled()) {
                        return false;
                    }
                    if (!ok || !manager_->assets().hasDetachedFallback()) {
                        ctx.log(QStringLiteral("Required detached-fallback asset could not be downloaded for SSH recovery."));
                        return false;
                    }
                    QMetaObject::invokeMethod(
                        this,
                        [this, isReset]() { pendingKernelFlashIsReset_ = isReset; },
                        Qt::QueuedConnection);
                    return true;
                },
                TaskCancelPolicy::FileOperation,
                QStringLiteral("Stopping now will abort the transfer and leave no output or an incomplete file."));
            return;
        }
        launchKernelFlashTask(isReset);
        return;
    }

    runAsyncTask(
        QStringLiteral("Checking for Hakchi kernel updates..."),
        [this, isReset](core::TaskContext& ctx) {
            ctx.setStatus(QStringLiteral("Checking for Hakchi kernel updates..."));
            const auto upd = manager_->assets().checkForHakchiHmodUpdate(
                [&ctx]() { return ctx.isCancelled(); });
            if (ctx.isCancelled()) {
                return false;
            }
            if (upd.updateAvailable) {
                QMetaObject::invokeMethod(
                    this,
                    [this, isReset, upd]() { pendingKernelPrompt_ = PendingKernelPrompt{isReset, upd}; },
                    Qt::QueuedConnection);
                return true;
            }
            const bool needsDetached = manager_->shell()->isOnline()
                                       && manager_->info().state != core::ConnectionState::RecoveryMemboot;
            if (needsDetached && !manager_->assets().hasDetachedFallback()) {
                const bool ok = manager_->assets().downloadMissingSupplementalAssets(
                    [&ctx](const QString& m) { ctx.log(m); },
                    [&ctx]() { return ctx.isCancelled(); });
                if (ctx.isCancelled()) {
                    return false;
                }
                if (!ok || !manager_->assets().hasDetachedFallback()) {
                    ctx.log(QStringLiteral("Required detached-fallback asset could not be downloaded for SSH recovery."));
                    return false;
                }
            }
            QMetaObject::invokeMethod(
                this,
                [this, isReset]() { pendingKernelFlashIsReset_ = isReset; },
                Qt::QueuedConnection);
            return true;
        },
        TaskCancelPolicy::ReadOnly);
}

void MainWindow::promptKernelUpdateAndContinue(bool isReset, const core::HmodUpdateCheck& upd) {
    QString text = QStringLiteral("A newer Hakchi kernel package is available online.");
    if (upd.localModifiedUtc.isValid() && upd.remoteModifiedUtc.isValid()) {
        const QLocale loc = QLocale::system();
        text += QStringLiteral("\n\nCached: %1\nAvailable: %2")
                    .arg(loc.toString(upd.localModifiedUtc.toLocalTime(), QLocale::ShortFormat),
                         loc.toString(upd.remoteModifiedUtc.toLocalTime(), QLocale::ShortFormat));
    }
    text += QStringLiteral("\n\nDownload the newer package before continuing?");

    const auto reply = QMessageBox::question(
        this,
        QStringLiteral("Kernel Package Update"),
        text,
        QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel,
        QMessageBox::Yes);
    if (reply != QMessageBox::Yes && reply != QMessageBox::No) {
        return;
    }

    if (reply == QMessageBox::Yes) {
        runAsyncTask(
            QStringLiteral("Downloading updated Hakchi kernel package..."),
            [this, isReset](core::TaskContext& ctx) {
                ctx.setStatus(QStringLiteral("Downloading updated Hakchi kernel package..."));
                if (!manager_->assets().downloadLatestHakchiHmod(
                        [&ctx](const QString& m) { ctx.log(m); },
                        [&ctx]() { return ctx.isCancelled(); })) {
                    return false;
                }
                if (ctx.isCancelled()) {
                    return false;
                }
                const bool needsDetached = manager_->shell()->isOnline()
                                           && manager_->info().state != core::ConnectionState::RecoveryMemboot;
                if (needsDetached && !manager_->assets().hasDetachedFallback()) {
                    ctx.log(QStringLiteral("Required detached-fallback asset could not be downloaded for SSH recovery."));
                    return false;
                }
                QMetaObject::invokeMethod(
                    this,
                    [this, isReset]() { pendingKernelFlashIsReset_ = isReset; },
                    Qt::QueuedConnection);
                return true;
            },
            TaskCancelPolicy::FileOperation,
            QStringLiteral("Stopping now will abort the transfer and leave no output or an incomplete file."));
        return;
    }

    const bool needsDetached = manager_->shell()->isOnline()
                               && manager_->info().state != core::ConnectionState::RecoveryMemboot;
    if (needsDetached && !manager_->assets().hasDetachedFallback()) {
        runAsyncTask(
            QStringLiteral("Downloading recovery assets..."),
            [this, isReset](core::TaskContext& ctx) {
                const bool ok = manager_->assets().downloadMissingSupplementalAssets(
                    [&ctx](const QString& m) { ctx.log(m); },
                    [&ctx]() { return ctx.isCancelled(); });
                if (ctx.isCancelled()) {
                    return false;
                }
                if (!ok || !manager_->assets().hasDetachedFallback()) {
                    ctx.log(QStringLiteral("Required detached-fallback asset could not be downloaded for SSH recovery."));
                    return false;
                }
                QMetaObject::invokeMethod(
                    this,
                    [this, isReset]() { pendingKernelFlashIsReset_ = isReset; },
                    Qt::QueuedConnection);
                return true;
            },
            TaskCancelPolicy::FileOperation,
            QStringLiteral("Stopping now will abort the transfer and leave no output or an incomplete file."));
        return;
    }

    launchKernelFlashTask(isReset);
}

void MainWindow::onInstallKernelClicked() {
    auto reply = QMessageBox::question(
        this, QStringLiteral("Install / Repair Kernel"),
        QStringLiteral("Install or repair the custom Hakchi kernel on your console?"),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
    if (reply != QMessageBox::Yes) return;

    startKernelInstallOrReset(false);
}

void MainWindow::onResetKernelClicked() {
    auto reply = QMessageBox::warning(
        this, QStringLiteral("Reset Hakchi"),
        QStringLiteral("Reset Hakchi modules and reinstall the custom kernel? Your saved games will remain intact."),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
    if (reply != QMessageBox::Yes) return;

    startKernelInstallOrReset(true);
}

void MainWindow::onUninstallKernelClicked() {
    auto reply = QMessageBox::warning(
        this, QStringLiteral("Uninstall Hakchi"),
        QStringLiteral("Restore the original stock kernel and remove Hakchi from your console?"),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
    if (reply != QMessageBox::Yes) return;

    if (manager_->info().state == core::ConnectionState::Disconnected) {
        if (!WaitingConsoleDialog::waitForConsole(manager_, WaitingConsoleDialog::Mode::Fel, this)) {
            return;
        }
    }
    QString fallbackKernel = QFileDialog::getOpenFileName(
        this, QStringLiteral("Select Original Kernel Backup (optional if stored on console)"),
        QDir::homePath(), QStringLiteral("Kernel Image (*.img);;All Files (*)"));

    runAsyncTask(QStringLiteral("Uninstalling Hakchi..."), [this, fallbackKernel](core::TaskContext& ctx) {
        return tasks::KernelTasks::uninstallHakchi(manager_, fallbackKernel, false, ctx);
    }, TaskCancelPolicy::FirmwareWrite);
}

void MainWindow::onFactoryResetClicked() {
    auto reply = QMessageBox::critical(
        this, QStringLiteral("Factory Reset"),
        QStringLiteral("This will restore the stock kernel, uninstall Hakchi, and ERASE all added games and save states on the console.\n\nContinue?"),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
    if (reply != QMessageBox::Yes) return;

    if (manager_->info().state == core::ConnectionState::Disconnected) {
        if (!WaitingConsoleDialog::waitForConsole(manager_, WaitingConsoleDialog::Mode::Fel, this)) {
            return;
        }
    }
    QString fallbackKernel = QFileDialog::getOpenFileName(
        this, QStringLiteral("Select Original Kernel Backup (optional if stored on console)"),
        QDir::homePath(), QStringLiteral("Kernel Image (*.img);;All Files (*)"));

    runAsyncTask(QStringLiteral("Factory resetting console..."), [this, fallbackKernel](core::TaskContext& ctx) {
        return tasks::KernelTasks::uninstallHakchi(manager_, fallbackKernel, true, ctx);
    }, TaskCancelPolicy::FirmwareWrite);
}

void MainWindow::onFlashNormalUbootClicked() {
    auto reply = QMessageBox::question(
        this, QStringLiteral("Flash U-Boot (Normal Mode)"),
        QStringLiteral("Flash Normal mode U-Boot (disables SD card boot)?"),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
    if (reply != QMessageBox::Yes) return;

    if (!WaitingConsoleDialog::waitForConsole(manager_, WaitingConsoleDialog::Mode::SshAny, this)) {
        return;
    }
    runAsyncTask(QStringLiteral("Flashing Normal U-Boot..."), [this](core::TaskContext& ctx) {
        return tasks::KernelTasks::flashUboot(manager_, core::UbootType::Normal, ctx);
    }, TaskCancelPolicy::FirmwareWrite);
}

void MainWindow::onFlashSdUbootClicked() {
    auto reply = QMessageBox::question(
        this, QStringLiteral("Flash U-Boot (SD Mode)"),
        QStringLiteral("Flash SD-enabled U-Boot?"),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
    if (reply != QMessageBox::Yes) return;

    if (!WaitingConsoleDialog::waitForConsole(manager_, WaitingConsoleDialog::Mode::SshAny, this)) {
        return;
    }
    runAsyncTask(QStringLiteral("Flashing SD U-Boot..."), [this](core::TaskContext& ctx) {
        return tasks::KernelTasks::flashUboot(manager_, core::UbootType::SD, ctx);
    }, TaskCancelPolicy::FirmwareWrite);
}

void MainWindow::onDumpStockKernelClicked() {
    if (!WaitingConsoleDialog::waitForConsole(manager_, WaitingConsoleDialog::Mode::SshAny, this)) {
        return;
    }
    QString defaultName = QDir::home().filePath(QStringLiteral("snes_stock_kernel.img"));
    QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("Save Stock Kernel Dump"), defaultName,
        QStringLiteral("Kernel Image (*.img);;All Files (*)"));
    if (path.isEmpty()) return;

    runAsyncTask(
        QStringLiteral("Dumping stock kernel..."),
        [this, path](core::TaskContext& ctx) {
            return tasks::BackupTasks::dumpStockKernel(manager_, path, ctx);
        },
        TaskCancelPolicy::FileOperation,
        QStringLiteral("Stopping now will abort the transfer and leave no output or an incomplete file."));
}

void MainWindow::onOpenSaveStateManagerClicked() {
    if (!WaitingConsoleDialog::waitForConsole(manager_, WaitingConsoleDialog::Mode::SshOnline, this)) {
        return;
    }
    QMap<QString, QString> gameNames;
    for (const auto& g : library_->games()) {
        gameNames.insert(g.code, g.desktop.name);
    }
    SaveStateDialog dlg(manager_, gameNames, this);
    dlg.exec();
    if (manager_->shell()->isOnline() && !taskRunner_->isRunning()) {
        runAsyncTask(QStringLiteral("Refreshing storage usage..."), [this](core::TaskContext& ctx) {
            ctx.setStatus(QStringLiteral("Refreshing storage usage..."));
            manager_->refreshMemoryStats();
            const auto snap = manager_->info();
            QMetaObject::invokeMethod(this, [this, snap]() {
                updateConsoleMetricsUi(snap);
            }, Qt::QueuedConnection);
            return true;
        }, TaskCancelPolicy::ReadOnly);
    }
}

void MainWindow::onOpenFolderManagerClicked() {
    if (!ensureTargetConsoleSelected(QStringLiteral("managing folders"))) {
        return;
    }
    const QString path = games::FolderStructure::pathForLibrary(library_->libraryDir(), library_->consoleType());
    games::FolderStructure structure;
    structure.load(path);

    FolderManagerDialog dlg(structure, library_->games(), this);
    if (dlg.exec() == QDialog::Accepted && !dlg.resultStructure().save(path)) {
        QMessageBox::warning(this, QStringLiteral("Folder Manager"),
                             QStringLiteral("Could not save the folder layout to %1.").arg(path));
    }
}

void MainWindow::onOpenControllerBridgeClicked() {
    if (!WaitingConsoleDialog::waitForConsole(manager_, WaitingConsoleDialog::Mode::SshOnline, this)) {
        return;
    }
    ControllerBridgeDialog dlg(manager_, this);
    dlg.exec();
}

void MainWindow::onTakeScreenshotClicked() {
    if (!WaitingConsoleDialog::waitForConsole(manager_, WaitingConsoleDialog::Mode::SshOnline, this)) {
        return;
    }
    ScreenshotDialog dlg(manager_, this);
    dlg.exec();
}

void MainWindow::onOpenConsoleShellClicked() {
    if (!WaitingConsoleDialog::waitForConsole(manager_, WaitingConsoleDialog::Mode::SshAny, this)) {
        return;
    }
    const QString ip = manager_->shell()->ipAddress();
    const uint16_t port = manager_->shell()->port();
    const QStringList sshArgs = {
        QStringLiteral("-o"), QStringLiteral("StrictHostKeyChecking=no"),
        QStringLiteral("-o"), QStringLiteral("UserKnownHostsFile=/dev/null"),
        QStringLiteral("-p"), QString::number(port),
        QStringLiteral("root@%1").arg(ip),
    };

    const QVector<QPair<QString, QStringList>> terminals = {
        {QStringLiteral("konsole"), QStringList{QStringLiteral("-e"), QStringLiteral("ssh")} + sshArgs},
        {QStringLiteral("alacritty"), QStringList{QStringLiteral("-e"), QStringLiteral("ssh")} + sshArgs},
        {QStringLiteral("kitty"), QStringList{QStringLiteral("ssh")} + sshArgs},
        {QStringLiteral("gnome-terminal"), QStringList{QStringLiteral("--"), QStringLiteral("ssh")} + sshArgs},
        {QStringLiteral("xfce4-terminal"), QStringList{QStringLiteral("-e"), QStringLiteral("ssh ") + sshArgs.join(QLatin1Char(' '))}},
        {QStringLiteral("xterm"), QStringList{QStringLiteral("-e"), QStringLiteral("ssh")} + sshArgs},
    };

    for (const auto& term : terminals) {
        if (!QStandardPaths::findExecutable(term.first).isEmpty()) {
            if (QProcess::startDetached(term.first, term.second)) {
                return;
            }
        }
    }

    QMessageBox::information(
        this, QStringLiteral("Open Console Shell"),
        QStringLiteral("No supported terminal emulator found.\nConnect manually with:\nssh -p %1 root@%2")
            .arg(port)
            .arg(ip));
}

void MainWindow::onOpenConsoleFilesClicked() {
    if (!WaitingConsoleDialog::waitForConsole(manager_, WaitingConsoleDialog::Mode::SshAny, this)) {
        return;
    }
    const QString ip = manager_->shell()->ipAddress();
    const uint16_t port = manager_->shell()->port();
    const QUrl url(QStringLiteral("sftp://root@%1:%2/var/lib/hakchi").arg(ip).arg(port));
    if (!QDesktopServices::openUrl(url)) {
        QMessageBox::warning(this, QStringLiteral("Open Console Files"),
                             QStringLiteral("Could not open %1 in file manager.").arg(url.toString()));
    }
}

void MainWindow::onChangeBootSplashClicked() {
    const QString imgPath = QFileDialog::getOpenFileName(
        this, QStringLiteral("Select Boot Splash Image"), QDir::homePath(),
        QStringLiteral("Images (*.png *.jpg *.jpeg *.bmp *.webp);;All Files (*)"));
    if (imgPath.isEmpty()) return;

    if (!WaitingConsoleDialog::waitForConsole(manager_, WaitingConsoleDialog::Mode::SshOnline, this)) {
        return;
    }
    runAsyncTask(QStringLiteral("Updating boot splash..."), [this, imgPath](core::TaskContext& ctx) {
        return tasks::ConsoleToolsTasks::setBootSplash(manager_, imgPath, ctx);
    }, TaskCancelPolicy::FirmwareWrite);
}

void MainWindow::onSaveBootSplashClicked() {
    const QString destPath = QFileDialog::getSaveFileName(
        this, QStringLiteral("Save Current Boot Splash"),
        QDir::home().filePath(QStringLiteral("boot.png")),
        QStringLiteral("PNG Images (*.png);;All Files (*)"));
    if (destPath.isEmpty()) return;

    if (!WaitingConsoleDialog::waitForConsole(manager_, WaitingConsoleDialog::Mode::SshOnline, this)) {
        return;
    }
    runAsyncTask(QStringLiteral("Fetching boot splash..."),
                 [this, destPath](core::TaskContext& ctx) {
                     return tasks::ConsoleToolsTasks::fetchBootSplash(manager_, destPath, ctx);
                 },
                 TaskCancelPolicy::FileOperation,
                 QStringLiteral("Stopping now will abort the transfer and leave no output or an incomplete file."));
}

void MainWindow::onDisableBootSplashClicked() {
    if (!WaitingConsoleDialog::waitForConsole(manager_, WaitingConsoleDialog::Mode::SshOnline, this)) {
        return;
    }
    runAsyncTask(QStringLiteral("Disabling boot splash..."), [this](core::TaskContext& ctx) {
        return tasks::ConsoleToolsTasks::disableBootSplash(manager_, ctx);
    }, TaskCancelPolicy::FirmwareWrite);
}

void MainWindow::onResetBootSplashClicked() {
    if (!WaitingConsoleDialog::waitForConsole(manager_, WaitingConsoleDialog::Mode::SshOnline, this)) {
        return;
    }
    runAsyncTask(QStringLiteral("Resetting boot splash..."), [this](core::TaskContext& ctx) {
        return tasks::ConsoleToolsTasks::resetBootSplash(manager_, ctx);
    }, TaskCancelPolicy::FirmwareWrite);
}

void MainWindow::onFlashUserPartitionClicked() {
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("Select User Data Backup (.tar or raw image)"), QDir::homePath(),
        QStringLiteral("User Data Backups (*.tar *.img *.bin);;All Files (*)"));
    if (path.isEmpty()) return;

    if (QMessageBox::warning(
            this, QStringLiteral("Flash User Data Partition"),
            QStringLiteral("Overwrite the console's user data partition with:\n%1?\n\nExisting games and saves on the console will be replaced.")
                .arg(path),
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes) {
        return;
    }

    if (!WaitingConsoleDialog::waitForConsole(manager_, WaitingConsoleDialog::Mode::SshAny, this)) {
        return;
    }
    runAsyncTask(QStringLiteral("Flashing user data partition..."), [this, path](core::TaskContext& ctx) {
        return tasks::KernelTasks::flashUserPartition(manager_, path, ctx);
    }, TaskCancelPolicy::FirmwareWrite);
}

void MainWindow::onFlashKernelImageClicked() {
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("Select Kernel Image (.img)"), QDir::homePath(),
        QStringLiteral("Kernel Image (*.img);;All Files (*)"));
    if (path.isEmpty()) return;

    if (QMessageBox::warning(
            this, QStringLiteral("Flash Kernel Image"),
            QStringLiteral("Flash kernel image:\n%1\nto the console?").arg(path),
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes) {
        return;
    }

    if (!WaitingConsoleDialog::waitForConsole(manager_, WaitingConsoleDialog::Mode::SshAny, this)) {
        return;
    }
    runAsyncTask(QStringLiteral("Flashing kernel image..."), [this, path](core::TaskContext& ctx) {
        return tasks::KernelTasks::flashKernelImage(manager_, path, ctx);
    }, TaskCancelPolicy::FirmwareWrite);
}

void MainWindow::onDumpSystemPartitionClicked() {
    if (!WaitingConsoleDialog::waitForConsole(manager_, WaitingConsoleDialog::Mode::SshAny, this)) {
        return;
    }
    const QString defaultName = QDir::home().filePath(QStringLiteral("snes_system.hsqs"));
    const QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("Save System Partition Dump"), defaultName,
        QStringLiteral("SquashFS Image (*.hsqs);;All Files (*)"));
    if (path.isEmpty()) return;

    runAsyncTask(
        QStringLiteral("Dumping system partition..."),
        [this, path](core::TaskContext& ctx) {
            return tasks::BackupTasks::dumpSystemPartition(manager_, path, ctx);
        },
        TaskCancelPolicy::FileOperation,
        QStringLiteral("Stopping now will abort the transfer and leave no output or an incomplete file."));
}

void MainWindow::onFlashSystemPartitionClicked() {
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("Select System Partition Image (.hsqs)"), QDir::homePath(),
        QStringLiteral("SquashFS Image (*.hsqs);;All Files (*)"));
    if (path.isEmpty()) return;

    if (QMessageBox::warning(
            this, QStringLiteral("Flash System Partition"),
            QStringLiteral("Overwrite the console's system rootfs partition with:\n%1?").arg(path),
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes) {
        return;
    }

    if (!WaitingConsoleDialog::waitForConsole(manager_, WaitingConsoleDialog::Mode::SshAny, this)) {
        return;
    }
    runAsyncTask(QStringLiteral("Flashing system partition..."), [this, path](core::TaskContext& ctx) {
        return tasks::KernelTasks::flashSystemPartition(manager_, path, ctx);
    }, TaskCancelPolicy::FirmwareWrite);
}

void MainWindow::onFormatUserDataClicked() {
    if (QMessageBox::critical(
            this, QStringLiteral("Format User Data Partition"),
            QStringLiteral("This will ERASE all added games, installed modules, and save states on the console's user data partition.\n\nContinue?"),
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes) {
        return;
    }

    if (!WaitingConsoleDialog::waitForConsole(manager_, WaitingConsoleDialog::Mode::SshAny, this)) {
        return;
    }
    runAsyncTask(QStringLiteral("Formatting user data partition..."), [this](core::TaskContext& ctx) {
        return tasks::KernelTasks::formatUserDataPartition(manager_, ctx);
    }, TaskCancelPolicy::FirmwareWrite);
}

void MainWindow::onRebootConsoleClicked() {
    if (!WaitingConsoleDialog::waitForConsole(manager_, WaitingConsoleDialog::Mode::SshAny, this)) {
        return;
    }

    const bool inRecovery = (manager_->info().state == core::ConnectionState::RecoveryMemboot);
    bool bootFromRecovery = false;
    if (inRecovery) {
        QMessageBox box(this);
        box.setWindowTitle(QStringLiteral("Reboot Console"));
        box.setIcon(QMessageBox::Question);
        box.setText(QStringLiteral("Console is currently in Recovery mode. Boot into normal mode or perform a full reboot?"));
        auto* bootBtn = box.addButton(QStringLiteral("Boot Normal Mode"), QMessageBox::AcceptRole);
        auto* rebootBtn = box.addButton(QStringLiteral("Reboot"), QMessageBox::ActionRole);
        box.addButton(QMessageBox::Cancel);
        box.exec();
        if (box.clickedButton() == bootBtn) {
            bootFromRecovery = true;
        } else if (box.clickedButton() != rebootBtn) {
            return;
        }
    } else {
        if (QMessageBox::question(
                this, QStringLiteral("Reboot Console"),
                QStringLiteral("Reboot the connected console now?"),
                QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Yes) != QMessageBox::Yes) {
            return;
        }
    }

    runAsyncTask(bootFromRecovery ? QStringLiteral("Booting console...") : QStringLiteral("Rebooting console..."),
                 [this, bootFromRecovery](core::TaskContext& ctx) {
                     return tasks::ConsoleToolsTasks::rebootConsole(manager_, bootFromRecovery, ctx);
                 },
                 TaskCancelPolicy::FirmwareWrite);
}

void MainWindow::onSaveKernelLogClicked() {
    if (!WaitingConsoleDialog::waitForConsole(manager_, WaitingConsoleDialog::Mode::SshAny, this)) {
        return;
    }
    const QString defaultName = QDir::home().filePath(QStringLiteral("hakchi_dmesg.txt"));
    const QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("Save Console Kernel Log"), defaultName,
        QStringLiteral("Text Files (*.txt);;All Files (*)"));
    if (path.isEmpty()) return;

    runAsyncTask(
        QStringLiteral("Saving console kernel log..."),
        [this, path](core::TaskContext& ctx) {
            return tasks::ConsoleToolsTasks::saveKernelLog(manager_, path, ctx);
        },
        TaskCancelPolicy::FileOperation,
        QStringLiteral("Stopping now will abort the transfer and leave no output or an incomplete file."));
}

void MainWindow::onSwitchFirmwareClicked() {
    if (!WaitingConsoleDialog::waitForConsole(manager_, WaitingConsoleDialog::Mode::SshOnline, this)) {
        return;
    }

    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("Switch Running Firmware"));
    dlg.resize(520, 320);

    auto* layout = new QVBoxLayout(&dlg);
    layout->setContentsMargins(14, 14, 14, 14);
    layout->setSpacing(10);

    auto* statusLbl = new QLabel(QStringLiteral("Scanning available firmwares..."), &dlg);
    layout->addWidget(statusLbl);

    auto* list = new QListWidget(&dlg);
    list->setAlternatingRowColors(true);
    layout->addWidget(list, 1);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    auto* switchBtn = buttons->button(QDialogButtonBox::Ok);
    switchBtn->setText(QStringLiteral("Switch Firmware"));
    switchBtn->setEnabled(false);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    connect(list, &QListWidget::itemSelectionChanged, &dlg, [list, switchBtn]() {
        auto* item = list->currentItem();
        switchBtn->setEnabled(item != nullptr && !item->data(Qt::UserRole + 1).toBool());
    });
    connect(list, &QListWidget::itemDoubleClicked, &dlg, [&dlg](QListWidgetItem* item) {
        if (item && !item->data(Qt::UserRole + 1).toBool()) {
            dlg.accept();
        }
    });
    layout->addWidget(buttons);

    QPointer<QDialog> dlgPtr(&dlg);
    QThread* scanThread = QThread::create([this, dlgPtr, list, statusLbl]() {
        QString err;
        const auto firmwares = tasks::ConsoleToolsTasks::listAvailableFirmwares(manager_, &err);
        if (!dlgPtr) return;
        QMetaObject::invokeMethod(dlgPtr.data(), [dlgPtr, list, statusLbl, firmwares, err]() {
            if (!dlgPtr) return;
            list->clear();
            if (!err.isEmpty()) {
                statusLbl->setText(err);
                return;
            }
            for (const auto& fw : firmwares) {
                const QString text = fw.current ? QStringLiteral("%1  [Current]").arg(fw.label) : fw.label;
                auto* item = new QListWidgetItem(text, list);
                item->setData(Qt::UserRole, fw.path);
                item->setData(Qt::UserRole + 1, fw.current);
                if (fw.current) {
                    QFont f = item->font();
                    f.setBold(true);
                    item->setFont(f);
                }
            }
            statusLbl->setText(QStringLiteral("Select a firmware image to boot:"));
            if (list->count() > 0) {
                list->setCurrentRow(0);
            }
        }, Qt::QueuedConnection);
    });
    scanThread->start();

    const int res = dlg.exec();
    scanThread->wait();
    delete scanThread;

    if (res != QDialog::Accepted || !list->currentItem()) return;
    const QString selectedPath = list->currentItem()->data(Qt::UserRole).toString();
    if (selectedPath.isEmpty()) return;

    runAsyncTask(QStringLiteral("Switching firmware..."), [this, selectedPath](core::TaskContext& ctx) {
        return tasks::ConsoleToolsTasks::switchFirmware(manager_, selectedPath, ctx);
    }, TaskCancelPolicy::FirmwareWrite);
}

void MainWindow::onTechnicalInfoClicked() {
    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("Technical Information"));
    dlg.resize(580, 440);

    auto* layout = new QVBoxLayout(&dlg);
    layout->setContentsMargins(14, 14, 14, 14);
    layout->setSpacing(10);

    auto* view = new QPlainTextEdit(&dlg);
    view->setReadOnly(true);
    view->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    const auto initialInfo = manager_->info();
    view->setPlainText(tasks::ConsoleToolsTasks::formatTechnicalInfo(initialInfo));
    layout->addWidget(view, 1);

    auto* footer = new QHBoxLayout();
    auto* copyBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("edit-copy-symbolic"),
                                                     QIcon::fromTheme(QStringLiteral("edit-copy"))),
                                    QStringLiteral("Copy"), &dlg);
    connect(copyBtn, &QPushButton::clicked, &dlg, [view]() {
        QApplication::clipboard()->setText(view->toPlainText());
    });
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dlg);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    footer->addWidget(copyBtn);
    footer->addStretch(1);
    footer->addWidget(buttons);
    layout->addLayout(footer);

    QThread* queryThread = nullptr;
    if (manager_->shell()->isOnline()) {
        QPointer<QDialog> dlgPtr(&dlg);
        queryThread = QThread::create([this, dlgPtr, view]() {
            const auto info = manager_->info();
            const auto nand = manager_->queryNandInfo();
            QStringList hmods;
            try {
                hmods = manager_->getInstalledHmods();
            } catch (...) {
            }
            const QString text = tasks::ConsoleToolsTasks::formatTechnicalInfo(info, nand, hmods);
            if (!dlgPtr) return;
            QMetaObject::invokeMethod(dlgPtr.data(), [dlgPtr, view, text]() {
                if (dlgPtr) view->setPlainText(text);
            }, Qt::QueuedConnection);
        });
        queryThread->start();
    }

    dlg.exec();
    if (queryThread) {
        queryThread->wait();
        delete queryThread;
    }
}

void MainWindow::onFetchMissingArtClicked() {
    fetchMissingArtForCodes({});
}

void MainWindow::fetchMissingArtForCodes(const QStringList& filterCodes) {
    struct Target { QString code; QString name; QString libretroSystem; };
    const QSet<QString> allowed(filterCodes.begin(), filterCodes.end());
    QVector<Target> missing;
    const auto fallbackConsole = library_->consoleType();
    for (const auto& g : library_->games()) {
        if (!g.isOriginal && g.coverPath.isEmpty() && (allowed.isEmpty() || allowed.contains(g.code))) {
            const QString sys = games::CoreRegistry::libretroSystemForGame(g.code, g.desktop.exec, fallbackConsole);
            missing.push_back({g.code, g.desktop.name, sys});
        }
    }
    if (missing.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("Fetch Missing Box Art"),
                                 QStringLiteral("All selected custom games already have box art."));
        return;
    }

    QPointer<games::GameLibrary> libPtr(library_);
    runAsyncTask(QStringLiteral("Fetching missing box art..."), [libPtr, missing](core::TaskContext& ctx) {
        auto& db = games::CartDatabase::instance();
        db.ensureLoaded();
        QNetworkAccessManager nam;
        int found = 0;

        auto downloadImage = [&](const QUrl& url) -> QImage {
            QNetworkRequest req(url);
            req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("cloverkit/0.1"));
            req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
            QNetworkReply* reply = nam.get(req);
            QEventLoop loop;
            QTimer timer;
            timer.setSingleShot(true);
            QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
            QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
            timer.start(6000);
            loop.exec();
            QImage img;
            if (reply->isFinished() && reply->error() == QNetworkReply::NoError) {
                img.loadFromData(reply->readAll());
            } else {
                reply->abort();
            }
            reply->deleteLater();
            return img;
        };

        for (int i = 0; i < missing.size(); ++i) {
            if (ctx.isCancelled()) return false;
            const auto& t = missing[i];
            ctx.setStatus(QStringLiteral("Fetching art (%1/%2): %3").arg(i + 1).arg(missing.size()).arg(t.name));
            ctx.setProgress(i, missing.size());

            QImage img;
            // 1. Try offline CartDatabase <cover> URL for SNES titles
            if (t.libretroSystem == QStringLiteral("Nintendo - Super Nintendo Entertainment System")) {
                const QStringList urls = db.findCoverUrlsByName(t.name);
                for (const QString& u : urls) {
                    img = downloadImage(QUrl(u));
                    if (!img.isNull()) break;
                }
            }
            // 2. Fallback to Libretro Thumbnails CDN (spaces percent-encoded)
            if (img.isNull()) {
                QString clean = t.name;
                clean.replace(QRegularExpression(QStringLiteral(R"([&*/:`<>?\\|"])")), QStringLiteral("_"));
                clean = clean.trimmed();
                const QString encodedSys = QString::fromLatin1(QUrl::toPercentEncoding(t.libretroSystem));
                for (const QString& region : {QStringLiteral(" (USA)"), QStringLiteral(" (Europe)"),
                                              QStringLiteral(" (Japan)"), QStringLiteral(" (USA, Europe)"),
                                              QString()}) {
                    const QString fileName = QStringLiteral("%1%2.png").arg(clean, region);
                    const QString encodedFile = QString::fromLatin1(QUrl::toPercentEncoding(fileName));
                    const QUrl url(QStringLiteral("https://thumbnails.libretro.com/%1/Named_Boxarts/%2")
                                       .arg(encodedSys, encodedFile));
                    img = downloadImage(url);
                    if (!img.isNull()) break;
                }
            }

            if (!img.isNull() && !ctx.isCancelled() && libPtr) {
                QMetaObject::invokeMethod(libPtr.data(), [libPtr, code = t.code, img]() {
                    if (libPtr) {
                        libPtr->setCoverImage(code, img);
                    }
                }, Qt::QueuedConnection);
                ++found;
            }
        }
        ctx.setProgress(missing.size(), missing.size());
        ctx.log(QStringLiteral("Fetched box art for %1 of %2 game(s).").arg(found).arg(missing.size()));
        return true;
    }, TaskCancelPolicy::ReadOnly);
}

void MainWindow::onDumpFullNandClicked() {
    if (!WaitingConsoleDialog::waitForConsole(manager_, WaitingConsoleDialog::Mode::SshAny, this)) {
        return;
    }
    QString defaultName = QDir::home().filePath(QStringLiteral("snes_nand_backup.bin"));
    QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("Save Full NAND Dump"), defaultName,
        QStringLiteral("NAND Image (*.bin);;All Files (*)"));
    if (path.isEmpty()) return;

    runAsyncTask(
        QStringLiteral("Dumping NAND..."),
        [this, path](core::TaskContext& ctx) {
            return tasks::BackupTasks::dumpFullNand(manager_, path, ctx);
        },
        TaskCancelPolicy::FileOperation,
        QStringLiteral("Stopping now will abort the transfer and leave no output or an incomplete file."));
}

void MainWindow::onDumpUserPartitionClicked() {
    if (!WaitingConsoleDialog::waitForConsole(manager_, WaitingConsoleDialog::Mode::SshAny, this)) {
        return;
    }
    QString defaultName = QDir::home().filePath(QStringLiteral("snes_userdata.tar"));
    QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("Save User Data Backup"), defaultName,
        QStringLiteral("Tar Archive (*.tar);;All Files (*)"));
    if (path.isEmpty()) return;

    runAsyncTask(
        QStringLiteral("Backing up user data..."),
        [this, path](core::TaskContext& ctx) {
            return tasks::BackupTasks::dumpUserPartition(manager_, path, ctx);
        },
        TaskCancelPolicy::FileOperation,
        QStringLiteral("Stopping now will abort the transfer and leave no output or an incomplete file."));
}

void MainWindow::onCheckKernelUpdatesClicked() {
    checkKernelPackageUpdatesManually(this);
}

void MainWindow::checkKernelPackageUpdatesManually(QWidget* dialogParent) {
    QPointer<QWidget> parentGuard(dialogParent ? dialogParent : this);
    QWidget* parent = parentGuard ? parentGuard.data() : this;

    if (taskRunner_->isRunning()) {
        QMessageBox::information(parent, QStringLiteral("Operation in Progress"),
                                 QStringLiteral("Wait for the current operation to finish before checking for updates."));
        return;
    }

    if (!manager_->assets().hasHakchiHmod()) {
        const auto reply = QMessageBox::question(
            parent,
            QStringLiteral("Kernel Package"),
            QStringLiteral("The Hakchi kernel package has not been downloaded yet.\n\nDownload it now?"),
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::Yes);
        if (reply == QMessageBox::Yes) {
            runAsyncTask(
                QStringLiteral("Downloading Hakchi kernel package..."),
                [this](core::TaskContext& ctx) {
                    ctx.setStatus(QStringLiteral("Downloading Hakchi kernel package..."));
                    return manager_->assets().downloadLatestHakchiHmod(
                        [&ctx](const QString& m) { ctx.log(m); },
                        [&ctx]() { return ctx.isCancelled(); });
                },
                TaskCancelPolicy::FileOperation,
                QStringLiteral("Stopping now will abort the transfer and leave no output or an incomplete file."));
        }
        return;
    }

    runAsyncTask(QStringLiteral("Checking for kernel package updates..."), [this, parentGuard](core::TaskContext& ctx) {
        ctx.setStatus(QStringLiteral("Checking for kernel package updates..."));
        const auto upd = manager_->assets().checkForHakchiHmodUpdate(
            [&ctx]() { return ctx.isCancelled(); });
        if (ctx.isCancelled()) {
            return false;
        }
        if (upd.reachable && !upd.updateAvailable && !manager_->assets().hasDetachedFallback()) {
            manager_->assets().downloadMissingSupplementalAssets(
                [&ctx](const QString& m) { ctx.log(m); },
                [&ctx]() { return ctx.isCancelled(); });
            if (ctx.isCancelled()) {
                return false;
            }
        }
        QMetaObject::invokeMethod(
            this,
            [this, parentGuard, upd]() {
                pendingManualKernelCheck_ = PendingManualKernelCheck{parentGuard, upd};
            },
            Qt::QueuedConnection);
        return true;
    }, TaskCancelPolicy::ReadOnly);
}

void MainWindow::finishManualKernelUpdateCheck(const QPointer<QWidget>& parentGuard,
                                               const core::HmodUpdateCheck& upd) {
    QWidget* parent = parentGuard ? parentGuard.data() : this;
    if (upd.updateAvailable) {
        QString text = QStringLiteral("A newer Hakchi kernel package is available online.");
        if (upd.localModifiedUtc.isValid() && upd.remoteModifiedUtc.isValid()) {
            const QLocale loc = QLocale::system();
            text += QStringLiteral("\n\nCached: %1\nAvailable: %2")
                        .arg(loc.toString(upd.localModifiedUtc.toLocalTime(), QLocale::ShortFormat),
                             loc.toString(upd.remoteModifiedUtc.toLocalTime(), QLocale::ShortFormat));
        }
        text += QStringLiteral("\n\nDownload the newer package?");

        const auto reply = QMessageBox::question(
            parent,
            QStringLiteral("Kernel Package Update"),
            text,
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::Yes);
        if (reply == QMessageBox::Yes) {
            runAsyncTask(QStringLiteral("Downloading updated Hakchi kernel package..."),
                         [this](core::TaskContext& ctx) {
                             ctx.setStatus(QStringLiteral("Downloading updated Hakchi kernel package..."));
                             return manager_->assets().downloadLatestHakchiHmod(
                                 [&ctx](const QString& m) { ctx.log(m); },
                                 [&ctx]() { return ctx.isCancelled(); });
                         },
                         TaskCancelPolicy::FileOperation,
                         QStringLiteral("Stopping now will abort the transfer and leave no output or an incomplete file."));
        }
    } else if (upd.reachable) {
        QMessageBox::information(parent,
                                 QStringLiteral("Kernel Package Update"),
                                 QStringLiteral("The cached Hakchi kernel package is already up to date."));
    } else {
        QMessageBox::warning(parent,
                             QStringLiteral("Kernel Package Update"),
                             QStringLiteral("Could not check for updates (offline or server unreachable)."));
    }
}

void MainWindow::onOpenSettings() {
    const auto initial = manager_->info();
    const bool online = initial.state == core::ConnectionState::Online;
    SettingsDialog dlg(settings_, online, initial.detectedConsole, initial.configValues, this);
    connect(manager_, &core::HakchiManager::consoleInfoUpdated, &dlg, [&dlg](const core::ConsoleInfo& info) {
        dlg.updateDetectedTarget(info.state == core::ConnectionState::Online
                                     ? info.detectedConsole : core::ConsoleType::Unknown);
    });
    connect(&dlg, &SettingsDialog::checkKernelUpdatesRequested, this, [this, &dlg]() {
        checkKernelPackageUpdatesManually(&dlg);
    });
    if (dlg.exec() == QDialog::Accepted) {
        const auto current = manager_->info();
        const bool nowOnline = current.state == core::ConnectionState::Online;
        auto updated = dlg.settings();
        if (nowOnline && core::isTargetConsole(current.detectedConsole))
            updated.targetConsole = current.detectedConsole;
        settings_ = updated;
        settings_.save();
        const auto activeConsole = settings_.targetConsole;
        library_->setCoverOptions({settings_.compressBoxArtPngs, settings_.centerBoxArtThumbnails});
        library_->setAutoPatchOnImport(settings_.autoPatchOnImport);
        if (gamesPage_) {
            gamesPage_->setConsoleType(activeConsole);
            gamesPage_->setShowAllCores(settings_.showAllCores);
            gamesPage_->setAlwaysShowCommandLine(settings_.alwaysShowCommandLine);
        } else {
            library_->setConsoleType(activeConsole);
        }
        if (dlg.consoleConfigModified()) {
            submitRemoteConfig({{initial.sshSessionId, initial.detectedConsole}, dlg.consoleConfig()});
        }
    }
}

void MainWindow::submitRemoteConfig(const core::RemoteConfigUpdate& update) {
    const auto* shell = manager_->shell();
    if (!update.session.matches(manager_->info(), shell->isOnline() ? shell->sessionId() : 0)) {
        onLogMessage(QStringLiteral("Console settings skipped because the connection changed or is not ready."));
        return;
    }
    if (taskRunner_->isRunning()) {
        pendingRemoteConfigSync_ = update;
        onLogMessage(QStringLiteral("Queued console configuration sync (p0000_config) until current operation finishes."));
        return;
    }
    runAsyncTask(QStringLiteral("Syncing console configuration..."),
                 [this, update](core::TaskContext& ctx) {
                     ctx.setStatus(QStringLiteral("Writing p0000_config to console..."));
                     manager_->syncRemoteConfig(update);
                     ctx.log(QStringLiteral("Synced console configuration (p0000_config)."));
                     return true;
                 },
                 TaskCancelPolicy::ReadOnly);
}

void MainWindow::onOpenLinuxSetup() {
    LinuxSetupDialog dlg(this);
    dlg.exec();
}

void MainWindow::onAboutClicked() {
    AboutDialog dlg(this);
    dlg.exec();
}

} // namespace hakchi::ui
