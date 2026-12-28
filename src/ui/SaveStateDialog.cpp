#include "ui/SaveStateDialog.h"
#include "tasks/BackupTasks.h"

#include <QCloseEvent>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLocale>
#include <QMessageBox>
#include <QPointer>
#include <QScopedValueRollback>
#include <QShortcut>
#include <QThread>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

namespace hakchi::ui {

namespace {

class NumericSortItem : public QTreeWidgetItem {
public:
    using QTreeWidgetItem::QTreeWidgetItem;

    bool operator<(const QTreeWidgetItem& other) const override {
        const int col = treeWidget() ? treeWidget()->sortColumn() : 0;
        if (col == 2) {
            return data(2, Qt::UserRole).toLongLong() < other.data(2, Qt::UserRole).toLongLong();
        }
        return QString::compare(text(col), other.text(col), Qt::CaseInsensitive) < 0;
    }
};

QString formatKb(int64_t kb) {
    if (kb < 0) return QStringLiteral("—");
    const int precision = (kb >= 1024) ? 1 : 0;
    return QLocale::system().formattedDataSize(kb * 1024, precision, QLocale::DataSizeTraditionalFormat);
}

} // namespace

SaveStateDialog::SaveStateDialog(core::HakchiManager* manager,
                                 const QMap<QString, QString>& gameNames,
                                 QWidget* parent)
    : QDialog(parent),
      manager_(manager),
      runner_(new core::TaskRunner(this)),
      gameNames_(gameNames) {
    setWindowTitle(QStringLiteral("Save-State Manager"));
    resize(740, 480);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(14, 14, 14, 14);
    root->setSpacing(10);

    // Filter + refresh bar
    auto* topRow = new QHBoxLayout();
    topRow->setSpacing(8);

    filterEdit_ = new QLineEdit(this);
    filterEdit_->setPlaceholderText(QStringLiteral("Filter saves..."));
    filterEdit_->setClearButtonEnabled(true);
    connect(filterEdit_, &QLineEdit::textChanged, this, &SaveStateDialog::onFilterChanged);

    backupAllBtn_ = new QPushButton(
        QIcon::fromTheme(QStringLiteral("document-save-symbolic"),
                         QIcon::fromTheme(QStringLiteral("document-save"))),
        QStringLiteral("Backup All..."), this);
    backupAllBtn_->setToolTip(QStringLiteral("Back up all console saves into a single .tar.gz archive"));
    connect(backupAllBtn_, &QPushButton::clicked, this, &SaveStateDialog::onBackupAll);

    refreshBtn_ = new QPushButton(
        QIcon::fromTheme(QStringLiteral("view-refresh-symbolic"),
                         QIcon::fromTheme(QStringLiteral("view-refresh"))),
        QStringLiteral("Refresh"), this);
    connect(refreshBtn_, &QPushButton::clicked, this, &SaveStateDialog::onRefresh);

    topRow->addWidget(filterEdit_, 1);
    topRow->addWidget(backupAllBtn_);
    topRow->addWidget(refreshBtn_);
    root->addLayout(topRow);

    // Saves list
    tree_ = new QTreeWidget(this);
    tree_->setColumnCount(5);
    tree_->setHeaderLabels({
        QStringLiteral("Game"),
        QStringLiteral("Code"),
        QStringLiteral("Size"),
        QStringLiteral("In-game"),
        QStringLiteral("Suspend slots"),
    });
    tree_->setRootIsDecorated(false);
    tree_->setAlternatingRowColors(true);
    tree_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    tree_->setSortingEnabled(true);
    tree_->sortByColumn(0, Qt::AscendingOrder);

    auto* hdr = tree_->header();
    hdr->setStretchLastSection(false);
    hdr->setSectionResizeMode(0, QHeaderView::Stretch);
    hdr->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    hdr->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    hdr->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    hdr->setSectionResizeMode(4, QHeaderView::ResizeToContents);

    connect(tree_, &QTreeWidget::itemSelectionChanged, this, &SaveStateDialog::onSelectionChanged);

    auto* delShortcut = new QShortcut(QKeySequence::Delete, tree_);
    delShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(delShortcut, &QShortcut::activated, this, [this]() {
        if (!busy_ && deleteBtn_->isEnabled()) {
            onDelete();
        }
    });

    root->addWidget(tree_, 1);

    // Suspend-point screenshot preview strip (visible when thumbnails exist)
    thumbStrip_ = new QWidget(this);
    thumbLayout_ = new QHBoxLayout(thumbStrip_);
    thumbLayout_->setContentsMargins(0, 2, 0, 2);
    thumbLayout_->setSpacing(8);
    thumbStrip_->setVisible(false);
    root->addWidget(thumbStrip_);

    // Bottom status + actions
    auto* bottomRow = new QHBoxLayout();
    bottomRow->setSpacing(8);

    summaryLabel_ = new QLabel(this);
    progressBar_ = new QProgressBar(this);
    progressBar_->setFixedWidth(130);
    progressBar_->setMaximumHeight(14);
    progressBar_->setTextVisible(false);
    progressBar_->setVisible(false);

    importBtn_ = new QPushButton(
        QIcon::fromTheme(QStringLiteral("document-import-symbolic"),
                         QIcon::fromTheme(QStringLiteral("document-import"))),
        QStringLiteral("Import..."), this);
    connect(importBtn_, &QPushButton::clicked, this, &SaveStateDialog::onImport);

    exportBtn_ = new QPushButton(
        QIcon::fromTheme(QStringLiteral("document-export-symbolic"),
                         QIcon::fromTheme(QStringLiteral("document-export"))),
        QStringLiteral("Export Game..."), this);
    exportBtn_->setEnabled(false);
    connect(exportBtn_, &QPushButton::clicked, this, &SaveStateDialog::onExport);

    sftpBtn_ = new QPushButton(
        QIcon::fromTheme(QStringLiteral("folder-remote-symbolic"),
                         QIcon::fromTheme(QStringLiteral("system-file-manager"))),
        QStringLiteral("Open in SFTP"), this);
    sftpBtn_->setEnabled(false);
    connect(sftpBtn_, &QPushButton::clicked, this, &SaveStateDialog::onOpenSftp);

    deleteBtn_ = new QPushButton(
        QIcon::fromTheme(QStringLiteral("edit-delete-symbolic"),
                         QIcon::fromTheme(QStringLiteral("edit-delete"))),
        QStringLiteral("Delete Game"), this);
    deleteBtn_->setEnabled(false);
    connect(deleteBtn_, &QPushButton::clicked, this, &SaveStateDialog::onDelete);

    auto* buttonBox = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttonBox, &QDialogButtonBox::rejected, this, &QDialog::reject);

    bottomRow->addWidget(summaryLabel_, 1);
    bottomRow->addWidget(progressBar_);
    bottomRow->addWidget(importBtn_);
    bottomRow->addWidget(exportBtn_);
    bottomRow->addWidget(sftpBtn_);
    bottomRow->addWidget(deleteBtn_);
    bottomRow->addWidget(buttonBox);
    root->addLayout(bottomRow);

    connect(runner_, &core::TaskRunner::statusChanged, this, [this](const QString& s) {
        if (busy_) {
            summaryLabel_->setText(s);
        }
    });
    connect(runner_, &core::TaskRunner::progressChanged, this, [this](qint64 cur, qint64 tot) {
        if (!busy_) return;
        if (tot > 0) {
            progressBar_->setRange(0, 100);
            progressBar_->setValue(static_cast<int>((cur * 100) / tot));
        } else {
            progressBar_->setRange(0, 0);
        }
    });

    onRefresh();
}

SaveStateDialog::~SaveStateDialog() {
    if (runner_) {
        runner_->disconnect(this);
        runner_->cancel();
        runner_->wait();
    }
    joinAllThreads();
}

void SaveStateDialog::reapFinishedThreads() {
    for (qsizetype i = bgThreads_.size() - 1; i >= 0; --i) {
        if (bgThreads_[i]->isFinished()) {
            bgThreads_[i]->wait();
            delete bgThreads_[i];
            bgThreads_.removeAt(i);
        }
    }
}

void SaveStateDialog::joinAllThreads() {
    for (QThread* t : bgThreads_) {
        if (t) {
            t->wait();
            delete t;
        }
    }
    bgThreads_.clear();
}

bool SaveStateDialog::confirmCloseWhileBusy() {
    if (!busy_ || !busyIsFileOp_) return true;
    if (confirmingClose_) return false;
    QScopedValueRollback<bool> guard(confirmingClose_, true);
    const auto reply = QMessageBox::warning(
        this,
        QStringLiteral("Save-State Operation in Progress"),
        QStringLiteral("A save-state transfer or deletion is currently in progress.\n\n"
                       "Closing now may leave save states partially written or removed on the console.\n\n"
                       "Cancel this operation and close?"),
        QMessageBox::Yes | QMessageBox::No,
        QMessageBox::No);
    return reply == QMessageBox::Yes;
}

bool SaveStateDialog::confirmAndCleanupForClose() {
    if (closeCleanupDone_) {
        return true;
    }
    if (!confirmCloseWhileBusy()) {
        return false;
    }
    closeCleanupDone_ = true;
    if (busy_) {
        runner_->disconnect(this);
        runner_->cancel();
    }
    reapFinishedThreads();
    // Resume console UI if still online (matches Hakchi2-CE SaveStateManager_FormClosed)
    if (manager_ && manager_->shell() && manager_->shell()->isOnline()) {
        auto* shell = manager_->shell();
        auto* t = QThread::create([shell]() {
            try {
                shell->executeSimple(QStringLiteral("uistart"), 500, false);
            } catch (...) {
            }
        });
        bgThreads_.push_back(t);
        t->start();
    }
    return true;
}

void SaveStateDialog::reject() {
    if (!confirmAndCleanupForClose()) {
        return;
    }
    QDialog::reject();
}

void SaveStateDialog::closeEvent(QCloseEvent* event) {
    if (!confirmAndCleanupForClose()) {
        event->ignore();
        return;
    }
    QDialog::closeEvent(event);
}

void SaveStateDialog::setBusy(bool busy, const QString& status, bool isFileOp) {
    busy_ = busy;
    busyIsFileOp_ = busy && isFileOp;
    progressBar_->setVisible(busy);
    if (busy) {
        progressBar_->setRange(0, 0);
        if (!status.isEmpty()) {
            summaryLabel_->setText(status);
        }
    }
    backupAllBtn_->setEnabled(!busy);
    refreshBtn_->setEnabled(!busy);
    importBtn_->setEnabled(!busy);
    const auto sel = tree_->selectedItems();
    const bool hasSel = !busy && !sel.isEmpty();
    exportBtn_->setEnabled(hasSel);
    sftpBtn_->setEnabled(!busy && sel.size() == 1);
    deleteBtn_->setEnabled(hasSel);
    if (!busy) {
        updateSummary();
    }
}

void SaveStateDialog::populateList(const QVector<tasks::SaveEntry>& entries) {
    entries_ = entries;
    tree_->setSortingEnabled(false);
    tree_->clear();

    for (const auto& entry : entries_) {
        auto* item = new NumericSortItem(tree_);
        item->setText(0, entry.name);
        item->setText(1, entry.code);
        item->setText(2, formatKb(entry.sizeKb));
        item->setData(2, Qt::UserRole, static_cast<qlonglong>(entry.sizeKb));
        item->setTextAlignment(2, Qt::AlignRight | Qt::AlignVCenter);
        const QStringList tokens = entry.flags.split(QLatin1Char(' '), Qt::SkipEmptyParts);
        bool hasSram = false;
        QStringList slotList;
        for (const QString& tok : tokens) {
            if (tok == QStringLiteral("S")) {
                hasSram = true;
            } else {
                slotList << tok;
            }
        }
        item->setData(3, Qt::UserRole, hasSram ? 1 : 0);
        if (hasSram) {
            const QIcon baseIcon = QIcon::fromTheme(QStringLiteral("dialog-ok-apply"));
            QIcon tickIcon;
            for (int sz : {16, 32}) {
                const QPixmap pm = baseIcon.pixmap(sz, sz, QIcon::Normal);
                tickIcon.addPixmap(pm, QIcon::Normal);
                tickIcon.addPixmap(pm, QIcon::Selected);
            }
            item->setIcon(3, tickIcon);
            item->setToolTip(3, QStringLiteral("Has in-game (SRAM) save"));
        }
        item->setTextAlignment(3, Qt::AlignCenter);

        item->setData(4, Qt::UserRole, entry.flags);
        item->setText(4, slotList.isEmpty() ? QStringLiteral("—") : slotList.join(QStringLiteral(", ")));
        item->setTextAlignment(4, Qt::AlignCenter);
    }

    tree_->setSortingEnabled(true);
    onFilterChanged(filterEdit_->text());
    onSelectionChanged();
}

void SaveStateDialog::onFilterChanged(const QString& text) {
    const QString needle = text.trimmed();
    for (int i = 0; i < tree_->topLevelItemCount(); ++i) {
        auto* item = tree_->topLevelItem(i);
        const bool match = needle.isEmpty()
            || item->text(0).contains(needle, Qt::CaseInsensitive)
            || item->text(1).contains(needle, Qt::CaseInsensitive);
        item->setHidden(!match);
    }
}

void SaveStateDialog::onSelectionChanged() {
    const auto selected = tree_->selectedItems();
    const bool hasSel = !busy_ && !selected.isEmpty();
    const bool multi = selected.size() >= 2;
    exportBtn_->setText(multi ? QStringLiteral("Export Selected...") : QStringLiteral("Export Game..."));
    deleteBtn_->setText(multi ? QStringLiteral("Delete Selected") : QStringLiteral("Delete Game"));
    exportBtn_->setEnabled(hasSel);
    sftpBtn_->setEnabled(!busy_ && selected.size() == 1);
    deleteBtn_->setEnabled(hasSel);
    if (!busy_) {
        updateSummary();
        if (selected.size() == 1) {
            const auto selEntries = selectedEntries();
            if (!selEntries.isEmpty()) {
                loadThumbnailsFor(selEntries.first());
            }
        } else {
            clearThumbnails();
        }
    }
}

void SaveStateDialog::clearThumbnails() {
    lastThumbCode_.clear();
    while (QLayoutItem* item = thumbLayout_->takeAt(0)) {
        if (QWidget* w = item->widget()) w->deleteLater();
        delete item;
    }
    thumbStrip_->setVisible(false);
}

QWidget* SaveStateDialog::buildSaveCard(const QString& code,
                                         const QString& gameName,
                                         int slot,
                                         const QString& labelText,
                                         const QPixmap& pixmap,
                                         bool isIconCard) {
    constexpr int kCardW = 104;
    constexpr int kPreviewH = 84;

    auto* card = new QWidget(thumbStrip_);
    card->setFixedWidth(kCardW);
    auto* vbox = new QVBoxLayout(card);
    vbox->setContentsMargins(0, 0, 0, 0);
    vbox->setSpacing(4);

    auto* frame = new QFrame(card);
    frame->setFixedSize(kCardW, kPreviewH);
    frame->setFrameShape(QFrame::StyledPanel);
    frame->setToolTip((slot == 0) ? QStringLiteral("In-game save (SRAM)")
                                  : QStringLiteral("Suspend slot %1").arg(slot));
    auto* frameLayout = new QVBoxLayout(frame);
    frameLayout->setContentsMargins(4, 4, 4, 4);
    frameLayout->setSpacing(4);

    if (isIconCard) {
        auto* iconLbl = new QLabel(frame);
        iconLbl->setAlignment(Qt::AlignCenter);
        iconLbl->setPixmap(pixmap);
        auto* textLbl = new QLabel(labelText, frame);
        textLbl->setAlignment(Qt::AlignCenter);
        frameLayout->addStretch();
        frameLayout->addWidget(iconLbl);
        frameLayout->addWidget(textLbl);
        frameLayout->addStretch();
    } else {
        auto* imgLbl = new QLabel(frame);
        imgLbl->setAlignment(Qt::AlignCenter);
        imgLbl->setPixmap(pixmap.scaled(kCardW - 8, kPreviewH - 8, Qt::KeepAspectRatio, Qt::SmoothTransformation));
        frameLayout->addWidget(imgLbl);
    }
    vbox->addWidget(frame);

    auto* btnRow = new QHBoxLayout();
    btnRow->setContentsMargins(0, 0, 0, 0);
    btnRow->setSpacing(6);
    btnRow->addStretch();

    const QString targetName = (slot == 0) ? QStringLiteral("in-game save")
                                           : QStringLiteral("Slot %1").arg(slot);

    auto* exportBtn = new QToolButton(card);
    exportBtn->setAutoRaise(true);
    exportBtn->setIcon(QIcon::fromTheme(QStringLiteral("document-export-symbolic"),
                                        QIcon::fromTheme(QStringLiteral("document-export"))));
    exportBtn->setIconSize(QSize(16, 16));
    exportBtn->setToolTip(QStringLiteral("Export %1").arg(targetName));
    exportBtn->setEnabled(!busy_);
    connect(exportBtn, &QToolButton::clicked, this, [this, code, gameName, slot]() {
        onExportItem(code, gameName, slot);
    });
    btnRow->addWidget(exportBtn);

    auto* deleteBtn = new QToolButton(card);
    deleteBtn->setAutoRaise(true);
    deleteBtn->setIcon(QIcon::fromTheme(QStringLiteral("edit-delete-symbolic")));
    deleteBtn->setIconSize(QSize(16, 16));
    deleteBtn->setToolTip(QStringLiteral("Delete %1").arg(targetName));
    deleteBtn->setEnabled(!busy_);
    connect(deleteBtn, &QToolButton::clicked, this, [this, code, gameName, slot]() {
        onDeleteItem(code, gameName, slot);
    });
    btnRow->addWidget(deleteBtn);

    btnRow->addStretch();
    vbox->addLayout(btnRow);
    return card;
}

void SaveStateDialog::loadThumbnailsFor(const tasks::SaveEntry& entry) {
    const QString code = entry.code;
    const QString gameName = entry.name;
    if (code.isEmpty() || code == lastThumbCode_) return;
    clearThumbnails();
    lastThumbCode_ = code;
    reapFinishedThreads();

    const bool hasSram = entry.flags.split(QLatin1Char(' '), Qt::SkipEmptyParts).contains(QStringLiteral("S"));
    if (hasSram) {
        const QPixmap iconPm = QIcon::fromTheme(QStringLiteral("document-save-symbolic")).pixmap(36, 36);
        thumbLayout_->addWidget(buildSaveCard(code, gameName, 0, QStringLiteral("In-game"), iconPm, true));
        thumbLayout_->addStretch();
        thumbStrip_->setVisible(true);
    }

    auto* mgr = manager_;
    QPointer<SaveStateDialog> self(this);
    auto* thread = QThread::create([self, mgr, code, gameName]() {
        const auto thumbs = tasks::SaveTasks::fetchSaveSlotThumbnails(mgr, code);
        if (!self) return;
        QMetaObject::invokeMethod(self, [self, code, gameName, thumbs]() {
            if (!self || code != self->lastThumbCode_ || thumbs.isEmpty()) return;
            // Remove trailing stretch added for the In-game card (if any) before appending slot cards
            while (self->thumbLayout_->count() > 0) {
                QLayoutItem* last = self->thumbLayout_->itemAt(self->thumbLayout_->count() - 1);
                if (last && last->spacerItem()) {
                    delete self->thumbLayout_->takeAt(self->thumbLayout_->count() - 1);
                } else {
                    break;
                }
            }
            for (const auto& t : thumbs) {
                self->thumbLayout_->addWidget(self->buildSaveCard(
                    code, gameName, t.slot,
                    QStringLiteral("Slot %1").arg(t.slot),
                    QPixmap::fromImage(t.image),
                    false));
            }
            self->thumbLayout_->addStretch();
            self->thumbStrip_->setVisible(true);
        }, Qt::QueuedConnection);
    });
    bgThreads_.push_back(thread);
    thread->start();
}

void SaveStateDialog::onExportItem(const QString& code, const QString& gameName, int slot) {
    if (busy_) return;
    const QString safeName = tasks::SaveTasks::sanitizeFileName(gameName);
    const bool isSram = (slot == 0);
    const QString defaultFile = isSram
        ? QStringLiteral("%1 (%2).sram").arg(safeName, code)
        : QStringLiteral("%1 (%2) slot %3.clvs").arg(safeName, code).arg(slot);
    const QString filter = isSram
        ? QStringLiteral("SRAM Save (*.sram);;All Files (*)")
        : QStringLiteral("Clover Save Archive (*.clvs);;All Files (*)");
    const QString title = isSram
        ? QStringLiteral("Export In-game Save")
        : QStringLiteral("Export Suspend Slot %1").arg(slot);

    const QString destPath = QFileDialog::getSaveFileName(this, title, QDir::home().filePath(defaultFile), filter);
    if (destPath.isEmpty()) return;

    setBusy(true, isSram ? QStringLiteral("Exporting in-game save...")
                         : QStringLiteral("Exporting Slot %1...").arg(slot),
            true);

    disconnect(runner_, &core::TaskRunner::finished, this, nullptr);
    connect(runner_, &core::TaskRunner::finished, this, [this](bool ok, const QString& summary) {
        setBusy(false);
        if (!ok) {
            QMessageBox::warning(this, QStringLiteral("Export Failed"), summary);
        }
    });

    auto* mgr = manager_;
    runner_->start(title, [mgr, code, slot, destPath](core::TaskContext& ctx) {
        return tasks::SaveTasks::exportSaveItem(mgr, code, slot, destPath, ctx);
    });
}

void SaveStateDialog::onDeleteItem(const QString& code, const QString& gameName, int slot) {
    if (busy_) return;
    const QString target = (slot == 0) ? QStringLiteral("in-game save")
                                       : QStringLiteral("suspend slot %1").arg(slot);
    const QString prompt = QStringLiteral("Delete %1 for \"%2\" from the console?").arg(target, gameName);
    if (QMessageBox::question(this, QStringLiteral("Delete Save"), prompt,
                              QMessageBox::Yes | QMessageBox::Cancel,
                              QMessageBox::Cancel) != QMessageBox::Yes) {
        return;
    }

    setBusy(true, QStringLiteral("Deleting %1...").arg(target), true);

    disconnect(runner_, &core::TaskRunner::finished, this, nullptr);
    connect(runner_, &core::TaskRunner::finished, this, [this](bool ok, const QString& summary) {
        setBusy(false);
        if (!ok) {
            QMessageBox::warning(this, QStringLiteral("Delete Failed"), summary);
        }
        onRefresh();
    });

    auto* mgr = manager_;
    runner_->start(QStringLiteral("Delete save"), [mgr, code, slot](core::TaskContext& ctx) {
        return tasks::SaveTasks::deleteSaveItem(mgr, code, slot, ctx);
    });
}

void SaveStateDialog::updateSummary() {
    const auto selected = tree_->selectedItems();
    if (!selected.isEmpty()) {
        int64_t kb = 0;
        for (const auto* item : selected) {
            kb += item->data(2, Qt::UserRole).toLongLong();
        }
        summaryLabel_->setText(QStringLiteral("%1 selected (%2)")
                                   .arg(selected.size())
                                   .arg(formatKb(kb)));
        return;
    }

    int64_t totalKb = 0;
    for (const auto& e : entries_) {
        totalKb += e.sizeKb;
    }
    summaryLabel_->setText(QStringLiteral("%1 save%2 (%3)")
                               .arg(entries_.size())
                               .arg(entries_.size() == 1 ? QString() : QStringLiteral("s"))
                               .arg(formatKb(totalKb)));
}

QVector<tasks::SaveEntry> SaveStateDialog::selectedEntries() const {
    QVector<tasks::SaveEntry> out;
    const auto items = tree_->selectedItems();
    for (const auto* item : items) {
        tasks::SaveEntry e;
        e.name = item->text(0);
        e.code = item->text(1);
        e.sizeKb = item->data(2, Qt::UserRole).toLongLong();
        e.flags = item->data(4, Qt::UserRole).toString();
        out.push_back(std::move(e));
    }
    return out;
}

void SaveStateDialog::onRefresh() {
    if (busy_) return;
    setBusy(true, QStringLiteral("Loading saves..."));

    auto resultPtr = std::make_shared<QVector<tasks::SaveEntry>>();
    auto errPtr = std::make_shared<QString>();
    const auto namesCopy = gameNames_;

    // Disconnect any previous finished handler before starting a new task
    disconnect(runner_, &core::TaskRunner::finished, this, nullptr);
    connect(runner_, &core::TaskRunner::finished, this, [this, resultPtr, errPtr](bool ok, const QString&) {
        setBusy(false);
        if (!ok) {
            QMessageBox::warning(this, QStringLiteral("Save-State Manager"),
                                 errPtr->isEmpty() ? QStringLiteral("Failed to load save states.") : *errPtr);
            return;
        }
        populateList(*resultPtr);
    });

    runner_->start(QStringLiteral("Load saves"), [this, namesCopy, resultPtr, errPtr](core::TaskContext& ctx) {
        ctx.setStatus(QStringLiteral("Loading saves..."));
        if (manager_ && manager_->shell() && manager_->shell()->isOnline()) {
            manager_->showSplashScreen();
        }
        QString err;
        *resultPtr = tasks::SaveTasks::listSaves(manager_, namesCopy, &err);
        if (!err.isEmpty()) {
            *errPtr = err;
            return false;
        }
        return true;
    });
}

void SaveStateDialog::onBackupAll() {
    if (busy_) return;
    const QString defaultName = QDir::home().filePath(QStringLiteral("snes_saves.tar.gz"));
    const QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("Back Up All Save States"), defaultName,
        QStringLiteral("Gzip Tar Archive (*.tar.gz);;All Files (*)"));
    if (path.isEmpty()) return;

    setBusy(true, QStringLiteral("Backing up all saves..."), true);

    disconnect(runner_, &core::TaskRunner::finished, this, nullptr);
    connect(runner_, &core::TaskRunner::finished, this, [this](bool ok, const QString& summary) {
        setBusy(false);
        if (!ok) {
            QMessageBox::warning(this, QStringLiteral("Backup Failed"), summary);
        }
    });

    auto* mgr = manager_;
    runner_->start(QStringLiteral("Back up all saves"), [mgr, path](core::TaskContext& ctx) {
        return tasks::BackupTasks::dumpSaveStates(mgr, path, ctx);
    });
}

void SaveStateDialog::onExport() {
    if (busy_) return;
    const auto selected = selectedEntries();
    if (selected.isEmpty()) return;

    QVector<QPair<QString, QString>> exportPairs;
    for (const auto& entry : selected) {
        const QString defaultName = tasks::SaveTasks::sanitizeFileName(entry.name) + QStringLiteral(".clvs");
        const QString dest = QFileDialog::getSaveFileName(
            this,
            QStringLiteral("Export Save — %1").arg(entry.name),
            QDir::homePath() + QLatin1Char('/') + defaultName,
            QStringLiteral("Hakchi Save States (*.clvs);;All Files (*)"));
        if (dest.isEmpty()) {
            break;
        }
        exportPairs.append({entry.code, dest});
    }
    if (exportPairs.isEmpty()) return;

    setBusy(true, QStringLiteral("Exporting saves..."), true);

    disconnect(runner_, &core::TaskRunner::finished, this, nullptr);
    connect(runner_, &core::TaskRunner::finished, this, [this, count = exportPairs.size()](bool ok, const QString&) {
        setBusy(false);
        if (!ok) {
            QMessageBox::warning(this, QStringLiteral("Export Failed"),
                                 QStringLiteral("Failed to export one or more save states."));
        } else {
            summaryLabel_->setText(QStringLiteral("Exported %1 save%2.")
                                       .arg(count)
                                       .arg(count == 1 ? QString() : QStringLiteral("s")));
        }
    });

    runner_->start(QStringLiteral("Export saves"), [this, exportPairs](core::TaskContext& ctx) {
        for (const auto& pair : exportPairs) {
            if (!tasks::SaveTasks::exportSave(manager_, pair.first, pair.second, ctx)) {
                return false;
            }
        }
        return true;
    });
}

void SaveStateDialog::onImport() {
    if (busy_) return;
    const QStringList files = QFileDialog::getOpenFileNames(
        this,
        QStringLiteral("Import Save States"),
        QDir::homePath(),
        QStringLiteral("Hakchi Save States (*.clvs);;All Files (*)"));
    if (files.isEmpty()) return;

    setBusy(true, QStringLiteral("Importing saves..."), true);

    disconnect(runner_, &core::TaskRunner::finished, this, nullptr);
    connect(runner_, &core::TaskRunner::finished, this, [this](bool ok, const QString&) {
        setBusy(false);
        if (!ok) {
            QMessageBox::warning(this, QStringLiteral("Import Failed"),
                                 QStringLiteral("Failed to import one or more save archives."));
        }
        onRefresh();
    });

    runner_->start(QStringLiteral("Import saves"), [this, files](core::TaskContext& ctx) {
        return tasks::SaveTasks::importSaves(manager_, files, ctx);
    });
}

void SaveStateDialog::onDelete() {
    if (busy_) return;
    const auto selected = selectedEntries();
    if (selected.isEmpty()) return;

    const QString prompt = selected.size() == 1
        ? QStringLiteral("Delete save data for \"%1\" from the console?").arg(selected.first().name)
        : QStringLiteral("Delete save data for %1 games from the console?").arg(selected.size());

    if (QMessageBox::question(this, QStringLiteral("Delete Saves"), prompt,
                              QMessageBox::Yes | QMessageBox::Cancel,
                              QMessageBox::Cancel) != QMessageBox::Yes) {
        return;
    }

    QStringList codes;
    codes.reserve(selected.size());
    for (const auto& e : selected) {
        codes.append(e.code);
    }

    setBusy(true, QStringLiteral("Deleting saves..."), true);

    disconnect(runner_, &core::TaskRunner::finished, this, nullptr);
    connect(runner_, &core::TaskRunner::finished, this, [this](bool ok, const QString&) {
        setBusy(false);
        if (!ok) {
            QMessageBox::warning(this, QStringLiteral("Delete Failed"),
                                 QStringLiteral("Failed to delete one or more saves."));
        }
        onRefresh();
    });

    runner_->start(QStringLiteral("Delete saves"), [this, codes](core::TaskContext& ctx) {
        return tasks::SaveTasks::deleteSaves(manager_, codes, ctx);
    });
}

void SaveStateDialog::onOpenSftp() {
    const auto selected = selectedEntries();
    if (selected.size() != 1 || !manager_ || !manager_->shell() || !manager_->shell()->isOnline()) return;
    const QString ip = manager_->shell()->ipAddress();
    const uint16_t port = manager_->shell()->port();
    const QUrl url(QStringLiteral("sftp://root@%1:%2/var/saves/%3").arg(ip).arg(port).arg(selected.first().code));
    QDesktopServices::openUrl(url);
}

} // namespace hakchi::ui
