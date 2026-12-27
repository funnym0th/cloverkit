#pragma once

#include "core/HakchiManager.h"

#include <QDialog>
#include <QTimer>

namespace hakchi::ui {

// KDE HIG waiting dialog that shows connection instructions and auto-accepts when the console appears
class WaitingConsoleDialog : public QDialog {
    Q_OBJECT

public:
    enum class Mode {
        Fel,
        SshOnline,
        SshAny // Online or Recovery
    };

    static bool waitForConsole(core::HakchiManager* mgr, Mode mode, QWidget* parent = nullptr);

private:
    explicit WaitingConsoleDialog(core::HakchiManager* mgr, Mode mode, QWidget* parent = nullptr);
    bool isConditionMet() const;

    core::HakchiManager* manager_ = nullptr;
    Mode mode_;
    QTimer* pollTimer_ = nullptr;
};

} // namespace hakchi::ui
