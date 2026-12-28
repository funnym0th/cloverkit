#include "ui/LinuxSetupDialog.h"
#include "core/ConsoleTypes.h"

#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFrame>
#include <QHBoxLayout>
#include <QIcon>
#include <QMessageBox>
#include <QNetworkInterface>
#include <QProcess>
#include <QStandardPaths>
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
    connect(udevActionBtn_, &QPushButton::clicked, this, &LinuxSetupDialog::onInstallUdevRule);

    udevRow->addWidget(udevIcon_);
    udevRow->addLayout(udevText, 1);
    udevRow->addWidget(udevActionBtn_, 0, Qt::AlignVCenter);
    layout->addLayout(udevRow);

    layout->addWidget(makeHLine(this));

    // Row 2: NetworkManager Link-Local USB Ethernet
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

    refreshStatus();
}

QString LinuxSetupDialog::findRulesSourcePath() const {
    QStringList candidates;
    const QString appDir = QCoreApplication::applicationDirPath();
    if (!appDir.isEmpty()) {
        candidates << QDir(appDir).filePath(QStringLiteral("udev/99-hakchi.rules"))
                   << QDir(appDir).filePath(QStringLiteral("../udev/99-hakchi.rules"))
                   << QDir(appDir).filePath(QStringLiteral("../share/cloverkit/udev/99-hakchi.rules"));
    }
    for (const QString& dataDir : QStandardPaths::standardLocations(QStandardPaths::GenericDataLocation)) {
        candidates << QDir(dataDir).filePath(QStringLiteral("cloverkit/udev/99-hakchi.rules"))
                   << QDir(dataDir).filePath(QStringLiteral("cloverkit/99-hakchi.rules"));
    }
    for (const QString& p : candidates) {
        if (QFile::exists(p)) return QDir::cleanPath(p);
    }
    return {};
}

bool LinuxSetupDialog::hasActiveLinkLocalInterface() const {
    for (const auto& iface : QNetworkInterface::allInterfaces()) {
        if (!(iface.flags() & QNetworkInterface::IsUp) || (iface.flags() & QNetworkInterface::IsLoopBack)) {
            continue;
        }
        for (const auto& entry : iface.addressEntries()) {
            if (entry.ip().protocol() == QAbstractSocket::IPv4Protocol
                && entry.ip().toString().startsWith(QStringLiteral("169.254."))) {
                return true;
            }
        }
    }
    return false;
}

QString LinuxSetupDialog::detectUnconfiguredUsbConnection(QString* outDevice) const {
    QProcess proc;
    proc.start(QStringLiteral("nmcli"), {QStringLiteral("-t"), QStringLiteral("-f"),
                                         QStringLiteral("DEVICE,TYPE,STATE,CONNECTION"),
                                         QStringLiteral("device"), QStringLiteral("status")});
    if (!proc.waitForFinished(2000) || proc.exitCode() != 0) {
        return {};
    }

    const QString output = QString::fromUtf8(proc.readAllStandardOutput());
    for (const QString& line : output.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        const QStringList parts = core::splitNmcliFields(line);
        if (parts.size() < 4) continue;
        const QString& dev = parts[0];
        const QString& type = parts[1];
        const QString& state = parts[2];
        const QString& conn = parts[3];

        // USB RNDIS gadgets on Linux typically appear as enp*u* or usb* with ethernet type
        const bool isUsbNic = dev.contains(QStringLiteral("u")) || dev.startsWith(QStringLiteral("usb"));
        if (type == QStringLiteral("ethernet") && isUsbNic && !conn.isEmpty() && conn != QStringLiteral("--")
            && state.contains(QStringLiteral("connecting"), Qt::CaseInsensitive)) {
            if (outDevice) *outDevice = dev;
            return conn;
        }
    }
    return {};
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

    // 2. Check USB link-local networking
    QString usbDev;
    pendingNmConnection_ = detectUnconfiguredUsbConnection(&usbDev);

    if (hasActiveLinkLocalInterface()) {
        netIcon_->setPixmap(QIcon::fromTheme(QStringLiteral("dialog-ok-apply")).pixmap(24, 24));
        netTitle_->setText(QStringLiteral("USB link-local network active"));
        netDetail_->hide();
        netActionBtn_->setEnabled(false);
    } else if (!pendingNmConnection_.isEmpty()) {
        netIcon_->setPixmap(QIcon::fromTheme(QStringLiteral("dialog-warning")).pixmap(24, 24));
        netTitle_->setText(QStringLiteral("USB network waiting for DHCP"));
        netDetail_->setText(QStringLiteral("\"%1\" on %2 needs Link-Local IPv4.").arg(pendingNmConnection_, usbDev));
        netDetail_->show();
        netActionBtn_->setEnabled(true);
    } else {
        netIcon_->setPixmap(QIcon::fromTheme(QStringLiteral("dialog-information")).pixmap(24, 24));
        netTitle_->setText(QStringLiteral("No console USB network detected"));
        netDetail_->setText(QStringLiteral("Power on the console via USB, then click Refresh."));
        netDetail_->show();
        netActionBtn_->setEnabled(false);
    }
}

void LinuxSetupDialog::onInstallUdevRule() {
    const QString src = findRulesSourcePath();
    if (src.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Rules File Not Found"),
                             QStringLiteral("Could not locate 99-hakchi.rules in the installation directory."));
        return;
    }

    QProcess proc;
    const QString script = QStringLiteral(
        "install -m 644 \"$1\" /etc/udev/rules.d/99-hakchi.rules && "
        "udevadm control --reload-rules && udevadm trigger");
    proc.start(QStringLiteral("pkexec"),
               {QStringLiteral("sh"), QStringLiteral("-c"), script, QStringLiteral("sh"), src});
    proc.waitForFinished(-1);

    if (proc.exitCode() != 0) {
        const QString err = QString::fromUtf8(proc.readAllStandardError()).trimmed();
        if (!err.isEmpty() && !err.contains(QStringLiteral("dismissed"), Qt::CaseInsensitive)) {
            QMessageBox::warning(this, QStringLiteral("Installation Failed"), err);
        }
    }
    refreshStatus();
}

void LinuxSetupDialog::onConfigureLinkLocal() {
    if (pendingNmConnection_.isEmpty()) return;

    QProcess modProc;
    modProc.start(QStringLiteral("nmcli"), {QStringLiteral("connection"), QStringLiteral("modify"),
                                            pendingNmConnection_, QStringLiteral("ipv4.method"),
                                            QStringLiteral("link-local")});
    modProc.waitForFinished(5000);
    if (modProc.exitCode() != 0) {
        QMessageBox::warning(this, QStringLiteral("Network Configuration Failed"),
                             QString::fromUtf8(modProc.readAllStandardError()).trimmed());
        return;
    }

    QProcess upProc;
    upProc.start(QStringLiteral("nmcli"), {QStringLiteral("connection"), QStringLiteral("up"), pendingNmConnection_});
    upProc.waitForFinished(5000);
    refreshStatus();
}

} // namespace hakchi::ui
