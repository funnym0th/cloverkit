#include "ui/ModHubDialog.h"
#include "core/HakchiAssets.h"

#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QHBoxLayout>
#include <QIcon>
#include <QMessageBox>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QSplitter>
#include <QStandardPaths>
#include <QUrl>
#include <QVBoxLayout>
#include <algorithm>
#include <cstring>

namespace hakchi::ui {

ModHubDialog::ModHubDialog(bool consoleOnline, QWidget* parent)
    : QDialog(parent),
      consoleOnline_(consoleOnline),
      nam_(new QNetworkAccessManager(this)) {
    setWindowTitle(QStringLiteral("Mod Hub"));
    resize(820, 560);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(14, 12, 14, 12);
    root->setSpacing(10);

    // Repository bar (default KMFD + saved custom repos)
    auto* repoRow = new QHBoxLayout();
    repoCombo_ = new QComboBox(this);
    repoCombo_->setEditable(true);
    repoCombo_->addItem(QString::fromLatin1(kDefaultRepoUrl));
    {
        QSettings qs;
        for (const QString& url : qs.value(QStringLiteral("modHub/customRepos")).toStringList()) {
            if (!url.trimmed().isEmpty() && repoCombo_->findText(url.trimmed()) < 0) {
                repoCombo_->addItem(url.trimmed());
            }
        }
    }
    auto* saveRepoBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("bookmark-new-symbolic"),
                                                         QIcon::fromTheme(QStringLiteral("list-add"))),
                                        QStringLiteral("Save Repo"), this);
    connect(saveRepoBtn, &QPushButton::clicked, this, [this]() {
        const QString url = repoCombo_->currentText().trimmed();
        if (url.isEmpty()) return;
        if (repoCombo_->findText(url) < 0) repoCombo_->addItem(url);
        QSettings qs;
        QStringList repos = qs.value(QStringLiteral("modHub/customRepos")).toStringList();
        if (!repos.contains(url) && url != QString::fromLatin1(kDefaultRepoUrl)) {
            repos.append(url);
            qs.setValue(QStringLiteral("modHub/customRepos"), repos);
        }
    });
    auto* reloadBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("view-refresh-symbolic"),
                                                       QIcon::fromTheme(QStringLiteral("view-refresh"))),
                                      QStringLiteral("Load Repository"), this);
    connect(reloadBtn, &QPushButton::clicked, this, &ModHubDialog::fetchRepository);
    repoRow->addWidget(repoCombo_, 1);
    repoRow->addWidget(saveRepoBtn);
    repoRow->addWidget(reloadBtn);
    root->addLayout(repoRow);

    // Filter row
    auto* filterRow = new QHBoxLayout();
    categoryCombo_ = new QComboBox(this);
    categoryCombo_->addItem(QStringLiteral("All Categories"), QString());
    connect(categoryCombo_, &QComboBox::currentIndexChanged, this, &ModHubDialog::rebuildModList);

    filterEdit_ = new QLineEdit(this);
    filterEdit_->setPlaceholderText(QStringLiteral("Filter modules..."));
    filterEdit_->setClearButtonEnabled(true);
    connect(filterEdit_, &QLineEdit::textChanged, this, &ModHubDialog::rebuildModList);

    filterRow->addWidget(categoryCombo_);
    filterRow->addWidget(filterEdit_, 1);
    root->addLayout(filterRow);

    // Master-detail splitter
    auto* splitter = new QSplitter(Qt::Horizontal, this);

    modsList_ = new QListWidget(splitter);
    modsList_->setAlternatingRowColors(true);
    connect(modsList_, &QListWidget::currentItemChanged, this, [this]() { onModSelected(); });

    readmeView_ = new QTextBrowser(splitter);
    readmeView_->setOpenExternalLinks(true);

    splitter->addWidget(modsList_);
    splitter->addWidget(readmeView_);
    splitter->setStretchFactor(0, 2);
    splitter->setStretchFactor(1, 3);
    root->addWidget(splitter, 1);

    // Progress & footer
    auto* footer = new QHBoxLayout();
    statusLabel_ = new QLabel(this);
    statusLabel_->setEnabled(false);

    progressBar_ = new QProgressBar(this);
    progressBar_->setFixedWidth(150);
    progressBar_->setFixedHeight(14);
    progressBar_->setTextVisible(false);
    progressBar_->hide();

    downloadBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("download-symbolic"),
                                                    QIcon::fromTheme(QStringLiteral("download"))),
                                   QStringLiteral("Download"), this);
    downloadBtn_->setEnabled(false);
    connect(downloadBtn_, &QPushButton::clicked, this, [this]() { onDownloadClicked(false); });

    installBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("list-add-symbolic"),
                                                   QIcon::fromTheme(QStringLiteral("download-symbolic"))),
                                  QStringLiteral("Download && Install"), this);
    installBtn_->setEnabled(false);
    connect(installBtn_, &QPushButton::clicked, this, [this]() { onDownloadClicked(true); });

    auto* buttonBox = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttonBox, &QDialogButtonBox::rejected, this, &QDialog::reject);

    footer->addWidget(statusLabel_, 1);
    footer->addWidget(progressBar_);
    footer->addWidget(downloadBtn_);
    footer->addWidget(installBtn_);
    footer->addWidget(buttonBox);
    root->addLayout(footer);

    fetchRepository();
}

void ModHubDialog::parseFrontmatter(ModHubItem& item, const QString& readmeText) {
    QString text = readmeText;
    text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));

    if (text.startsWith(QStringLiteral("---\n"))) {
        int endIdx = text.indexOf(QStringLiteral("\n---"), 4);
        if (endIdx > 4) {
            QString fm = text.mid(4, endIdx - 4);
            for (const QString& line : fm.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
                int colon = line.indexOf(QLatin1Char(':'));
                if (colon <= 0) continue;
                QString key = line.left(colon).trimmed();
                QString val = line.mid(colon + 1).trimmed();
                if (val.startsWith(QLatin1Char('"')) && val.endsWith(QLatin1Char('"')) && val.size() >= 2) {
                    val = val.mid(1, val.size() - 2);
                }
                if (key.compare(QStringLiteral("Name"), Qt::CaseInsensitive) == 0) item.name = val;
                else if (key.compare(QStringLiteral("Category"), Qt::CaseInsensitive) == 0) item.category = val;
                else if (key.compare(QStringLiteral("Creator"), Qt::CaseInsensitive) == 0) item.creator = val;
                else if (key.compare(QStringLiteral("Version"), Qt::CaseInsensitive) == 0) item.version = val;
                else if (key.compare(QStringLiteral("Emulated System"), Qt::CaseInsensitive) == 0) item.emulatedSystem = val;
            }
            item.readmeMarkdown = text.mid(endIdx + 4).trimmed();
            return;
        }
    }
    item.readmeMarkdown = text;
}

QVector<ModHubItem> ModHubDialog::parsePackTar(const std::vector<uint8_t>& tarData, const QString& repoBaseUrl) {
    QMap<QString, ModHubItem> byFile;
    static const QRegularExpression entryRe(
        QStringLiteral(R"(^(?:\./)?([^/]+)/(link|readme(?:\.(?:md|txt))?)$)"),
        QRegularExpression::CaseInsensitiveOption);

    size_t offset = 0;
    QString pendingLongName;
    while (offset + 512 <= tarData.size()) {
        const uint8_t* hdr = tarData.data() + offset;
        bool allZero = true;
        for (size_t i = 0; i < 512; ++i) {
            if (hdr[i] != 0) {
                allZero = false;
                break;
            }
        }
        if (allZero) break;

        std::string name(reinterpret_cast<const char*>(hdr), strnlen(reinterpret_cast<const char*>(hdr), 100));
        std::string prefix(reinterpret_cast<const char*>(hdr + 345), strnlen(reinterpret_cast<const char*>(hdr + 345), 155));
        QString fullName;
        if (!pendingLongName.isEmpty()) {
            fullName = std::move(pendingLongName);
            pendingLongName.clear();
        } else {
            fullName = prefix.empty()
                ? QString::fromUtf8(name.c_str())
                : QString::fromUtf8(prefix.c_str()) + QLatin1Char('/') + QString::fromUtf8(name.c_str());
        }
        const uint8_t typeFlag = hdr[156];

        std::string sizeStr(reinterpret_cast<const char*>(hdr + 124), strnlen(reinterpret_cast<const char*>(hdr + 124), 12));
        uint64_t fileSize = 0;
        for (char c : sizeStr) {
            if (c >= '0' && c <= '7') {
                fileSize = (fileSize << 3) | static_cast<uint64_t>(c - '0');
            }
        }

        offset += 512;
        if (fileSize > tarData.size() - offset) break;

        if (typeFlag == 'L') {
            size_t linkLen = static_cast<size_t>(fileSize);
            while (linkLen > 0 && tarData[offset + linkLen - 1] == 0) {
                --linkLen;
            }
            pendingLongName = QString::fromUtf8(
                reinterpret_cast<const char*>(tarData.data() + offset),
                static_cast<qsizetype>(linkLen));
        } else {
            auto m = entryRe.match(fullName);
            if (m.hasMatch()) {
                const QString modFile = m.captured(1);
                const QString subFile = m.captured(2).toLower();
                if (modFile.endsWith(QStringLiteral(".hmod"), Qt::CaseInsensitive)) {
                    auto& item = byFile[modFile];
                    if (item.fileName.isEmpty()) {
                        item.fileName = modFile;
                        item.name = modFile.chopped(5).replace(QLatin1Char('_'), QLatin1Char(' '));
                    }
                    QString content = QString::fromUtf8(
                        reinterpret_cast<const char*>(tarData.data() + offset),
                        static_cast<qsizetype>(fileSize));

                    if (subFile == QStringLiteral("link")) {
                        item.downloadUrl = content.trimmed();
                    } else {
                        parseFrontmatter(item, content);
                    }
                }
            }
        }

        const uint64_t padded = (fileSize + 511u) & ~511ull;
        if (padded > tarData.size() - offset) break;
        offset += static_cast<size_t>(padded);
    }

    QVector<ModHubItem> result;
    for (auto it = byFile.begin(); it != byFile.end(); ++it) {
        if (it->downloadUrl.isEmpty()) {
            QString base = repoBaseUrl;
            if (!base.endsWith(QLatin1Char('/'))) base += QLatin1Char('/');
            it->downloadUrl = base + QStringLiteral("../") + it->fileName;
        }
        result.push_back(*it);
    }
    std::sort(result.begin(), result.end(), [](const ModHubItem& a, const ModHubItem& b) {
        return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
    });
    return result;
}

void ModHubDialog::fetchRepository() {
    QString baseUrl = repoCombo_->currentText().trimmed();
    if (baseUrl.isEmpty()) return;
    if (!baseUrl.endsWith(QLatin1Char('/'))) baseUrl += QLatin1Char('/');
    if (!baseUrl.endsWith(QStringLiteral(".repo/"))) baseUrl += QStringLiteral(".repo/");

    const int token = ++repoFetchToken_;
    if (activeRepoReply_) {
        activeRepoReply_->abort();
        activeRepoReply_->deleteLater();
        activeRepoReply_.clear();
    }

    const QUrl packUrl(baseUrl + QStringLiteral("pack.tgz"));
    statusLabel_->setText(QStringLiteral("Loading repository index..."));
    progressBar_->setRange(0, 0);
    progressBar_->show();
    modsList_->clear();
    readmeView_->clear();
    items_.clear();
    downloadBtn_->setEnabled(false);
    installBtn_->setEnabled(false);

    QNetworkRequest req(packUrl);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("cloverkit/0.1"));

    QNetworkReply* reply = nam_->get(req);
    activeRepoReply_ = reply;
    connect(reply, &QNetworkReply::downloadProgress, this, [this, token](qint64 rec, qint64 tot) {
        if (token != repoFetchToken_) return;
        if (tot > 0) {
            progressBar_->setRange(0, 100);
            progressBar_->setValue(static_cast<int>((rec * 100) / tot));
        }
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, baseUrl, token]() {
        reply->deleteLater();
        if (token != repoFetchToken_) return;
        activeRepoReply_.clear();
        progressBar_->hide();

        if (reply->error() != QNetworkReply::NoError) {
            statusLabel_->setText(QStringLiteral("Failed to load repository: %1").arg(reply->errorString()));
            return;
        }

        try {
            QByteArray gz = reply->readAll();
            std::vector<uint8_t> gzVec(gz.begin(), gz.end());
            auto tar = core::HakchiAssets::gunzip(gzVec);
            items_ = parsePackTar(tar, baseUrl);

            QSet<QString> categories;
            for (const auto& item : items_) {
                if (!item.category.isEmpty()) categories.insert(item.category);
            }
            QStringList sortedCats = categories.values();
            sortedCats.sort(Qt::CaseInsensitive);

            categoryCombo_->blockSignals(true);
            categoryCombo_->clear();
            categoryCombo_->addItem(QStringLiteral("All Categories"), QString());
            for (const QString& c : sortedCats) {
                categoryCombo_->addItem(c, c);
            }
            categoryCombo_->blockSignals(false);

            rebuildModList();
            statusLabel_->setText(QStringLiteral("%1 module(s) available").arg(items_.size()));
        } catch (const std::exception& ex) {
            statusLabel_->setText(QStringLiteral("Failed to parse repository: %1").arg(QString::fromUtf8(ex.what())));
        }
    });
}

void ModHubDialog::rebuildModList() {
    modsList_->clear();
    const QString cat = categoryCombo_->currentData().toString();
    const QString filter = filterEdit_->text().trimmed();

    for (int i = 0; i < items_.size(); ++i) {
        const auto& item = items_[i];
        if (!cat.isEmpty() && item.category != cat) continue;
        if (!filter.isEmpty()
            && !item.name.contains(filter, Qt::CaseInsensitive)
            && !item.fileName.contains(filter, Qt::CaseInsensitive)
            && !item.emulatedSystem.contains(filter, Qt::CaseInsensitive)) {
            continue;
        }
        auto* li = new QListWidgetItem(QIcon::fromTheme(QStringLiteral("extension-symbolic")), item.name, modsList_);
        li->setData(Qt::UserRole, i);
    }

    if (modsList_->count() > 0) {
        modsList_->setCurrentRow(0);
    } else {
        onModSelected();
    }
}

void ModHubDialog::onModSelected() {
    auto* cur = modsList_->currentItem();
    if (!cur) {
        readmeView_->clear();
        downloadBtn_->setEnabled(false);
        installBtn_->setEnabled(false);
        return;
    }

    int idx = cur->data(Qt::UserRole).toInt();
    if (idx < 0 || idx >= items_.size()) return;
    const auto& item = items_[idx];

    QString md = QStringLiteral("## %1\n\n").arg(item.name);
    if (!item.category.isEmpty()) md += QStringLiteral("**Category:** %1  \n").arg(item.category);
    if (!item.creator.isEmpty()) md += QStringLiteral("**Creator:** %1  \n").arg(item.creator);
    if (!item.version.isEmpty()) md += QStringLiteral("**Version:** %1  \n").arg(item.version);
    if (!item.emulatedSystem.isEmpty()) md += QStringLiteral("**System:** %1  \n").arg(item.emulatedSystem);
    md += QStringLiteral("\n---\n\n") + item.readmeMarkdown;

    readmeView_->setMarkdown(md);
    const bool downloading = !activeDownloadReply_.isNull();
    downloadBtn_->setEnabled(!downloading);
    installBtn_->setEnabled(consoleOnline_ && !downloading);
}

void ModHubDialog::onDownloadClicked(bool installAfter) {
    if (activeDownloadReply_) return;
    auto* cur = modsList_->currentItem();
    if (!cur) return;
    int idx = cur->data(Qt::UserRole).toInt();
    if (idx < 0 || idx >= items_.size()) return;
    const auto& item = items_[idx];

    const QString modsDir =
        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/user_mods");
    QDir().mkpath(modsDir);
    const QString destPath = QDir(modsDir).filePath(item.fileName);

    const int token = ++downloadToken_;
    statusLabel_->setText(QStringLiteral("Downloading %1...").arg(item.fileName));
    progressBar_->setRange(0, 0);
    progressBar_->show();
    downloadBtn_->setEnabled(false);
    installBtn_->setEnabled(false);

    QNetworkRequest req{QUrl(item.downloadUrl)};
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("cloverkit/0.1"));

    QNetworkReply* reply = nam_->get(req);
    activeDownloadReply_ = reply;
    connect(reply, &QNetworkReply::downloadProgress, this, [this, token](qint64 rec, qint64 tot) {
        if (token != downloadToken_) return;
        if (tot > 0) {
            progressBar_->setRange(0, 100);
            progressBar_->setValue(static_cast<int>((rec * 100) / tot));
        }
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, destPath, installAfter, fileName = item.fileName, token]() {
        reply->deleteLater();
        if (token != downloadToken_) return;
        activeDownloadReply_.clear();
        progressBar_->hide();
        const bool hasSelection = (modsList_->currentItem() != nullptr);
        downloadBtn_->setEnabled(hasSelection);
        installBtn_->setEnabled(hasSelection && consoleOnline_);

        if (reply->error() != QNetworkReply::NoError) {
            statusLabel_->setText(QStringLiteral("Download failed: %1").arg(reply->errorString()));
            return;
        }

        const QByteArray payload = reply->readAll();
        QSaveFile out(destPath);
        if (!out.open(QIODevice::WriteOnly) || out.write(payload) != payload.size() || !out.commit()) {
            statusLabel_->setText(QStringLiteral("Could not write %1").arg(destPath));
            return;
        }

        statusLabel_->setText(QStringLiteral("Saved %1").arg(fileName));
        if (installAfter) {
            downloadedHmodToInstall_ = destPath;
            accept();
        }
    });
}

} // namespace hakchi::ui
