#pragma once

#include <QDialog>
#include <QLabel>
#include <QPushButton>
#include <QString>

namespace hakchi::ui {

class LinuxSetupDialog : public QDialog {
    Q_OBJECT

public:
    explicit LinuxSetupDialog(QWidget* parent = nullptr);

private slots:
    void refreshStatus();
    void onInstallUdevRule();
    void onConfigureLinkLocal();

private:
    QString findRulesSourcePath() const;
    QString detectUnconfiguredUsbConnection(QString* outDevice = nullptr) const;
    bool hasActiveLinkLocalInterface() const;

    QLabel* udevIcon_ = nullptr;
    QLabel* udevTitle_ = nullptr;
    QLabel* udevDetail_ = nullptr;
    QPushButton* udevActionBtn_ = nullptr;

    QLabel* netIcon_ = nullptr;
    QLabel* netTitle_ = nullptr;
    QLabel* netDetail_ = nullptr;
    QPushButton* netActionBtn_ = nullptr;

    QString pendingNmConnection_;
};

} // namespace hakchi::ui
