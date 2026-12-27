#pragma once

#include "games/FolderStructure.h"
#include "games/GameLibrary.h"

#include <QCheckBox>
#include <QDialog>
#include <QLabel>
#include <QListWidget>
#include <QMap>
#include <QPushButton>
#include <QTreeWidget>

namespace hakchi::ui {

class FolderManagerDialog : public QDialog {
    Q_OBJECT

public:
    explicit FolderManagerDialog(const games::FolderStructure& initial,
                                 const QVector<games::GameEntry>& games,
                                 QWidget* parent = nullptr);

    games::FolderStructure resultStructure() const { return structure_; }

private slots:
    void onEnabledToggled(bool checked);
    void onFolderSelected();
    void onNewFolder();
    void onRenameFolder();
    void onSetIcon();
    void onChooseStockIcon();
    void onClearIcon();
    void onDeleteFolder();
    void onMoveGames();
    void onSplitByLetter();
    void onSplitByCore();
    void onSplitEqually();
    void onResetFlat();

private:
    void normalizeAssignments();
    void rebuildTree(const QVector<int>& selectPath = {});
    void populateFolderGames();
    void moveGameCodesToFolder(const QStringList& codes,
                               const QVector<int>& srcPath,
                               const QVector<int>& dstPath);
    games::FolderNode* nodeAtPath(const QVector<int>& path);
    const games::FolderNode* nodeAtPath(const QVector<int>& path) const;
    QVector<int> currentFolderPath() const;
    void collectFolderPaths(const games::FolderNode& node,
                            const QVector<int>& path,
                            const QString& prefix,
                            QVector<QPair<QString, QVector<int>>>& out) const;

    games::FolderStructure structure_;
    QMap<QString, QString> gameNames_;
    QMap<QString, QString> gameCores_;
    QStringList allGameCodes_;

    QCheckBox* enableCheck_ = nullptr;
    QWidget* editorContainer_ = nullptr;
    QTreeWidget* folderTree_ = nullptr;
    QListWidget* gamesList_ = nullptr;
    QLabel* folderHeaderLabel_ = nullptr;
    QLabel* folderIconPreview_ = nullptr;

    QPushButton* newFolderBtn_ = nullptr;
    QPushButton* renameBtn_ = nullptr;
    QPushButton* setIconBtn_ = nullptr;
    QPushButton* stockIconBtn_ = nullptr;
    QPushButton* clearIconBtn_ = nullptr;
    QPushButton* deleteBtn_ = nullptr;
    QPushButton* moveGamesBtn_ = nullptr;
    QPushButton* presetsBtn_ = nullptr;
    QPushButton* resetBtn_ = nullptr;
};

} // namespace hakchi::ui
