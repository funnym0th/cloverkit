#pragma once

#include "ui/ConsoleNetwork.h"
#include <QDialog>
#include <QLabel>
#include <QPushButton>
#include <QString>

namespace hakchi::ui {

class LinuxSetupDialog : public QDialog {
    Q_OBJECT

public:
    explicit LinuxSetupDialog(QWidget* parent = nullptr);

    enum class RuleState { Missing, Incomplete, Installed };
    static RuleState networkRuleState(const QString& prefix);

private slots:
    void refreshStatus();
    void onInstallUdevRule();
    void onConfigureLinkLocal();

private:
    void changeNetworkRules();
    void runSetup(const QString& script, const QString& action);
    QLabel* rulesStatus_ = nullptr;
    QPushButton* rulesButton_ = nullptr;
    bool setupRunning_ = false;
    bool removeRules_ = false;
    QLabel* udevIcon_ = nullptr;
    QLabel* udevTitle_ = nullptr;
    QLabel* udevDetail_ = nullptr;
    QPushButton* udevActionBtn_ = nullptr;

    QLabel* netIcon_ = nullptr;
    QLabel* netTitle_ = nullptr;
    QLabel* netDetail_ = nullptr;
    QPushButton* netActionBtn_ = nullptr;

    network::ConsoleLink pendingLink_;
};

} // namespace hakchi::ui
