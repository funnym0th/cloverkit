#pragma once

#include "core/HakchiManager.h"
#include "tasks/ControllerBridge.h"

#include <QCheckBox>
#include <QDialog>
#include <QLabel>
#include <QListWidget>
#include <QMap>
#include <QPushButton>
#include <QVector>

namespace hakchi::ui {

class ControllerBridgeDialog : public QDialog {
    Q_OBJECT

public:
    explicit ControllerBridgeDialog(core::HakchiManager* manager, QWidget* parent = nullptr);
    ~ControllerBridgeDialog() override;

protected:
    void closeEvent(QCloseEvent* event) override;

private slots:
    void onRefreshDevices();
    void onToggleBridge();
    void onBridgeStopped();

private:
    void updateUiState();

    core::HakchiManager* manager_ = nullptr;
    tasks::ControllerBridge* bridge_ = nullptr;
    QVector<tasks::RemoteInputDevice> devices_;

    QLabel* uinputWarning_ = nullptr;
    QListWidget* deviceList_ = nullptr;
    QCheckBox* pauseUiCheck_ = nullptr;
    QCheckBox* positionalFaceCheck_ = nullptr;
    QLabel* statusLabel_ = nullptr;
    QLabel* liveButtonsLabel_ = nullptr;
    QPushButton* refreshBtn_ = nullptr;
    QPushButton* toggleBtn_ = nullptr;

    QMap<int, QStringList> activeButtonsByPlayer_;
    QMap<int, qint64> eventCountsByPlayer_;
    QThread* scanThread_ = nullptr;
};

} // namespace hakchi::ui
