#pragma once

#include <QDialog>
#include <QLineEdit>
#include <QListWidget>
#include <QString>
#include <QStringList>

namespace hakchi::ui {

class GameGenieDialog : public QDialog {
    Q_OBJECT

public:
    explicit GameGenieDialog(const QString& gameName,
                             const QString& gameCode,
                             const QString& gameDir,
                             QWidget* parent = nullptr);

private slots:
    void onAddCode();
    void onRemoveSelected();
    void onApplyAndClose();

private:
    QString gameDir_;
    QLineEdit* codeInput_ = nullptr;
    QListWidget* codesList_ = nullptr;
};

} // namespace hakchi::ui
