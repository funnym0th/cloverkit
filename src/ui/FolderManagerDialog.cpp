#include "ui/FolderManagerDialog.h"
#include "games/CoreRegistry.h"

#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QDir>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QMenu>
#include <QMessageBox>
#include <QPixmap>
#include <QShortcut>
#include <QSplitter>
#include <QStandardPaths>
#include <QVBoxLayout>
#include <functional>

namespace hakchi::ui {

namespace {
constexpr int kPathRole = Qt::UserRole + 1;
constexpr int kCodeRole = Qt::UserRole + 2;

QVariant pathToVariant(const QVector<int>& path) {
    QVariantList list;
    for (int idx : path) list.append(idx);
    return list;
}

QVector<int> variantToPath(const QVariant& v) {
    QVector<int> path;
    for (const QVariant& item : v.toList()) {
        path.push_back(item.toInt());
    }
    return path;
}

class FolderDropTreeWidget : public QTreeWidget {
public:
    using DropHandler = std::function<void(const QStringList& codes, const QVector<int>& dstPath)>;

    FolderDropTreeWidget(QListWidget* dragSource, DropHandler onDrop, QWidget* parent = nullptr)
        : QTreeWidget(parent), dragSource_(dragSource), onDrop_(std::move(onDrop)) {
        setAcceptDrops(true);
        setDropIndicatorShown(true);
        setDragDropMode(QAbstractItemView::DropOnly);
    }

    void setDragSource(QListWidget* src) { dragSource_ = src; }

protected:
    void dragEnterEvent(QDragEnterEvent* event) override {
        if (dragSource_ && event->source() == dragSource_) {
            event->acceptProposedAction();
        } else {
            event->ignore();
        }
    }

    void dragMoveEvent(QDragMoveEvent* event) override {
        if (!dragSource_ || event->source() != dragSource_) {
            event->ignore();
            return;
        }
        auto* target = itemAt(event->position().toPoint());
        auto* cur = currentItem();
        if (target && (!cur || target->data(0, kPathRole) != cur->data(0, kPathRole))) {
            event->acceptProposedAction();
        } else {
            event->ignore();
        }
    }

    void dropEvent(QDropEvent* event) override {
        if (!dragSource_ || event->source() != dragSource_) {
            event->ignore();
            return;
        }
        auto* target = itemAt(event->position().toPoint());
        auto* cur = currentItem();
        if (!target || (cur && target->data(0, kPathRole) == cur->data(0, kPathRole))) {
            event->ignore();
            return;
        }
        QStringList codes;
        for (const auto* item : dragSource_->selectedItems()) {
            const QString c = item->data(kCodeRole).toString();
            if (!c.isEmpty()) codes.append(c);
        }
        if (codes.isEmpty()) {
            event->ignore();
            return;
        }
        event->acceptProposedAction();
        if (onDrop_) {
            onDrop_(codes, variantToPath(target->data(0, kPathRole)));
        }
    }

private:
    QListWidget* dragSource_ = nullptr;
    DropHandler onDrop_;
};
} // namespace

FolderManagerDialog::FolderManagerDialog(const games::FolderStructure& initial,
                                         const QVector<games::GameEntry>& games,
                                         QWidget* parent)
    : QDialog(parent),
      structure_(initial) {
    setWindowTitle(QStringLiteral("Custom Folder Manager"));
    resize(780, 520);

    for (const auto& g : games) {
        if (g.selected && !g.isOriginal) {
            gameNames_.insert(g.code, g.desktop.name.isEmpty() ? g.code : g.desktop.name);
            auto core = games::CoreRegistry::matchCoreFromExec(g.desktop.exec);
            gameCores_.insert(g.code, core.has_value() ? core->displayName : QStringLiteral("Other"));
            allGameCodes_.append(g.code);
        }
    }
    normalizeAssignments();

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(14, 14, 14, 14);
    root->setSpacing(10);

    enableCheck_ = new QCheckBox(QStringLiteral("Use custom folder structure"), this);
    enableCheck_->setChecked(structure_.enabled);
    connect(enableCheck_, &QCheckBox::toggled, this, &FolderManagerDialog::onEnabledToggled);
    root->addWidget(enableCheck_);

    editorContainer_ = new QWidget(this);
    auto* editorLayout = new QVBoxLayout(editorContainer_);
    editorLayout->setContentsMargins(0, 0, 0, 0);
    editorLayout->setSpacing(8);

    auto* splitter = new QSplitter(Qt::Horizontal, editorContainer_);

    // Left: Folder hierarchy
    auto* leftPane = new QWidget(splitter);
    auto* leftLayout = new QVBoxLayout(leftPane);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->setSpacing(6);

    auto* dropTree = new FolderDropTreeWidget(
        nullptr,
        [this](const QStringList& codes, const QVector<int>& dstPath) {
            moveGameCodesToFolder(codes, currentFolderPath(), dstPath);
        },
        leftPane);
    folderTree_ = dropTree;
    folderTree_->setHeaderLabel(QStringLiteral("Folders"));
    folderTree_->setIconSize(QSize(20, 20));
    connect(folderTree_, &QTreeWidget::currentItemChanged, this, [this]() { onFolderSelected(); });
    auto* deleteFolderShortcut = new QShortcut(QKeySequence::Delete, folderTree_);
    deleteFolderShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(deleteFolderShortcut, &QShortcut::activated, this, &FolderManagerDialog::onDeleteFolder);
    auto* renameFolderShortcut = new QShortcut(QKeySequence(Qt::Key_F2), folderTree_);
    renameFolderShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(renameFolderShortcut, &QShortcut::activated, this, &FolderManagerDialog::onRenameFolder);
    leftLayout->addWidget(folderTree_, 1);

    auto* folderBtnsRow1 = new QHBoxLayout();
    folderBtnsRow1->setSpacing(6);
    newFolderBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("folder-new-symbolic"),
                                                     QIcon::fromTheme(QStringLiteral("list-add"))),
                                    QStringLiteral("New Folder"), leftPane);
    renameBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("edit-rename-symbolic"),
                                                  QIcon::fromTheme(QStringLiteral("edit-rename"))),
                                 QStringLiteral("Rename"), leftPane);
    deleteBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("edit-delete-symbolic"),
                                                  QIcon::fromTheme(QStringLiteral("edit-delete"))),
                                 QStringLiteral("Delete"), leftPane);
    connect(newFolderBtn_, &QPushButton::clicked, this, &FolderManagerDialog::onNewFolder);
    connect(renameBtn_, &QPushButton::clicked, this, &FolderManagerDialog::onRenameFolder);
    connect(deleteBtn_, &QPushButton::clicked, this, &FolderManagerDialog::onDeleteFolder);
    folderBtnsRow1->addWidget(newFolderBtn_);
    folderBtnsRow1->addWidget(renameBtn_);
    folderBtnsRow1->addWidget(deleteBtn_);
    leftLayout->addLayout(folderBtnsRow1);

    auto* folderBtnsRow2 = new QHBoxLayout();
    folderBtnsRow2->setSpacing(6);
    setIconBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("insert-image-symbolic"),
                                                   QIcon::fromTheme(QStringLiteral("view-preview"))),
                                  QStringLiteral("Browse Icon..."), leftPane);
    stockIconBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("folder-pictures-symbolic"),
                                                     QIcon::fromTheme(QStringLiteral("folder"))),
                                    QStringLiteral("Stock Icon..."), leftPane);
    clearIconBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("edit-clear-symbolic"),
                                                     QIcon::fromTheme(QStringLiteral("edit-clear"))),
                                    QStringLiteral("Clear"), leftPane);
    connect(setIconBtn_, &QPushButton::clicked, this, &FolderManagerDialog::onSetIcon);
    connect(stockIconBtn_, &QPushButton::clicked, this, &FolderManagerDialog::onChooseStockIcon);
    connect(clearIconBtn_, &QPushButton::clicked, this, &FolderManagerDialog::onClearIcon);
    folderBtnsRow2->addWidget(setIconBtn_);
    folderBtnsRow2->addWidget(stockIconBtn_);
    folderBtnsRow2->addWidget(clearIconBtn_);
    leftLayout->addLayout(folderBtnsRow2);

    // Right: Games in selected folder
    auto* rightPane = new QWidget(splitter);
    auto* rightLayout = new QVBoxLayout(rightPane);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->setSpacing(6);

    auto* headerRow = new QHBoxLayout();
    headerRow->setSpacing(8);
    folderIconPreview_ = new QLabel(rightPane);
    folderIconPreview_->setFixedSize(24, 24);
    folderIconPreview_->setAlignment(Qt::AlignCenter);
    folderHeaderLabel_ = new QLabel(QStringLiteral("Home"), rightPane);
    QFont hf = folderHeaderLabel_->font();
    hf.setBold(true);
    folderHeaderLabel_->setFont(hf);
    headerRow->addWidget(folderIconPreview_);
    headerRow->addWidget(folderHeaderLabel_, 1);
    rightLayout->addLayout(headerRow);

    gamesList_ = new QListWidget(rightPane);
    gamesList_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    gamesList_->setAlternatingRowColors(true);
    gamesList_->setDragEnabled(true);
    gamesList_->setDragDropMode(QAbstractItemView::DragOnly);
    dropTree->setDragSource(gamesList_);
    connect(gamesList_, &QListWidget::itemSelectionChanged, this, [this]() {
        moveGamesBtn_->setEnabled(!gamesList_->selectedItems().isEmpty());
    });
    rightLayout->addWidget(gamesList_, 1);

    auto* gameBtnsRow = new QHBoxLayout();
    gameBtnsRow->setSpacing(6);
    moveGamesBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("go-next-symbolic"),
                                                     QIcon::fromTheme(QStringLiteral("folder"))),
                                    QStringLiteral("Move Selected to Folder..."), rightPane);
    moveGamesBtn_->setEnabled(false);
    connect(moveGamesBtn_, &QPushButton::clicked, this, &FolderManagerDialog::onMoveGames);
    gameBtnsRow->addWidget(moveGamesBtn_);
    gameBtnsRow->addStretch();
    rightLayout->addLayout(gameBtnsRow);

    splitter->addWidget(leftPane);
    splitter->addWidget(rightPane);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 2);
    editorLayout->addWidget(splitter, 1);

    root->addWidget(editorContainer_, 1);

    // Bottom buttons
    auto* bottomRow = new QHBoxLayout();
    bottomRow->setSpacing(8);
    presetsBtn_ = new QPushButton(QStringLiteral("Auto-Split"), this);
    auto* presetsMenu = new QMenu(presetsBtn_);
    presetsMenu->addAction(QStringLiteral("Split by First Letter (A–Z)"), this, &FolderManagerDialog::onSplitByLetter);
    presetsMenu->addAction(QStringLiteral("Split by Core / System"), this, &FolderManagerDialog::onSplitByCore);
    presetsMenu->addAction(QStringLiteral("Split Equally..."), this, &FolderManagerDialog::onSplitEqually);
    presetsBtn_->setMenu(presetsMenu);

    resetBtn_ = new QPushButton(QStringLiteral("Reset to Flat"), this);
    connect(resetBtn_, &QPushButton::clicked, this, &FolderManagerDialog::onResetFlat);

    auto* buttonBox = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
    connect(buttonBox, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttonBox, &QDialogButtonBox::rejected, this, &QDialog::reject);

    bottomRow->addWidget(presetsBtn_);
    bottomRow->addWidget(resetBtn_);
    bottomRow->addStretch();
    bottomRow->addWidget(buttonBox);
    root->addLayout(bottomRow);

    rebuildTree({});
    onEnabledToggled(structure_.enabled);
}

void FolderManagerDialog::normalizeAssignments() {
    // Remove codes that are no longer in selected custom games, and ensure every selected game is placed once
    QSet<QString> valid(allGameCodes_.begin(), allGameCodes_.end());
    QSet<QString> seen;

    std::function<void(games::FolderNode&)> cleanNode = [&](games::FolderNode& node) {
        QStringList kept;
        for (const QString& c : node.gameCodes) {
            if (valid.contains(c) && !seen.contains(c)) {
                kept.append(c);
                seen.insert(c);
            }
        }
        node.gameCodes = kept;
        for (auto& sub : node.subfolders) {
            cleanNode(sub);
        }
    };
    cleanNode(structure_.root);

    for (const QString& c : allGameCodes_) {
        if (!seen.contains(c)) {
            structure_.root.gameCodes.append(c);
        }
    }
}

games::FolderNode* FolderManagerDialog::nodeAtPath(const QVector<int>& path) {
    games::FolderNode* cur = &structure_.root;
    for (int idx : path) {
        if (idx < 0 || idx >= cur->subfolders.size()) return nullptr;
        cur = &cur->subfolders[idx];
    }
    return cur;
}

const games::FolderNode* FolderManagerDialog::nodeAtPath(const QVector<int>& path) const {
    const games::FolderNode* cur = &structure_.root;
    for (int idx : path) {
        if (idx < 0 || idx >= cur->subfolders.size()) return nullptr;
        cur = &cur->subfolders[idx];
    }
    return cur;
}

QVector<int> FolderManagerDialog::currentFolderPath() const {
    auto* item = folderTree_->currentItem();
    if (!item) return {};
    return variantToPath(item->data(0, kPathRole));
}

void FolderManagerDialog::rebuildTree(const QVector<int>& selectPath) {
    folderTree_->clear();

    QTreeWidgetItem* itemToSelect = nullptr;
    std::function<void(const games::FolderNode&, const QVector<int>&, QTreeWidgetItem*)> addNode =
        [&](const games::FolderNode& node, const QVector<int>& path, QTreeWidgetItem* parentItem) {
            auto* item = parentItem ? new QTreeWidgetItem(parentItem) : new QTreeWidgetItem(folderTree_);
            const QString label = QStringLiteral("%1 (%2)").arg(node.name).arg(node.gameCodes.size());
            item->setText(0, label);
            item->setData(0, kPathRole, pathToVariant(path));
            if (!node.iconPath.isEmpty() && QFile::exists(node.iconPath)) {
                item->setIcon(0, QIcon(node.iconPath));
            } else {
                item->setIcon(0, QIcon::fromTheme(path.isEmpty() ? QStringLiteral("go-home-symbolic")
                                                                 : QStringLiteral("folder-symbolic"),
                                                  QIcon::fromTheme(QStringLiteral("folder"))));
            }
            if (path == selectPath) {
                itemToSelect = item;
            }
            for (int i = 0; i < node.subfolders.size(); ++i) {
                QVector<int> childPath = path;
                childPath.push_back(i);
                addNode(node.subfolders[i], childPath, item);
            }
            item->setExpanded(true);
        };

    addNode(structure_.root, {}, nullptr);
    folderTree_->setCurrentItem(itemToSelect ? itemToSelect : folderTree_->topLevelItem(0));
    onFolderSelected();
}

void FolderManagerDialog::populateFolderGames() {
    gamesList_->clear();
    const auto path = currentFolderPath();
    const auto* node = nodeAtPath(path);
    if (!node) return;

    folderHeaderLabel_->setText(QStringLiteral("%1 (%2)").arg(node->name).arg(node->gameCodes.size()));
    if (!node->iconPath.isEmpty() && QFile::exists(node->iconPath)) {
        folderIconPreview_->setPixmap(
            QPixmap(node->iconPath).scaled(22, 22, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    } else {
        folderIconPreview_->setPixmap(
            QIcon::fromTheme(path.isEmpty() ? QStringLiteral("go-home-symbolic")
                                            : QStringLiteral("folder-symbolic"))
                .pixmap(20, 20));
    }

    for (const QString& code : node->gameCodes) {
        auto* item = new QListWidgetItem(gameNames_.value(code, code), gamesList_);
        item->setData(kCodeRole, code);
    }
    moveGamesBtn_->setEnabled(false);
}

void FolderManagerDialog::onEnabledToggled(bool checked) {
    structure_.enabled = checked;
    editorContainer_->setEnabled(checked);
    presetsBtn_->setEnabled(checked);
    resetBtn_->setEnabled(checked);
}

void FolderManagerDialog::onFolderSelected() {
    const auto path = currentFolderPath();
    const bool isRoot = path.isEmpty();
    const auto* node = nodeAtPath(path);

    renameBtn_->setEnabled(!isRoot);
    deleteBtn_->setEnabled(!isRoot);
    setIconBtn_->setEnabled(!isRoot);
    stockIconBtn_->setEnabled(!isRoot);
    clearIconBtn_->setEnabled(!isRoot && node && !node->iconPath.isEmpty());
    populateFolderGames();
}

void FolderManagerDialog::onNewFolder() {
    bool ok = false;
    const QString name = QInputDialog::getText(
        this, QStringLiteral("New Folder"), QStringLiteral("Folder name:"),
        QLineEdit::Normal, QStringLiteral("New Folder"), &ok).trimmed();
    if (!ok || name.isEmpty()) return;

    auto path = currentFolderPath();
    auto* parentNode = nodeAtPath(path);
    if (!parentNode) return;

    games::FolderNode sub;
    sub.name = name;
    parentNode->subfolders.push_back(std::move(sub));
    path.push_back(parentNode->subfolders.size() - 1);
    rebuildTree(path);
}

void FolderManagerDialog::onRenameFolder() {
    const auto path = currentFolderPath();
    if (path.isEmpty()) return;
    auto* node = nodeAtPath(path);
    if (!node) return;

    bool ok = false;
    const QString name = QInputDialog::getText(
        this, QStringLiteral("Rename Folder"), QStringLiteral("Folder name:"),
        QLineEdit::Normal, node->name, &ok).trimmed();
    if (!ok || name.isEmpty()) return;

    node->name = name;
    rebuildTree(path);
}

void FolderManagerDialog::onSetIcon() {
    const auto path = currentFolderPath();
    if (path.isEmpty()) return;
    auto* node = nodeAtPath(path);
    if (!node) return;

    const QString file = QFileDialog::getOpenFileName(
        this, QStringLiteral("Select Folder Icon"), QDir::homePath(),
        QStringLiteral("Images (*.png *.jpg *.jpeg *.bmp *.webp);;All Files (*)"));
    if (file.isEmpty()) return;

    node->iconPath = file;
    rebuildTree(path);
}

void FolderManagerDialog::onChooseStockIcon() {
    const auto path = currentFolderPath();
    if (path.isEmpty()) return;
    auto* node = nodeAtPath(path);
    if (!node) return;

    QStringList searchDirs = {
        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/folder_images"),
    };
    const QString appDir = QCoreApplication::applicationDirPath();
    if (!appDir.isEmpty()) {
        searchDirs << QDir::cleanPath(appDir + QStringLiteral("/../data/folder_images"))
                   << QDir::cleanPath(appDir + QStringLiteral("/data/folder_images"));
    }
    for (const QString& gen : QStandardPaths::standardLocations(QStandardPaths::GenericDataLocation)) {
        searchDirs << QDir(gen).filePath(QStringLiteral("cloverkit/data/folder_images"))
                   << QDir(gen).filePath(QStringLiteral("cloverkit/folder_images"));
    }
    searchDirs << QStringLiteral("/usr/share/cloverkit/data/folder_images")
               << QStringLiteral("/usr/share/cloverkit/folder_images");
    QString iconDir;
    for (const QString& d : searchDirs) {
        if (QDir(d).exists()) {
            iconDir = d;
            break;
        }
    }
    if (iconDir.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("Stock Icons"),
                                 QStringLiteral("No stock folder_images directory found. Use Browse Icon instead."));
        return;
    }

    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("Choose Stock Folder Icon"));
    dlg.resize(560, 420);
    auto* lay = new QVBoxLayout(&dlg);
    auto* list = new QListWidget(&dlg);
    list->setViewMode(QListView::IconMode);
    list->setResizeMode(QListView::Adjust);
    list->setIconSize(QSize(72, 72));
    list->setGridSize(QSize(96, 100));
    list->setMovement(QListView::Static);

    const QDir dir(iconDir);
    for (const QFileInfo& fi : dir.entryInfoList({QStringLiteral("*.png")}, QDir::Files, QDir::Name)) {
        auto* item = new QListWidgetItem(QIcon(fi.absoluteFilePath()), fi.completeBaseName(), list);
        item->setData(Qt::UserRole, fi.absoluteFilePath());
    }
    connect(list, &QListWidget::itemDoubleClicked, &dlg, &QDialog::accept);
    lay->addWidget(list, 1);

    auto* btns = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(btns, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(btns, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    lay->addWidget(btns);

    if (dlg.exec() == QDialog::Accepted && list->currentItem()) {
        node->iconPath = list->currentItem()->data(Qt::UserRole).toString();
        rebuildTree(path);
    }
}

void FolderManagerDialog::onSplitByLetter() {
    structure_.root.subfolders.clear();
    structure_.root.gameCodes.clear();

    QMap<QString, QStringList> groups;
    for (const QString& code : allGameCodes_) {
        const QString name = gameNames_.value(code, code).trimmed();
        const QChar ch = name.isEmpty() ? QLatin1Char('#') : name[0].toUpper();
        const QString bucket = ch.isLetter() ? QString(ch) : QStringLiteral("0–9");
        groups[bucket].append(code);
    }
    for (auto it = groups.constBegin(); it != groups.constEnd(); ++it) {
        games::FolderNode sub;
        sub.name = it.key();
        sub.gameCodes = it.value();
        structure_.root.subfolders.push_back(std::move(sub));
    }
    rebuildTree({});
}

void FolderManagerDialog::onSplitByCore() {
    structure_.root.subfolders.clear();
    structure_.root.gameCodes.clear();

    QMap<QString, QStringList> groups;
    for (const QString& code : allGameCodes_) {
        groups[gameCores_.value(code, QStringLiteral("Other"))].append(code);
    }
    for (auto it = groups.constBegin(); it != groups.constEnd(); ++it) {
        games::FolderNode sub;
        sub.name = it.key();
        sub.gameCodes = it.value();
        structure_.root.subfolders.push_back(std::move(sub));
    }
    rebuildTree({});
}

void FolderManagerDialog::onSplitEqually() {
    bool ok = false;
    const int maxPer = QInputDialog::getInt(
        this, QStringLiteral("Split Equally"), QStringLiteral("Maximum games per folder:"),
        30, 1, 100, 1, &ok);
    if (!ok) return;

    structure_.root.subfolders.clear();
    structure_.root.gameCodes.clear();

    if (allGameCodes_.size() <= maxPer) {
        structure_.root.gameCodes = allGameCodes_;
        rebuildTree({});
        return;
    }

    int page = 1;
    for (int i = 0; i < allGameCodes_.size(); i += maxPer) {
        games::FolderNode sub;
        sub.name = QStringLiteral("Page %1").arg(page++);
        for (int j = i; j < std::min<int>(i + maxPer, allGameCodes_.size()); ++j) {
            sub.gameCodes.append(allGameCodes_[j]);
        }
        structure_.root.subfolders.push_back(std::move(sub));
    }
    rebuildTree({});
}

void FolderManagerDialog::onClearIcon() {
    const auto path = currentFolderPath();
    if (path.isEmpty()) return;
    auto* node = nodeAtPath(path);
    if (!node) return;

    node->iconPath.clear();
    rebuildTree(path);
}

void FolderManagerDialog::onDeleteFolder() {
    const auto path = currentFolderPath();
    if (path.isEmpty()) return;
    auto* node = nodeAtPath(path);
    if (!node) return;

    // Collect all games inside this folder & its descendants and move them back to Home
    QSet<QString> rescued;
    node->collectCodes(rescued);
    for (const QString& c : rescued) {
        if (!structure_.root.gameCodes.contains(c)) {
            structure_.root.gameCodes.append(c);
        }
    }

    QVector<int> parentPath = path;
    const int childIdx = parentPath.takeLast();
    auto* parentNode = nodeAtPath(parentPath);
    if (parentNode && childIdx >= 0 && childIdx < parentNode->subfolders.size()) {
        parentNode->subfolders.removeAt(childIdx);
    }
    rebuildTree(parentPath);
}

void FolderManagerDialog::collectFolderPaths(const games::FolderNode& node,
                                             const QVector<int>& path,
                                             const QString& prefix,
                                             QVector<QPair<QString, QVector<int>>>& out) const {
    const QString label = prefix.isEmpty() ? node.name : (prefix + QStringLiteral(" / ") + node.name);
    out.push_back({label, path});
    for (int i = 0; i < node.subfolders.size(); ++i) {
        QVector<int> childPath = path;
        childPath.push_back(i);
        collectFolderPaths(node.subfolders[i], childPath, label, out);
    }
}

void FolderManagerDialog::moveGameCodesToFolder(const QStringList& codes,
                                                const QVector<int>& srcPath,
                                                const QVector<int>& dstPath) {
    if (codes.isEmpty() || srcPath == dstPath) return;
    auto* srcNode = nodeAtPath(srcPath);
    auto* dstNode = nodeAtPath(dstPath);
    if (!srcNode || !dstNode || srcNode == dstNode) return;

    for (const QString& code : codes) {
        srcNode->gameCodes.removeAll(code);
        if (!dstNode->gameCodes.contains(code)) {
            dstNode->gameCodes.append(code);
        }
    }
    rebuildTree(srcPath);
}

void FolderManagerDialog::onMoveGames() {
    const auto selectedItems = gamesList_->selectedItems();
    if (selectedItems.isEmpty()) return;

    const auto srcPath = currentFolderPath();
    QVector<QPair<QString, QVector<int>>> targets;
    collectFolderPaths(structure_.root, {}, QString(), targets);

    QMenu menu(this);
    for (const auto& t : targets) {
        auto* act = menu.addAction(t.first);
        act->setEnabled(t.second != srcPath);
        act->setData(pathToVariant(t.second));
    }

    QAction* chosen = menu.exec(moveGamesBtn_->mapToGlobal(QPoint(0, moveGamesBtn_->height())));
    if (!chosen) return;

    QStringList codes;
    for (const auto* item : selectedItems) {
        codes.append(item->data(kCodeRole).toString());
    }
    moveGameCodesToFolder(codes, srcPath, variantToPath(chosen->data()));
}

void FolderManagerDialog::onResetFlat() {
    structure_.root.subfolders.clear();
    structure_.root.gameCodes = allGameCodes_;
    rebuildTree({});
}

} // namespace hakchi::ui
