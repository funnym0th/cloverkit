#include "ui/DesktopNotify.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QStringList>
#include <QVariantMap>
#include <QWidget>

namespace hakchi::ui {

void sendDesktopNotification(const QString& title,
                             const QString& body,
                             bool isError,
                             QWidget* window) {
    if (window && window->isActiveWindow()) {
        return;
    }

    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        return;
    }

    QDBusMessage msg = QDBusMessage::createMethodCall(
        QStringLiteral("org.freedesktop.Notifications"),
        QStringLiteral("/org/freedesktop/Notifications"),
        QStringLiteral("org.freedesktop.Notifications"),
        QStringLiteral("Notify"));

    QVariantMap hints;
    // freedesktop urgency levels: 0 = low, 1 = normal, 2 = critical
    hints.insert(QStringLiteral("urgency"), static_cast<uchar>(isError ? 2 : 1));
    hints.insert(QStringLiteral("desktop-entry"), QStringLiteral("cloverkit"));

    msg << QStringLiteral("CloverKit")  // app_name
        << static_cast<uint>(0)         // replaces_id
        << QStringLiteral("cloverkit")  // app_icon
        << title                        // summary
        << body                         // body
        << QStringList{}                // actions
        << hints                        // hints
        << -1;                          // expire_timeout (server default)

    bus.asyncCall(msg);
}

} // namespace hakchi::ui
