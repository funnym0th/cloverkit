#pragma once

#include "games/CoreRegistry.h"
#include "games/GameLibrary.h"

#include <QAction>
#include <QCloseEvent>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPointer>
#include <QProgressDialog>
#include <QPushButton>
#include <QStringList>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QVector>
#include <atomic>

namespace hakchi::ui {

class UsbDriveDialog : public QDialog {
    Q_OBJECT

public:
    explicit UsbDriveDialog(bool autoCompress,
                            games::CoverOptions coverOptions,
                            bool autoPatch = true,
                            int maxGamesPerFolder = 30,
                            bool showAllCores = false,
                            bool alwaysShowCommandLine = false,
                            int builtInNoteMode = 0,
                            QWidget* parent = nullptr);

public slots:
    void reject() override;

protected:
    void closeEvent(QCloseEvent* event) override;

private slots:
    void onDriveComboChanged(int index);
    void onRefreshDrives();
    void onBrowseDrive();
    void onAddGames();
    void onCompressSelected();
    void onDecompressSelected();
    void onRemoveSelected();
    void onOpenFolder();
    void onTreeSelectionChanged();
    void onTreeContextMenu(const QPoint& pos);
    void onFetchCoverClicked();
    void onBrowseCoverClicked();
    void onClearCoverClicked();
    void onSaveInspectorClicked();
    void rebuildList();
    void updateButtonStates();

private:
    enum class BusyOp {
        None,
        Importing,
        Compressing,
        Decompressing
    };

    struct FolderLibrary {
        QString folderName;
        QString folderPath;
        games::GameLibrary* library = nullptr;
    };

    struct SelectedGameRef {
        QString folderName;
        QString folderPath;
        QString code;
    };

    bool isBusy() const { return busyOp_ != BusyOp::None; }
    bool hasDrive() const { return !usbRoot_.isEmpty() && !gamesBaseDir_.isEmpty(); }
    void refreshDriveList(const QString& preferredRoot = {});
    void updateCurrentDriveComboText();
    bool selectDriveRoot(const QString& usbRoot, bool createIfMissing);
    bool ensureBaseGamesDir();
    void reloadAllFolders();

    FolderLibrary* findFolderLibrary(const QString& folderName);
    const FolderLibrary* findFolderLibrary(const QString& folderName) const;
    games::GameEntry* findEntry(const QString& folderName, const QString& code);
    const games::GameEntry* findEntry(const QString& folderName, const QString& code) const;
    QVector<SelectedGameRef> selectedGames() const;

    QVector<games::CoreInfo> coresForGame(const games::GameEntry* entry) const;
    void populateInspectorCoreCombo(const games::GameEntry* entry, const QString& currentExec);
    void updateCommandLineVisibility();
    void updateCompatibilityBanner(const games::GameEntry* entry, const QString& execText);
    void syncInspectorFromSelection();
    void loadInspector(const QString& folderName, const games::GameEntry* entry);

    void importFiles(const QStringList& files);
    void runCompressOperation(const QVector<SelectedGameRef>& targets, bool compress);
    bool confirmCancelBusyOp(bool closeDialogAfter);

    bool autoCompress_ = true;
    bool autoPatch_ = true;
    int maxGamesPerFolder_ = 30;
    bool showAllCores_ = false;
    bool alwaysShowCommandLine_ = false;
    int builtInNoteMode_ = 0;
    games::CoverOptions coverOptions_;

    BusyOp busyOp_ = BusyOp::None;
    bool confirmingCancel_ = false;
    bool closeAfterOp_ = false;
    bool updatingUi_ = false;
    std::atomic<bool>* activeCancel_ = nullptr;
    QPointer<QProgressDialog> activeProgress_;

    QString usbRoot_;
    QString gamesBaseDir_;
    QStringList customDriveRoots_;
    QVector<FolderLibrary> folderLibraries_;
    QString currentFolder_;
    QString currentCode_;

    // Top drive bar
    QComboBox* driveCombo_ = nullptr;
    QPushButton* refreshDrivesBtn_ = nullptr;
    QPushButton* browseBtn_ = nullptr;

    // Left games pane
    QLineEdit* filterEdit_ = nullptr;
    QTreeWidget* tree_ = nullptr;

    // Right inspector pane
    QWidget* inspectorWidget_ = nullptr;
    QFormLayout* inspectorForm_ = nullptr;
    QLabel* coverPreview_ = nullptr;
    QPushButton* fetchCoverBtn_ = nullptr;
    QPushButton* browseCoverBtn_ = nullptr;
    QPushButton* clearCoverBtn_ = nullptr;
    QLabel* codeValue_ = nullptr;
    QLineEdit* nameEdit_ = nullptr;
    QComboBox* coreCombo_ = nullptr;
    QLineEdit* execEdit_ = nullptr;
    QWidget* compatBanner_ = nullptr;
    QVBoxLayout* compatBannerLayout_ = nullptr;
    QPushButton* saveBtn_ = nullptr;

    // Footer bar
    QLabel* summaryLabel_ = nullptr;
    QPushButton* addBtn_ = nullptr;
    QPushButton* compressBtn_ = nullptr;
    QMenu* compressMenu_ = nullptr;
    QAction* compressAction_ = nullptr;
    QAction* decompressAction_ = nullptr;
    QPushButton* removeBtn_ = nullptr;
    QPushButton* openFolderBtn_ = nullptr;
    QDialogButtonBox* buttonBox_ = nullptr;
};

} // namespace hakchi::ui
