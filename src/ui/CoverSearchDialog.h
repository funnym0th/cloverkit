#pragma once

#include <QDialog>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QNetworkAccessManager>
#include <QPushButton>
#include <QVector>

namespace hakchi::ui {

// Native CAPTCHA-free box art picker using snescarts.xml + Libretro Thumbnails CDN
class CoverSearchDialog : public QDialog {
    Q_OBJECT

public:
    explicit CoverSearchDialog(const QString& initialTitle,
                               bool isSnes,
                               QWidget* parent = nullptr);
    explicit CoverSearchDialog(const QString& initialTitle,
                               const QString& libretroSystem,
                               QWidget* parent = nullptr);

    QImage selectedImage() const { return selectedImage_; }

private slots:
    void startSearch();
    void onAcceptSelection();
    void onOpenWebSearch();

private:
    static QString sanitizeLibretroName(QString name);
    void fetchUrl(const QUrl& url, const QString& label);
    void updateStatus();

    QString libretroSystem_;
    bool isSnes_ = true;
    QNetworkAccessManager* nam_ = nullptr;
    QLineEdit* queryEdit_ = nullptr;
    QListWidget* resultsList_ = nullptr;
    QLabel* statusLabel_ = nullptr;
    QPushButton* useBtn_ = nullptr;

    QVector<QImage> images_;
    QImage selectedImage_;
    int pendingRequests_ = 0;
    int searchToken_ = 0;
};

} // namespace hakchi::ui
