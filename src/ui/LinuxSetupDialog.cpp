#include "ui/LinuxSetupDialog.h"

#include "LinuxRules.h"
#include <QApplication>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QFile>
#include <QFrame>
#include <QHBoxLayout>
#include <QIcon>
#include <QMessageBox>
#include <QProcess>

#include <QVBoxLayout>

namespace hakchi::ui {

namespace {
QFrame* makeHLine(QWidget* parent) {
    auto* line = new QFrame(parent);
    line->setFrameShape(QFrame::HLine);
    line->setFrameShadow(QFrame::Sunken);
    return line;
}

QLabel* makeBoldLabel(const QString& text, QWidget* parent) {
    auto* lbl = new QLabel(text, parent);
    QFont f = lbl->font();
    f.setBold(true);
    lbl->setFont(f);
    return lbl;
}
} // namespace

LinuxSetupDialog::LinuxSetupDialog(QWidget* parent)
    : QDialog(parent) {
    setWindowTitle(QStringLiteral("Connection Troubleshooting"));
    setMinimumWidth(520);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 18, 20, 16);
    layout->setSpacing(14);

    // Row 1: USB udev rule
    auto* udevRow = new QHBoxLayout();
    udevRow->setSpacing(12);
    udevIcon_ = new QLabel(this);
    udevIcon_->setFixedSize(28, 28);
    udevIcon_->setAlignment(Qt::AlignTop | Qt::AlignHCenter);

    auto* udevText = new QVBoxLayout();
    udevText->setSpacing(2);
    udevTitle_ = makeBoldLabel(QStringLiteral("USB Device Permissions"), this);
    udevDetail_ = new QLabel(this);
    udevDetail_->setWordWrap(true);
    udevDetail_->setEnabled(false);
    udevText->addWidget(udevTitle_);
    udevText->addWidget(udevDetail_);

    udevActionBtn_ = new QPushButton(this);
    udevActionBtn_->setObjectName("installPermissions");
    connect(udevActionBtn_, &QPushButton::clicked, this, &LinuxSetupDialog::onInstallUdevRule);

    udevRow->addWidget(udevIcon_);
    udevRow->addLayout(udevText, 1);
    udevRow->addWidget(udevActionBtn_, 0, Qt::AlignVCenter);
    layout->addLayout(udevRow);

    layout->addWidget(makeHLine(this));

    auto* rulesRow = new QHBoxLayout();
    rulesStatus_ = new QLabel(this);
    rulesStatus_->setWordWrap(true);
    rulesButton_ = new QPushButton(this);
    rulesButton_->setObjectName("networkRules");
    connect(rulesButton_, &QPushButton::clicked, this, &LinuxSetupDialog::changeNetworkRules);
    rulesRow->addWidget(rulesStatus_, 1);
    rulesRow->addWidget(rulesButton_);
    layout->addLayout(rulesRow);
    layout->addWidget(makeHLine(this));

    // NetworkManager Link-Local USB Ethernet
    auto* netRow = new QHBoxLayout();
    netRow->setSpacing(12);
    netIcon_ = new QLabel(this);
    netIcon_->setFixedSize(28, 28);
    netIcon_->setAlignment(Qt::AlignTop | Qt::AlignHCenter);

    auto* netText = new QVBoxLayout();
    netText->setSpacing(2);
    netTitle_ = makeBoldLabel(QStringLiteral("USB Network (Link-Local)"), this);
    netDetail_ = new QLabel(this);
    netDetail_->setWordWrap(true);
    netDetail_->setEnabled(false);
    netText->addWidget(netTitle_);
    netText->addWidget(netDetail_);

    netActionBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("configure-symbolic"),
                                                     QIcon::fromTheme(QStringLiteral("configure"))),
                                    QStringLiteral("Configure"), this);
    connect(netActionBtn_, &QPushButton::clicked, this, &LinuxSetupDialog::onConfigureLinkLocal);

    netRow->addWidget(netIcon_);
    netRow->addLayout(netText, 1);
    netRow->addWidget(netActionBtn_, 0, Qt::AlignVCenter);
    layout->addLayout(netRow);

    layout->addSpacing(6);

    // Footer: Refresh + Close
    auto* footer = new QHBoxLayout();
    auto* refreshBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("view-refresh-symbolic"),
                                                        QIcon::fromTheme(QStringLiteral("view-refresh"))),
                                       QStringLiteral("Refresh"), this);
    connect(refreshBtn, &QPushButton::clicked, this, &LinuxSetupDialog::refreshStatus);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    footer->addWidget(refreshBtn);
    footer->addStretch(1);
    footer->addWidget(buttons);
    layout->addLayout(footer);

    connect(&network::ConsoleNetwork::instance(), &network::ConsoleNetwork::changed,
            this, &LinuxSetupDialog::refreshStatus);
    refreshStatus();
}

void LinuxSetupDialog::refreshStatus() {
    // 1. Check udev rule (manual /etc install or distro package /usr/lib|/lib)
    const bool hasUdev = QFile::exists(QStringLiteral("/etc/udev/rules.d/99-hakchi.rules"))
                      || QFile::exists(QStringLiteral("/usr/lib/udev/rules.d/99-hakchi.rules"))
                      || QFile::exists(QStringLiteral("/lib/udev/rules.d/99-hakchi.rules"));
    if (hasUdev) {
        udevIcon_->setPixmap(QIcon::fromTheme(QStringLiteral("dialog-ok-apply")).pixmap(24, 24));
        udevTitle_->setText(QStringLiteral("USB udev rule installed"));
        udevDetail_->hide();
        udevActionBtn_->setIcon(QIcon::fromTheme(QStringLiteral("view-refresh-symbolic"),
                                                 QIcon::fromTheme(QStringLiteral("view-refresh"))));
        udevActionBtn_->setText(QStringLiteral("Reinstall"));
    } else {
        udevIcon_->setPixmap(QIcon::fromTheme(QStringLiteral("dialog-warning")).pixmap(24, 24));
        udevTitle_->setText(QStringLiteral("USB udev rule missing"));
        udevDetail_->setText(QStringLiteral("Required for FEL mode without root."));
        udevDetail_->show();
        udevActionBtn_->setIcon(QIcon::fromTheme(QStringLiteral("object-locked-symbolic"),
                                                 QIcon::fromTheme(QStringLiteral("dialog-password"))));
        udevActionBtn_->setText(QStringLiteral("Install Rule"));
    }

    const auto local = networkRuleState("/etc");
    const auto vendor = networkRuleState("/usr/lib");
    removeRules_ = local != RuleState::Missing;
    const bool packaged = vendor != RuleState::Missing;
    udevActionBtn_->setEnabled(!setupRunning_);
    rulesButton_->setEnabled(!setupRunning_);
    rulesButton_->setVisible(removeRules_ || !packaged);
    rulesButton_->setText(removeRules_ ? "Remove Network Rules" : "Install Network Rules");
    if (removeRules_ || packaged) {
        const QString prefix = removeRules_ ? "/etc" : "/usr/lib";
        if ((removeRules_ ? local : vendor) != RuleState::Installed)
            rulesStatus_->setText("Incomplete or modified console network rules in " + prefix +
                                  ". Check both files before reconnecting.");
        else if (removeRules_)
            rulesStatus_->setText("Local console network rules installed. Removal leaves package files intact.");
        else
            rulesStatus_->setText("Console network rules installed by the system package.");
    } else {
        rulesStatus_->setText("Prevent generic wired connections on Hakchi consoles. Install once, then reconnect the console.");
    }

    const auto current = network::detect();
    pendingLink_ = current.link;
    if (current.multiple) {
        netIcon_->setPixmap(QIcon::fromTheme("dialog-warning").pixmap(24, 24));
        netTitle_->setText("Multiple consoles detected");
        netDetail_->setText("Connect one console and click Refresh.");
        netDetail_->show();
        netActionBtn_->setEnabled(false);
    } else if (current.active) {
        netIcon_->setPixmap(QIcon::fromTheme(QStringLiteral("dialog-ok-apply")).pixmap(24, 24));
        netTitle_->setText(QStringLiteral("USB link-local network active"));
        netDetail_->hide();
        netActionBtn_->setEnabled(false);
    } else if (network::ConsoleNetwork::instance().busy()) {
        netIcon_->setPixmap(QIcon::fromTheme("network-wired").pixmap(24, 24));
        netTitle_->setText("Configuring console USB network…");
        netDetail_->hide();
        netActionBtn_->setEnabled(false);
    } else if (pendingLink_.index > 0) {
        netIcon_->setPixmap(QIcon::fromTheme(QStringLiteral("dialog-warning")).pixmap(24, 24));
        netTitle_->setText(QStringLiteral("Console needs link-local IPv4"));
        netDetail_->setText(QStringLiteral("Configure %1 until the console disconnects. Saved profiles stay unchanged.").arg(pendingLink_.name));
        netDetail_->show();
        netActionBtn_->setEnabled(!setupRunning_);
    } else {
        netIcon_->setPixmap(QIcon::fromTheme(QStringLiteral("dialog-information")).pixmap(24, 24));
        netTitle_->setText(QStringLiteral("No console USB network detected"));
        netDetail_->setText(QStringLiteral("Power on the console via USB, then click Refresh."));
        netDetail_->show();
        netActionBtn_->setEnabled(false);
    }
}

LinuxSetupDialog::RuleState LinuxSetupDialog::networkRuleState(const QString& prefix) {
    const QFileInfo config(prefix + "/NetworkManager/conf.d/90-cloverkit.conf");
    const QFileInfo rule(prefix + "/udev/rules.d/70-cloverkit-console-net.rules");
    // The installer refuses symlinks, including dangling ones.
    if (config.isSymLink() || rule.isSymLink()) return RuleState::Incomplete;
    if (!config.exists() && !rule.exists()) return RuleState::Missing;
    const auto matches = [](const QFileInfo& info, const QByteArray& expected) {
        QFile f(info.filePath());
        return info.isFile() && f.open(QIODevice::ReadOnly) && f.read(expected.size() + 1) == expected;
    };
    return matches(config, rules::config) && matches(rule, rules::rename)
        ? RuleState::Installed : RuleState::Incomplete;
}

void LinuxSetupDialog::runSetup(const QString& script, const QString& action) {
    if (setupRunning_) return;
    setupRunning_ = true;
    refreshStatus();

    // Closing the dialog must not kill a privileged install halfway through.
    auto* proc = new QProcess(qApp);
    connect(proc, &QProcess::finished, proc, &QObject::deleteLater);
    connect(proc, &QProcess::errorOccurred, proc, [proc](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) proc->deleteLater();
    });
    const auto complete = [this, proc](int code, QProcess::ExitStatus status) {
        setupRunning_ = false;
        refreshStatus();
        if (status == QProcess::NormalExit && code == 126) return; // authentication cancelled
        const bool ok = status == QProcess::NormalExit && code == 0;
        QString message = status == QProcess::NormalExit
            ? QString::fromUtf8(proc->readAllStandardError()).trimmed() : proc->errorString();
        if (ok) message = "Reconnect the console to apply the changes.";
        else if (message.isEmpty()) message = "Could not apply USB rules.";
        auto* result = new QMessageBox(ok ? QMessageBox::Information : QMessageBox::Warning,
                                      ok ? "Setup Complete" : "Setup Failed", message, QMessageBox::Ok, this);
        result->setTextFormat(Qt::PlainText);
        result->setAttribute(Qt::WA_DeleteOnClose);
        result->open();
    };
    connect(proc, &QProcess::finished, this, complete);
    connect(proc, &QProcess::errorOccurred, this, [complete](QProcess::ProcessError error) {
        // Crashes also emit finished. Failed starts do not.
        if (error == QProcess::FailedToStart) complete(-1, QProcess::CrashExit);
    });
    proc->start("pkexec", {"/bin/sh", "-c", script, "cloverkit", action});
}

void LinuxSetupDialog::onInstallUdevRule() {
    runSetup(QStringLiteral("set -e\ninstall -d /etc/udev/rules.d\n"
                            "install -m 644 /dev/stdin /etc/udev/rules.d/99-hakchi.rules <<'RULES'\n")
             + QString::fromUtf8(rules::permissions) + "RULES\nudevadm control --reload-rules", "install");
}

void LinuxSetupDialog::changeNetworkRules() {
    runSetup(QString::fromUtf8(rules::networkSetup), removeRules_ ? "remove" : "install");
}

void LinuxSetupDialog::onConfigureLinkLocal() {
    if (netActionBtn_->isEnabled()) network::ConsoleNetwork::instance().retry(pendingLink_);
}

} // namespace hakchi::ui
