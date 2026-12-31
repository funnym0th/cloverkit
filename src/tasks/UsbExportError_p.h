#pragma once

#include <QString>
#include <cerrno>

namespace hakchi::tasks::detail {

// A short write can leave both errno and Qt's error string unset. A failed
// storage query returns -1, which must not be mistaken for a full drive.
inline QString usbExportError(const QString& path, int error, qint64 available,
                              const QString& detail, qint64 missing = 1) {
    if (error == ENOSPC || error == EDQUOT || (available >= 0 && available < missing)) {
        return QStringLiteral("Insufficient space for USB export at %1. Free space on the destination, "
                              "then preview and retry the export.").arg(path);
    }
    const auto message = QStringLiteral("USB export could not write %1.").arg(path);
    if (detail.isEmpty() || detail == QStringLiteral("Unknown error"))
        return message + QStringLiteral(" Check the drive connection, permissions and available space.");
    return message + ' ' + detail;
}

} // namespace hakchi::tasks::detail
