#include "ui/ControllerBridgeDialog.h"

#include <QCloseEvent>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QMessageBox>
#include <QPointer>
#include <QThread>
#include <QVBoxLayout>

namespace hakchi::ui {

ControllerBridgeDialog::ControllerBridgeDialog(core::HakchiManager* manager, QWidget* parent)
    : QDialog(parent),
      manager_(manager),
      bridge_(new tasks::ControllerBridge(this)) {
    setWindowTitle(QStringLiteral("Controller Bridge"));
    resize(480, 380);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(14, 14, 14, 14);
    root->setSpacing(10);

    uinputWarning_ = new QLabel(this);
    uinputWarning_->setWordWrap(true);
    uinputWarning_->setVisible(false);
    QString uerr;
    if (!tasks::ControllerBridge::isUinputAvailable(&uerr)) {
        uinputWarning_->setText(uerr);
        QPalette pal = uinputWarning_->palette();
        pal.setColor(QPalette::WindowText, QColor(QStringLiteral("#da4453")));
        uinputWarning_->setPalette(pal);
        uinputWarning_->setVisible(true);
    }
    root->addWidget(uinputWarning_);

    auto* topRow = new QHBoxLayout();
    auto* listLbl = new QLabel(QStringLiteral("Console controllers:"), this);
    refreshBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("view-refresh-symbolic"),
                                                   QIcon::fromTheme(QStringLiteral("view-refresh"))),
                                  QStringLiteral("Refresh"), this);
    connect(refreshBtn_, &QPushButton::clicked, this, &ControllerBridgeDialog::onRefreshDevices);
    topRow->addWidget(listLbl, 1);
    topRow->addWidget(refreshBtn_);
    root->addLayout(topRow);

    deviceList_ = new QListWidget(this);
    deviceList_->setAlternatingRowColors(true);
    root->addWidget(deviceList_, 1);

    pauseUiCheck_ = new QCheckBox(QStringLiteral("Pause console UI while active"), this);
    pauseUiCheck_->setChecked(true);
    root->addWidget(pauseUiCheck_);

    positionalFaceCheck_ = new QCheckBox(QStringLiteral("Swap A and B to match physical button positions"), this);
    positionalFaceCheck_->setChecked(true);
    root->addWidget(positionalFaceCheck_);

    statusLabel_ = new QLabel(QStringLiteral("Stopped"), this);
    QFont sf = statusLabel_->font();
    sf.setBold(true);
    statusLabel_->setFont(sf);
    root->addWidget(statusLabel_);

    liveButtonsLabel_ = new QLabel(this);
    liveButtonsLabel_->setEnabled(false);
    liveButtonsLabel_->setWordWrap(true);
    root->addWidget(liveButtonsLabel_);

    auto* footer = new QHBoxLayout();
    toggleBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("media-playback-start-symbolic"),
                                                  QIcon::fromTheme(QStringLiteral("input-gamepad-symbolic"))),
                                 QStringLiteral("Start Bridge"), this);
    connect(toggleBtn_, &QPushButton::clicked, this, &ControllerBridgeDialog::onToggleBridge);

    auto* buttonBox = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttonBox, &QDialogButtonBox::rejected, this, &QDialog::accept);

    footer->addWidget(toggleBtn_);
    footer->addStretch();
    footer->addWidget(buttonBox);
    root->addLayout(footer);

    connect(bridge_, &tasks::ControllerBridge::statusChanged, this, [this](const QString& s) {
        statusLabel_->setText(s);
    });
    connect(bridge_, &tasks::ControllerBridge::errorOccurred, this, [this](const QString& err) {
        statusLabel_->setText(err);
    });
    connect(bridge_, &tasks::ControllerBridge::buttonStateChanged, this, [this](int player, const QStringList& btns) {
        activeButtonsByPlayer_[player] = btns;
        QStringList lines;
        for (auto it = activeButtonsByPlayer_.constBegin(); it != activeButtonsByPlayer_.constEnd(); ++it) {
            const qint64 cnt = eventCountsByPlayer_.value(it.key(), 0);
            const QString pressed = it.value().isEmpty() ? QStringLiteral("—") : it.value().join(QStringLiteral(" + "));
            lines.append(QStringLiteral("P%1: %2 (%3 events)").arg(it.key()).arg(pressed).arg(cnt));
        }
        liveButtonsLabel_->setText(lines.join(QStringLiteral("\n")));
    });
    connect(bridge_, &tasks::ControllerBridge::eventCountChanged, this, [this](int player, qint64 cnt) {
        eventCountsByPlayer_[player] = cnt;
    });
    connect(bridge_, &tasks::ControllerBridge::stopped, this, &ControllerBridgeDialog::onBridgeStopped);

    onRefreshDevices();
}

ControllerBridgeDialog::~ControllerBridgeDialog() {
    if (scanThread_) {
        scanThread_->wait();
        delete scanThread_;
        scanThread_ = nullptr;
    }
    bridge_->stop();
}

void ControllerBridgeDialog::closeEvent(QCloseEvent* event) {
    bridge_->stop();
    QDialog::closeEvent(event);
}

void ControllerBridgeDialog::onRefreshDevices() {
    if (bridge_->isRunning() || (scanThread_ && scanThread_->isRunning())) return;
    if (scanThread_) {
        scanThread_->wait();
        delete scanThread_;
        scanThread_ = nullptr;
    }
    deviceList_->clear();
    refreshBtn_->setEnabled(false);
    toggleBtn_->setEnabled(false);
    statusLabel_->setText(QStringLiteral("Scanning console input devices..."));

    auto* mgr = manager_;
    QPointer<ControllerBridgeDialog> self(this);
    scanThread_ = QThread::create([self, mgr]() {
        QString err;
        const auto devs = tasks::ControllerBridge::listRemoteDevices(mgr, &err);
        if (!self) return;
        QMetaObject::invokeMethod(self, [self, devs, err]() {
            if (!self) return;
            self->devices_ = devs;
            self->deviceList_->clear();
            for (const auto& d : devs) {
                auto* item = new QListWidgetItem(
                    QStringLiteral("Player %1 — %2 (%3)").arg(d.player).arg(d.name, d.path),
                    self->deviceList_);
                item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
                item->setData(Qt::UserRole, d.path);
                // Auto-check up to 2 detected clovercon/Nintendo controllers
                const QString lower = d.name.toLower();
                const bool isPad = lower.contains(QStringLiteral("clovercon"))
                                   || lower.contains(QStringLiteral("nintendo"))
                                   || lower.contains(QStringLiteral("gamepad"));
                item->setCheckState((isPad && d.player <= 2) ? Qt::Checked : Qt::Unchecked);
            }
            self->statusLabel_->setText(
                err.isEmpty()
                    ? QStringLiteral("Found %1 input device%2").arg(devs.size()).arg(devs.size() == 1 ? QString() : QStringLiteral("s"))
                    : err);
            self->refreshBtn_->setEnabled(true);
            self->toggleBtn_->setEnabled(!devs.isEmpty());
        }, Qt::QueuedConnection);
    });
    scanThread_->start();
}

void ControllerBridgeDialog::onToggleBridge() {
    if (bridge_->isRunning()) {
        bridge_->stop();
        updateUiState();
        return;
    }

    QVector<tasks::RemoteInputDevice> selected;
    int slot = 1;
    for (int i = 0; i < deviceList_->count(); ++i) {
        const auto* item = deviceList_->item(i);
        if (item->checkState() != Qt::Checked) continue;
        const QString path = item->data(Qt::UserRole).toString();
        for (const auto& d : devices_) {
            if (d.path == path) {
                tasks::RemoteInputDevice copy = d;
                copy.player = slot++;
                selected.push_back(std::move(copy));
                break;
            }
        }
    }

    if (selected.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("Controller Bridge"),
                                 QStringLiteral("Check at least one controller to forward."));
        return;
    }

    activeButtonsByPlayer_.clear();
    eventCountsByPlayer_.clear();
    liveButtonsLabel_->clear();

    if (!manager_ || !manager_->shell() || !manager_->shell()->isOnline()) {
        QMessageBox::warning(this, QStringLiteral("Controller Bridge"),
                             QStringLiteral("Console is not connected."));
        return;
    }

    QString err;
    const QString host = manager_->shell()->ipAddress();
    const uint16_t port = manager_->shell()->port();
    if (!bridge_->start(host, port, selected, pauseUiCheck_->isChecked(), positionalFaceCheck_->isChecked(), manager_, &err)) {
        QMessageBox::warning(this, QStringLiteral("Controller Bridge"), err);
        return;
    }
    updateUiState();
}

void ControllerBridgeDialog::onBridgeStopped() {
    updateUiState();
}

void ControllerBridgeDialog::updateUiState() {
    const bool running = bridge_->isRunning();
    deviceList_->setEnabled(!running);
    refreshBtn_->setEnabled(!running);
    pauseUiCheck_->setEnabled(!running);
    positionalFaceCheck_->setEnabled(!running);
    toggleBtn_->setText(running ? QStringLiteral("Stop Bridge") : QStringLiteral("Start Bridge"));
    toggleBtn_->setIcon(QIcon::fromTheme(
        running ? QStringLiteral("media-playback-stop-symbolic") : QStringLiteral("media-playback-start-symbolic")));
}

} // namespace hakchi::ui
