#include "ui/UsbDriveDialog.h"
#include "ui/CoverSearchDialog.h"
#include "ui/DesktopNotify.h"

#include <QDesktopServices>
#include <QDir>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QHash>
#include <QHeaderView>
#include <QIcon>
#include <QItemSelectionModel>
#include <QLocale>
#include <QMap>
#include <QMessageBox>
#include <QMimeData>
#include <QPixmap>
#include <QScopedValueRollback>
#include <QScrollArea>
#include <QSet>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStorageInfo>
#include <QTextStream>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <algorithm>
#include <functional>
#include <memory>

namespace hakchi::ui {

namespace {

constexpr int kColName = 0;
constexpr int kColPlatform = 1;
constexpr int kColFolder = 2;
constexpr int kColSize = 3;

QIcon compatWarningIcon() {
    const QIcon base = QIcon::fromTheme(QStringLiteral("data-warning"),
                                        QIcon::fromTheme(QStringLiteral("dialog-warning")));
    QIcon out;
    for (int sz : {16, 32}) {
        const QPixmap pm = base.pixmap(sz, sz, QIcon::Normal);
        if (!pm.isNull()) {
            out.addPixmap(pm, QIcon::Normal);
            out.addPixmap(pm, QIcon::Selected);
        }
    }
    return out.isNull() ? base : out;
}

QIcon compatInfoIcon() {
    const QIcon base = QIcon::fromTheme(QStringLiteral("data-information"),
                                        QIcon::fromTheme(QStringLiteral("dialog-information"),
                                                         QIcon::fromTheme(QStringLiteral("documentinfo-symbolic"))));
    QIcon out;
    for (int sz : {16, 32}) {
        const QPixmap pm = base.pixmap(sz, sz, QIcon::Normal);
        if (!pm.isNull()) {
            out.addPixmap(pm, QIcon::Normal);
            out.addPixmap(pm, QIcon::Selected);
        }
    }
    return out.isNull() ? base : out;
}

QColor parseRgbTriple(const QString& value) {
    const QStringList parts = value.split(QLatin1Char(','));
    if (parts.size() < 3) return {};
    bool okR = false, okG = false, okB = false;
    const int r = parts[0].trimmed().toInt(&okR);
    const int g = parts[1].trimmed().toInt(&okG);
    const int b = parts[2].trimmed().toInt(&okB);
    if (!okR || !okG || !okB) return {};
    if (r < 0 || r > 255 || g < 0 || g > 255 || b < 0 || b > 255) return {};
    return QColor(r, g, b);
}

QColor readKdeColorsViewKey(const QString& primaryKey, const QString& secondaryKey = {}) {
    QFile f(QDir::homePath() + QStringLiteral("/.config/kdeglobals"));
    if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QTextStream in(&f);
        bool inColorsView = false;
        QColor primary;
        QColor secondary;
        const QString pPrefix = primaryKey + QLatin1Char('=');
        const QString sPrefix = secondaryKey.isEmpty() ? QString() : (secondaryKey + QLatin1Char('='));
        while (!in.atEnd()) {
            const QString line = in.readLine().trimmed();
            if (line.startsWith(QLatin1Char('[')) && line.endsWith(QLatin1Char(']'))) {
                inColorsView = (line == QStringLiteral("[Colors:View]"));
                continue;
            }
            if (!inColorsView) continue;
            if (line.startsWith(pPrefix)) {
                primary = parseRgbTriple(line.mid(pPrefix.size()));
            } else if (!sPrefix.isEmpty() && line.startsWith(sPrefix)) {
                secondary = parseRgbTriple(line.mid(sPrefix.size()));
            }
        }
        if (primary.isValid()) return primary;
        if (secondary.isValid()) return secondary;
    }
    return {};
}

QColor kdeWarningTextColor() {
    const QColor c = readKdeColorsViewKey(QStringLiteral("ForegroundNeutral"),
                                          QStringLiteral("ForegroundNegative"));
    return c.isValid() ? c : QColor(246, 116, 0); // Breeze NeutralText fallback
}

QColor kdeInfoTextColor(const QPalette& fallbackPal) {
    const QColor c = readKdeColorsViewKey(QStringLiteral("ForegroundActive"));
    return c.isValid() ? c : fallbackPal.color(QPalette::WindowText);
}

QString platformLabelForGame(const games::GameEntry& g) {
    if (const auto matched = games::CoreRegistry::matchCoreFromExec(g.desktop.exec);
        matched.has_value() && !matched->systemName.isEmpty()) {
        return matched->systemName;
    }
    if (g.code.startsWith(QStringLiteral("CLV-U-"))) return QStringLiteral("SNES");
    if (g.code.startsWith(QStringLiteral("CLV-H-"))) return QStringLiteral("NES");
    if (g.code.startsWith(QStringLiteral("CLV-A-"))) return QStringLiteral("GBA");
    if (g.code.startsWith(QStringLiteral("CLV-C-"))) return QStringLiteral("GB/GBC");
    if (g.code.startsWith(QStringLiteral("CLV-G-"))) return QStringLiteral("Genesis");
    if (g.code.startsWith(QStringLiteral("CLV-6-"))) return QStringLiteral("N64");
    if (g.code.startsWith(QStringLiteral("CLV-P-"))
        && !g.code.startsWith(QStringLiteral("CLV-P-S"))
        && !g.code.startsWith(QStringLiteral("CLV-P-N"))
        && !g.code.startsWith(QStringLiteral("CLV-P-H"))) {
        return QStringLiteral("PS1");
    }
    return QStringLiteral("—");
}

constexpr int kRoleCode = Qt::UserRole;
constexpr int kRoleFolder = Qt::UserRole + 1;

QString formatBytes(int64_t bytes) {
    if (bytes < 0) return QStringLiteral("—");
    const int precision = (bytes >= 1024 * 1024) ? 1 : 0;
    return QLocale::system().formattedDataSize(bytes, precision, QLocale::DataSizeTraditionalFormat);
}

bool isNumberedFolderName(const QString& name) {
    if (name.size() < 3) return false;
    for (QChar ch : name) {
        if (!ch.isDigit()) return false;
    }
    return true;
}

bool isMenuNavigationEntry(const games::GameEntry& entry) {
    return entry.code.startsWith(QStringLiteral("CLV-S-"))
           || entry.desktop.exec.trimmed().startsWith(QStringLiteral("/bin/chmenu"));
}

int countClvDirs(const QString& folderPath) {
    QDir dir(folderPath);
    if (!dir.exists()) return 0;
    return static_cast<int>(
        dir.entryList({QStringLiteral("CLV-*")}, QDir::Dirs | QDir::NoDotAndDotDot).size());
}

QStringList listNumberedFoldersSorted(const QString& baseDir) {
    QDir dir(baseDir);
    if (!dir.exists()) return {};
    QStringList names;
    const auto subdirs = dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QFileInfo& fi : subdirs) {
        const QString name = fi.fileName();
        if (isNumberedFolderName(name)) {
            names.append(name);
        }
    }
    std::sort(names.begin(), names.end(), [](const QString& a, const QString& b) {
        const int ai = a.toInt();
        const int bi = b.toInt();
        if (ai != bi) return ai < bi;
        return a < b;
    });
    return names;
}

QString pickTargetFolderForImport(const QString& baseDir, int maxGamesPerFolder) {
    if (maxGamesPerFolder <= 0) {
        const QString folder000 = QDir(baseDir).filePath(QStringLiteral("000"));
        QDir().mkpath(folder000);
        return folder000;
    }
    for (int idx = 0; idx < 10000; ++idx) {
        const QString folderName = QStringLiteral("%1").arg(idx, 3, 10, QLatin1Char('0'));
        const QString folderPath = QDir(baseDir).filePath(folderName);
        if (!QDir(folderPath).exists()) {
            QDir().mkpath(folderPath);
            return folderPath;
        }
        if (countClvDirs(folderPath) < maxGamesPerFolder) {
            return folderPath;
        }
    }
    const QString fallback = QDir(baseDir).filePath(QStringLiteral("000"));
    QDir().mkpath(fallback);
    return fallback;
}

QString resolveUsbGamesBaseDir(const QString& usbRoot) {
    const QString rawGamesDir = QDir(usbRoot).filePath(QStringLiteral("hakchi/games"));
    QDir rawDir(rawGamesDir);
    if (!rawDir.exists()) {
        return rawGamesDir;
    }

    if (!listNumberedFoldersSorted(rawGamesDir).isEmpty()
        || !rawDir.entryList({QStringLiteral("CLV-*")}, QDir::Dirs | QDir::NoDotAndDotDot).isEmpty()) {
        return rawGamesDir;
    }

    QStringList separateSysBases;
    const auto subdirs = rawDir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QFileInfo& sub : subdirs) {
        const QString name = sub.fileName();
        if (name.startsWith(QLatin1Char('.'))
            || name.startsWith(QStringLiteral("CLV-"))
            || isNumberedFolderName(name)) {
            continue;
        }
        const QString subPath = sub.absoluteFilePath();
        if (!listNumberedFoldersSorted(subPath).isEmpty()
            || !QDir(subPath).entryList({QStringLiteral("CLV-*")}, QDir::Dirs | QDir::NoDotAndDotDot).isEmpty()) {
            separateSysBases.append(subPath);
        }
    }

    if (separateSysBases.size() == 1) {
        return separateSysBases.first();
    }
    return rawGamesDir;
}

bool isCandidateRemovableVolume(const QStorageInfo& vol) {
    if (!vol.isValid() || !vol.isReady() || vol.isReadOnly() || vol.bytesTotal() <= 0) {
        return false;
    }

    const QString fsType = QString::fromUtf8(vol.fileSystemType()).toLower();
    static const QSet<QString> excludedFs = {
        QStringLiteral("tmpfs"),         QStringLiteral("devtmpfs"),
        QStringLiteral("squashfs"),      QStringLiteral("overlay"),
        QStringLiteral("overlayfs"),     QStringLiteral("proc"),
        QStringLiteral("sysfs"),         QStringLiteral("devpts"),
        QStringLiteral("securityfs"),    QStringLiteral("pstore"),
        QStringLiteral("efivarfs"),      QStringLiteral("bpf"),
        QStringLiteral("tracefs"),       QStringLiteral("debugfs"),
        QStringLiteral("configfs"),      QStringLiteral("fusectl"),
        QStringLiteral("mqueue"),        QStringLiteral("hugetlbfs"),
        QStringLiteral("autofs"),        QStringLiteral("rpc_pipefs"),
        QStringLiteral("nsfs"),          QStringLiteral("ramfs"),
        QStringLiteral("fuse.portal"),   QStringLiteral("fuse.gvfsd-fuse"),
        QStringLiteral("fuse.kio-fuse"), QStringLiteral("fuse.sshfs"),
    };
    if (excludedFs.contains(fsType) || fsType.startsWith(QStringLiteral("cgroup"))) {
        return false;
    }

    const QString device = QString::fromUtf8(vol.device());
    if (device.startsWith(QStringLiteral("/dev/loop"))) {
        return false;
    }

    const QString rootPath = QDir::cleanPath(vol.rootPath());
    static const QSet<QString> excludedExact = {
        QStringLiteral("/"),         QStringLiteral("/boot"),
        QStringLiteral("/boot/efi"), QStringLiteral("/efi"),
        QStringLiteral("/home"),     QStringLiteral("/var"),
        QStringLiteral("/usr"),      QStringLiteral("/tmp"),
        QStringLiteral("/opt"),      QStringLiteral("/srv"),
        QStringLiteral("/root"),     QStringLiteral("/etc"),
        QStringLiteral("/nix"),      QStringLiteral("/snap"),
    };
    if (excludedExact.contains(rootPath)) {
        return false;
    }

    if (rootPath.startsWith(QStringLiteral("/run/"))
        && !rootPath.startsWith(QStringLiteral("/run/media/"))) {
        return false;
    }

    static const QStringList excludedPrefixes = {
        QStringLiteral("/boot/"), QStringLiteral("/var/"),  QStringLiteral("/usr/"),
        QStringLiteral("/proc/"), QStringLiteral("/sys/"),  QStringLiteral("/dev/"),
        QStringLiteral("/snap/"), QStringLiteral("/nix/"),
    };
    for (const QString& prefix : excludedPrefixes) {
        if (rootPath.startsWith(prefix)) {
            return false;
        }
    }

    return true;
}

int volumePriorityRank(const QString& rootPath) {
    if (QDir(rootPath).exists(QStringLiteral("hakchi/games"))) {
        return 0;
    }
    if (rootPath.startsWith(QStringLiteral("/run/media/"))
        || rootPath.startsWith(QStringLiteral("/media/"))
        || rootPath.startsWith(QStringLiteral("/mnt/"))) {
        return 1;
    }
    return 2;
}

QString formatDriveComboLabel(const QString& rootPath, bool isCustomFolder) {
    QStorageInfo info(rootPath);
    info.refresh();

    QString title;
    if (!isCustomFolder) {
        const QString volName = info.name().trimmed();
        if (!volName.isEmpty() && volName != rootPath) {
            title = QStringLiteral("%1 (%2)").arg(volName, rootPath);
        }
    }
    if (title.isEmpty()) {
        const QString leaf = QFileInfo(rootPath).fileName();
        if (!leaf.isEmpty() && leaf != rootPath) {
            title = QStringLiteral("%1 (%2)").arg(leaf, rootPath);
        } else {
            title = rootPath;
        }
    }

    if (info.isValid() && info.isReady() && info.bytesTotal() > 0) {
        return QStringLiteral("%1 — %2 free of %3")
            .arg(title, formatBytes(info.bytesAvailable()), formatBytes(info.bytesTotal()));
    }
    return title;
}

bool isSupportedRomOrArchiveFile(const QFileInfo& fi) {
    if (!fi.isFile()) return false;
    const QString ext = fi.suffix().toLower();
    return ext == QStringLiteral("zip")
           || ext == QStringLiteral("7z")
           || games::CoreRegistry::isSupportedExtension(ext);
}

QStringList extractDroppedRomFiles(const QMimeData* mime) {
    if (!mime || !mime->hasUrls()) return {};
    QStringList files;
    for (const QUrl& url : mime->urls()) {
        if (!url.isLocalFile()) continue;
        const QFileInfo fi(url.toLocalFile());
        if (isSupportedRomOrArchiveFile(fi)) {
            const QString abs = fi.absoluteFilePath();
            if (!files.contains(abs)) {
                files.append(abs);
            }
        }
    }
    return files;
}

class NumericSizeTreeItem : public QTreeWidgetItem {
public:
    using QTreeWidgetItem::QTreeWidgetItem;

    bool operator<(const QTreeWidgetItem& other) const override {
        const int col = treeWidget() ? treeWidget()->sortColumn() : 0;
        if (col == kColSize) {
            return data(kColSize, Qt::UserRole).toLongLong() < other.data(kColSize, Qt::UserRole).toLongLong();
        }
        if (col == kColFolder) {
            bool okA = false;
            bool okB = false;
            const int a = text(kColFolder).toInt(&okA);
            const int b = other.text(kColFolder).toInt(&okB);
            if (okA && okB && a != b) {
                return a < b;
            }
        }
        return QString::compare(text(col), other.text(col), Qt::CaseInsensitive) < 0;
    }
};

class RomDropTreeWidget : public QTreeWidget {
public:
    std::function<bool()> canAcceptFileDrop;
    std::function<void(const QStringList&)> filesDropped;

    explicit RomDropTreeWidget(QWidget* parent = nullptr) : QTreeWidget(parent) {
        setAcceptDrops(true);
        viewport()->setAcceptDrops(true);
    }

protected:
    void dragEnterEvent(QDragEnterEvent* event) override {
        if ((!canAcceptFileDrop || canAcceptFileDrop())
            && !extractDroppedRomFiles(event->mimeData()).isEmpty()) {
            event->acceptProposedAction();
            return;
        }
        event->ignore();
    }

    void dragMoveEvent(QDragMoveEvent* event) override {
        if ((!canAcceptFileDrop || canAcceptFileDrop())
            && !extractDroppedRomFiles(event->mimeData()).isEmpty()) {
            event->acceptProposedAction();
            return;
        }
        event->ignore();
    }

    void dropEvent(QDropEvent* event) override {
        if (canAcceptFileDrop && !canAcceptFileDrop()) {
            event->ignore();
            return;
        }
        const QStringList files = extractDroppedRomFiles(event->mimeData());
        if (files.isEmpty()) {
            event->ignore();
            return;
        }
        event->acceptProposedAction();
        if (filesDropped) {
            QTimer::singleShot(0, this, [cb = filesDropped, files]() { cb(files); });
        }
    }
};

void disableAutoDefault(QPushButton* btn) {
    if (!btn) return;
    btn->setAutoDefault(false);
    btn->setDefault(false);
}

} // namespace

UsbDriveDialog::UsbDriveDialog(bool autoCompress,
                               games::CoverOptions coverOptions,
                               bool autoPatch,
                               int maxGamesPerFolder,
                               bool showAllCores,
                               bool alwaysShowCommandLine,
                               int builtInNoteMode,
                               QWidget* parent)
    : QDialog(parent),
      autoCompress_(autoCompress),
      autoPatch_(autoPatch),
      maxGamesPerFolder_(maxGamesPerFolder),
      showAllCores_(showAllCores),
      alwaysShowCommandLine_(alwaysShowCommandLine),
      builtInNoteMode_(builtInNoteMode),
      coverOptions_(coverOptions) {
    setWindowTitle(QStringLiteral("USB Drive Manager"));
    resize(920, 540);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(14, 14, 14, 14);
    root->setSpacing(10);

    // Top drive selector bar
    auto* driveRow = new QHBoxLayout();
    driveRow->setSpacing(8);

    driveCombo_ = new QComboBox(this);
    driveCombo_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    driveCombo_->setMinimumContentsLength(24);
    connect(driveCombo_, &QComboBox::currentIndexChanged, this, &UsbDriveDialog::onDriveComboChanged);

    refreshDrivesBtn_ = new QPushButton(
        QIcon::fromTheme(QStringLiteral("view-refresh-symbolic"),
                         QIcon::fromTheme(QStringLiteral("view-refresh"))),
        QString(), this);
    refreshDrivesBtn_->setAccessibleName(QStringLiteral("Refresh drives"));
    disableAutoDefault(refreshDrivesBtn_);
    connect(refreshDrivesBtn_, &QPushButton::clicked, this, &UsbDriveDialog::onRefreshDrives);

    browseBtn_ = new QPushButton(
        QIcon::fromTheme(QStringLiteral("folder-open-symbolic"),
                         QIcon::fromTheme(QStringLiteral("folder-open"))),
        QStringLiteral("Browse..."), this);
    disableAutoDefault(browseBtn_);
    connect(browseBtn_, &QPushButton::clicked, this, &UsbDriveDialog::onBrowseDrive);

    driveRow->addWidget(driveCombo_, 1);
    driveRow->addWidget(refreshDrivesBtn_);
    driveRow->addWidget(browseBtn_);
    root->addLayout(driveRow);

    // Main horizontal splitter: games list on left, single-game inspector on right
    auto* splitter = new QSplitter(Qt::Horizontal, this);
    splitter->setChildrenCollapsible(false);

    auto* leftPane = new QWidget(splitter);
    auto* leftLayout = new QVBoxLayout(leftPane);
    leftLayout->setContentsMargins(0, 0, 6, 0);
    leftLayout->setSpacing(8);

    filterEdit_ = new QLineEdit(leftPane);
    filterEdit_->setPlaceholderText(QStringLiteral("Filter games..."));
    filterEdit_->setClearButtonEnabled(true);
    filterEdit_->addAction(
        QIcon::fromTheme(QStringLiteral("edit-find-symbolic"),
                         QIcon::fromTheme(QStringLiteral("edit-find"))),
        QLineEdit::LeadingPosition);
    connect(filterEdit_, &QLineEdit::textChanged, this, &UsbDriveDialog::rebuildList);
    leftLayout->addWidget(filterEdit_);

    auto* dropTree = new RomDropTreeWidget(leftPane);
    dropTree->canAcceptFileDrop = [this]() { return !isBusy() && hasDrive(); };
    dropTree->filesDropped = [this](const QStringList& files) { importFiles(files); };
    tree_ = dropTree;

    tree_->setColumnCount(4);
    tree_->setHeaderLabels({
        QStringLiteral("Game"),
        QStringLiteral("Platform"),
        QStringLiteral("Folder"),
        QStringLiteral("Size"),
    });
    tree_->setRootIsDecorated(false);
    tree_->setAlternatingRowColors(true);
    tree_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    tree_->setSortingEnabled(true);
    tree_->sortByColumn(kColName, Qt::AscendingOrder);
    tree_->setColumnHidden(kColFolder, true);
    tree_->setContextMenuPolicy(Qt::CustomContextMenu);

    auto* hdr = tree_->header();
    hdr->setStretchLastSection(false);
    hdr->setSectionResizeMode(kColName, QHeaderView::Stretch);
    hdr->setSectionResizeMode(kColPlatform, QHeaderView::ResizeToContents);
    hdr->setSectionResizeMode(kColFolder, QHeaderView::ResizeToContents);
    hdr->setSectionResizeMode(kColSize, QHeaderView::ResizeToContents);

    connect(tree_, &QTreeWidget::itemSelectionChanged, this, &UsbDriveDialog::onTreeSelectionChanged);
    connect(tree_, &QTreeWidget::customContextMenuRequested, this, &UsbDriveDialog::onTreeContextMenu);

    auto* delShortcut = new QShortcut(QKeySequence::Delete, tree_);
    delShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(delShortcut, &QShortcut::activated, this, [this]() {
        if (removeBtn_ && removeBtn_->isEnabled()) {
            onRemoveSelected();
        }
    });
    leftLayout->addWidget(tree_, 1);

    // Right-side inspector
    auto* rightScroll = new QScrollArea(splitter);
    rightScroll->setFrameShape(QFrame::NoFrame);
    rightScroll->setWidgetResizable(true);
    rightScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    inspectorWidget_ = new QWidget(rightScroll);
    auto* inspectorLayout = new QVBoxLayout(inspectorWidget_);
    inspectorLayout->setContentsMargins(10, 4, 4, 4);
    inspectorLayout->setSpacing(12);

    auto* coverRow = new QHBoxLayout();
    coverRow->setSpacing(12);

    coverPreview_ = new QLabel(inspectorWidget_);
    coverPreview_->setFixedSize(160, 144);
    coverPreview_->setAlignment(Qt::AlignCenter);
    coverPreview_->setFrameShape(QFrame::StyledPanel);
    coverPreview_->setText(QStringLiteral("No box art"));

    auto* coverBtns = new QVBoxLayout();
    coverBtns->setSpacing(6);

    fetchCoverBtn_ = new QPushButton(
        QIcon::fromTheme(QStringLiteral("edit-find-symbolic"),
                         QIcon::fromTheme(QStringLiteral("edit-find"))),
        QStringLiteral("Fetch Art..."), inspectorWidget_);
    disableAutoDefault(fetchCoverBtn_);
    connect(fetchCoverBtn_, &QPushButton::clicked, this, &UsbDriveDialog::onFetchCoverClicked);

    browseCoverBtn_ = new QPushButton(
        QIcon::fromTheme(QStringLiteral("insert-image-symbolic"),
                         QIcon::fromTheme(QStringLiteral("insert-image"))),
        QStringLiteral("Browse Art..."), inspectorWidget_);
    disableAutoDefault(browseCoverBtn_);
    connect(browseCoverBtn_, &QPushButton::clicked, this, &UsbDriveDialog::onBrowseCoverClicked);

    clearCoverBtn_ = new QPushButton(
        QIcon::fromTheme(QStringLiteral("edit-clear-symbolic"),
                         QIcon::fromTheme(QStringLiteral("edit-clear"))),
        QStringLiteral("Clear"), inspectorWidget_);
    disableAutoDefault(clearCoverBtn_);
    clearCoverBtn_->setEnabled(false);
    connect(clearCoverBtn_, &QPushButton::clicked, this, &UsbDriveDialog::onClearCoverClicked);

    coverBtns->addWidget(fetchCoverBtn_);
    coverBtns->addWidget(browseCoverBtn_);
    coverBtns->addWidget(clearCoverBtn_);
    coverBtns->addStretch(1);

    coverRow->addWidget(coverPreview_);
    coverRow->addLayout(coverBtns);
    coverRow->addStretch(1);
    inspectorLayout->addLayout(coverRow);

    inspectorForm_ = new QFormLayout();
    inspectorForm_->setHorizontalSpacing(12);
    inspectorForm_->setVerticalSpacing(8);
    inspectorForm_->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);

    codeValue_ = new QLabel(QStringLiteral("—"), inspectorWidget_);
    codeValue_->setTextInteractionFlags(Qt::TextSelectableByMouse);

    nameEdit_ = new QLineEdit(inspectorWidget_);

    coreCombo_ = new QComboBox(inspectorWidget_);
    coreCombo_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    coreCombo_->setMinimumContentsLength(16);
    coreCombo_->addItem(QStringLiteral("Custom / Unlisted"), QString());
    for (const auto& c : games::CoreRegistry::allCores()) {
        coreCombo_->addItem(c.displayName, c.id);
    }
    connect(coreCombo_, &QComboBox::currentIndexChanged, this, [this](int idx) {
        if (updatingUi_) return;
        updateCommandLineVisibility();
        if (idx > 0) {
            const QString coreId = coreCombo_->itemData(idx).toString();
            for (const auto& c : games::CoreRegistry::allCores()) {
                if (c.id == coreId) {
                    QScopedValueRollback<bool> guard(updatingUi_, true);
                    execEdit_->setText(games::CoreRegistry::applyCoreToExec(execEdit_->text(), c));
                    break;
                }
            }
        }
        updateCompatibilityBanner(findEntry(currentFolder_, currentCode_), execEdit_->text());
    });

    execEdit_ = new QLineEdit(inspectorWidget_);
    connect(execEdit_, &QLineEdit::textChanged, this, [this](const QString& text) {
        if (updatingUi_) return;
        updateCompatibilityBanner(findEntry(currentFolder_, currentCode_), text);
    });

    inspectorForm_->addRow(QStringLiteral("Code:"), codeValue_);
    inspectorForm_->addRow(QStringLiteral("Name:"), nameEdit_);
    inspectorForm_->addRow(QStringLiteral("Core:"), coreCombo_);
    inspectorForm_->addRow(QStringLiteral("Command line:"), execEdit_);
    inspectorLayout->addLayout(inspectorForm_);
    updateCommandLineVisibility();

    compatBanner_ = new QWidget(inspectorWidget_);
    compatBannerLayout_ = new QVBoxLayout(compatBanner_);
    compatBannerLayout_->setContentsMargins(0, 2, 0, 2);
    compatBannerLayout_->setSpacing(8);
    compatBanner_->hide();
    inspectorLayout->addWidget(compatBanner_);

    auto* inspectorActions = new QHBoxLayout();
    inspectorActions->setSpacing(8);

    saveBtn_ = new QPushButton(
        QIcon::fromTheme(QStringLiteral("document-save-symbolic"),
                         QIcon::fromTheme(QStringLiteral("document-save"))),
        QStringLiteral("Save"), inspectorWidget_);
    disableAutoDefault(saveBtn_);
    connect(saveBtn_, &QPushButton::clicked, this, &UsbDriveDialog::onSaveInspectorClicked);

    inspectorActions->addStretch(1);
    inspectorActions->addWidget(saveBtn_);
    inspectorLayout->addLayout(inspectorActions);
    inspectorLayout->addStretch(1);

    rightScroll->setWidget(inspectorWidget_);

    splitter->addWidget(leftPane);
    splitter->addWidget(rightScroll);
    splitter->setStretchFactor(0, 3);
    splitter->setStretchFactor(1, 2);
    splitter->setSizes({520, 360});
    root->addWidget(splitter, 1);

    // Footer actions
    auto* footer = new QHBoxLayout();
    footer->setSpacing(8);

    summaryLabel_ = new QLabel(QStringLiteral("No USB drive selected"), this);
    summaryLabel_->setEnabled(false);

    addBtn_ = new QPushButton(
        QIcon::fromTheme(QStringLiteral("list-add-symbolic"),
                         QIcon::fromTheme(QStringLiteral("list-add"))),
        QStringLiteral("Add Games..."), this);
    disableAutoDefault(addBtn_);
    addBtn_->setEnabled(false);
    connect(addBtn_, &QPushButton::clicked, this, &UsbDriveDialog::onAddGames);

    compressBtn_ = new QPushButton(
        QIcon::fromTheme(QStringLiteral("archive-insert-symbolic"),
                         QIcon::fromTheme(QStringLiteral("package-x-generic"))),
        QStringLiteral("Compress"), this);
    disableAutoDefault(compressBtn_);
    compressBtn_->setEnabled(false);
    compressMenu_ = new QMenu(compressBtn_);
    compressAction_ = compressMenu_->addAction(
        QIcon::fromTheme(QStringLiteral("archive-insert-symbolic"),
                         QIcon::fromTheme(QStringLiteral("package-x-generic"))),
        QStringLiteral("Compress (.7z)"),
        this,
        &UsbDriveDialog::onCompressSelected);
    decompressAction_ = compressMenu_->addAction(
        QIcon::fromTheme(QStringLiteral("archive-extract-symbolic"),
                         QIcon::fromTheme(QStringLiteral("archive-extract"))),
        QStringLiteral("Decompress"),
        this,
        &UsbDriveDialog::onDecompressSelected);
    compressBtn_->setMenu(compressMenu_);

    removeBtn_ = new QPushButton(
        QIcon::fromTheme(QStringLiteral("edit-delete-symbolic"),
                         QIcon::fromTheme(QStringLiteral("edit-delete"))),
        QStringLiteral("Remove"), this);
    disableAutoDefault(removeBtn_);
    removeBtn_->setEnabled(false);
    connect(removeBtn_, &QPushButton::clicked, this, &UsbDriveDialog::onRemoveSelected);

    openFolderBtn_ = new QPushButton(
        QIcon::fromTheme(QStringLiteral("folder-open-symbolic"),
                         QIcon::fromTheme(QStringLiteral("folder-open"))),
        QStringLiteral("Open Folder"), this);
    disableAutoDefault(openFolderBtn_);
    openFolderBtn_->setEnabled(false);
    connect(openFolderBtn_, &QPushButton::clicked, this, &UsbDriveDialog::onOpenFolder);

    buttonBox_ = new QDialogButtonBox(QDialogButtonBox::Close, this);
    disableAutoDefault(buttonBox_->button(QDialogButtonBox::Close));
    connect(buttonBox_, &QDialogButtonBox::rejected, this, &QDialog::reject);

    footer->addWidget(summaryLabel_, 1);
    footer->addWidget(addBtn_);
    footer->addWidget(compressBtn_);
    footer->addWidget(removeBtn_);
    footer->addWidget(openFolderBtn_);
    footer->addWidget(buttonBox_);
    root->addLayout(footer);

    loadInspector({}, nullptr);
    refreshDriveList();
}

bool UsbDriveDialog::confirmCancelBusyOp(bool closeDialogAfter) {
    if (!isBusy() || !activeCancel_) return false;
    if (activeCancel_->load()) {
        if (closeDialogAfter) closeAfterOp_ = true;
        return true;
    }
    if (confirmingCancel_) return false;

    QScopedValueRollback<bool> guard(confirmingCancel_, true);

    QString title;
    QString text;
    if (busyOp_ == BusyOp::Importing) {
        title = QStringLiteral("Import in Progress");
        text = QStringLiteral(
            "Importing games to the USB drive is currently in progress.\n\n"
            "Games already imported will remain on the USB drive, and the remaining files in this batch will be skipped.\n\n"
            "Stop importing?");
    } else if (busyOp_ == BusyOp::Compressing) {
        title = QStringLiteral("Compression in Progress");
        text = QStringLiteral(
            "Compressing ROMs on the USB drive is currently in progress.\n\n"
            "Games already processed will keep their new state, and remaining selected games will stay unchanged.\n\n"
            "Stop compressing?");
    } else {
        title = QStringLiteral("Decompression in Progress");
        text = QStringLiteral(
            "Decompressing ROMs on the USB drive is currently in progress.\n\n"
            "Games already processed will keep their new state, and remaining selected games will stay unchanged.\n\n"
            "Stop decompressing?");
    }

    const auto reply = QMessageBox::question(
        this, title, text, QMessageBox::Yes | QMessageBox::No, QMessageBox::No);

    if (reply == QMessageBox::Yes) {
        if (isBusy() && activeCancel_) {
            activeCancel_->store(true);
            if (closeDialogAfter) closeAfterOp_ = true;
            if (activeProgress_) {
                activeProgress_->setLabelText(QStringLiteral("Cancelling..."));
                activeProgress_->setCancelButton(nullptr);
                activeProgress_->show();
            }
        }
        return true;
    }

    // User chose No (keep running): QProgressDialog::cancel() hides the dialog even with autoClose=false,
    // so explicitly re-show it if the operation is still running.
    if (isBusy() && activeCancel_ && !activeCancel_->load() && activeProgress_) {
        activeProgress_->show();
    }
    return false;
}

void UsbDriveDialog::reject() {
    if (isBusy()) {
        confirmCancelBusyOp(true);
        return;
    }
    QDialog::reject();
}

void UsbDriveDialog::closeEvent(QCloseEvent* event) {
    if (isBusy()) {
        confirmCancelBusyOp(true);
        event->ignore();
        return;
    }
    QDialog::closeEvent(event);
}

void UsbDriveDialog::refreshDriveList(const QString& preferredRoot) {
    const QString targetRoot = !preferredRoot.isEmpty() ? QDir::cleanPath(preferredRoot) : usbRoot_;

    struct DriveCandidate {
        QString rootPath;
        bool isCustom = false;
        int rank = 2;
    };

    QVector<DriveCandidate> candidates;
    QSet<QString> seenPaths;

    for (const QStorageInfo& vol : QStorageInfo::mountedVolumes()) {
        if (!isCandidateRemovableVolume(vol)) continue;
        const QString rootPath = QDir::cleanPath(vol.rootPath());
        if (rootPath.isEmpty() || seenPaths.contains(rootPath)) continue;
        seenPaths.insert(rootPath);
        candidates.push_back(DriveCandidate{rootPath, false, volumePriorityRank(rootPath)});
    }

    std::sort(candidates.begin(), candidates.end(), [](const DriveCandidate& a, const DriveCandidate& b) {
        if (a.rank != b.rank) return a.rank < b.rank;
        return a.rootPath < b.rootPath;
    });

    for (qsizetype i = customDriveRoots_.size() - 1; i >= 0; --i) {
        const QString customPath = QDir::cleanPath(customDriveRoots_[i]);
        if (customPath.isEmpty() || !QDir(customPath).exists()) {
            customDriveRoots_.removeAt(i);
            continue;
        }
        if (!seenPaths.contains(customPath)) {
            seenPaths.insert(customPath);
            candidates.push_back(DriveCandidate{customPath, true, 3});
        }
    }

    const QIcon usbIcon = QIcon::fromTheme(
        QStringLiteral("drive-removable-media-usb-symbolic"),
        QIcon::fromTheme(QStringLiteral("drive-removable-media-usb")));
    const QIcon folderIcon = QIcon::fromTheme(
        QStringLiteral("folder-open-symbolic"),
        QIcon::fromTheme(QStringLiteral("folder-open")));

    int selectedIdx = -1;
    {
        QSignalBlocker blocker(driveCombo_);
        driveCombo_->clear();
        if (candidates.isEmpty()) {
            driveCombo_->addItem(QStringLiteral("No removable drives detected"), QString());
            driveCombo_->setCurrentIndex(0);
        } else {
            for (int i = 0; i < candidates.size(); ++i) {
                const auto& cand = candidates[i];
                driveCombo_->addItem(
                    cand.isCustom ? folderIcon : usbIcon,
                    formatDriveComboLabel(cand.rootPath, cand.isCustom),
                    cand.rootPath);
                if (!targetRoot.isEmpty() && cand.rootPath == targetRoot) {
                    selectedIdx = i;
                }
            }
            if (selectedIdx < 0) {
                selectedIdx = 0;
            }
            driveCombo_->setCurrentIndex(selectedIdx);
        }
    }

    if (candidates.isEmpty()) {
        usbRoot_.clear();
        gamesBaseDir_.clear();
        for (auto& fl : folderLibraries_) {
            delete fl.library;
        }
        folderLibraries_.clear();
        rebuildList();
        return;
    }

    selectDriveRoot(candidates[selectedIdx].rootPath, false);
}

void UsbDriveDialog::updateCurrentDriveComboText() {
    if (!driveCombo_ || usbRoot_.isEmpty()) return;
    const int idx = driveCombo_->findData(usbRoot_);
    if (idx < 0) return;
    const bool isCustom = customDriveRoots_.contains(usbRoot_);
    driveCombo_->setItemText(idx, formatDriveComboLabel(usbRoot_, isCustom));
}

void UsbDriveDialog::onDriveComboChanged(int index) {
    if (updatingUi_ || isBusy() || index < 0) return;
    const QString rootPath = driveCombo_->itemData(index).toString();
    if (rootPath.isEmpty()) {
        usbRoot_.clear();
        gamesBaseDir_.clear();
        for (auto& fl : folderLibraries_) {
            delete fl.library;
        }
        folderLibraries_.clear();
        rebuildList();
        return;
    }
    if (rootPath == usbRoot_) return;
    selectDriveRoot(rootPath, false);
}

void UsbDriveDialog::onRefreshDrives() {
    if (isBusy()) return;
    refreshDriveList(usbRoot_);
}

void UsbDriveDialog::onBrowseDrive() {
    if (isBusy()) return;
    const QString startDir = !usbRoot_.isEmpty() ? usbRoot_ : QStringLiteral("/run/media");
    const QString fallbackDir = QDir(startDir).exists() ? startDir : QDir::homePath();
    const QString chosen = QFileDialog::getExistingDirectory(
        this, QStringLiteral("Select USB Drive Root Folder"), fallbackDir);
    if (chosen.isEmpty()) return;

    const QString cleanRoot = QDir::cleanPath(chosen);
    const QString baseDir = resolveUsbGamesBaseDir(cleanRoot);
    const QString default000 = QDir(baseDir).filePath(QStringLiteral("000"));
    if (!QDir().mkpath(default000)) {
        QMessageBox::warning(this, QStringLiteral("USB Drive Manager"),
                             QStringLiteral("Could not create %1.").arg(default000));
        return;
    }

    if (driveCombo_->findData(cleanRoot) < 0 && !customDriveRoots_.contains(cleanRoot)) {
        customDriveRoots_.append(cleanRoot);
    }
    refreshDriveList(cleanRoot);
}

bool UsbDriveDialog::selectDriveRoot(const QString& usbRoot, bool createIfMissing) {
    const QString cleanRoot = QDir::cleanPath(usbRoot);
    if (cleanRoot.isEmpty() || !QDir(cleanRoot).exists()) {
        return false;
    }

    const QString baseDir = resolveUsbGamesBaseDir(cleanRoot);
    const QString default000 = QDir(baseDir).filePath(QStringLiteral("000"));

    if (createIfMissing && !QDir().mkpath(default000)) {
        QMessageBox::warning(this, QStringLiteral("USB Drive Manager"),
                             QStringLiteral("Could not create %1.").arg(default000));
        return false;
    }

    // Migrate any legacy flat <gamesBaseDir>/CLV-* directories into <gamesBaseDir>/000/
    if (QDir(baseDir).exists()) {
        const auto legacyDirs = QDir(baseDir).entryInfoList(
            {QStringLiteral("CLV-*")}, QDir::Dirs | QDir::NoDotAndDotDot);
        if (!legacyDirs.isEmpty()) {
            if (!QDir().mkpath(default000)) {
                if (createIfMissing) {
                    QMessageBox::warning(this, QStringLiteral("USB Drive Manager"),
                                         QStringLiteral("Could not create %1.").arg(default000));
                    return false;
                }
            } else {
                for (const QFileInfo& legacy : legacyDirs) {
                    const QString dest = QDir(default000).filePath(legacy.fileName());
                    if (!QDir(dest).exists()) {
                        QDir().rename(legacy.absoluteFilePath(), dest);
                    }
                }
            }
        }
    }

    usbRoot_ = cleanRoot;
    gamesBaseDir_ = baseDir;
    reloadAllFolders();
    return true;
}

bool UsbDriveDialog::ensureBaseGamesDir() {
    if (!hasDrive()) return false;
    const QString default000 = QDir(gamesBaseDir_).filePath(QStringLiteral("000"));
    if (!QDir().mkpath(default000)) {
        QMessageBox::warning(this, QStringLiteral("USB Drive Manager"),
                             QStringLiteral("Could not create %1.").arg(default000));
        return false;
    }
    return true;
}

void UsbDriveDialog::reloadAllFolders() {
    if (!hasDrive() || !QDir(gamesBaseDir_).exists()) {
        for (auto& fl : folderLibraries_) {
            delete fl.library;
        }
        folderLibraries_.clear();
        rebuildList();
        return;
    }

    const QStringList folderNames = listNumberedFoldersSorted(gamesBaseDir_);
    QHash<QString, games::GameLibrary*> existingByPath;
    for (const auto& fl : folderLibraries_) {
        existingByPath.insert(fl.folderPath, fl.library);
    }

    QVector<FolderLibrary> nextLibraries;
    nextLibraries.reserve(folderNames.size());

    for (const QString& folderName : folderNames) {
        const QString folderPath = QDir(gamesBaseDir_).filePath(folderName);
        games::GameLibrary* lib = existingByPath.take(folderPath);
        if (!lib) {
            lib = new games::GameLibrary(games::LibraryRole::UsbLibrary, folderPath, this);
            {
                QSignalBlocker blocker(lib);
                lib->setIncludeOriginalGames(false);
                lib->setConsoleType(core::ConsoleType::Unknown);
                lib->setCoverOptions(coverOptions_);
                lib->setAutoPatchOnImport(autoPatch_);
            }
            connect(lib, &games::GameLibrary::libraryChanged, this, [this]() {
                if (!updatingUi_ && !isBusy()) {
                    rebuildList();
                }
            });
        } else {
            QSignalBlocker blocker(lib);
            lib->setCoverOptions(coverOptions_);
            lib->setAutoPatchOnImport(autoPatch_);
            lib->reload();
        }
        nextLibraries.push_back(FolderLibrary{folderName, folderPath, lib});
    }

    for (games::GameLibrary* stale : existingByPath) {
        delete stale;
    }

    folderLibraries_ = std::move(nextLibraries);
    updateCurrentDriveComboText();
    rebuildList();
}

UsbDriveDialog::FolderLibrary* UsbDriveDialog::findFolderLibrary(const QString& folderName) {
    for (auto& fl : folderLibraries_) {
        if (fl.folderName == folderName) return &fl;
    }
    return nullptr;
}

const UsbDriveDialog::FolderLibrary* UsbDriveDialog::findFolderLibrary(const QString& folderName) const {
    for (const auto& fl : folderLibraries_) {
        if (fl.folderName == folderName) return &fl;
    }
    return nullptr;
}

games::GameEntry* UsbDriveDialog::findEntry(const QString& folderName, const QString& code) {
    if (auto* fl = findFolderLibrary(folderName); fl && fl->library) {
        return fl->library->findByCode(code);
    }
    return nullptr;
}

const games::GameEntry* UsbDriveDialog::findEntry(const QString& folderName, const QString& code) const {
    if (const auto* fl = findFolderLibrary(folderName); fl && fl->library) {
        return fl->library->findByCode(code);
    }
    return nullptr;
}

void UsbDriveDialog::rebuildList() {
    QScopedValueRollback<bool> guard(updatingUi_, true);

    QSet<QString> previouslySelectedKeys;
    for (const auto* item : tree_->selectedItems()) {
        if (!item) continue;
        previouslySelectedKeys.insert(
            item->data(kColName, kRoleFolder).toString() + QLatin1Char('/') + item->data(kColName, kRoleCode).toString());
    }
    const QString prevCurrentKey = (!currentFolder_.isEmpty() && !currentCode_.isEmpty())
        ? (currentFolder_ + QLatin1Char('/') + currentCode_)
        : QString();

    QTreeWidgetItem* itemToMakeCurrent = nullptr;
    int shown = 0;
    int totalGames = 0;
    int64_t shownBytes = 0;
    int64_t totalBytes = 0;
    bool hasMultipleOrNonDefaultFolders = (folderLibraries_.size() > 1);

    {
        QSignalBlocker treeBlocker(tree_);
        tree_->setSortingEnabled(false);
        tree_->clear();

        if (hasDrive()) {
            const QString filter = filterEdit_->text().trimmed();

            for (const auto& fl : folderLibraries_) {
                if (!fl.library) continue;
                if (fl.folderName != QStringLiteral("000") && !fl.library->games().isEmpty()) {
                    hasMultipleOrNonDefaultFolders = true;
                }
                for (const auto& g : fl.library->games()) {
                    if (g.isOriginal || isMenuNavigationEntry(g)) {
                        continue;
                    }
                    ++totalGames;
                    totalBytes += g.totalSize;

                    if (!filter.isEmpty()
                        && !g.desktop.name.contains(filter, Qt::CaseInsensitive)
                        && !g.code.contains(filter, Qt::CaseInsensitive)
                        && !fl.folderName.contains(filter, Qt::CaseInsensitive)) {
                        continue;
                    }

                    auto* item = new NumericSizeTreeItem(tree_);
                    item->setText(kColName, g.desktop.name.isEmpty() ? g.code : g.desktop.name);
                    item->setText(kColPlatform, platformLabelForGame(g));
                    const QString compatWarn = games::GameLibrary::compatibilityWarning(g);
                    item->setIcon(kColPlatform, compatWarn.isEmpty() ? QIcon() : compatWarningIcon());
                    item->setText(kColFolder, fl.folderName);
                    item->setTextAlignment(kColFolder, Qt::AlignCenter);
                    item->setText(kColSize, formatBytes(g.totalSize));
                    item->setData(kColSize, Qt::UserRole, static_cast<qlonglong>(g.totalSize));
                    item->setTextAlignment(kColSize, Qt::AlignRight | Qt::AlignVCenter);
                    item->setData(kColName, kRoleCode, g.code);
                    item->setData(kColName, kRoleFolder, fl.folderName);

                    const QString key = fl.folderName + QLatin1Char('/') + g.code;
                    if (previouslySelectedKeys.contains(key)) {
                        item->setSelected(true);
                    }
                    if (!prevCurrentKey.isEmpty() && key == prevCurrentKey) {
                        itemToMakeCurrent = item;
                    }

                    shownBytes += g.totalSize;
                    ++shown;
                }
            }
        }

        tree_->setColumnHidden(kColFolder, !hasMultipleOrNonDefaultFolders);
        tree_->setSortingEnabled(true);

        if (itemToMakeCurrent) {
            tree_->setCurrentItem(itemToMakeCurrent, kColName, QItemSelectionModel::Current);
        }
    }

    if (!hasDrive()) {
        summaryLabel_->setText(QStringLiteral("No USB drive selected"));
    } else {
        const QString summary = (shown == totalGames)
            ? QStringLiteral("%1 game%2 (%3)")
                  .arg(totalGames)
                  .arg(totalGames == 1 ? QString() : QStringLiteral("s"))
                  .arg(formatBytes(totalBytes))
            : QStringLiteral("%1 of %2 games (%3)")
                  .arg(shown)
                  .arg(totalGames)
                  .arg(formatBytes(shownBytes));
        summaryLabel_->setText(summary);
    }

    syncInspectorFromSelection();
    updateButtonStates();
}

QVector<UsbDriveDialog::SelectedGameRef> UsbDriveDialog::selectedGames() const {
    QVector<SelectedGameRef> out;
    for (const auto* item : tree_->selectedItems()) {
        if (!item) continue;
        const QString code = item->data(kColName, kRoleCode).toString();
        const QString folderName = item->data(kColName, kRoleFolder).toString();
        const auto* fl = findFolderLibrary(folderName);
        if (!code.isEmpty() && fl) {
            out.push_back(SelectedGameRef{folderName, fl->folderPath, code});
        }
    }
    return out;
}

QVector<games::CoreInfo> UsbDriveDialog::coresForGame(const games::GameEntry* entry) const {
    if (showAllCores_ || !entry) {
        return games::CoreRegistry::allCores();
    }
    return games::CoreRegistry::compatibleCoresForGame(
        entry->code, entry->directory, entry->desktop.exec, core::ConsoleType::Unknown);
}

void UsbDriveDialog::populateInspectorCoreCombo(const games::GameEntry* entry, const QString& currentExec) {
    QSignalBlocker blocker(coreCombo_);
    coreCombo_->clear();
    coreCombo_->addItem(QStringLiteral("Custom / Unlisted"), QString());
    for (const auto& c : coresForGame(entry)) {
        coreCombo_->addItem(c.displayName, c.id);
    }
    const auto matchedCore = games::CoreRegistry::matchCoreFromExec(currentExec);
    if (matchedCore.has_value()) {
        const int idx = coreCombo_->findData(matchedCore->id);
        coreCombo_->setCurrentIndex(idx >= 0 ? idx : 0);
    } else {
        coreCombo_->setCurrentIndex(0);
    }
}

void UsbDriveDialog::updateCommandLineVisibility() {
    if (!inspectorForm_ || !execEdit_) return;
    const bool isCustomCore = !currentCode_.isEmpty() && coreCombo_->currentData().toString().isEmpty();
    const bool visible = alwaysShowCommandLine_ || isCustomCore;
    if (QWidget* label = inspectorForm_->labelForField(execEdit_)) {
        label->setVisible(visible);
    }
    execEdit_->setVisible(visible);
}

void UsbDriveDialog::updateCompatibilityBanner(const games::GameEntry* entry, const QString& execText) {
    if (!compatBanner_ || !compatBannerLayout_) return;

    while (QLayoutItem* item = compatBannerLayout_->takeAt(0)) {
        if (QWidget* w = item->widget()) {
            w->deleteLater();
        }
        delete item;
    }

    if (!entry) {
        compatBanner_->hide();
        return;
    }

    auto addRow = [this](const QIcon& icon, const QColor& color, const QString& text) {
        auto* row = new QWidget(compatBanner_);
        auto* rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(0, 0, 0, 0);
        rowLayout->setSpacing(8);

        auto* iconLabel = new QLabel(row);
        iconLabel->setPixmap(icon.pixmap(16, 16));
        iconLabel->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);

        auto* textLabel = new QLabel(text, row);
        textLabel->setWordWrap(true);
        QPalette pal = textLabel->palette();
        pal.setColor(QPalette::WindowText, color);
        textLabel->setPalette(pal);

        rowLayout->addWidget(iconLabel, 0, Qt::AlignTop);
        rowLayout->addWidget(textLabel, 1);
        compatBannerLayout_->addWidget(row);
    };

    bool anyShown = false;
    const QColor warnColor = kdeWarningTextColor();
    const QIcon warnIcon = compatWarningIcon();

    const QString compatWarn = games::GameLibrary::compatibilityWarning(*entry, execText);
    if (!compatWarn.isEmpty()) {
        addRow(warnIcon, warnColor, compatWarn);
        anyShown = true;
    }

    const auto matchedCore = games::CoreRegistry::matchCoreFromExec(execText);
    if (matchedCore.has_value()) {
        const bool showCanoeNote = (builtInNoteMode_ == 0 || builtInNoteMode_ == 2);
        const bool showKachikachiNote = (builtInNoteMode_ == 0 || builtInNoteMode_ == 1);
        if (matchedCore->id == QStringLiteral("canoe") && showCanoeNote) {
            addRow(warnIcon, warnColor,
                   QStringLiteral("Canoe will only work on the SNES/Super Famicom mini."));
            anyShown = true;
        } else if (matchedCore->id == QStringLiteral("kachikachi") && showKachikachiNote) {
            addRow(warnIcon, warnColor,
                   QStringLiteral("Kachikachi will only work on the NES/Famicom mini."));
            anyShown = true;
        }
    }

    const QString info = games::CoreRegistry::missingCoreModuleReminder(
        execText, {}, {}, core::ConsoleType::Unknown);
    if (!info.isEmpty()) {
        addRow(compatInfoIcon(), kdeInfoTextColor(palette()), info);
        anyShown = true;
    }

    compatBanner_->setVisible(anyShown);
}

void UsbDriveDialog::syncInspectorFromSelection() {
    const auto sel = selectedGames();
    if (sel.size() == 1) {
        const auto& ref = sel.first();
        loadInspector(ref.folderName, findEntry(ref.folderName, ref.code));
    } else {
        loadInspector({}, nullptr);
    }
}

void UsbDriveDialog::loadInspector(const QString& folderName, const games::GameEntry* entry) {
    QScopedValueRollback<bool> guard(updatingUi_, true);
    if (!entry) {
        currentFolder_.clear();
        currentCode_.clear();
        inspectorWidget_->setEnabled(false);
        codeValue_->setText(QStringLiteral("—"));
        nameEdit_->clear();
        execEdit_->clear();
        {
            QSignalBlocker blocker(coreCombo_);
            coreCombo_->setCurrentIndex(0);
        }
        coverPreview_->setPixmap(QPixmap());
        coverPreview_->setText(QStringLiteral("No box art"));
        clearCoverBtn_->setEnabled(false);
        updateCommandLineVisibility();
        updateCompatibilityBanner(nullptr, {});
        return;
    }

    currentFolder_ = folderName;
    currentCode_ = entry->code;
    inspectorWidget_->setEnabled(!isBusy());

    codeValue_->setText(entry->code);
    nameEdit_->setText(entry->desktop.name);
    execEdit_->setText(entry->desktop.exec);
    populateInspectorCoreCombo(entry, entry->desktop.exec);
    updateCommandLineVisibility();
    updateCompatibilityBanner(entry, entry->desktop.exec);

    if (!entry->coverPath.isEmpty()) {
        QPixmap pm(entry->coverPath);
        if (!pm.isNull()) {
            coverPreview_->setPixmap(
                pm.scaled(coverPreview_->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
        } else {
            coverPreview_->setPixmap(QPixmap());
            coverPreview_->setText(QStringLiteral("No box art"));
        }
    } else {
        coverPreview_->setPixmap(QPixmap());
        coverPreview_->setText(QStringLiteral("No box art"));
    }
    clearCoverBtn_->setEnabled(!entry->coverPath.isEmpty());
}

void UsbDriveDialog::onTreeSelectionChanged() {
    if (updatingUi_) return;
    syncInspectorFromSelection();
    updateButtonStates();
}

void UsbDriveDialog::updateButtonStates() {
    const bool interactive = !isBusy();
    const bool driveReady = hasDrive();
    const auto sel = selectedGames();
    const bool hasSelection = !sel.isEmpty();

    if (driveCombo_) driveCombo_->setEnabled(interactive);
    if (refreshDrivesBtn_) refreshDrivesBtn_->setEnabled(interactive);
    if (browseBtn_) browseBtn_->setEnabled(interactive);
    if (filterEdit_) filterEdit_->setEnabled(interactive);
    if (tree_) tree_->setEnabled(interactive);
    if (buttonBox_) buttonBox_->setEnabled(interactive);

    if (inspectorWidget_) {
        inspectorWidget_->setEnabled(interactive && sel.size() == 1 && !currentCode_.isEmpty());
    }

    if (addBtn_) addBtn_->setEnabled(interactive && driveReady);
    if (openFolderBtn_) openFolderBtn_->setEnabled(interactive && driveReady);
    if (removeBtn_) removeBtn_->setEnabled(interactive && driveReady && hasSelection);

    bool anyCompressed = false;
    bool anyUncompressed = false;
    for (const auto& ref : sel) {
        const auto* fl = findFolderLibrary(ref.folderName);
        if (!fl || !fl->library) continue;
        if (fl->library->isGameCompressed(ref.code)) {
            anyCompressed = true;
        } else {
            anyUncompressed = true;
        }
    }

    if (compressAction_) compressAction_->setEnabled(interactive && driveReady && anyUncompressed);
    if (decompressAction_) decompressAction_->setEnabled(interactive && driveReady && anyCompressed);
    if (compressBtn_) compressBtn_->setEnabled(interactive && driveReady && (anyCompressed || anyUncompressed));
}

void UsbDriveDialog::onTreeContextMenu(const QPoint& pos) {
    if (isBusy() || !hasDrive()) return;
    auto* hit = tree_->itemAt(pos);
    if (!hit) return;
    if (!hit->isSelected()) {
        tree_->clearSelection();
        hit->setSelected(true);
        tree_->setCurrentItem(hit);
    }

    const auto sel = selectedGames();
    if (sel.isEmpty()) return;

    QMenu menu(this);
    if (sel.size() == 1) {
        const auto& ref = sel.first();
        const auto* entry = findEntry(ref.folderName, ref.code);
        const QString dirPath = entry ? entry->directory : QString();

        auto* openAct = menu.addAction(
            QIcon::fromTheme(QStringLiteral("folder-open-symbolic"),
                             QIcon::fromTheme(QStringLiteral("folder-open"))),
            QStringLiteral("Open Folder"),
            this,
            [dirPath]() {
                if (!dirPath.isEmpty()) {
                    QDesktopServices::openUrl(QUrl::fromLocalFile(dirPath));
                }
            });
        openAct->setEnabled(!dirPath.isEmpty());

        menu.addSeparator();

        const auto* fl = findFolderLibrary(ref.folderName);
        const bool compressed = fl && fl->library && fl->library->isGameCompressed(ref.code);
        auto* compAct = menu.addAction(
            compressed
                ? QIcon::fromTheme(QStringLiteral("archive-extract-symbolic"),
                                   QIcon::fromTheme(QStringLiteral("archive-extract")))
                : QIcon::fromTheme(QStringLiteral("archive-insert-symbolic"),
                                   QIcon::fromTheme(QStringLiteral("package-x-generic"))),
            compressed ? QStringLiteral("Decompress") : QStringLiteral("Compress (.7z)"),
            this,
            [this, sel, compressed]() { runCompressOperation(sel, !compressed); });
        compAct->setEnabled(!dirPath.isEmpty());
    } else {
        bool anyCompressed = false;
        bool anyUncompressed = false;
        for (const auto& ref : sel) {
            if (const auto* fl = findFolderLibrary(ref.folderName); fl && fl->library) {
                if (fl->library->isGameCompressed(ref.code)) {
                    anyCompressed = true;
                } else {
                    anyUncompressed = true;
                }
            }
        }

        auto* compAct = menu.addAction(
            QIcon::fromTheme(QStringLiteral("archive-insert-symbolic"),
                             QIcon::fromTheme(QStringLiteral("package-x-generic"))),
            QStringLiteral("Compress (.7z)"),
            this,
            &UsbDriveDialog::onCompressSelected);
        compAct->setEnabled(anyUncompressed);

        auto* decompAct = menu.addAction(
            QIcon::fromTheme(QStringLiteral("archive-extract-symbolic"),
                             QIcon::fromTheme(QStringLiteral("archive-extract"))),
            QStringLiteral("Decompress"),
            this,
            &UsbDriveDialog::onDecompressSelected);
        decompAct->setEnabled(anyCompressed);
    }

    menu.addSeparator();
    menu.addAction(
        QIcon::fromTheme(QStringLiteral("edit-delete-symbolic"),
                         QIcon::fromTheme(QStringLiteral("edit-delete"))),
        QStringLiteral("Remove"),
        this,
        &UsbDriveDialog::onRemoveSelected);

    menu.exec(tree_->viewport()->mapToGlobal(pos));
}

void UsbDriveDialog::onFetchCoverClicked() {
    if (isBusy() || currentCode_.isEmpty() || currentFolder_.isEmpty()) return;
    const QString folder = currentFolder_;
    const QString code = currentCode_;
    const auto* entry = findEntry(folder, code);
    if (!entry) return;

    const QString pendingName = nameEdit_->text();
    const QString pendingExec = execEdit_->text();
    const QString effectiveExec = pendingExec.trimmed().isEmpty() ? entry->desktop.exec : pendingExec.trimmed();
    const QString queryTitle = pendingName.trimmed().isEmpty() ? entry->desktop.name : pendingName.trimmed();
    const QString libretroSys = games::CoreRegistry::libretroSystemForGame(
        code, effectiveExec, core::ConsoleType::Unknown);

    CoverSearchDialog dlg(queryTitle, libretroSys, this);
    if (dlg.exec() != QDialog::Accepted || dlg.selectedImage().isNull()) {
        return;
    }

    auto* fl = findFolderLibrary(folder);
    if (!fl || !fl->library) return;
    if (fl->library->setCoverImage(code, dlg.selectedImage())) {
        if (currentFolder_ == folder && currentCode_ == code) {
            QScopedValueRollback<bool> guard(updatingUi_, true);
            nameEdit_->setText(pendingName);
            execEdit_->setText(pendingExec);
            populateInspectorCoreCombo(findEntry(folder, code), pendingExec);
            updateCommandLineVisibility();
        }
    }
}

void UsbDriveDialog::onBrowseCoverClicked() {
    if (isBusy() || currentCode_.isEmpty() || currentFolder_.isEmpty()) return;
    const QString folder = currentFolder_;
    const QString code = currentCode_;
    if (!findEntry(folder, code)) return;

    const QString pendingName = nameEdit_->text();
    const QString pendingExec = execEdit_->text();

    const QString imgPath = QFileDialog::getOpenFileName(
        this,
        QStringLiteral("Select Box Art"),
        QDir::homePath(),
        QStringLiteral("Images (*.png *.jpg *.jpeg *.webp *.bmp);;All Files (*)"));
    if (imgPath.isEmpty()) return;

    auto* fl = findFolderLibrary(folder);
    if (!fl || !fl->library) return;
    if (!fl->library->setCoverImage(code, imgPath)) {
        QMessageBox::warning(this, QStringLiteral("Invalid Image"),
                             QStringLiteral("Could not load the selected image."));
        return;
    }

    if (currentFolder_ == folder && currentCode_ == code) {
        QScopedValueRollback<bool> guard(updatingUi_, true);
        nameEdit_->setText(pendingName);
        execEdit_->setText(pendingExec);
        populateInspectorCoreCombo(findEntry(folder, code), pendingExec);
        updateCommandLineVisibility();
    }
}

void UsbDriveDialog::onClearCoverClicked() {
    if (isBusy() || currentCode_.isEmpty() || currentFolder_.isEmpty()) return;
    const QString folder = currentFolder_;
    const QString code = currentCode_;
    const QString pendingName = nameEdit_->text();
    const QString pendingExec = execEdit_->text();

    auto* fl = findFolderLibrary(folder);
    if (!fl || !fl->library) return;
    if (fl->library->clearCoverImage(code)) {
        if (currentFolder_ == folder && currentCode_ == code) {
            QScopedValueRollback<bool> guard(updatingUi_, true);
            nameEdit_->setText(pendingName);
            execEdit_->setText(pendingExec);
            populateInspectorCoreCombo(findEntry(folder, code), pendingExec);
            updateCommandLineVisibility();
        }
    }
}

void UsbDriveDialog::onSaveInspectorClicked() {
    if (isBusy() || currentCode_.isEmpty() || currentFolder_.isEmpty()) return;
    const QString folder = currentFolder_;
    const QString code = currentCode_;
    auto* fl = findFolderLibrary(folder);
    if (!fl || !fl->library) return;
    const auto* entry = fl->library->findByCode(code);
    if (!entry) return;

    games::DesktopFile updated = entry->desktop;
    const QString prevNameLower = entry->desktop.name.toLower();
    const QString trimmedName = nameEdit_->text().trimmed();
    if (!trimmedName.isEmpty()) {
        updated.name = trimmedName;
        if (updated.sortName.isEmpty() || updated.sortName == prevNameLower) {
            updated.sortName = trimmedName.toLower();
        }
    }
    const QString trimmedExec = execEdit_->text().trimmed();
    if (!trimmedExec.isEmpty()) {
        updated.exec = trimmedExec;
    }

    const bool snesExtra = code.startsWith(QStringLiteral("CLV-U-"))
                           || updated.exec.contains(QStringLiteral("canoe"));
    fl->library->saveGame(code, updated, snesExtra);
}

void UsbDriveDialog::onAddGames() {
    if (!hasDrive() || isBusy()) return;
    const QStringList files = QFileDialog::getOpenFileNames(
        this,
        QStringLiteral("Add Games to USB Drive"),
        QDir::homePath(),
        games::CoreRegistry::fileDialogFilter());
    if (files.isEmpty()) return;
    importFiles(files);
}

void UsbDriveDialog::importFiles(const QStringList& files) {
    if (!hasDrive() || isBusy() || files.isEmpty()) return;
    if (!ensureBaseGamesDir()) return;

    for (auto& fl : folderLibraries_) {
        if (fl.library) {
            fl.library->saveSelectionState();
        }
    }

    const QString baseDir = gamesBaseDir_;
    const int maxPerFolder = maxGamesPerFolder_;
    const auto coverOpts = coverOptions_;
    const bool autoPatch = autoPatch_;
    const bool autoCompress = autoCompress_;

    std::atomic<bool> cancelled{false};
    busyOp_ = BusyOp::Importing;
    closeAfterOp_ = false;
    activeCancel_ = &cancelled;
    updateButtonStates();

    QProgressDialog progress(
        QStringLiteral("Importing games..."),
        QStringLiteral("Cancel"),
        0,
        static_cast<int>(files.size()),
        this);
    progress.setWindowTitle(QStringLiteral("Add Games to USB Drive"));
    progress.setWindowModality(Qt::WindowModal);
    progress.setAutoClose(false);
    progress.setAutoReset(false);
    progress.setMinimumDuration(0);
    progress.show();

    QPointer<QProgressDialog> progressGuard(&progress);
    activeProgress_ = progressGuard;
    connect(&progress, &QProgressDialog::canceled, this, [this]() {
        confirmCancelBusyOp(false);
    });

    QStringList errors;
    QEventLoop loop;
    QThread* worker = QThread::create([&]() {
        QHash<QString, std::shared_ptr<games::GameLibrary>> workerLibs;
        auto getWorkerLib = [&](const QString& folderPath) -> games::GameLibrary& {
            auto it = workerLibs.find(folderPath);
            if (it == workerLibs.end()) {
                auto lib = std::make_shared<games::GameLibrary>(games::LibraryRole::UsbLibrary, folderPath);
                lib->setIncludeOriginalGames(false);
                lib->setConsoleType(core::ConsoleType::Unknown);
                lib->setCoverOptions(coverOpts);
                lib->setAutoPatchOnImport(autoPatch);
                it = workerLibs.insert(folderPath, std::move(lib));
            }
            return *it.value();
        };

        for (int i = 0; i < files.size(); ++i) {
            if (cancelled.load()) break;
            const QString& f = files[i];
            const QString label = QStringLiteral("Importing (%1/%2): %3...")
                                      .arg(i + 1)
                                      .arg(files.size())
                                      .arg(QFileInfo(f).fileName());
            QMetaObject::invokeMethod(
                &progress,
                [progressGuard, &cancelled, label, i]() {
                    if (progressGuard && !cancelled.load()) {
                        progressGuard->setLabelText(label);
                        progressGuard->setValue(i);
                    }
                },
                Qt::QueuedConnection);
            try {
                const QString targetFolder = pickTargetFolderForImport(baseDir, maxPerFolder);
                auto& workerLib = getWorkerLib(targetFolder);
                const auto importedEntries = workerLib.importRomOrArchive(
                    f, true, autoCompress, [&cancelled] { return cancelled.load(); });

                if (maxPerFolder > 0
                    && importedEntries.size() > 1
                    && countClvDirs(targetFolder) > maxPerFolder) {
                    bool relocated = false;
                    for (qsizetype k = 0;
                         k < importedEntries.size() && countClvDirs(targetFolder) > maxPerFolder;
                         ++k) {
                        const auto& entry = importedEntries[importedEntries.size() - 1 - k];
                        if (entry.directory.isEmpty() || !QDir(entry.directory).exists()) continue;
                        const QString overflowFolder = pickTargetFolderForImport(baseDir, maxPerFolder);
                        if (overflowFolder.isEmpty() || overflowFolder == targetFolder) break;
                        const QString destGameDir = QDir(overflowFolder).filePath(entry.code);
                        if (!QDir(destGameDir).exists() && QDir().rename(entry.directory, destGameDir)) {
                            workerLibs.remove(overflowFolder);
                            relocated = true;
                        }
                    }
                    if (relocated) {
                        workerLibs.remove(targetFolder);
                    }
                }
            } catch (const std::exception& ex) {
                if (cancelled.load()) break;
                errors.append(
                    QStringLiteral("%1: %2").arg(QFileInfo(f).fileName(), QString::fromUtf8(ex.what())));
            }
        }
    });
    connect(worker, &QThread::finished, &loop, &QEventLoop::quit);
    worker->start();
    loop.exec();
    worker->wait();
    delete worker;

    activeProgress_.clear();
    activeCancel_ = nullptr;
    busyOp_ = BusyOp::None;
    const bool shouldClose = closeAfterOp_;
    closeAfterOp_ = false;
    progress.close();

    reloadAllFolders();
    updateButtonStates();
    if (!shouldClose && !cancelled.load()) {
        const bool failed = !errors.isEmpty();
        sendDesktopNotification(
            failed ? QStringLiteral("USB import finished with errors")
                   : QStringLiteral("USB import complete"),
            failed ? QStringLiteral("%1 error(s)").arg(errors.size())
                   : QStringLiteral("%1 file(s) processed").arg(files.size()),
            failed,
            this);
    }
    if (!errors.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Add Games"), errors.join(QLatin1Char('\n')));
    }
    if (shouldClose) {
        QDialog::reject();
    }
}

void UsbDriveDialog::onCompressSelected() {
    if (isBusy() || !hasDrive()) return;
    QVector<SelectedGameRef> targets;
    for (const auto& ref : selectedGames()) {
        const auto* fl = findFolderLibrary(ref.folderName);
        if (fl && fl->library && !fl->library->isGameCompressed(ref.code)) {
            targets.push_back(ref);
        }
    }
    if (!targets.isEmpty()) {
        runCompressOperation(targets, true);
    }
}

void UsbDriveDialog::onDecompressSelected() {
    if (isBusy() || !hasDrive()) return;
    QVector<SelectedGameRef> targets;
    for (const auto& ref : selectedGames()) {
        const auto* fl = findFolderLibrary(ref.folderName);
        if (fl && fl->library && fl->library->isGameCompressed(ref.code)) {
            targets.push_back(ref);
        }
    }
    if (!targets.isEmpty()) {
        runCompressOperation(targets, false);
    }
}

void UsbDriveDialog::runCompressOperation(const QVector<SelectedGameRef>& targets, bool compress) {
    if (!hasDrive() || isBusy() || targets.isEmpty()) return;

    for (auto& fl : folderLibraries_) {
        if (fl.library) {
            fl.library->saveSelectionState();
        }
    }

    const auto coverOpts = coverOptions_;
    const bool autoPatch = autoPatch_;

    std::atomic<bool> cancelled{false};
    busyOp_ = compress ? BusyOp::Compressing : BusyOp::Decompressing;
    closeAfterOp_ = false;
    activeCancel_ = &cancelled;
    updateButtonStates();

    QProgressDialog progress(
        compress ? QStringLiteral("Compressing ROMs...") : QStringLiteral("Decompressing ROMs..."),
        QStringLiteral("Cancel"),
        0,
        static_cast<int>(targets.size()),
        this);
    progress.setWindowTitle(
        compress ? QStringLiteral("Compress ROMs (.7z)") : QStringLiteral("Decompress ROMs"));
    progress.setWindowModality(Qt::WindowModal);
    progress.setAutoClose(false);
    progress.setAutoReset(false);
    progress.setMinimumDuration(0);
    progress.show();

    QPointer<QProgressDialog> progressGuard(&progress);
    activeProgress_ = progressGuard;
    connect(&progress, &QProgressDialog::canceled, this, [this]() {
        confirmCancelBusyOp(false);
    });

    QStringList errors;
    QEventLoop loop;
    QThread* worker = QThread::create([&]() {
        QHash<QString, std::shared_ptr<games::GameLibrary>> workerLibs;
        auto getWorkerLib = [&](const QString& folderPath) -> games::GameLibrary& {
            auto it = workerLibs.find(folderPath);
            if (it == workerLibs.end()) {
                auto lib = std::make_shared<games::GameLibrary>(games::LibraryRole::UsbLibrary, folderPath);
                lib->setIncludeOriginalGames(false);
                lib->setConsoleType(core::ConsoleType::Unknown);
                lib->setCoverOptions(coverOpts);
                lib->setAutoPatchOnImport(autoPatch);
                lib->reload();
                it = workerLibs.insert(folderPath, std::move(lib));
            }
            return *it.value();
        };

        for (int i = 0; i < targets.size(); ++i) {
            if (cancelled.load()) break;
            const auto& ref = targets[i];
            const QString label = QStringLiteral("%1 (%2/%3): %4...")
                                      .arg(compress ? QStringLiteral("Compressing")
                                                    : QStringLiteral("Decompressing"))
                                      .arg(i + 1)
                                      .arg(targets.size())
                                      .arg(ref.code);
            QMetaObject::invokeMethod(
                &progress,
                [progressGuard, &cancelled, label, i]() {
                    if (progressGuard && !cancelled.load()) {
                        progressGuard->setLabelText(label);
                        progressGuard->setValue(i);
                    }
                },
                Qt::QueuedConnection);

            auto& wlib = getWorkerLib(ref.folderPath);
            QString err;
            const auto cancel = [&cancelled] { return cancelled.load(); };
            const bool ok = compress ? wlib.compressGame(ref.code, &err, cancel)
                                     : wlib.decompressGame(ref.code, &err, cancel);
            if (!ok && cancelled.load()) break;
            if (!ok) {
                errors.append(QStringLiteral("%1: %2").arg(
                    ref.code, err.isEmpty() ? QStringLiteral("Operation failed.") : err));
            }
        }
    });
    connect(worker, &QThread::finished, &loop, &QEventLoop::quit);
    worker->start();
    loop.exec();
    worker->wait();
    delete worker;

    activeProgress_.clear();
    activeCancel_ = nullptr;
    busyOp_ = BusyOp::None;
    const bool shouldClose = closeAfterOp_;
    closeAfterOp_ = false;
    progress.close();

    reloadAllFolders();
    updateButtonStates();
    if (!shouldClose && !cancelled.load()) {
        const bool failed = !errors.isEmpty();
        const QString op = compress ? QStringLiteral("Compression") : QStringLiteral("Decompression");
        sendDesktopNotification(
            failed ? QStringLiteral("%1 finished with errors").arg(op)
                   : QStringLiteral("%1 complete").arg(op),
            failed ? QStringLiteral("%1 error(s)").arg(errors.size())
                   : QStringLiteral("%1 game(s) processed").arg(targets.size()),
            failed,
            this);
    }
    if (!errors.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Compression"), errors.join(QLatin1Char('\n')));
    }
    if (shouldClose) {
        QDialog::reject();
    }
}

void UsbDriveDialog::onRemoveSelected() {
    if (!hasDrive() || isBusy()) return;
    const auto sel = selectedGames();
    if (sel.isEmpty()) return;

    QString singleName;
    if (sel.size() == 1) {
        if (const auto* entry = findEntry(sel.first().folderName, sel.first().code)) {
            singleName = entry->desktop.name;
        }
        if (singleName.isEmpty()) {
            singleName = sel.first().code;
        }
    }

    const QString prompt = sel.size() == 1
        ? QStringLiteral("Remove \"%1\" from the USB drive?").arg(singleName)
        : QStringLiteral("Remove %1 selected games from the USB drive?").arg(sel.size());

    if (QMessageBox::question(this,
                              QStringLiteral("Remove Games"),
                              prompt,
                              QMessageBox::Yes | QMessageBox::Cancel,
                              QMessageBox::Cancel) != QMessageBox::Yes) {
        return;
    }

    QMap<QString, QStringList> codesByFolder;
    for (const auto& ref : sel) {
        codesByFolder[ref.folderName].append(ref.code);
    }

    for (auto it = codesByFolder.cbegin(); it != codesByFolder.cend(); ++it) {
        auto* fl = findFolderLibrary(it.key());
        if (!fl || !fl->library) continue;
        const QString folderName = fl->folderName;
        const QString folderPath = fl->folderPath;
        {
            QSignalBlocker blocker(fl->library);
            fl->library->removeGames(it.value());
        }
        if (folderName != QStringLiteral("000")) {
            QDir fdir(folderPath);
            const auto remaining = fdir.entryList(
                QDir::Dirs | QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot);
            if (remaining.isEmpty()
                || (remaining.size() == 1 && remaining.first() == QStringLiteral(".selection.json"))) {
                fdir.remove(QStringLiteral(".selection.json"));
                QDir(gamesBaseDir_).rmdir(folderName);
            }
        }
    }

    reloadAllFolders();
}

void UsbDriveDialog::onOpenFolder() {
    if (!hasDrive() || isBusy()) return;

    const auto sel = selectedGames();
    if (sel.size() == 1) {
        if (const auto* entry = findEntry(sel.first().folderName, sel.first().code);
            entry && !entry->directory.isEmpty() && QDir(entry->directory).exists()) {
            QDesktopServices::openUrl(QUrl::fromLocalFile(entry->directory));
            return;
        }
    } else if (sel.size() > 1) {
        QSet<QString> folders;
        for (const auto& ref : sel) {
            folders.insert(ref.folderPath);
        }
        if (folders.size() == 1 && QDir(*folders.cbegin()).exists()) {
            QDesktopServices::openUrl(QUrl::fromLocalFile(*folders.cbegin()));
            return;
        }
    }

    if (!ensureBaseGamesDir()) return;
    if (folderLibraries_.isEmpty()) {
        reloadAllFolders();
    }

    const QString target = (folderLibraries_.size() > 1)
        ? gamesBaseDir_
        : QDir(gamesBaseDir_).filePath(QStringLiteral("000"));
    QDesktopServices::openUrl(QUrl::fromLocalFile(target));
}

} // namespace hakchi::ui
