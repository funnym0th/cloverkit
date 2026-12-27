#include "ui/WaitingConsoleDialog.h"
#include "ui/LinuxSetupDialog.h"

#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QVBoxLayout>

namespace hakchi::ui {

bool WaitingConsoleDialog::waitForConsole(core::HakchiManager* mgr, Mode mode, QWidget* parent) {
    WaitingConsoleDialog dlg(mgr, mode, parent);
    if (dlg.isConditionMet()) {
        return true;
    }
    return dlg.exec() == QDialog::Accepted;
}

WaitingConsoleDialog::WaitingConsoleDialog(core::HakchiManager* mgr, Mode mode, QWidget* parent)
    : QDialog(parent), manager_(mgr), mode_(mode), pollTimer_(new QTimer(this)) {
    setModal(true);
    setMinimumWidth(460);

    const bool isFel = (mode_ == Mode::Fel);
    setWindowTitle(isFel ? QStringLiteral("Waiting for FEL Mode") : QStringLiteral("Waiting for Console"));

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 18, 20, 16);
    layout->setSpacing(12);

    auto* topRow = new QHBoxLayout();
    topRow->setSpacing(14);
    auto* iconLbl = new QLabel(this);
    iconLbl->setPixmap(QIcon::fromTheme(isFel ? QStringLiteral("drive-removable-media-usb")
                                              : QStringLiteral("network-connect"))
                           .pixmap(40, 40));
    iconLbl->setAlignment(Qt::AlignTop | Qt::AlignHCenter);

    auto* textCol = new QVBoxLayout();
    textCol->setSpacing(6);

    auto* titleLbl = new QLabel(
        isFel ? QStringLiteral("Put your console into FEL mode")
              : QStringLiteral("Connect your console"),
        this);
    QFont tf = titleLbl->font();
    tf.setBold(true);
    tf.setPointSize(tf.pointSize() + 1);
    titleLbl->setFont(tf);

    auto* stepsLbl = new QLabel(
        isFel
            ? QStringLiteral(
                  "1. Make sure the console is powered <b>off</b> and connected with a data-capable USB cable.<br>"
                  "2. Hold down the <b>Reset</b> button on the console.<br>"
                  "3. While holding Reset, turn the <b>Power</b> switch <b>on</b>.<br>"
                  "4. Keep holding Reset for about 4 seconds, then release (the power LED will stay off).")
            : QStringLiteral(
                  "1. Connect your console to your computer using a data-capable USB cable.<br>"
                  "2. Turn the <b>Power</b> switch <b>on</b> normally (do not hold Reset).<br>"
                  "3. Wait a few seconds for the USB network connection to come online."),
        this);
    stepsLbl->setWordWrap(true);
    stepsLbl->setTextFormat(Qt::RichText);

    textCol->addWidget(titleLbl);
    textCol->addWidget(stepsLbl);
    topRow->addWidget(iconLbl);
    topRow->addLayout(textCol, 1);
    layout->addLayout(topRow);

    auto* bar = new QProgressBar(this);
    bar->setRange(0, 0);
    bar->setFixedHeight(14);
    bar->setTextVisible(false);
    layout->addWidget(bar);

    auto* footer = new QHBoxLayout();
    auto* setupBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("configure-symbolic"),
                                                      QIcon::fromTheme(QStringLiteral("configure"))),
                                     QStringLiteral("Connection Troubleshooting"), this);
    connect(setupBtn, &QPushButton::clicked, this, [this]() {
        LinuxSetupDialog dlg(this);
        dlg.exec();
    });

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    footer->addWidget(setupBtn);
    footer->addStretch(1);
    footer->addWidget(buttons);
    layout->addLayout(footer);

    connect(manager_, &core::HakchiManager::stateChanged, this, [this]() {
        if (isConditionMet()) {
            accept();
        }
    });
    connect(pollTimer_, &QTimer::timeout, this, [this]() {
        if (isConditionMet()) {
            accept();
        }
    });
    pollTimer_->start(400);
}

bool WaitingConsoleDialog::isConditionMet() const {
    const auto state = manager_->info().state;
    switch (mode_) {
        case Mode::Fel:
            return state == core::ConnectionState::FelDetected || fel::FelDevice::deviceExists();
        case Mode::SshOnline:
            return state == core::ConnectionState::Online;
        case Mode::SshAny:
            return state == core::ConnectionState::Online || state == core::ConnectionState::RecoveryMemboot;
    }
    return false;
}

} // namespace hakchi::ui
