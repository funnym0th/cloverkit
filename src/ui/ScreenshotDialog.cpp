#include "ui/ScreenshotDialog.h"
#include "tasks/ConsoleToolsTasks.h"

#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QMessageBox>
#include <QResizeEvent>
#include <QVBoxLayout>
#include <memory>

namespace hakchi::ui {

ScreenshotDialog::ScreenshotDialog(core::HakchiManager* manager, QWidget* parent)
    : QDialog(parent),
      manager_(manager),
      runner_(new core::TaskRunner(this)) {
    setWindowTitle(QStringLiteral("Console Screenshot"));
    resize(720, 460);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(14, 14, 14, 14);
    root->setSpacing(10);

    previewLabel_ = new QLabel(QStringLiteral("Capturing..."), this);
    previewLabel_->setAlignment(Qt::AlignCenter);
    previewLabel_->setMinimumSize(480, 270);
    previewLabel_->setFrameShape(QFrame::StyledPanel);
    root->addWidget(previewLabel_, 1);

    auto* btnRow = new QHBoxLayout();
    btnRow->setSpacing(8);

    retakeBtn_ = new QPushButton(
        QIcon::fromTheme(QStringLiteral("view-refresh-symbolic"),
                         QIcon::fromTheme(QStringLiteral("view-refresh"))),
        QStringLiteral("Retake"), this);
    connect(retakeBtn_, &QPushButton::clicked, this, &ScreenshotDialog::onRetake);

    copyBtn_ = new QPushButton(
        QIcon::fromTheme(QStringLiteral("edit-copy-symbolic"),
                         QIcon::fromTheme(QStringLiteral("edit-copy"))),
        QStringLiteral("Copy"), this);
    copyBtn_->setEnabled(false);
    connect(copyBtn_, &QPushButton::clicked, this, &ScreenshotDialog::onCopy);

    saveBtn_ = new QPushButton(
        QIcon::fromTheme(QStringLiteral("document-save-symbolic"),
                         QIcon::fromTheme(QStringLiteral("document-save"))),
        QStringLiteral("Save As..."), this);
    saveBtn_->setEnabled(false);
    connect(saveBtn_, &QPushButton::clicked, this, &ScreenshotDialog::onSave);

    auto* buttonBox = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttonBox, &QDialogButtonBox::rejected, this, &QDialog::accept);

    btnRow->addWidget(retakeBtn_);
    btnRow->addStretch();
    btnRow->addWidget(copyBtn_);
    btnRow->addWidget(saveBtn_);
    btnRow->addWidget(buttonBox);
    root->addLayout(btnRow);

    onRetake();
}

ScreenshotDialog::~ScreenshotDialog() {
    if (runner_) {
        runner_->disconnect(this);
        runner_->cancel();
        runner_->wait();
    }
}

void ScreenshotDialog::resizeEvent(QResizeEvent* event) {
    QDialog::resizeEvent(event);
    updatePreview();
}

void ScreenshotDialog::updatePreview() {
    if (screenshot_.isNull()) return;
    const QSize target = previewLabel_->size() - QSize(4, 4);
    if (target.width() <= 0 || target.height() <= 0) return;
    previewLabel_->setPixmap(
        QPixmap::fromImage(screenshot_).scaled(target, Qt::KeepAspectRatio, Qt::SmoothTransformation));
}

void ScreenshotDialog::onRetake() {
    retakeBtn_->setEnabled(false);
    copyBtn_->setEnabled(false);
    saveBtn_->setEnabled(false);
    previewLabel_->setPixmap(QPixmap());
    previewLabel_->setText(QStringLiteral("Capturing..."));

    auto imgPtr = std::make_shared<QImage>();
    auto errPtr = std::make_shared<QString>();

    disconnect(runner_, &core::TaskRunner::finished, this, nullptr);
    connect(runner_, &core::TaskRunner::finished, this, [this, imgPtr, errPtr](bool ok, const QString&) {
        retakeBtn_->setEnabled(true);
        if (!ok || imgPtr->isNull()) {
            previewLabel_->setText(errPtr->isEmpty() ? QStringLiteral("Failed to capture screenshot.") : *errPtr);
            return;
        }
        screenshot_ = *imgPtr;
        copyBtn_->setEnabled(true);
        saveBtn_->setEnabled(true);
        updatePreview();
    });

    runner_->start(QStringLiteral("Take screenshot"), [this, imgPtr, errPtr](core::TaskContext&) {
        QString err;
        *imgPtr = tasks::ConsoleToolsTasks::takeScreenshot(manager_, &err);
        if (!err.isEmpty()) {
            *errPtr = err;
            return false;
        }
        return !imgPtr->isNull();
    });
}

void ScreenshotDialog::onCopy() {
    if (screenshot_.isNull()) return;
    if (auto* cb = QApplication::clipboard()) {
        cb->setImage(screenshot_);
    }
}

void ScreenshotDialog::onSave() {
    if (screenshot_.isNull()) return;
    const QString ts = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
    const QString path = QFileDialog::getSaveFileName(
        this,
        QStringLiteral("Save Screenshot"),
        QDir::home().filePath(QStringLiteral("hakchi-screenshot-%1.png").arg(ts)),
        QStringLiteral("PNG Image (*.png);;All Files (*)"));
    if (path.isEmpty()) return;
    if (!screenshot_.save(path, "PNG")) {
        QMessageBox::warning(this, QStringLiteral("Save Failed"),
                             QStringLiteral("Could not write screenshot to %1.").arg(path));
    }
}

} // namespace hakchi::ui
