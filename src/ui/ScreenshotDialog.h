#pragma once

#include "core/HakchiManager.h"
#include "core/TaskRunner.h"

#include <QDialog>
#include <QImage>
#include <QLabel>
#include <QPushButton>

namespace hakchi::ui {

class ScreenshotDialog : public QDialog {
    Q_OBJECT

public:
    explicit ScreenshotDialog(core::HakchiManager* manager, QWidget* parent = nullptr);
    ~ScreenshotDialog() override;

protected:
    void resizeEvent(QResizeEvent* event) override;

private slots:
    void onRetake();
    void onCopy();
    void onSave();

private:
    void updatePreview();

    core::HakchiManager* manager_ = nullptr;
    core::TaskRunner* runner_ = nullptr;
    QImage screenshot_;

    QLabel* previewLabel_ = nullptr;
    QPushButton* retakeBtn_ = nullptr;
    QPushButton* copyBtn_ = nullptr;
    QPushButton* saveBtn_ = nullptr;
};

} // namespace hakchi::ui
