#pragma once

#include <QString>

class QWidget;

namespace hakchi::ui {

// Sends a freedesktop.org desktop notification asynchronously via D-Bus.
// No-op when `window` is currently active/focused or no session bus is available.
void sendDesktopNotification(const QString& title,
                             const QString& body,
                             bool isError = false,
                             QWidget* window = nullptr);

} // namespace hakchi::ui
