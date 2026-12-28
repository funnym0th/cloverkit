#pragma once

#include "core/HakchiManager.h"
#include "core/TaskRunner.h"
#include "tasks/SaveTasks.h"

#include <QDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMap>
#include <QProgressBar>
#include <QPushButton>
#include <QThread>
#include <QTreeWidget>
#include <QVector>

namespace hakchi::ui {

class SaveStateDialog : public QDialog {
    Q_OBJECT

public:
    explicit SaveStateDialog(core::HakchiManager* manager,
                             const QMap<QString, QString>& gameNames,
                             QWidget* parent = nullptr);
    ~SaveStateDialog() override;

public slots:
    void reject() override;

protected:
    void closeEvent(QCloseEvent* event) override;

private slots:
    void onRefresh();
    void onBackupAll();
    void onExport();
    void onImport();
    void onDelete();
    void onOpenSftp();
    void onFilterChanged(const QString& text);
    void onSelectionChanged();

private:
    void populateList(const QVector<tasks::SaveEntry>& entries);
    void setBusy(bool busy, const QString& status = QString(), bool isFileOp = false);
    bool confirmCloseWhileBusy();
    bool confirmAndCleanupForClose();
    void updateSummary();
    void loadThumbnailsFor(const tasks::SaveEntry& entry);
    QWidget* buildSaveCard(const QString& code,
                           const QString& gameName,
                           int slot,
                           const QString& labelText,
                           const QPixmap& pixmap,
                           bool isIconCard);
    void onExportItem(const QString& code, const QString& gameName, int slot);
    void onDeleteItem(const QString& code, const QString& gameName, int slot);
    void clearThumbnails();
    void reapFinishedThreads();
    void joinAllThreads();
    QVector<tasks::SaveEntry> selectedEntries() const;

    core::HakchiManager* manager_ = nullptr;
    core::TaskRunner* runner_ = nullptr;
    QVector<QThread*> bgThreads_;
    QMap<QString, QString> gameNames_;
    QVector<tasks::SaveEntry> entries_;
    bool busy_ = false;
    bool busyIsFileOp_ = false;
    bool confirmingClose_ = false;
    bool closeCleanupDone_ = false;
    QString lastThumbCode_;

    QLineEdit* filterEdit_ = nullptr;
    QPushButton* backupAllBtn_ = nullptr;
    QPushButton* refreshBtn_ = nullptr;
    QTreeWidget* tree_ = nullptr;
    QWidget* thumbStrip_ = nullptr;
    QHBoxLayout* thumbLayout_ = nullptr;
    QLabel* summaryLabel_ = nullptr;
    QProgressBar* progressBar_ = nullptr;
    QPushButton* importBtn_ = nullptr;
    QPushButton* exportBtn_ = nullptr;
    QPushButton* sftpBtn_ = nullptr;
    QPushButton* deleteBtn_ = nullptr;
};

} // namespace hakchi::ui
