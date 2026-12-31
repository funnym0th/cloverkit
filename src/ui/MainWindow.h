#pragma once

#include "core/HakchiAssets.h"
#include "core/HakchiManager.h"
#include "core/TaskRunner.h"
#include "games/GameLibrary.h"
#include "ui/GamesPage.h"
#include "ui/SettingsDialog.h"

#include <QAction>
#include <QCloseEvent>
#include <QDockWidget>
#include <QLabel>
#include <QListWidget>
#include <QMainWindow>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QTabWidget>
#include <QToolBar>
#include <QToolButton>
#include <memory>
#include <optional>

class QMenu;

namespace hakchi::tasks { struct UsbExportPlan; }

namespace hakchi::ui {

struct PendingConsoleImportPrompt {
    core::ConsoleSession session;
    QString libDir;
    QSet<QString> remoteCodes;

    bool matches(const core::ConsoleInfo& info, quint64 onlineSessionId, const QString& library) const {
        return libDir == library && session.matches(info, onlineSessionId);
    }
};

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;
    void startMonitoring();

protected:
    void closeEvent(QCloseEvent* event) override;

private slots:
    void onConsoleInfoUpdated(const core::ConsoleInfo& info);
    void onLogMessage(const QString& msg);
    void onTaskStarted(const QString& title);
    void onTaskStatusChanged(const QString& status);
    void onTaskProgressChanged(qint64 current, qint64 total);
    void onTaskFinished(bool success, const QString& summary, quint64 taskId);

    void onRefreshClicked();
    void onRefreshModsClicked();
    void onOpenModHubClicked();
    void onInstallModsClicked();
    void onUninstallModClicked();
    void onAddGamesClicked();
    void onAddCustomAppClicked();
    void onSyncGamesClicked();
    void onExportGamesClicked();
    void onImportUsbGamesClicked();
    void onImportFromConsoleClicked();
    void onMembootFelClicked();
    void onInstallKernelClicked();
    void onResetKernelClicked();
    void onUninstallKernelClicked();
    void onFactoryResetClicked();
    void onFlashNormalUbootClicked();
    void onFlashSdUbootClicked();
    void onDumpStockKernelClicked();
    void onOpenSaveStateManagerClicked();
    void onOpenFolderManagerClicked();
    void onTakeScreenshotClicked();
    void onOpenControllerBridgeClicked();
    void onOpenConsoleShellClicked();
    void onOpenConsoleFilesClicked();
    void onChangeBootSplashClicked();
    void onSaveBootSplashClicked();
    void onDisableBootSplashClicked();
    void onResetBootSplashClicked();
    void onFlashUserPartitionClicked();
    void onFlashKernelImageClicked();
    void onDumpSystemPartitionClicked();
    void onFlashSystemPartitionClicked();
    void onFormatUserDataClicked();
    void onRebootConsoleClicked();
    void onSaveKernelLogClicked();
    void onSwitchFirmwareClicked();
    void onTechnicalInfoClicked();
    void onFetchMissingArtClicked();
    void onDumpFullNandClicked();
    void onDumpUserPartitionClicked();
    void onCheckKernelUpdatesClicked();
    void onOpenSettings();
    void onOpenLinuxSetup();
    void onAboutClicked();

private:
    void setupActions();
    void setupMenus();
    void setupToolBar();
    void setupCentralUi();
    void setupLogDock();
    void setupStatusBar();

    QWidget* createGamesPage();
    QWidget* createConsolePage();
    QWidget* createModsPage();

    enum class TaskCancelPolicy {
        ReadOnly,
        FileOperation,
        FirmwareWrite
    };

    void updateActionStates();
    void updateSyncActionBadge();
    void updateStatusDot();
    void updateConsoleMetricsUi(const core::ConsoleInfo& info);
    void startInitialConsoleLoad();
    void submitRemoteConfig(const core::RemoteConfigUpdate& update);
    bool promptBusyDeletionState();
    bool promptDamagedDeletionState(bool forcePrompt = false);
    bool ensureTargetConsoleSelected(const QString& actionLabel);
    bool sessionCurrent(const core::ConsoleSession& session) const;
    void promptConsoleImportAndContinue(const PendingConsoleImportPrompt& prompt);
    void startKernelInstallOrReset(bool isReset);
    void launchKernelFlashTask(bool isReset);
    void promptKernelUpdateAndContinue(bool isReset, const core::HmodUpdateCheck& upd);
    void checkKernelPackageUpdatesManually(QWidget* dialogParent = nullptr);
    void finishManualKernelUpdateCheck(const QPointer<QWidget>& parentGuard, const core::HmodUpdateCheck& upd);
    void onCompressGamesRequested(const QStringList& codes, bool compress);
    void importRomFiles(const QStringList& files, bool prevalidated = false);
    void fetchMissingArtForCodes(const QStringList& filterCodes);
    void showUsbExportPreview(quint64 taskId, std::shared_ptr<const tasks::UsbExportPlan> plan);
    void runAsyncTask(const QString& title,
                      core::TaskRunner::WorkFunc work,
                      TaskCancelPolicy policy = TaskCancelPolicy::FileOperation,
                      QString cancelWarning = {});

    core::HakchiManager* manager_ = nullptr;
    core::TaskRunner* taskRunner_ = nullptr;
    games::GameLibrary* library_ = nullptr;
    GamesPage* gamesPage_ = nullptr;

    // Actions (shared across menus, toolbar, and shortcuts)
    QAction* addGamesAction_ = nullptr;
    QAction* addCustomAppAction_ = nullptr;
    QAction* syncGamesAction_ = nullptr;
    QAction* exportGamesAction_ = nullptr;
    QAction* importUsbGamesAction_ = nullptr;
    QAction* quitAction_ = nullptr;
    QAction* refreshAction_ = nullptr;
    QAction* installKernelAction_ = nullptr;
    QAction* resetKernelAction_ = nullptr;
    QAction* uninstallKernelAction_ = nullptr;
    QAction* factoryResetAction_ = nullptr;
    QAction* flashNormalUbootAction_ = nullptr;
    QAction* flashSdUbootAction_ = nullptr;
    QAction* membootFelAction_ = nullptr;
    QAction* dumpKernelAction_ = nullptr;
    QAction* saveStateManagerAction_ = nullptr;
    QAction* folderManagerAction_ = nullptr;
    QAction* screenshotAction_ = nullptr;
    QAction* controllerBridgeAction_ = nullptr;
    QAction* openShellAction_ = nullptr;
    QAction* openFilesAction_ = nullptr;
    QAction* changeSplashAction_ = nullptr;
    QAction* saveSplashAction_ = nullptr;
    QAction* disableSplashAction_ = nullptr;
    QAction* resetSplashAction_ = nullptr;
    QAction* flashUserAction_ = nullptr;
    QAction* flashKernelAction_ = nullptr;
    QAction* dumpSystemAction_ = nullptr;
    QAction* flashSystemAction_ = nullptr;
    QAction* formatUserDataAction_ = nullptr;
    QAction* rebootConsoleAction_ = nullptr;
    QAction* saveDmesgAction_ = nullptr;
    QAction* switchFirmwareAction_ = nullptr;
    QAction* techInfoAction_ = nullptr;
    QAction* fetchMissingArtAction_ = nullptr;
    QAction* dumpUserAction_ = nullptr;
    QAction* dumpNandAction_ = nullptr;
    QAction* checkKernelUpdateAction_ = nullptr;
    QAction* modHubAction_ = nullptr;
    QAction* settingsAction_ = nullptr;
    QAction* settingsToolbarAction_ = nullptr;
    QAction* linuxSetupAction_ = nullptr;
    QAction* toggleLogAction_ = nullptr;
    QAction* reportIssueAction_ = nullptr;
    QAction* aboutAction_ = nullptr;
    QVector<QAction*> sshAnyActions_;
    QVector<QMenu*> sshAnyMenus_;
    QVector<QAction*> sshOnlineActions_;
    QVector<QMenu*> sshOnlineMenus_;

    // Navigation
    QToolBar* mainToolbar_ = nullptr;
    QTabWidget* tabs_ = nullptr;

    // Console page widgets
    QLabel* statusIcon_ = nullptr;
    QLabel* statusHeading_ = nullptr;
    QLabel* statusSubheading_ = nullptr;
    QLabel* systemCodeValue_ = nullptr;
    QLabel* uniqueIdValue_ = nullptr;
    QLabel* versionsValue_ = nullptr;
    QProgressBar* storageBar_ = nullptr;
    QLabel* storageDetail_ = nullptr;
    QLabel* gamesSizeValue_ = nullptr;
    QLabel* savesSizeValue_ = nullptr;

    // Mods page widgets
    QListWidget* modsList_ = nullptr;
    QLabel* modsHintLabel_ = nullptr;
    QPushButton* modHubBtn_ = nullptr;
    QPushButton* installModBtn_ = nullptr;
    QPushButton* uninstallModBtn_ = nullptr;
    struct PendingKernelPrompt {
        bool isReset = false;
        core::HmodUpdateCheck check;
    };
    struct PendingManualKernelCheck {
        QPointer<QWidget> parentGuard;
        core::HmodUpdateCheck check;
    };
    std::shared_ptr<const tasks::UsbExportPlan> pendingUsbExport_;
    std::optional<PendingKernelPrompt> pendingKernelPrompt_;
    std::optional<PendingManualKernelCheck> pendingManualKernelCheck_;
    std::optional<PendingConsoleImportPrompt> pendingConsoleImportPrompt_;
    std::optional<core::RemoteConfigUpdate> pendingRemoteConfigSync_;
    std::optional<bool> pendingKernelFlashIsReset_;
    TaskCancelPolicy currentTaskPolicy_ = TaskCancelPolicy::ReadOnly;
    QString currentTaskTitle_;
    QString currentTaskCancelWarning_;
    bool confirmingCancel_ = false;
    bool closingAfterCancel_ = false;

    AppSettings settings_;
    core::ConnectionState lastConsoleState_ = core::ConnectionState::Disconnected;
    core::ConsoleType lastDetectedConsole_ = core::ConsoleType::Unknown;
    bool needsInitialSyncRefresh_ = false;
    QStringList pendingRomFiles_;
    bool damagedStatePrompted_ = false;
    bool busyStatePrompted_ = false;

    // Collapsible log dock
    QDockWidget* logDock_ = nullptr;
    QPlainTextEdit* logView_ = nullptr;

    // Inline KDE HIG status bar widgets
    QLabel* statusDotLabel_ = nullptr;
    QLabel* statusTextLabel_ = nullptr;
    QProgressBar* taskProgressBar_ = nullptr;
    QToolButton* taskCancelBtn_ = nullptr;
    QString connectionStatusText_;
    QString currentTaskStatus_;
};

} // namespace hakchi::ui
