#include "games/DefaultCover.h"
#include "ui/GamesPage.h"
#include "games/CoreRegistry.h"
#include "games/RomPatcher.h"
#include "games/SfromHeader.h"
#include "ui/CoverSearchDialog.h"
#include "ui/GameGenieDialog.h"
#include "ui/SfromEditorDialog.h"

#include <QApplication>
#include <QDate>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPainter>
#include <QPalette>
#include <QPixmap>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScopedValueRollback>
#include <QScrollArea>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTimer>
#include <QStyledItemDelegate>
#include <QTextStream>
#include <QUrl>
#include <QVBoxLayout>
#include <algorithm>

namespace hakchi::ui {

namespace {
class LockedCheckboxDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        if (index.column() == 0
            && index.data(Qt::CheckStateRole).isValid()
            && !(index.flags() & Qt::ItemIsUserCheckable)) {
            QStyleOptionViewItem opt = option;
            initStyleOption(&opt, index);

            // Paint background & text normally (selectable), but draw the checkbox in Breeze disabled state
            QStyle* style = opt.widget ? opt.widget->style() : QApplication::style();
            QStyleOptionViewItem textOpt = opt;
            textOpt.features &= ~QStyleOptionViewItem::HasCheckIndicator;
            textOpt.checkState = Qt::Unchecked;

            const QRect checkRect = style->subElementRect(QStyle::SE_ItemViewItemCheckIndicator, &opt, opt.widget);
            style->drawPrimitive(QStyle::PE_PanelItemViewItem, &opt, painter, opt.widget);

            QStyleOptionButton checkOpt;
            checkOpt.rect = checkRect;
            checkOpt.palette = opt.palette;
            checkOpt.palette.setCurrentColorGroup(QPalette::Disabled);
            checkOpt.state = QStyle::State_On;
            style->drawPrimitive(QStyle::PE_IndicatorItemViewItemCheck, &checkOpt, painter, opt.widget);

            QRect textRect = style->subElementRect(QStyle::SE_ItemViewItemText, &opt, opt.widget);
            painter->save();
            painter->setFont(opt.font);
            painter->setPen(opt.palette.color((opt.state & QStyle::State_Selected) ? QPalette::HighlightedText : QPalette::Text));
            painter->drawText(textRect, opt.displayAlignment | Qt::AlignVCenter, opt.text);
            painter->restore();
            return;
        }
        QStyledItemDelegate::paint(painter, option, index);
    }
};

QString formatSizeMb(int64_t bytes) {
    if (bytes < 0) return QStringLiteral("—");
    return QLocale::system().formattedDataSize(bytes, 1, QLocale::DataSizeTraditionalFormat);
}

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
} // namespace

GamesPage::GamesPage(games::GameLibrary* library, QWidget* parent)
    : QWidget(parent), library_(library) {
    setAcceptDrops(true);

    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(0, 0, 0, 0);

    auto* splitter = new QSplitter(Qt::Horizontal, this);

    // Left master list (grouped into Original Games and Custom Games)
    auto* leftPane = new QWidget(splitter);
    auto* leftLayout = new QVBoxLayout(leftPane);
    leftLayout->setContentsMargins(12, 12, 8, 12);
    leftLayout->setSpacing(8);

    filterEdit_ = new QLineEdit(leftPane);
    filterEdit_->setPlaceholderText(QStringLiteral("Search games"));
    filterEdit_->setClearButtonEnabled(true);
    filterEdit_->addAction(QIcon::fromTheme(QStringLiteral("edit-find-symbolic"),
                                            QIcon::fromTheme(QStringLiteral("edit-find"))),
                           QLineEdit::LeadingPosition);
    connect(filterEdit_, &QLineEdit::textChanged, this, &GamesPage::rebuildList);
    leftLayout->addWidget(filterEdit_);

    gamesTree_ = new QTreeWidget(leftPane);
    gamesTree_->setItemDelegateForColumn(0, new LockedCheckboxDelegate(gamesTree_));
    gamesTree_->setColumnCount(2);
    gamesTree_->setHeaderHidden(true);
    gamesTree_->header()->setStretchLastSection(false);
    gamesTree_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    gamesTree_->header()->setSectionResizeMode(1, QHeaderView::Fixed);
    const int statusColWidth =
        gamesTree_->fontMetrics().horizontalAdvance(QStringLiteral("Pending deletion")) + 38;
    gamesTree_->setColumnWidth(1, statusColWidth);
    gamesTree_->setAlternatingRowColors(true);
    gamesTree_->setAnimated(true);
    gamesTree_->setIndentation(18);
    gamesTree_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    gamesTree_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(gamesTree_, &QTreeWidget::customContextMenuRequested, this, &GamesPage::onGamesContextMenu);
    connect(gamesTree_, &QTreeWidget::itemSelectionChanged, this, &GamesPage::onSelectionChanged);
    connect(gamesTree_, &QTreeWidget::itemChanged, this, &GamesPage::onItemChanged);
    auto* deleteShortcut = new QShortcut(QKeySequence::Delete, gamesTree_);
    deleteShortcut->setContext(Qt::WidgetShortcut);
    connect(deleteShortcut, &QShortcut::activated, this, [this]() {
        if (removeBtn_->isEnabled()) {
            onRemoveClicked();
        }
    });
    leftLayout->addWidget(gamesTree_, 1);

    auto* leftFooter = new QHBoxLayout();
    countLabel_ = new QLabel(QStringLiteral("0 games"), leftPane);
    countLabel_->setEnabled(false);

    removeBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("edit-delete-symbolic"),
                                                  QIcon::fromTheme(QStringLiteral("edit-delete"))),
                                 QStringLiteral("Delete from Library"), leftPane);
    removeBtn_->setEnabled(false);
    connect(removeBtn_, &QPushButton::clicked, this, &GamesPage::onRemoveClicked);

    leftFooter->addWidget(countLabel_, 1);
    leftFooter->addWidget(removeBtn_);
    leftLayout->addLayout(leftFooter);

    // Right stack: page 0 = single-game inspector, page 1 = multi-select batch panel
    rightStack_ = new QStackedWidget(splitter);

    auto* rightScroll = new QScrollArea(rightStack_);
    rightScroll->setFrameShape(QFrame::NoFrame);
    rightScroll->setWidgetResizable(true);
    rightScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    inspectorWidget_ = new QWidget(rightScroll);
    auto* rightLayout = new QVBoxLayout(inspectorWidget_);
    rightLayout->setContentsMargins(16, 16, 20, 16);
    rightLayout->setSpacing(14);

    // Cover art row
    auto* coverRow = new QHBoxLayout();
    coverRow->setSpacing(14);
    coverPreview_ = new QLabel(inspectorWidget_);
    coverPreview_->setFixedSize(160, 144);
    coverPreview_->setAlignment(Qt::AlignCenter);
    coverPreview_->setFrameShape(QFrame::StyledPanel);
    coverPreview_->setText(QStringLiteral("No box art"));

    auto* coverButtons = new QVBoxLayout();
    browseCoverBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("insert-image-symbolic"),
                                                       QIcon::fromTheme(QStringLiteral("insert-image"))),
                                      QStringLiteral("Browse Art..."), inspectorWidget_);
    connect(browseCoverBtn_, &QPushButton::clicked, this, &GamesPage::onBrowseCoverClicked);

    findCoverBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("edit-find-symbolic"),
                                                     QIcon::fromTheme(QStringLiteral("edit-find"))),
                                    QStringLiteral("Find Art..."), inspectorWidget_);
    connect(findCoverBtn_, &QPushButton::clicked, this, &GamesPage::onFindCoverClicked);

    clearCoverBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("edit-clear-symbolic"),
                                                      QIcon::fromTheme(QStringLiteral("edit-delete-symbolic"))),
                                     QStringLiteral("Clear Art"), inspectorWidget_);
    clearCoverBtn_->setEnabled(false);
    connect(clearCoverBtn_, &QPushButton::clicked, this, &GamesPage::onClearCoverClicked);

    coverButtons->addWidget(browseCoverBtn_);
    coverButtons->addWidget(findCoverBtn_);
    coverButtons->addWidget(clearCoverBtn_);
    coverButtons->addStretch(1);

    coverRow->addWidget(coverPreview_);
    coverRow->addLayout(coverButtons);
    coverRow->addStretch(1);
    rightLayout->addLayout(coverRow);

    // Metadata form
    inspectorForm_ = new QFormLayout();
    inspectorForm_->setHorizontalSpacing(16);
    inspectorForm_->setVerticalSpacing(8);
    inspectorForm_->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);

    codeValue_ = new QLabel(QStringLiteral("—"), inspectorWidget_);
    codeValue_->setTextInteractionFlags(Qt::TextSelectableByMouse);

    nameEdit_ = new QLineEdit(inspectorWidget_);
    sortNameEdit_ = new QLineEdit(inspectorWidget_);
    publisherEdit_ = new QLineEdit(inspectorWidget_);
    releaseDateEdit_ = new QDateEdit(inspectorWidget_);
    releaseDateEdit_->setCalendarPopup(true);
    releaseDateEdit_->setLocale(QLocale::system());
    QString dateFmt = QLocale::system().dateFormat(QLocale::ShortFormat);
    static const QRegularExpression twoDigitYearRe(QStringLiteral(R"((?<!y)yy(?!y))"));
    dateFmt.replace(twoDigitYearRe, QStringLiteral("yyyy"));
    releaseDateEdit_->setDisplayFormat(dateFmt);
    releaseDateEdit_->setMinimumDate(QDate(1900, 1, 1));
    releaseDateEdit_->setDate(QDate(1900, 1, 1));

    auto* playersRow = new QHBoxLayout();
    playersRow->setSpacing(12);
    playersSpin_ = new QSpinBox(inspectorWidget_);
    playersSpin_->setRange(1, 5);
    simultaneousCheck_ = new QCheckBox(QStringLiteral("Simultaneous"), inspectorWidget_);
    playersRow->addWidget(playersSpin_);
    playersRow->addWidget(simultaneousCheck_);
    playersRow->addStretch(1);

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
        if (idx <= 0) return;
        const QString coreId = coreCombo_->itemData(idx).toString();
        for (const auto& c : games::CoreRegistry::allCores()) {
            if (c.id == coreId) {
                execEdit_->setText(games::CoreRegistry::applyCoreToExec(execEdit_->text(), c));
                break;
            }
        }
    });

    execEdit_ = new QLineEdit(inspectorWidget_);
    connect(execEdit_, &QLineEdit::textChanged, this, [this](const QString& text) {
        if (updatingUi_ || currentCode_.isEmpty()) return;
        const auto* entry = library_->findByCode(currentCode_);
        updateCompatibilityBanner(entry, text);
        if (auto* item = gamesTree_->currentItem();
            item && item->parent() && item->data(0, Qt::UserRole).toString() == currentCode_) {
            const QString warn = entry ? games::GameLibrary::compatibilityWarning(*entry, text) : QString();
            item->setIcon(1, warn.isEmpty() ? QIcon() : compatWarningIcon());
            item->setToolTip(1, warn);
        }
    });

    inspectorForm_->addRow(QStringLiteral("Code:"), codeValue_);
    inspectorForm_->addRow(QStringLiteral("Name:"), nameEdit_);
    inspectorForm_->addRow(QStringLiteral("Sort name:"), sortNameEdit_);
    inspectorForm_->addRow(QStringLiteral("Publisher:"), publisherEdit_);
    inspectorForm_->addRow(QStringLiteral("Release date:"), releaseDateEdit_);
    inspectorForm_->addRow(QStringLiteral("Players:"), playersRow);
    inspectorForm_->addRow(QStringLiteral("Core:"), coreCombo_);
    inspectorForm_->addRow(QStringLiteral("Command line:"), execEdit_);
    rightLayout->addLayout(inspectorForm_);
    updateCommandLineVisibility();

    compatBanner_ = new QWidget(inspectorWidget_);
    auto* compatLayout = new QHBoxLayout(compatBanner_);
    compatLayout->setContentsMargins(0, 2, 0, 2);
    compatLayout->setSpacing(8);
    compatBannerIcon_ = new QLabel(compatBanner_);
    compatBannerIcon_->setPixmap(compatWarningIcon().pixmap(16, 16));
    compatBannerIcon_->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    compatBannerText_ = new QLabel(compatBanner_);
    compatBannerText_->setWordWrap(true);
    QPalette warnPal = compatBannerText_->palette();
    warnPal.setColor(QPalette::WindowText, kdeWarningTextColor());
    compatBannerText_->setPalette(warnPal);
    compatLayout->addWidget(compatBannerIcon_, 0, Qt::AlignTop);
    compatLayout->addWidget(compatBannerText_, 1);
    compatBanner_->hide();
    rightLayout->addWidget(compatBanner_);

    auto* saveRow = new QHBoxLayout();
    romToolsBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("configure-symbolic"),
                                                    QIcon::fromTheme(QStringLiteral("configure"))),
                                   QStringLiteral("ROM Tools"), inspectorWidget_);
    auto* romToolsMenu = new QMenu(romToolsBtn_);
    sfromAction_ = romToolsMenu->addAction(
        QIcon::fromTheme(QStringLiteral("configure-symbolic")),
        QStringLiteral("Canoe SFROM Preset..."), this, &GamesPage::onSfromHeaderClicked);
    patchRomAction_ = romToolsMenu->addAction(
        QIcon::fromTheme(QStringLiteral("document-edit-symbolic")),
        QStringLiteral("Patch ROM (IPS/BPS)..."), this, &GamesPage::onPatchRomClicked);
    gameGenieAction_ = romToolsMenu->addAction(
        QIcon::fromTheme(QStringLiteral("games-config-custom-symbolic"),
                         QIcon::fromTheme(QStringLiteral("input-gamepad-symbolic"))),
        QStringLiteral("Game Genie Cheats..."), this, &GamesPage::onGameGenieClicked);
    romToolsMenu->addSeparator();
    compressAction_ = romToolsMenu->addAction(
        QIcon::fromTheme(QStringLiteral("archive-insert-symbolic"),
                     QIcon::fromTheme(QStringLiteral("package-x-generic"))),
        QStringLiteral("Compress ROM (.7z)"), this, &GamesPage::onToggleCompressClicked);
    romToolsBtn_->setMenu(romToolsMenu);

    saveBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("document-save-symbolic"),
                                                QIcon::fromTheme(QStringLiteral("document-save"))),
                               QStringLiteral("Save Changes"), inspectorWidget_);
    connect(saveBtn_, &QPushButton::clicked, this, &GamesPage::onSaveClicked);
    saveRow->addWidget(romToolsBtn_);
    saveRow->addStretch(1);
    saveRow->addWidget(saveBtn_);
    rightLayout->addLayout(saveRow);
    rightLayout->addStretch(1);

    rightScroll->setWidget(inspectorWidget_);
    rightStack_->addWidget(rightScroll);

    // Batch operations panel (shown when 2+ custom games are selected)
    batchWidget_ = new QWidget(rightStack_);
    auto* batchLayout = new QVBoxLayout(batchWidget_);
    batchLayout->setContentsMargins(20, 20, 20, 20);
    batchLayout->setSpacing(14);

    batchTitleLabel_ = new QLabel(QStringLiteral("Multiple games selected"), batchWidget_);
    QFont bf = batchTitleLabel_->font();
    bf.setBold(true);
    bf.setPointSize(bf.pointSize() + 2);
    batchTitleLabel_->setFont(bf);
    batchLayout->addWidget(batchTitleLabel_);

    auto* batchCoreRow = new QHBoxLayout();
    batchCoreRow->setSpacing(8);
    batchCoreCombo_ = new QComboBox(batchWidget_);
    for (const auto& c : games::CoreRegistry::allCores()) {
        batchCoreCombo_->addItem(c.displayName, c.id);
    }
    batchApplyCoreBtn_ = new QPushButton(QStringLiteral("Apply Core"), batchWidget_);
    connect(batchApplyCoreBtn_, &QPushButton::clicked, this, &GamesPage::onBatchApplyCoreClicked);
    batchCoreRow->addWidget(new QLabel(QStringLiteral("Core:"), batchWidget_));
    batchCoreRow->addWidget(batchCoreCombo_, 1);
    batchCoreRow->addWidget(batchApplyCoreBtn_);
    batchLayout->addLayout(batchCoreRow);

    auto* batchCompRow = new QHBoxLayout();
    batchCompRow->setSpacing(8);
    batchCompressBtn_ = new QPushButton(
        QIcon::fromTheme(QStringLiteral("archive-insert-symbolic"),
                         QIcon::fromTheme(QStringLiteral("package-x-generic"))),
        QStringLiteral("Compress Selected (.7z)"), batchWidget_);
    batchDecompressBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("archive-extract-symbolic")),
                                          QStringLiteral("Decompress Selected"), batchWidget_);
    connect(batchCompressBtn_, &QPushButton::clicked, this, &GamesPage::onBatchCompressClicked);
    connect(batchDecompressBtn_, &QPushButton::clicked, this, &GamesPage::onBatchDecompressClicked);
    batchCompRow->addWidget(batchCompressBtn_);
    batchCompRow->addWidget(batchDecompressBtn_);
    batchCompRow->addStretch();
    batchLayout->addLayout(batchCompRow);

    batchRemoveBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("edit-delete-symbolic")),
                                      QStringLiteral("Delete from Library"), batchWidget_);
    connect(batchRemoveBtn_, &QPushButton::clicked, this, &GamesPage::onRemoveClicked);
    batchLayout->addWidget(batchRemoveBtn_, 0, Qt::AlignLeft);
    batchLayout->addStretch(1);

    rightStack_->addWidget(batchWidget_);

    splitter->addWidget(leftPane);
    splitter->addWidget(rightStack_);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({420, 420});
    rootLayout->addWidget(splitter);

    connect(library_, &games::GameLibrary::libraryChanged, this, &GamesPage::rebuildList);
    rebuildList();
}

namespace {
QStringList droppedFiles(const QDropEvent& event) {
    QStringList paths;
    if (!event.possibleActions().testFlag(Qt::CopyAction) || !event.mimeData()) return paths;
    for (const auto& url : event.mimeData()->urls()) {
        if (!url.isLocalFile()) continue;
        const QString path = url.toLocalFile();
        if (QFileInfo(path).isFile() && !paths.contains(path)) paths.append(path);
    }
    return paths;
}
} // namespace

void GamesPage::dragEnterEvent(QDragEnterEvent* event) {
    if (busy_ || droppedFiles(*event).isEmpty()) {
        event->ignore();
        return;
    }
    // Import is asynchronous. Never authorize the source to remove its files.
    event->setDropAction(Qt::CopyAction);
    event->accept();
}

void GamesPage::dropEvent(QDropEvent* event) {
    const QStringList paths = busy_ ? QStringList{} : droppedFiles(*event);
    if (paths.isEmpty()) {
        event->ignore();
        return;
    }
    event->setDropAction(Qt::CopyAction);
    event->accept();
    emit filesDropped(paths);
}

void GamesPage::setBusy(bool busy) {
    busy_ = busy;
    filterEdit_->setEnabled(!busy_);
    gamesTree_->setEnabled(!busy_);
    const bool multiCustom = (selectedCustomCodes().size() >= 2);
    const auto* entry = currentCode_.isEmpty() ? nullptr : library_->findByCode(currentCode_);
    inspectorWidget_->setEnabled(!busy_ && entry != nullptr);
    const bool hasBatchCore = batchCoreCombo_->count() > 0 && !batchCoreCombo_->itemData(0).toString().isEmpty();
    removeBtn_->setEnabled(!busy_ && (multiCustom || (entry && !entry->isOriginal)));
    batchCoreCombo_->setEnabled(!busy_ && multiCustom && hasBatchCore);
    batchApplyCoreBtn_->setEnabled(!busy_ && multiCustom && hasBatchCore);
    batchCompressBtn_->setEnabled(!busy_ && multiCustom);
    batchDecompressBtn_->setEnabled(!busy_ && multiCustom);
    batchRemoveBtn_->setEnabled(!busy_ && multiCustom);
}

void GamesPage::setShowAllCores(bool show) {
    if (showAllCores_ == show) return;
    showAllCores_ = show;
    const QStringList customCodes = selectedCustomCodes();
    if (customCodes.size() >= 2) {
        loadBatchPanel(customCodes);
    } else if (!currentCode_.isEmpty()) {
        if (const auto* entry = library_->findByCode(currentCode_)) {
            populateInspectorCoreCombo(entry, execEdit_->text());
            updateCommandLineVisibility();
        }
    }
}

void GamesPage::setAlwaysShowCommandLine(bool show) {
    if (alwaysShowCommandLine_ == show) return;
    alwaysShowCommandLine_ = show;
    updateCommandLineVisibility();
}

void GamesPage::updateCommandLineVisibility() {
    if (!inspectorForm_ || !execEdit_) return;
    const bool isCustomCore = !currentCode_.isEmpty() && coreCombo_->currentData().toString().isEmpty();
    const bool visible = alwaysShowCommandLine_ || isCustomCore;
    if (QWidget* label = inspectorForm_->labelForField(execEdit_)) {
        label->setVisible(visible);
    }
    execEdit_->setVisible(visible);
}

QVector<games::CoreInfo> GamesPage::coresForSingleGame(const games::GameEntry* entry) const {
    if (showAllCores_ || !entry || entry->isOriginal) {
        return games::CoreRegistry::allCores();
    }
    return games::CoreRegistry::compatibleCoresForGame(
        entry->code, entry->directory, entry->desktop.exec, library_->consoleType(), remoteBinaries_);
}

QVector<games::CoreInfo> GamesPage::coresForGames(const QStringList& codes) const {
    if (showAllCores_ || codes.isEmpty()) {
        return games::CoreRegistry::allCores();
    }
    QVector<games::CoreInfo> result;
    bool initialized = false;
    for (const QString& code : codes) {
        const auto* entry = library_->findByCode(code);
        if (!entry) continue;
        const auto compat = games::CoreRegistry::compatibleCoresForGame(
            entry->code, entry->directory, entry->desktop.exec, library_->consoleType(), remoteBinaries_);
        if (!initialized) {
            result = compat;
            initialized = true;
        } else {
            QSet<QString> allowedIds;
            for (const auto& c : compat) allowedIds.insert(c.id);
            QVector<games::CoreInfo> intersection;
            for (const auto& c : result) {
                if (allowedIds.contains(c.id)) {
                    intersection.push_back(c);
                }
            }
            result = std::move(intersection);
            if (result.isEmpty()) break;
        }
    }
    return result;
}

void GamesPage::populateInspectorCoreCombo(const games::GameEntry* entry, const QString& currentExec) {
    QSignalBlocker blocker(coreCombo_);
    coreCombo_->clear();
    coreCombo_->addItem(QStringLiteral("Custom / Unlisted"), QString());
    for (const auto& c : coresForSingleGame(entry)) {
        coreCombo_->addItem(c.displayName, c.id);
    }
    const auto matchedCore = games::CoreRegistry::matchCoreFromExec(currentExec);
    if (matchedCore.has_value()) {
        const int cIdx = coreCombo_->findData(matchedCore->id);
        coreCombo_->setCurrentIndex(cIdx >= 0 ? cIdx : 0);
    } else {
        coreCombo_->setCurrentIndex(0);
    }
}

void GamesPage::setConsoleType(core::ConsoleType type) {
    library_->setConsoleType(type);
    const QStringList customCodes = selectedCustomCodes();
    if (customCodes.size() >= 2) {
        loadBatchPanel(customCodes);
    } else if (!currentCode_.isEmpty()) {
        if (const auto* entry = library_->findByCode(currentCode_)) {
            populateInspectorCoreCombo(entry, execEdit_->text());
            updateCommandLineVisibility();
            updateCompatibilityBanner(entry, execEdit_->text());
        }
    }
}

void GamesPage::setConsoleOnline(bool online) {
    if (consoleOnline_ == online) return;
    consoleOnline_ = online;
    if (!consoleOnline_) {
        remoteSyncedCodes_.clear();
        remoteGameFiles_.clear();
        remoteModifiedCodes_.clear();
    }
    rebuildList();
}

void GamesPage::setRemoteSyncedCodes(const QSet<QString>& codes, bool consoleOnline) {
    consoleOnline_ = consoleOnline;
    if (!consoleOnline_) {
        remoteSyncedCodes_.clear();
        remoteGameFiles_.clear();
        remoteModifiedCodes_.clear();
    } else {
        remoteSyncedCodes_ = codes;
    }
    rebuildList();
}

void GamesPage::setRemoteGameFiles(const tasks::RemoteGameFiles& files) {
    remoteGameFiles_ = files;
    recomputeRemoteModifiedCodes();
    rebuildList();
}

void GamesPage::recomputeRemoteModifiedCodes() {
    remoteModifiedCodes_.clear();
    if (!consoleOnline_ || remoteGameFiles_.isEmpty()) return;
    for (const auto& g : library_->games()) {
        if (g.isOriginal || !g.selected || library_->isPendingDelete(g.code)) continue;
        if (!remoteSyncedCodes_.contains(g.code)) continue;
        if (tasks::SyncTasks::isGameModifiedOnRemote(g, remoteGameFiles_)) {
            remoteModifiedCodes_.insert(g.code);
        }
    }
}

void GamesPage::setRemoteCoreEnvironment(bool loaded,
                                         const QSet<QString>& remoteBinaries,
                                         const QStringList& installedHmods) {
    remoteCoreEnvLoaded_ = loaded;
    remoteBinaries_ = remoteBinaries;
    installedHmods_ = installedHmods;
    const QStringList customCodes = selectedCustomCodes();
    if (customCodes.size() >= 2) {
        loadBatchPanel(customCodes);
    } else if (!currentCode_.isEmpty()) {
        if (const auto* entry = library_->findByCode(currentCode_)) {
            populateInspectorCoreCombo(entry, execEdit_->text());
            updateCommandLineVisibility();
            updateCompatibilityBanner(entry, execEdit_->text());
        }
    }
}

void GamesPage::setOriginalGamesMode(OriginalGamesMode mode) {
    if (origMode_ == mode) return;
    origMode_ = mode;
    rebuildList();
}

void GamesPage::setSortMode(GameSortMode mode) {
    if (sortMode_ == mode) return;
    sortMode_ = mode;
    rebuildList();
}

void GamesPage::applySyncIndicator(QTreeWidgetItem* item, const games::GameEntry& g) {
    if (!item) return;
    item->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
    if (g.isOriginal) return;

    const bool pendingDelete = library_->isPendingDelete(g.code);
    if (!consoleOnline_) {
        QFont f = item->font(0);
        f.setItalic(false);
        f.setStrikeOut(pendingDelete);
        item->setFont(0, f);
        item->setIcon(0, QIcon());
        item->setIcon(1, QIcon());
        item->setToolTip(1, QString());
        if (pendingDelete) {
            item->setText(1, QStringLiteral("Pending deletion"));
            item->setForeground(1, QColor(QStringLiteral("#da4453")));
            item->setToolTip(0, QStringLiteral("Will be removed from console and deleted from library on next synchronize"));
        } else {
            item->setText(1, QString());
            item->setToolTip(0, QString());
        }
        return;
    }

    const QString compatWarn = games::GameLibrary::compatibilityWarning(g);
    item->setIcon(1, compatWarn.isEmpty() ? QIcon() : compatWarningIcon());
    item->setToolTip(1, compatWarn);

    const bool onConsole = remoteSyncedCodes_.contains(g.code);
    QFont f = item->font(0);
    f.setItalic(!pendingDelete && g.selected && !onConsole);
    f.setStrikeOut(pendingDelete || (!g.selected && onConsole));
    item->setFont(0, f);

    item->setIcon(0, QIcon());
    if (pendingDelete) {
        item->setText(1, QStringLiteral("Pending deletion"));
        item->setForeground(1, QColor(QStringLiteral("#da4453")));
        item->setToolTip(0, QStringLiteral("Will be removed from console and deleted from library on next synchronize"));
    } else if (g.selected && onConsole) {
        if (remoteModifiedCodes_.contains(g.code)) {
            item->setText(1, QStringLiteral("Modified"));
            item->setForeground(1, QColor(QStringLiteral("#f67400")));
            item->setToolTip(0, QStringLiteral("Will be updated on console on next synchronize"));
        } else {
            item->setText(1, QStringLiteral("Installed"));
            item->setForeground(1, palette().color(QPalette::Disabled, QPalette::Text));
            item->setToolTip(0, QString());
        }
    } else if (g.selected && !onConsole) {
        item->setText(1, QStringLiteral("Will be added"));
        item->setForeground(1, QColor(QStringLiteral("#27ae60")));
        item->setToolTip(0, QStringLiteral("Will be added to console on next synchronize"));
    } else if (!g.selected && onConsole) {
        item->setText(1, QStringLiteral("Will be removed"));
        item->setForeground(1, QColor(QStringLiteral("#da4453")));
        item->setToolTip(0, QStringLiteral("Will be removed from console on next synchronize"));
    } else {
        item->setText(1, QString());
        item->setToolTip(0, QString());
    }
}

void GamesPage::updateGroupCheckState(QTreeWidgetItem* groupItem) {
    if (!groupItem || groupItem->childCount() == 0) return;
    int checkable = 0;
    int checked = 0;
    for (int i = 0; i < groupItem->childCount(); ++i) {
        auto* child = groupItem->child(i);
        if (!(child->flags() & Qt::ItemIsUserCheckable)) continue;
        ++checkable;
        if (child->checkState(0) == Qt::Checked) {
            ++checked;
        }
    }
    if (checkable == 0) {
        groupItem->setCheckState(0, Qt::Checked);
    } else if (checked == 0) {
        groupItem->setCheckState(0, Qt::Unchecked);
    } else if (checked == checkable) {
        groupItem->setCheckState(0, Qt::Checked);
    } else {
        groupItem->setCheckState(0, Qt::PartiallyChecked);
    }
}

void GamesPage::updateCountLabel() {
    const bool hideOriginals = !consoleOnline_ || origMode_ == OriginalGamesMode::Hidden;
    int totalVisible = 0;
    int selectedCount = 0;
    int64_t selectedBytes = 0;
    for (const auto& g : library_->games()) {
        if (hideOriginals && g.isOriginal) continue;
        ++totalVisible;
        if (g.selected) {
            ++selectedCount;
            selectedBytes += g.totalSize;
        }
    }
    countLabel_->setText(
        QStringLiteral("%1 / %2 selected (%3)")
            .arg(selectedCount)
            .arg(totalVisible)
            .arg(formatSizeMb(selectedBytes)));
}

void GamesPage::rebuildList() {
    QScopedValueRollback<bool> guard(updatingUi_, true);
    recomputeRemoteModifiedCodes();
    const QString prevCode = currentCode_;
    const QString filter = filterEdit_->text().trimmed();

    QVector<const games::GameEntry*> filtered;
    filtered.reserve(library_->games().size());
    for (const auto& g : library_->games()) {
        if ((!consoleOnline_ || origMode_ == OriginalGamesMode::Hidden) && g.isOriginal) {
            continue;
        }
        if (!filter.isEmpty()
            && !g.desktop.name.contains(filter, Qt::CaseInsensitive)
            && !g.code.contains(filter, Qt::CaseInsensitive)) {
            continue;
        }
        filtered.push_back(&g);
    }

    const auto consoleType = library_->consoleType();
    auto sortKeyFor = [this, consoleType](const games::GameEntry* g) -> QString {
        switch (sortMode_) {
            case GameSortMode::Name:
                return g->desktop.name.isEmpty() ? g->code : g->desktop.name;
            case GameSortMode::Core: {
                auto c = games::CoreRegistry::matchCoreFromExec(g->desktop.exec);
                return c.has_value() ? c->displayName : QStringLiteral("ZZZ");
            }
            case GameSortMode::System:
                return games::CoreRegistry::libretroSystemForGame(g->code, g->desktop.exec, consoleType);
            case GameSortMode::Region: {
                const QString reg = !g->desktop.regionTag.isEmpty() ? g->desktop.regionTag : g->desktop.country;
                return reg.isEmpty() ? QStringLiteral("ZZZ") : reg;
            }
        }
        return g->desktop.name;
    };

    std::sort(filtered.begin(), filtered.end(), [&](const games::GameEntry* a, const games::GameEntry* b) {
        const int primary = sortKeyFor(a).compare(sortKeyFor(b), Qt::CaseInsensitive);
        if (primary != 0) return primary < 0;
        const int byName = a->desktop.name.compare(b->desktop.name, Qt::CaseInsensitive);
        if (byName != 0) return byName < 0;
        return a->code < b->code;
    });

    QTreeWidgetItem* toSelect = nullptr;
    QTreeWidgetItem* firstGroup = nullptr;
    QTreeWidgetItem* secondGroup = nullptr;

    auto addGameRow = [&](QTreeWidgetItem* parentGroup, const games::GameEntry& g) {
        auto* item = new QTreeWidgetItem(parentGroup);
        item->setText(0, g.desktop.name.isEmpty() ? g.code : g.desktop.name);
        item->setData(0, Qt::UserRole, g.code);
        if (g.isOriginal) {
            // Original built-in games stay visually checked and locked ON
            item->setFlags(item->flags() & ~Qt::ItemIsUserCheckable);
            item->setCheckState(0, Qt::Checked);
        } else {
            item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
            item->setCheckState(0, g.selected ? Qt::Checked : Qt::Unchecked);
        }
        applySyncIndicator(item, g);
        if (g.code == prevCode) {
            toSelect = item;
        }
    };

    {
        QSignalBlocker treeBlocker(gamesTree_);
        gamesTree_->clear();

        QFont groupFont = gamesTree_->font();
        groupFont.setBold(true);

        if (origMode_ == OriginalGamesMode::Mixed) {
            auto* mixedGroup = new QTreeWidgetItem(gamesTree_);
            mixedGroup->setFont(0, groupFont);
            mixedGroup->setFlags((mixedGroup->flags() | Qt::ItemIsUserCheckable) & ~Qt::ItemIsAutoTristate);
            for (const auto* g : filtered) {
                addGameRow(mixedGroup, *g);
            }
            mixedGroup->setText(0, QStringLiteral("Games (%1)").arg(filtered.size()));
            if (filtered.isEmpty()) {
                delete mixedGroup;
            } else {
                updateGroupCheckState(mixedGroup);
                mixedGroup->setExpanded(true);
                firstGroup = mixedGroup;
            }
        } else {
            auto* originalGroup = new QTreeWidgetItem();
            originalGroup->setFont(0, groupFont);
            originalGroup->setFlags(originalGroup->flags() & ~Qt::ItemIsUserCheckable);
            originalGroup->setCheckState(0, Qt::Checked);

            auto* customGroup = new QTreeWidgetItem();
            customGroup->setFont(0, groupFont);
            customGroup->setFlags((customGroup->flags() | Qt::ItemIsUserCheckable) & ~Qt::ItemIsAutoTristate);

            int origCount = 0;
            int customCount = 0;
            for (const auto* g : filtered) {
                if (g->isOriginal) {
                    ++origCount;
                    addGameRow(originalGroup, *g);
                } else {
                    ++customCount;
                    addGameRow(customGroup, *g);
                }
            }

            originalGroup->setText(0, QStringLiteral("Original Games (%1)").arg(origCount));
            customGroup->setText(0, QStringLiteral("Custom Games (%1)").arg(customCount));

            auto attachGroup = [&](QTreeWidgetItem* grp, int count, bool updateCheck) {
                if (count == 0) {
                    delete grp;
                    return static_cast<QTreeWidgetItem*>(nullptr);
                }
                gamesTree_->addTopLevelItem(grp);
                if (updateCheck) updateGroupCheckState(grp);
                grp->setExpanded(true);
                return grp;
            };

            if (origMode_ == OriginalGamesMode::Bottom) {
                firstGroup = attachGroup(customGroup, customCount, true);
                secondGroup = attachGroup(originalGroup, origCount, false);
            } else {
                firstGroup = attachGroup(originalGroup, origCount, false);
                secondGroup = attachGroup(customGroup, customCount, true);
            }
        }
    }

    updateCountLabel();

    if (toSelect) {
        gamesTree_->setCurrentItem(toSelect);
    } else if (secondGroup && secondGroup->childCount() > 0 && origMode_ == OriginalGamesMode::Top) {
        gamesTree_->setCurrentItem(secondGroup->child(0));
    } else if (firstGroup && firstGroup->childCount() > 0) {
        gamesTree_->setCurrentItem(firstGroup->child(0));
    } else if (secondGroup && secondGroup->childCount() > 0) {
        gamesTree_->setCurrentItem(secondGroup->child(0));
    } else {
        loadInspector(nullptr);
    }
    emit syncStateChanged();
}

QStringList GamesPage::selectedCustomCodes() const {
    QStringList codes;
    for (const auto* item : gamesTree_->selectedItems()) {
        if (!item || !item->parent()) continue;
        const QString code = item->data(0, Qt::UserRole).toString();
        if (const auto* g = library_->findByCode(code); g && !g->isOriginal) {
            codes.append(code);
        }
    }
    return codes;
}

void GamesPage::onSelectionChanged() {
    const QStringList customCodes = selectedCustomCodes();
    if (customCodes.size() >= 2) {
        loadBatchPanel(customCodes);
        return;
    }

    rightStack_->setCurrentIndex(0);
    const auto sel = gamesTree_->selectedItems();
    auto* item = (sel.size() == 1) ? sel.first() : gamesTree_->currentItem();
    if (!item || !item->parent()) {
        loadInspector(nullptr);
        return;
    }
    QString code = item->data(0, Qt::UserRole).toString();
    loadInspector(library_->findByCode(code));
}

void GamesPage::loadBatchPanel(const QStringList& customCodes) {
    currentCode_.clear();
    batchTitleLabel_->setText(QStringLiteral("%1 custom games selected").arg(customCodes.size()));

    const auto compatCores = coresForGames(customCodes);
    {
        QSignalBlocker blocker(batchCoreCombo_);
        batchCoreCombo_->clear();
        if (compatCores.isEmpty()) {
            batchCoreCombo_->addItem(QStringLiteral("Mixed platforms selected"), QString());
        } else {
            for (const auto& c : compatCores) {
                batchCoreCombo_->addItem(c.displayName, c.id);
            }
        }
    }
    const bool hasBatchCore = !compatCores.isEmpty();
    removeBtn_->setEnabled(!busy_);
    batchCoreCombo_->setEnabled(!busy_ && hasBatchCore);
    batchApplyCoreBtn_->setEnabled(!busy_ && hasBatchCore);
    batchCompressBtn_->setEnabled(!busy_);
    batchDecompressBtn_->setEnabled(!busy_);
    batchRemoveBtn_->setEnabled(!busy_);
    rightStack_->setCurrentIndex(1);
}

void GamesPage::onItemChanged(QTreeWidgetItem* item, int column) {
    if (updatingUi_ || !item || column != 0) return;

    QScopedValueRollback<bool> guard(updatingUi_, true);
    QSignalBlocker treeBlocker(gamesTree_);
    bool failed = false;
    auto applyCheck = [&](const QString& code, bool checked, bool persist) {
        if (checked && library_->isPendingDelete(code))
            return library_->cancelPendingDelete(code, true);
        return library_->setSelected(code, checked, persist);
    };
    if (!item->parent()) {
        // Group header toggled -> apply to all checkable (custom) children and save selection state once
        const Qt::CheckState st = item->checkState(0);
        if (st != Qt::PartiallyChecked) {
            for (int i = 0; i < item->childCount(); ++i) {
                auto* child = item->child(i);
                if (!(child->flags() & Qt::ItemIsUserCheckable)) continue;
                child->setCheckState(0, st);
                const QString code = child->data(0, Qt::UserRole).toString();
                const bool checked = (st == Qt::Checked);
                if (!applyCheck(code, checked, false)) failed = true;
                if (const auto* g = library_->findByCode(code)) {
                    applySyncIndicator(child, *g);
                }
            }
            if (!library_->saveSelectionState()) failed = true;
        }
    } else {
        QString code = item->data(0, Qt::UserRole).toString();
        const bool checked = (item->checkState(0) == Qt::Checked);
        failed = !applyCheck(code, checked, true);
        updateGroupCheckState(item->parent());
        if (const auto* g = library_->findByCode(code)) {
            applySyncIndicator(item, *g);
        }
    }
    if (failed) {
        // Leave the tree's itemChanged callback before replacing its items.
        QTimer::singleShot(0, this, [this] {
            library_->reload();
            QMessageBox::warning(this, QStringLiteral("Selection Not Saved"),
                QStringLiteral("Check library permissions and review the selection before synchronizing."));
        });
    }
    updateCountLabel();
    emit syncStateChanged();
}

void GamesPage::onGamesContextMenu(const QPoint& pos) {
    auto* hit = gamesTree_->itemAt(pos);
    if (!hit || !hit->parent()) return;
    if (!hit->isSelected()) {
        gamesTree_->clearSelection();
        hit->setSelected(true);
        gamesTree_->setCurrentItem(hit);
    }

    const QStringList customCodes = selectedCustomCodes();
    QMenu menu(this);

    auto populateCoreMenu = [&](QMenu* coreMenu,
                                const QVector<games::CoreInfo>& cores,
                                const QString& currentCoreId,
                                const QStringList& targetCodes) {
        for (const auto& c : cores) {
            auto* act = coreMenu->addAction(c.displayName);
            act->setCheckable(true);
            act->setChecked(!currentCoreId.isEmpty() && c.id == currentCoreId);
            connect(act, &QAction::triggered, this, [this, targetCodes, c]() {
                int updatedCount = 0;
                for (const QString& code : targetCodes) {
                    if (const auto* g = library_->findByCode(code)) {
                        games::DesktopFile df = g->desktop;
                        df.exec = games::CoreRegistry::applyCoreToExec(df.exec, c);
                        if (library_->saveGame(code, df, c.id == QStringLiteral("canoe"))) {
                            ++updatedCount;
                        }
                    }
                }
                if (updatedCount > 0) {
                    emit logMessage(QStringLiteral("Assigned core %1 to %2 game(s).")
                                        .arg(c.displayName)
                                        .arg(updatedCount));
                }
            });
        }
    };

    if (customCodes.size() >= 2) {
        const auto compatCores = coresForGames(customCodes);
        auto* coreSub = menu.addMenu(
            QIcon::fromTheme(QStringLiteral("configure-symbolic"), QIcon::fromTheme(QStringLiteral("configure"))),
            QStringLiteral("Select Core"));
        coreSub->setEnabled(!busy_ && !compatCores.isEmpty());
        populateCoreMenu(coreSub, compatCores, {}, customCodes);

        auto* compAct = menu.addAction(
            QIcon::fromTheme(QStringLiteral("archive-insert-symbolic"),
                     QIcon::fromTheme(QStringLiteral("package-x-generic"))),
            QStringLiteral("Compress Selected (.7z)"), this, &GamesPage::onBatchCompressClicked);
        compAct->setEnabled(!busy_);

        auto* decompAct = menu.addAction(
            QIcon::fromTheme(QStringLiteral("archive-extract-symbolic")),
            QStringLiteral("Decompress Selected"), this, &GamesPage::onBatchDecompressClicked);
        decompAct->setEnabled(!busy_);

        QStringList missingArtCodes;
        for (const QString& code : customCodes) {
            if (const auto* g = library_->findByCode(code); g && g->coverPath.isEmpty()) {
                missingArtCodes.append(code);
            }
        }
        auto* fetchAct = menu.addAction(
            QIcon::fromTheme(QStringLiteral("insert-image-symbolic"), QIcon::fromTheme(QStringLiteral("view-preview"))),
            QStringLiteral("Fetch Missing Box Art"), this, [this, missingArtCodes]() {
                emit fetchMissingArtRequested(missingArtCodes);
            });
        fetchAct->setEnabled(!busy_ && !missingArtCodes.isEmpty());

        menu.addSeparator();
        QStringList pendingCodes;
        for (const QString& code : customCodes) {
            if (library_->isPendingDelete(code)) {
                pendingCodes.append(code);
            }
        }
        if (!pendingCodes.isEmpty()) {
            auto* cancelDelAct = menu.addAction(
                QIcon::fromTheme(QStringLiteral("edit-undo-symbolic"), QIcon::fromTheme(QStringLiteral("edit-undo"))),
                QStringLiteral("Cancel Pending Deletion"), this, [this, pendingCodes]() {
                    cancelPendingDeletes(pendingCodes);
                });
            cancelDelAct->setEnabled(!busy_);
        }
        auto* rmAct = menu.addAction(
            QIcon::fromTheme(QStringLiteral("edit-delete-symbolic"), QIcon::fromTheme(QStringLiteral("edit-delete"))),
            QStringLiteral("Delete from Library..."), this, &GamesPage::onRemoveClicked);
        rmAct->setEnabled(!busy_);
    } else {
        const QString code = hit->data(0, Qt::UserRole).toString();
        const auto* entry = library_->findByCode(code);
        if (!entry) return;

        auto* openAct = menu.addAction(
            QIcon::fromTheme(QStringLiteral("folder-open-symbolic"), QIcon::fromTheme(QStringLiteral("folder-open"))),
            QStringLiteral("Open Folder"), this, [dir = entry->directory]() {
                if (!dir.isEmpty()) {
                    QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
                }
            });
        openAct->setEnabled(!entry->directory.isEmpty());

        if (!entry->isOriginal) {
            menu.addSeparator();
            auto matched = games::CoreRegistry::matchCoreFromExec(entry->desktop.exec);
            const auto compatCores = coresForSingleGame(entry);
            auto* coreSub = menu.addMenu(
                QIcon::fromTheme(QStringLiteral("configure-symbolic"), QIcon::fromTheme(QStringLiteral("configure"))),
                QStringLiteral("Select Core"));
            coreSub->setEnabled(!busy_ && !compatCores.isEmpty());
            populateCoreMenu(coreSub, compatCores, matched.has_value() ? matched->id : QString(), {code});

            const bool compressed = !entry->directory.isEmpty() && library_->isGameCompressed(code);
            auto* compAct = menu.addAction(
                compressed
                    ? QIcon::fromTheme(QStringLiteral("archive-extract-symbolic"))
                    : QIcon::fromTheme(QStringLiteral("archive-insert-symbolic"),
                                       QIcon::fromTheme(QStringLiteral("package-x-generic"))),
                compressed ? QStringLiteral("Decompress ROM") : QStringLiteral("Compress ROM (.7z)"),
                this, &GamesPage::onToggleCompressClicked);
            compAct->setEnabled(!busy_ && !entry->directory.isEmpty());

            menu.addSeparator();
            auto* findArtAct = menu.addAction(
                QIcon::fromTheme(QStringLiteral("edit-find-symbolic"), QIcon::fromTheme(QStringLiteral("edit-find"))),
                QStringLiteral("Find Box Art..."), this, &GamesPage::onFindCoverClicked);
            findArtAct->setEnabled(!busy_);

            auto* clearArtAct = menu.addAction(
                QIcon::fromTheme(QStringLiteral("edit-clear-symbolic"), QIcon::fromTheme(QStringLiteral("edit-delete-symbolic"))),
                QStringLiteral("Clear Box Art"), this, &GamesPage::onClearCoverClicked);
            clearArtAct->setEnabled(!busy_ && !entry->coverPath.isEmpty());

            auto* fetchArtAct = menu.addAction(
                QIcon::fromTheme(QStringLiteral("insert-image-symbolic"), QIcon::fromTheme(QStringLiteral("view-preview"))),
                QStringLiteral("Fetch Missing Box Art"), this, [this, code]() {
                    emit fetchMissingArtRequested({code});
                });
            fetchArtAct->setEnabled(!busy_ && entry->coverPath.isEmpty());

            menu.addSeparator();
            if (library_->isPendingDelete(code)) {
                auto* cancelDelAct = menu.addAction(
                    QIcon::fromTheme(QStringLiteral("edit-undo-symbolic"), QIcon::fromTheme(QStringLiteral("edit-undo"))),
                    QStringLiteral("Cancel Pending Deletion"), this, [this, code]() {
                        cancelPendingDeletes({code});
                    });
                cancelDelAct->setEnabled(!busy_);
            }
            auto* rmAct = menu.addAction(
                QIcon::fromTheme(QStringLiteral("edit-delete-symbolic"), QIcon::fromTheme(QStringLiteral("edit-delete"))),
                QStringLiteral("Delete from Library..."), this, &GamesPage::onRemoveClicked);
            rmAct->setEnabled(!busy_);
        }
    }

    menu.exec(gamesTree_->viewport()->mapToGlobal(pos));
}

void GamesPage::loadInspector(const games::GameEntry* entry) {
    QScopedValueRollback<bool> guard(updatingUi_, true);
    if (!entry) {
        currentCode_.clear();
        inspectorWidget_->setEnabled(false);
        removeBtn_->setEnabled(false);
        codeValue_->setText(QStringLiteral("—"));
        nameEdit_->clear();
        sortNameEdit_->clear();
        publisherEdit_->clear();
        releaseDateEdit_->setDate(QDate(1900, 1, 1));
        playersSpin_->setValue(1);
        simultaneousCheck_->setChecked(false);
        execEdit_->clear();
        coverPreview_->setPixmap(QPixmap());
        coverPreview_->setText(QStringLiteral("No box art"));
        updateCompatibilityBanner(nullptr, {});
        updateCommandLineVisibility();
        return;
    }

    currentCode_ = entry->code;
    inspectorWidget_->setEnabled(!busy_);
    const bool editable = !entry->isOriginal;
    removeBtn_->setEnabled(!busy_ && editable);
    browseCoverBtn_->setEnabled(editable);
    findCoverBtn_->setEnabled(editable);
    clearCoverBtn_->setEnabled(editable && !entry->coverPath.isEmpty());
    const bool hasRomDir = editable && !entry->directory.isEmpty();
    const bool hasSfrom = hasRomDir
                          && !QDir(entry->directory).entryList({QStringLiteral("*.sfrom")}, QDir::Files).isEmpty();
    romToolsBtn_->setEnabled(hasRomDir);
    sfromAction_->setEnabled(hasSfrom);
    patchRomAction_->setEnabled(hasRomDir);
    gameGenieAction_->setEnabled(hasRomDir);
    const bool compressed = hasRomDir && library_->isGameCompressed(entry->code);
    compressAction_->setEnabled(hasRomDir);
    compressAction_->setText(compressed ? QStringLiteral("Decompress ROM") : QStringLiteral("Compress ROM (.7z)"));
    saveBtn_->setEnabled(editable);
    nameEdit_->setReadOnly(!editable);
    sortNameEdit_->setReadOnly(!editable);
    publisherEdit_->setReadOnly(!editable);
    releaseDateEdit_->setReadOnly(!editable);
    releaseDateEdit_->setCalendarPopup(editable);
    playersSpin_->setEnabled(editable);
    simultaneousCheck_->setEnabled(editable);
    coreCombo_->setEnabled(editable);
    execEdit_->setReadOnly(!editable);

    codeValue_->setText(entry->code);
    nameEdit_->setText(entry->desktop.name);
    sortNameEdit_->setText(entry->desktop.sortName);
    publisherEdit_->setText(entry->desktop.publisher);
    const QDate parsedDate = QDate::fromString(entry->desktop.releaseDate.trimmed(), QStringLiteral("yyyy-MM-dd"));
    releaseDateEdit_->setDate(parsedDate.isValid() && parsedDate >= QDate(1900, 1, 1)
                                  ? parsedDate
                                  : QDate(1900, 1, 1));
    playersSpin_->setValue(std::clamp<int>(entry->desktop.players, 1, 5));
    simultaneousCheck_->setChecked(entry->desktop.simultaneous);
    execEdit_->setText(entry->desktop.exec);

    populateInspectorCoreCombo(entry, entry->desktop.exec);
    updateCommandLineVisibility();

    QPixmap cover;
    if (!entry->coverPath.isEmpty()) cover.load(entry->coverPath);
    if (cover.isNull()) cover.loadFromData(games::defaultCover(*entry).mainPng, "PNG");
    coverPreview_->setPixmap(cover.scaled(coverPreview_->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));

    updateCompatibilityBanner(entry, entry->desktop.exec);
}

void GamesPage::updateCompatibilityBanner(const games::GameEntry* entry, const QString& execText) {
    const QString warn = entry ? games::GameLibrary::compatibilityWarning(*entry, execText) : QString();
    if (!warn.isEmpty()) {
        compatBannerIcon_->setPixmap(compatWarningIcon().pixmap(16, 16));
        QPalette pal = compatBannerText_->palette();
        pal.setColor(QPalette::WindowText, kdeWarningTextColor());
        compatBannerText_->setPalette(pal);
        compatBannerText_->setText(warn);
        compatBanner_->show();
        return;
    }

    if (entry && !entry->isOriginal) {
        const QString builtInNote = games::CoreRegistry::builtInMismatchNote(
            execText, library_->consoleType(), remoteCoreEnvLoaded_ ? remoteBinaries_ : QSet<QString>{});
        const QString info = !builtInNote.isEmpty()
            ? builtInNote
            : (remoteCoreEnvLoaded_
                   ? games::CoreRegistry::missingCoreModuleReminder(
                         execText, remoteBinaries_, installedHmods_, library_->consoleType())
                   : QString());
        if (!info.isEmpty()) {
            compatBannerIcon_->setPixmap(compatInfoIcon().pixmap(16, 16));
            QPalette pal = compatBannerText_->palette();
            pal.setColor(QPalette::WindowText, kdeInfoTextColor(palette()));
            compatBannerText_->setPalette(pal);
            compatBannerText_->setText(info);
            compatBanner_->show();
            return;
        }
    }

    compatBanner_->hide();
    compatBannerText_->clear();
}

void GamesPage::onSaveClicked() {
    if (currentCode_.isEmpty()) return;
    auto* entry = library_->findByCode(currentCode_);
    if (!entry) return;

    games::DesktopFile updated = entry->desktop;
    updated.name = nameEdit_->text().trimmed();
    updated.sortName = sortNameEdit_->text().trimmed();
    updated.publisher = publisherEdit_->text().trimmed();
    updated.releaseDate = releaseDateEdit_->date().toString(QStringLiteral("yyyy-MM-dd"));
    updated.players = static_cast<uint8_t>(playersSpin_->value());
    updated.simultaneous = simultaneousCheck_->isChecked();
    updated.exec = execEdit_->text().trimmed();

    if (library_->saveGame(currentCode_, updated, currentCode_.startsWith(QStringLiteral("CLV-U-")))) {
        emit logMessage(QStringLiteral("Saved %1 (%2)").arg(updated.name, currentCode_));
    }
}

void GamesPage::onBrowseCoverClicked() {
    if (currentCode_.isEmpty()) return;
    QString imgPath = QFileDialog::getOpenFileName(
        this, QStringLiteral("Select Box Art"), QDir::homePath(),
        QStringLiteral("Images (*.png *.jpg *.jpeg *.webp *.bmp);;All Files (*)"));
    if (imgPath.isEmpty()) return;

    if (!library_->setCoverImage(currentCode_, imgPath)) {
        QMessageBox::warning(this, QStringLiteral("Invalid Image"), QStringLiteral("Could not load the selected image."));
        return;
    }
    loadInspector(library_->findByCode(currentCode_));
}

void GamesPage::onFindCoverClicked() {
    if (currentCode_.isEmpty()) return;
    const auto* entry = library_->findByCode(currentCode_);
    if (!entry || entry->isOriginal) return;

    const QString code = currentCode_;
    const QString gameName = entry->desktop.name;
    const QString effectiveExec = execEdit_->text().trimmed().isEmpty()
        ? entry->desktop.exec
        : execEdit_->text().trimmed();
    const QString libretroSys = games::CoreRegistry::libretroSystemForGame(
        code, effectiveExec, library_->consoleType());
    CoverSearchDialog dlg(nameEdit_->text().trimmed().isEmpty() ? gameName : nameEdit_->text().trimmed(),
                          libretroSys, this);
    if (dlg.exec() == QDialog::Accepted && !dlg.selectedImage().isNull()) {
        if (library_->setCoverImage(code, dlg.selectedImage())) {
            if (currentCode_ == code) {
                loadInspector(library_->findByCode(code));
            }
            emit logMessage(QStringLiteral("Updated box art for %1").arg(gameName));
        }
    }
}

void GamesPage::onClearCoverClicked() {
    if (currentCode_.isEmpty()) return;
    if (library_->clearCoverImage(currentCode_)) {
        loadInspector(library_->findByCode(currentCode_));
        emit logMessage(QStringLiteral("Cleared box art for %1").arg(currentCode_));
    }
}

void GamesPage::onSfromHeaderClicked() {
    if (currentCode_.isEmpty()) return;
    const auto* entry = library_->findByCode(currentCode_);
    if (!entry || entry->isOriginal || entry->directory.isEmpty()) return;

    const QStringList sfroms = QDir(entry->directory).entryList({QStringLiteral("*.sfrom")}, QDir::Files);
    if (sfroms.isEmpty()) return;
    const QString sfromPath = QDir(entry->directory).filePath(sfroms.first());

    QString err;
    auto hdr = games::SfromHeader::readFromFile(sfromPath, &err);
    if (!hdr.has_value()) {
        QMessageBox::warning(this, QStringLiteral("SFROM Header"), err);
        return;
    }

    const QString gameName = entry->desktop.name;
    SfromEditorDialog dlg(gameName, *hdr, this);
    if (dlg.exec() == QDialog::Accepted) {
        if (!games::SfromHeader::writeToFile(sfromPath, dlg.resultData(), &err)) {
            QMessageBox::warning(this, QStringLiteral("SFROM Header"), err);
        } else {
            rebuildList();
            emit logMessage(QStringLiteral("Updated SFROM header for %1.").arg(gameName));
        }
    }
}

void GamesPage::onPatchRomClicked() {
    if (currentCode_.isEmpty()) return;
    const auto* entry = library_->findByCode(currentCode_);
    if (!entry || entry->isOriginal || entry->directory.isEmpty()) return;

    const QDir dir(entry->directory);
    QString romPath;
    bool foundCompressedOnly = false;
    for (const QFileInfo& fi : dir.entryInfoList(QDir::Files)) {
        const QString ext = fi.suffix().toLower();
        if (ext == QStringLiteral("desktop") || ext == QStringLiteral("png")
            || ext == QStringLiteral("jpg") || ext == QStringLiteral("jpeg")
            || ext == QStringLiteral("txt")) {
            continue;
        }
        if (ext == QStringLiteral("7z") || ext == QStringLiteral("zip")) {
            foundCompressedOnly = true;
            continue;
        }
        romPath = fi.absoluteFilePath();
        break;
    }
    if (romPath.isEmpty()) {
        QMessageBox::warning(
            this,
            QStringLiteral("Patch ROM"),
            foundCompressedOnly
                ? QStringLiteral("Decompress this ROM first (ROM Tools -> Decompress ROM) before applying a patch.")
                : QStringLiteral("No ROM file found for this game."));
        return;
    }

    const QString patchPath = QFileDialog::getOpenFileName(
        this, QStringLiteral("Select IPS or BPS Patch"), QDir::homePath(),
        QStringLiteral("ROM Patches (*.ips *.bps);;All Files (*)"));
    if (patchPath.isEmpty()) return;

    QString err;
    if (!games::RomPatcher::patchRomFile(romPath, patchPath, &err)) {
        QMessageBox::warning(this, QStringLiteral("Patch Failed"), err);
        return;
    }

    const QString patchFileName = QFileInfo(patchPath).fileName();
    const QString patchedMarkerPath = dir.filePath(QStringLiteral(".patched"));
    QByteArray existingMarker;
    if (QFile existingFile(patchedMarkerPath); existingFile.open(QIODevice::ReadOnly)) {
        existingMarker = existingFile.readAll();
    }
    if (!existingMarker.isEmpty() && !existingMarker.endsWith('\n')) {
        existingMarker.append('\n');
    }
    existingMarker.append(patchFileName.toUtf8());
    existingMarker.append('\n');
    QSaveFile mf(patchedMarkerPath);
    if (mf.open(QIODevice::WriteOnly)) {
        mf.write(existingMarker);
        mf.commit();
    }

    const QString savedExec = execEdit_->text();
    const QString gameName = entry->desktop.name;
    library_->reload();
    if (execEdit_->text() != savedExec) {
        execEdit_->setText(savedExec);
    } else if (const auto* refreshed = library_->findByCode(currentCode_)) {
        updateCompatibilityBanner(refreshed, savedExec);
    }

    emit logMessage(QStringLiteral("Applied patch %1 to %2.")
                        .arg(patchFileName, gameName));
    QMessageBox::information(this, QStringLiteral("Patch Applied"),
                             QStringLiteral("Patch applied to \"%1\".").arg(gameName));
}

void GamesPage::onGameGenieClicked() {
    if (currentCode_.isEmpty()) return;
    const auto* entry = library_->findByCode(currentCode_);
    if (!entry || entry->isOriginal || entry->directory.isEmpty()) return;

    const QString gameName = entry->desktop.name;
    GameGenieDialog dlg(gameName, entry->code, entry->directory, this);
    if (dlg.exec() == QDialog::Accepted) {
        rebuildList();
        emit logMessage(QStringLiteral("Updated Game Genie cheats for %1.").arg(gameName));
    }
}

void GamesPage::onToggleCompressClicked() {
    if (busy_ || currentCode_.isEmpty()) return;
    const bool wasCompressed = library_->isGameCompressed(currentCode_);
    emit compressGamesRequested({currentCode_}, !wasCompressed);
}

void GamesPage::onBatchApplyCoreClicked() {
    if (busy_) return;
    const QStringList codes = selectedCustomCodes();
    if (codes.isEmpty()) return;

    const QString coreId = batchCoreCombo_->currentData().toString();
    for (const auto& c : games::CoreRegistry::allCores()) {
        if (c.id != coreId) continue;
        int updatedCount = 0;
        for (const QString& code : codes) {
            if (const auto* g = library_->findByCode(code)) {
                games::DesktopFile df = g->desktop;
                df.exec = games::CoreRegistry::applyCoreToExec(df.exec, c);
                if (library_->saveGame(code, df, c.id == QStringLiteral("canoe"))) {
                    ++updatedCount;
                }
            }
        }
        emit logMessage(QStringLiteral("Assigned core %1 to %2 game(s).").arg(c.displayName).arg(updatedCount));
        break;
    }
}

void GamesPage::onBatchCompressClicked() {
    if (busy_) return;
    const QStringList codes = selectedCustomCodes();
    if (!codes.isEmpty()) {
        emit compressGamesRequested(codes, true);
    }
}

void GamesPage::onBatchDecompressClicked() {
    if (busy_) return;
    const QStringList codes = selectedCustomCodes();
    if (!codes.isEmpty()) {
        emit compressGamesRequested(codes, false);
    }
}

void GamesPage::cancelPendingDeletes(const QStringList& codes) {
    QStringList failed;
    for (const auto& code : codes) {
        if (!library_->cancelPendingDelete(code)) failed.append(code);
    }
    if (!failed.isEmpty()) {
        library_->reload();
        QMessageBox::warning(this, QStringLiteral("Pending Deletion"),
            QStringLiteral("Could not cancel deletion for %1. Check library permissions and retry before synchronizing.")
                .arg(failed.join(", ")));
    }
    rebuildList();
}

void GamesPage::onRemoveClicked() {
    if (busy_) return;

    QStringList customCodes = selectedCustomCodes();
    if (customCodes.isEmpty() && !currentCode_.isEmpty()) {
        if (const auto* entry = library_->findByCode(currentCode_); entry && !entry->isOriginal) {
            customCodes.append(entry->code);
        }
    }
    if (customCodes.isEmpty()) return;

    while (library_->isDeletionStateBusy()) {
        QMessageBox busyBox(this);
        busyBox.setWindowTitle(QStringLiteral("Library Busy"));
        busyBox.setIcon(QMessageBox::Warning);
        busyBox.setText(QStringLiteral("Library state is currently locked by another process."));
        busyBox.setInformativeText(QStringLiteral(
            "Close any other CloverKit instance or wait for it to finish, then retry."));
        auto* retryBtn = busyBox.addButton(QStringLiteral("Retry"), QMessageBox::AcceptRole);
        auto* cancelBtn = busyBox.addButton(QMessageBox::Cancel);
        busyBox.setDefaultButton(cancelBtn);
        busyBox.exec();
        if (busyBox.clickedButton() != retryBtn) {
            return;
        }
        library_->reload();
    }

    const QSet<QString> currentlyOnConsole = consoleOnline_ ? remoteSyncedCodes_ : QSet<QString>{};
    const games::DeletePlan plan = games::planDeletions(
        library_->games(),
        customCodes,
        library_->seenCodes(),
        library_->isSeenCodesStateDamaged(),
        currentlyOnConsole);
    if (plan.deleteNowCodes.isEmpty() && plan.markPendingCodes.isEmpty()) return;

    if (library_->isTombstoneStateDamaged() && !plan.deleteNowCodes.isEmpty()) {
        QMessageBox::warning(
            this,
            QStringLiteral("Unreadable Deletion History"),
            QStringLiteral("The deletion history file (.deleted.json) could not be read. "
                           "Restore its backup or reset it before deleting local-only games."));
        return;
    }
    if (library_->isPendingDeleteStateDamaged() && !plan.markPendingCodes.isEmpty()) {
        QMessageBox::warning(
            this,
            QStringLiteral("Unreadable Pending Deletions"),
            QStringLiteral("The pending-deletions file (.pending_delete.json) could not be read. "
                           "Restore its backup or reset it before deleting games."));
        return;
    }

    QString text;
    if (customCodes.size() == 1) {
        const auto* entry = library_->findByCode(customCodes.first());
        const QString name = entry ? entry->desktop.name : customCodes.first();
        text = QStringLiteral("Delete \"%1\" from your library?").arg(name);
    } else {
        text = QStringLiteral("Delete %1 custom games from your library?").arg(customCodes.size());
    }

    QStringList infoParts;
    if (!plan.markPendingCodes.isEmpty() && !plan.deleteNowCodes.isEmpty()) {
        infoParts << QStringLiteral(
            "%1 game(s) will be marked for deletion and removed from the console on the next Synchronize, "
            "then deleted from your library once sync succeeds. %2 game(s) will be deleted immediately.")
            .arg(plan.markPendingCodes.size())
            .arg(plan.deleteNowCodes.size());
    } else if (!plan.markPendingCodes.isEmpty()) {
        infoParts << QStringLiteral(
            "%1 game(s) will be marked for deletion and removed from the console on the next Synchronize, "
            "then deleted from your library once sync succeeds.")
            .arg(plan.markPendingCodes.size());
    } else {
        infoParts << QStringLiteral("%1 game(s) will be deleted immediately.").arg(plan.deleteNowCodes.size());
    }
    infoParts << QStringLiteral("Your original ROM files are not affected. Edited metadata and box art will also be deleted.");

    QMessageBox box(this);
    box.setWindowTitle(QStringLiteral("Delete from Library"));
    box.setIcon(QMessageBox::Question);
    box.setText(text);
    box.setInformativeText(infoParts.join(QStringLiteral("\n\n")));
    auto* deleteBtn = box.addButton(QStringLiteral("Delete"), QMessageBox::DestructiveRole);
    auto* cancelBtn = box.addButton(QMessageBox::Cancel);
    box.setDefaultButton(cancelBtn);
    box.exec();
    if (box.clickedButton() != deleteBtn) return;

    const games::DeleteGamesResult res = library_->deleteGames(customCodes, currentlyOnConsole);
    if (res.stateBusy) {
        QMessageBox busyBox(this);
        busyBox.setWindowTitle(QStringLiteral("Library Busy"));
        busyBox.setIcon(QMessageBox::Warning);
        busyBox.setText(QStringLiteral("Library state is currently locked by another process. No games were deleted."));
        auto* retryBtn = busyBox.addButton(QStringLiteral("Retry"), QMessageBox::AcceptRole);
        auto* cancelBtn = busyBox.addButton(QMessageBox::Cancel);
        busyBox.setDefaultButton(cancelBtn);
        busyBox.exec();
        if (busyBox.clickedButton() == retryBtn) {
            library_->reload();
            if (!library_->isDeletionStateBusy()) {
                const games::DeleteGamesResult retryRes = library_->deleteGames(customCodes, currentlyOnConsole);
                if (retryRes.stateBusy) {
                    QMessageBox::warning(
                        this,
                        QStringLiteral("Library Busy"),
                        QStringLiteral("Library state is still locked by another process. No games were deleted."));
                } else if (retryRes.tombstoneStateDamaged) {
                    QMessageBox::warning(
                        this,
                        QStringLiteral("Unreadable Deletion History"),
                        QStringLiteral("The deletion history file (.deleted.json) could not be read. No files were deleted."));
                } else if (!retryRes.failed.isEmpty()) {
                    QMessageBox::warning(
                        this,
                        QStringLiteral("Delete Failed"),
                        QStringLiteral("Could not delete %1 game(s): %2")
                            .arg(retryRes.failed.size())
                            .arg(retryRes.failed.join(QStringLiteral(", "))));
                }
            } else {
                QMessageBox::warning(
                    this,
                    QStringLiteral("Library Busy"),
                    QStringLiteral("Library state is still locked by another process. No games were deleted."));
            }
        }
    } else if (res.tombstoneStateDamaged) {
        QMessageBox::warning(
            this,
            QStringLiteral("Unreadable Deletion History"),
            QStringLiteral("The deletion history file (.deleted.json) could not be read. No files were deleted."));
    } else if (!res.failed.isEmpty()) {
        QMessageBox::warning(
            this,
            QStringLiteral("Delete Failed"),
            QStringLiteral("Could not delete %1 game(s): %2")
                .arg(res.failed.size())
                .arg(res.failed.join(QStringLiteral(", "))));
    }
}

} // namespace hakchi::ui
