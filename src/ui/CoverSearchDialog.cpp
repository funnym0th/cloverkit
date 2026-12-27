#include "ui/CoverSearchDialog.h"
#include "games/CartDatabase.h"

#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QIcon>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPixmap>
#include <QRegularExpression>
#include <QUrl>
#include <QVBoxLayout>

namespace hakchi::ui {

CoverSearchDialog::CoverSearchDialog(const QString& initialTitle, bool isSnes, QWidget* parent)
    : CoverSearchDialog(
          initialTitle,
          isSnes ? QStringLiteral("Nintendo - Super Nintendo Entertainment System")
                 : QStringLiteral("Nintendo - Nintendo Entertainment System"),
          parent) {}

CoverSearchDialog::CoverSearchDialog(const QString& initialTitle,
                                     const QString& libretroSystem,
                                     QWidget* parent)
    : QDialog(parent),
      libretroSystem_(libretroSystem.isEmpty()
                          ? QStringLiteral("Nintendo - Super Nintendo Entertainment System")
                          : libretroSystem),
      isSnes_(libretroSystem_ == QStringLiteral("Nintendo - Super Nintendo Entertainment System")),
      nam_(new QNetworkAccessManager(this)) {
    setWindowTitle(QStringLiteral("Find Box Art"));
    resize(660, 480);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(16, 14, 16, 14);
    root->setSpacing(10);

    // Search row
    auto* searchRow = new QHBoxLayout();
    queryEdit_ = new QLineEdit(initialTitle, this);
    queryEdit_->setPlaceholderText(QStringLiteral("Game title..."));
    queryEdit_->setClearButtonEnabled(true);
    connect(queryEdit_, &QLineEdit::returnPressed, this, &CoverSearchDialog::startSearch);

    auto* searchBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("edit-find-symbolic"),
                                                       QIcon::fromTheme(QStringLiteral("edit-find"))),
                                      QStringLiteral("Search"), this);
    searchBtn->setAutoDefault(false);
    connect(searchBtn, &QPushButton::clicked, this, &CoverSearchDialog::startSearch);

    searchRow->addWidget(queryEdit_, 1);
    searchRow->addWidget(searchBtn);
    root->addLayout(searchRow);

    // Thumbnail grid
    resultsList_ = new QListWidget(this);
    resultsList_->setViewMode(QListView::IconMode);
    resultsList_->setResizeMode(QListView::Adjust);
    resultsList_->setIconSize(QSize(140, 126));
    resultsList_->setGridSize(QSize(164, 162));
    resultsList_->setMovement(QListView::Static);
    resultsList_->setWordWrap(true);
    connect(resultsList_, &QListWidget::itemSelectionChanged, this, [this]() {
        useBtn_->setEnabled(!resultsList_->selectedItems().isEmpty());
    });
    connect(resultsList_, &QListWidget::itemDoubleClicked, this, &CoverSearchDialog::onAcceptSelection);
    root->addWidget(resultsList_, 1);

    statusLabel_ = new QLabel(this);
    statusLabel_->setEnabled(false);
    root->addWidget(statusLabel_);

    // Footer
    auto* footer = new QHBoxLayout();
    auto* webBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("internet-web-browser-symbolic"),
                                                    QIcon::fromTheme(QStringLiteral("internet-web-browser"))),
                                   QStringLiteral("Search in Browser"), this);
    connect(webBtn, &QPushButton::clicked, this, &CoverSearchDialog::onOpenWebSearch);

    auto* buttonBox = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    useBtn_ = buttonBox->button(QDialogButtonBox::Ok);
    useBtn_->setText(QStringLiteral("Use Selected"));
    useBtn_->setDefault(false);
    useBtn_->setAutoDefault(false);
    useBtn_->setEnabled(false);
    connect(buttonBox, &QDialogButtonBox::accepted, this, &CoverSearchDialog::onAcceptSelection);
    connect(buttonBox, &QDialogButtonBox::rejected, this, &QDialog::reject);

    footer->addWidget(webBtn);
    footer->addStretch(1);
    footer->addWidget(buttonBox);
    root->addLayout(footer);

    if (!initialTitle.trimmed().isEmpty()) {
        startSearch();
    }
}

QString CoverSearchDialog::sanitizeLibretroName(QString name) {
    // Libretro Thumbnails replaces &*/:`<>?\|" with _
    static const QRegularExpression badChars(QStringLiteral(R"([&*/:`<>?\\|"])"));
    name.replace(badChars, QStringLiteral("_"));
    return name.trimmed();
}

void CoverSearchDialog::startSearch() {
    const QString query = queryEdit_->text().trimmed();
    if (query.isEmpty()) return;

    ++searchToken_;
    pendingRequests_ = 0;
    resultsList_->clear();
    images_.clear();
    useBtn_->setEnabled(false);

    // 1. Direct box art URLs from offline snescarts.xml (TheGamesDB CDN)
    if (isSnes_) {
        auto& db = games::CartDatabase::instance();
        db.ensureLoaded();
        const QStringList dbUrls = db.findCoverUrlsByName(query);
        for (int i = 0; i < dbUrls.size() && i < 4; ++i) {
            fetchUrl(QUrl(dbUrls[i]), QStringLiteral("TheGamesDB #%1").arg(i + 1));
        }
    }

    // 2. Libretro Thumbnails CDN (free, open, zero-CAPTCHA No-Intro box art)
    const QString systemPath = libretroSystem_;
    const QString clean = sanitizeLibretroName(query);

    const QStringList regions = {
        QStringLiteral("USA"),
        QStringLiteral("Europe"),
        QStringLiteral("Japan"),
        QStringLiteral("USA, Europe"),
    };

    for (const QString& region : regions) {
        const QString fileName = QStringLiteral("%1 (%2).png").arg(clean, region);
        const QString encodedSys = QString::fromLatin1(QUrl::toPercentEncoding(systemPath));
        const QString encodedFile = QString::fromLatin1(QUrl::toPercentEncoding(fileName));
        QUrl url(QStringLiteral("https://thumbnails.libretro.com/%1/Named_Boxarts/%2")
                     .arg(encodedSys, encodedFile));
        fetchUrl(url, QStringLiteral("Libretro (%1)").arg(region));
    }

    updateStatus();
}

void CoverSearchDialog::fetchUrl(const QUrl& url, const QString& label) {
    if (!url.isValid()) return;

    ++pendingRequests_;
    const int token = searchToken_;

    QNetworkRequest req(url);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("cloverkit/0.1"));

    QNetworkReply* reply = nam_->get(req);
    connect(reply, &QNetworkReply::finished, this, [this, reply, label, token]() {
        reply->deleteLater();
        if (token != searchToken_) return;

        --pendingRequests_;
        if (reply->error() == QNetworkReply::NoError) {
            QImage img;
            if (img.loadFromData(reply->readAll()) && !img.isNull()) {
                int idx = images_.size();
                images_.push_back(img);

                QPixmap thumb = QPixmap::fromImage(
                    img.scaled(140, 126, Qt::KeepAspectRatio, Qt::SmoothTransformation));
                auto* item = new QListWidgetItem(QIcon(thumb), label, resultsList_);
                item->setData(Qt::UserRole, idx);
            }
        }
        updateStatus();
    });
}

void CoverSearchDialog::updateStatus() {
    if (pendingRequests_ > 0) {
        statusLabel_->setText(QStringLiteral("Searching... (%1 found)").arg(images_.size()));
    } else if (images_.isEmpty()) {
        statusLabel_->setText(QStringLiteral("No box art found — try adjusting the title or Search in Browser."));
    } else {
        statusLabel_->setText(QStringLiteral("%1 result(s)").arg(images_.size()));
    }
}

void CoverSearchDialog::onAcceptSelection() {
    auto* item = resultsList_->currentItem();
    if (!item) return;
    int idx = item->data(Qt::UserRole).toInt();
    if (idx >= 0 && idx < images_.size()) {
        selectedImage_ = images_[idx];
        accept();
    }
}

void CoverSearchDialog::onOpenWebSearch() {
    const int dash = libretroSystem_.indexOf(QStringLiteral(" - "));
    const QString shortSys = (dash >= 0) ? libretroSystem_.mid(dash + 3) : libretroSystem_;
    const QString q = queryEdit_->text().trimmed() + QLatin1Char(' ') + shortSys + QStringLiteral(" box art");
    QUrl url(QStringLiteral("https://duckduckgo.com/?iax=images&ia=images&q=%1")
                 .arg(QString::fromLatin1(QUrl::toPercentEncoding(q))));
    QDesktopServices::openUrl(url);
}

} // namespace hakchi::ui
