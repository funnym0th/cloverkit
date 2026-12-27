#include "ui/AboutDialog.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QFont>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QPushButton>
#include <QSysInfo>
#include <QTabWidget>
#include <QVBoxLayout>
#include <libssh/libssh.h>
#include <libusb-1.0/libusb.h>
#include <zlib.h>

namespace hakchi::ui {

namespace {

QLabel* makeRichLabel(const QString& html, QWidget* parent) {
    auto* lbl = new QLabel(html, parent);
    lbl->setWordWrap(true);
    lbl->setTextFormat(Qt::RichText);
    lbl->setTextInteractionFlags(Qt::TextBrowserInteraction);
    lbl->setOpenExternalLinks(true);
    return lbl;
}

QFrame* makeSeparator(QWidget* parent) {
    auto* line = new QFrame(parent);
    line->setFrameShape(QFrame::HLine);
    line->setFrameShadow(QFrame::Sunken);
    return line;
}

QString formatLibusbVersion() {
    const libusb_version* v = libusb_get_version();
    if (!v) return QStringLiteral("unknown");
    return QStringLiteral("%1.%2.%3").arg(v->major).arg(v->minor).arg(v->micro);
}

QString formatLibsshVersion() {
    const char* runtime = ssh_version(0);
    if (runtime && runtime[0] != '\0') {
        return QString::fromUtf8(runtime).section(QLatin1Char('/'), 0, 0);
    }
    return QStringLiteral("%1.%2.%3")
        .arg(LIBSSH_VERSION_MAJOR)
        .arg(LIBSSH_VERSION_MINOR)
        .arg(LIBSSH_VERSION_MICRO);
}

} // namespace

AboutDialog::AboutDialog(QWidget* parent) : QDialog(parent) {
    const QString version = QCoreApplication::applicationVersion().isEmpty()
                                ? QStringLiteral("0.1.0")
                                : QCoreApplication::applicationVersion();

    setWindowTitle(QStringLiteral("About CloverKit"));
    resize(500, 400);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(16, 16, 16, 14);
    root->setSpacing(12);

    // Header: icon + app title + version (mirrors KAboutApplicationDialog)
    auto* headerRow = new QHBoxLayout();
    headerRow->setSpacing(14);

    auto* iconLabel = new QLabel(this);
    const QIcon appIcon = QIcon::fromTheme(QStringLiteral("cloverkit"),
                                           QIcon(QStringLiteral(":/icons/cloverkit.svg")));
    iconLabel->setPixmap(appIcon.pixmap(48, 48));
    iconLabel->setFixedSize(48, 48);

    auto* titleCol = new QVBoxLayout();
    titleCol->setSpacing(2);
    auto* titleLabel = new QLabel(QStringLiteral("CloverKit"), this);
    QFont titleFont = titleLabel->font();
    titleFont.setPointSize(titleFont.pointSize() + 5);
    titleLabel->setFont(titleFont);

    auto* versionLabel = new QLabel(QStringLiteral("Version %1").arg(version), this);
    versionLabel->setEnabled(false);

    titleCol->addWidget(titleLabel);
    titleCol->addWidget(versionLabel);
    headerRow->addWidget(iconLabel, 0, Qt::AlignVCenter);
    headerRow->addLayout(titleCol, 1);
    root->addLayout(headerRow);

    // Tabs
    auto* tabs = new QTabWidget(this);

    // Tab 1: About
    auto* aboutTab = new QWidget(tabs);
    auto* aboutLayout = new QVBoxLayout(aboutTab);
    aboutLayout->setContentsMargins(16, 16, 16, 16);
    aboutLayout->setSpacing(12);

    auto* taglineLabel = new QLabel(
        QStringLiteral("A Linux Qt6 application to modify and manage devices from the Clover family of consoles."),
        aboutTab);
    taglineLabel->setWordWrap(true);
    aboutLayout->addWidget(taglineLabel);

    aboutLayout->addWidget(makeSeparator(aboutTab));

    auto* copyrightLabel = new QLabel(QStringLiteral("\u00A9 2026 funnym0th"), aboutTab);
    aboutLayout->addWidget(copyrightLabel);

    aboutLayout->addWidget(makeRichLabel(
        QStringLiteral("License: <a href=\"https://www.gnu.org/licenses/gpl-3.0.html\">"
                       "GNU General Public License Version 3</a>"),
        aboutTab));

    auto* disclaimerLabel = new QLabel(
        QStringLiteral("Independent project, not affiliated with or endorsed by Nintendo or Team Shinkansen. "
                       "Does not include ROMs, BIOS files, firmware dumps, or copyrighted game art."),
        aboutTab);
    disclaimerLabel->setWordWrap(true);
    disclaimerLabel->setEnabled(false);
    aboutLayout->addWidget(disclaimerLabel);
    aboutLayout->addStretch(1);

    tabs->addTab(aboutTab, QStringLiteral("About"));

    // Tab 2: Components
    auto* compTab = new QWidget(tabs);
    auto* compLayout = new QVBoxLayout(compTab);
    compLayout->setContentsMargins(16, 16, 16, 16);
    compLayout->setSpacing(10);

    const QString qtText = QStringLiteral("Using %1 and built against %2")
                               .arg(QString::fromLatin1(qVersion()), QStringLiteral(QT_VERSION_STR));
    const QString libsshVer = formatLibsshVersion();
    const QString libusbVer = formatLibusbVersion();
    const QString zlibVer = QString::fromLatin1(zlibVersion());
    const QString platformText = QStringLiteral("%1 (%2)")
                                     .arg(QSysInfo::prettyProductName(), QGuiApplication::platformName());

    auto addComponent = [compTab, compLayout](const QString& title, const QString& detail) {
        auto* row = new QVBoxLayout();
        row->setSpacing(1);
        auto* t = new QLabel(QStringLiteral("<b>%1</b>").arg(title), compTab);
        auto* d = new QLabel(detail, compTab);
        d->setTextFormat(Qt::PlainText);
        d->setWordWrap(true);
        d->setEnabled(false);
        row->addWidget(t);
        row->addWidget(d);
        compLayout->addLayout(row);
    };

    addComponent(QStringLiteral("Qt"), qtText);
    addComponent(QStringLiteral("libssh"), libsshVer);
    addComponent(QStringLiteral("libusb-1.0"), libusbVer);
    addComponent(QStringLiteral("zlib"), zlibVer);
    compLayout->addWidget(makeSeparator(compTab));
    addComponent(QStringLiteral("Platform"), platformText);

    const QString clipboardSummary =
        QStringLiteral("CloverKit %1\nQt: %2\nlibssh: %3\nlibusb-1.0: %4\nzlib: %5\nPlatform: %6")
            .arg(version, qtText, libsshVer, libusbVer, zlibVer, platformText);

    auto* copyBtn = new QPushButton(
        QIcon::fromTheme(QStringLiteral("edit-copy-symbolic"),
                         QIcon::fromTheme(QStringLiteral("edit-copy"))),
        QStringLiteral("Copy to Clipboard"), compTab);
    copyBtn->setAutoDefault(false);
    copyBtn->setDefault(false);
    connect(copyBtn, &QPushButton::clicked, this, [clipboardSummary]() {
        if (QClipboard* cb = QGuiApplication::clipboard()) {
            cb->setText(clipboardSummary);
        }
    });

    auto* copyRow = new QHBoxLayout();
    copyRow->addWidget(copyBtn);
    copyRow->addStretch(1);
    compLayout->addSpacing(4);
    compLayout->addLayout(copyRow);
    compLayout->addStretch(1);

    tabs->addTab(compTab, QStringLiteral("Components"));

    // Tab 3: Authors
    auto* authorsTab = new QWidget(tabs);
    auto* authorsLayout = new QVBoxLayout(authorsTab);
    authorsLayout->setContentsMargins(16, 16, 16, 16);
    authorsLayout->setSpacing(10);

    authorsLayout->addWidget(makeRichLabel(
        QStringLiteral("<b>funnym0th</b><br>"
                       "Creator &amp; Maintainer<br>"
                       "<a href=\"https://github.com/funnym0th\">github.com/funnym0th</a>"),
        authorsTab));
    authorsLayout->addStretch(1);

    tabs->addTab(authorsTab, QStringLiteral("Authors"));

    // Tab 4: Thanks To
    auto* thanksTab = new QWidget(tabs);
    auto* thanksLayout = new QVBoxLayout(thanksTab);
    thanksLayout->setContentsMargins(16, 16, 16, 16);
    thanksLayout->setSpacing(10);

    thanksLayout->addWidget(makeRichLabel(
        QStringLiteral("<b>Hakchi2 &amp; Hakchi2-CE</b><br>"
                       "Alexey &ldquo;Cluster&rdquo; Avdyukhin, madmonkey, DanTheMan827, "
                       "Princess Daphie, Skogaby, Team Shinkansen, and contributors (GPL-3.0)<br>"
                       "<a href=\"https://github.com/TeamShinkansen/Hakchi2-CE\">"
                       "github.com/TeamShinkansen/Hakchi2-CE</a>"),
        thanksTab));
    thanksLayout->addWidget(makeSeparator(thanksTab));
    thanksLayout->addWidget(makeRichLabel(
        QStringLiteral("<b>kexec-tools</b> (GPL-2.0)<br>"
                       "Static ARM binary for RAM recovery memboot."),
        thanksTab));
    thanksLayout->addWidget(makeRichLabel(
        QStringLiteral("<b>KDE Breeze Icons</b> (LGPL-3.0+)<br>"
                       "Desktop iconography."),
        thanksTab));
    thanksLayout->addStretch(1);

    tabs->addTab(thanksTab, QStringLiteral("Thanks To"));

    root->addWidget(tabs, 1);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    root->addWidget(buttons);
}

} // namespace hakchi::ui
