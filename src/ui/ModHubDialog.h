#pragma once

#include <QDialog>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QTextBrowser>
#include <QVector>

namespace hakchi::ui {

struct ModHubItem {
    QString fileName;       // e.g. "km_snes9x2010.hmod"
    QString name;           // From YAML frontmatter or cleaned filename
    QString category;       // e.g. "RetroArch Cores"
    QString creator;
    QString version;
    QString emulatedSystem;
    QString downloadUrl;    // From <mod>/link or repo base
    QString readmeMarkdown;
};

class ModHubDialog : public QDialog {
    Q_OBJECT

public:
    static constexpr const char* kDefaultRepoUrl =
        "https://hakchi.net/KMFDManic/NESC-SNESC-Modifications/.repo/";

    explicit ModHubDialog(bool consoleOnline, QWidget* parent = nullptr);

    // Populated if user clicks "Download & Install"
    QString downloadedHmodToInstall() const { return downloadedHmodToInstall_; }

    // Exposed for unit testing
    static QVector<ModHubItem> parsePackTar(const std::vector<uint8_t>& tarData, const QString& repoBaseUrl);

private slots:
    void fetchRepository();
    void rebuildModList();
    void onModSelected();
    void onDownloadClicked(bool installAfter);

private:
    static void parseFrontmatter(ModHubItem& item, const QString& readmeText);

    bool consoleOnline_ = false;
    QNetworkAccessManager* nam_ = nullptr;
    QPointer<QNetworkReply> activeRepoReply_;
    QPointer<QNetworkReply> activeDownloadReply_;
    int repoFetchToken_ = 0;
    int downloadToken_ = 0;
    QVector<ModHubItem> items_;
    QString downloadedHmodToInstall_;

    QComboBox* repoCombo_ = nullptr;
    QComboBox* categoryCombo_ = nullptr;
    QLineEdit* filterEdit_ = nullptr;
    QListWidget* modsList_ = nullptr;
    QTextBrowser* readmeView_ = nullptr;
    QProgressBar* progressBar_ = nullptr;
    QLabel* statusLabel_ = nullptr;
    QPushButton* downloadBtn_ = nullptr;
    QPushButton* installBtn_ = nullptr;
};

} // namespace hakchi::ui
