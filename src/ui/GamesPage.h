#pragma once

#include "games/CoreRegistry.h"
#include "games/GameLibrary.h"
#include "tasks/SyncTasks.h"

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QDateEdit>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSet>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTreeWidget>
#include <QWidget>
#include <functional>

namespace hakchi::ui {

class GamesPage : public QWidget {
    Q_OBJECT

public:
    enum class OriginalGamesMode { Top = 0, Bottom = 1, Mixed = 2, Hidden = 3 };
    enum class GameSortMode { Name = 0, Core = 1, System = 2, Region = 3 };

    explicit GamesPage(games::GameLibrary* library, QWidget* parent = nullptr);

    void setBusy(bool busy);
    void setConsoleType(core::ConsoleType type);
    void setConsoleOnline(bool online);
    bool isConsoleOnline() const { return consoleOnline_; }
    void setRemoteSyncedCodes(const QSet<QString>& codes, bool consoleOnline);
    const QSet<QString>& remoteSyncedCodes() const { return remoteSyncedCodes_; }
    void setRemoteGameFiles(const tasks::RemoteGameFiles& files);
    bool isRemoteModified(const QString& code) const { return remoteModifiedCodes_.contains(code); }
    void setRemoteCoreEnvironment(bool loaded,
                                  const QSet<QString>& remoteBinaries,
                                  const QStringList& installedHmods);

    void setOriginalGamesMode(OriginalGamesMode mode);
    OriginalGamesMode originalGamesMode() const { return origMode_; }
    void setSortMode(GameSortMode mode);
    GameSortMode sortMode() const { return sortMode_; }
    void setShowAllCores(bool show);
    bool showAllCores() const { return showAllCores_; }
    void setAlwaysShowCommandLine(bool show);
    bool alwaysShowCommandLine() const { return alwaysShowCommandLine_; }

signals:
    void addGamesRequested();
    void filesDropped(const QStringList& paths);
    void fetchMissingArtRequested(const QStringList& gameCodes);
    void compressGamesRequested(const QStringList& gameCodes, bool compress);
    void syncStateChanged();
    void logMessage(const QString& msg);

protected:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private slots:
    void rebuildList();
    void onSelectionChanged();
    void onItemChanged(QTreeWidgetItem* item, int column);
    void onGamesContextMenu(const QPoint& pos);
    void onSaveClicked();
    void onBrowseCoverClicked();
    void onFindCoverClicked();
    void onClearCoverClicked();
    void onSfromHeaderClicked();
    void onPatchRomClicked();
    void onGameGenieClicked();
    void onToggleCompressClicked();
    void onBatchApplyCoreClicked();
    void onBatchCompressClicked();
    void onBatchDecompressClicked();
    void onRemoveClicked();
    void cancelPendingDeletes(const QStringList& codes);

private:
    QStringList selectedCustomCodes() const;
    QVector<games::CoreInfo> coresForSingleGame(const games::GameEntry* entry) const;
    QVector<games::CoreInfo> coresForGames(const QStringList& codes) const;
    void populateInspectorCoreCombo(const games::GameEntry* entry, const QString& currentExec);
    void updateCommandLineVisibility();
    void loadInspector(const games::GameEntry* entry);
    void loadBatchPanel(const QStringList& customCodes);
    void applySyncIndicator(QTreeWidgetItem* item, const games::GameEntry& g);
    void updateCompatibilityBanner(const games::GameEntry* entry, const QString& execText);
    void updateGroupCheckState(QTreeWidgetItem* groupItem);
    void updateCountLabel();
    void recomputeRemoteModifiedCodes();

    games::GameLibrary* library_ = nullptr;
    QString currentCode_;
    bool updatingUi_ = false;
    bool busy_ = false;
    bool consoleOnline_ = false;
    QSet<QString> remoteSyncedCodes_;
    tasks::RemoteGameFiles remoteGameFiles_;
    QSet<QString> remoteModifiedCodes_;
    bool remoteCoreEnvLoaded_ = false;
    QSet<QString> remoteBinaries_;
    QStringList installedHmods_;
    OriginalGamesMode origMode_ = OriginalGamesMode::Top;
    GameSortMode sortMode_ = GameSortMode::Name;
    bool showAllCores_ = false;
    bool alwaysShowCommandLine_ = false;

    QLineEdit* filterEdit_ = nullptr;
    QTreeWidget* gamesTree_ = nullptr;
    QLabel* countLabel_ = nullptr;
    QPushButton* removeBtn_ = nullptr;

    // Right inspector / batch panel
    QStackedWidget* rightStack_ = nullptr;
    QWidget* inspectorWidget_ = nullptr;
    QFormLayout* inspectorForm_ = nullptr;
    QWidget* batchWidget_ = nullptr;
    QLabel* batchTitleLabel_ = nullptr;
    QComboBox* batchCoreCombo_ = nullptr;
    QPushButton* batchApplyCoreBtn_ = nullptr;
    QPushButton* batchCompressBtn_ = nullptr;
    QPushButton* batchDecompressBtn_ = nullptr;
    QPushButton* batchRemoveBtn_ = nullptr;

    QLabel* coverPreview_ = nullptr;
    QPushButton* browseCoverBtn_ = nullptr;
    QPushButton* findCoverBtn_ = nullptr;
    QPushButton* clearCoverBtn_ = nullptr;
    QLabel* codeValue_ = nullptr;
    QLineEdit* nameEdit_ = nullptr;
    QLineEdit* sortNameEdit_ = nullptr;
    QLineEdit* publisherEdit_ = nullptr;
    QDateEdit* releaseDateEdit_ = nullptr;
    QSpinBox* playersSpin_ = nullptr;
    QCheckBox* simultaneousCheck_ = nullptr;
    QComboBox* coreCombo_ = nullptr;
    QLineEdit* execEdit_ = nullptr;
    QWidget* compatBanner_ = nullptr;
    QLabel* compatBannerIcon_ = nullptr;
    QLabel* compatBannerText_ = nullptr;
    QPushButton* romToolsBtn_ = nullptr;
    QAction* sfromAction_ = nullptr;
    QAction* patchRomAction_ = nullptr;
    QAction* gameGenieAction_ = nullptr;
    QAction* compressAction_ = nullptr;
    QPushButton* saveBtn_ = nullptr;
};

} // namespace hakchi::ui
