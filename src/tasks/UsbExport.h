#pragma once

#include "tasks/SyncTasks.h"
#include <QMap>

namespace hakchi::tasks {

struct UsbExportPlan {
    QString root;
    QString base;
    QString filesystem;
    QString compatibilityWarning;
    core::ConsoleType target = core::ConsoleType::Unknown;
    quint64 device = 0;
    quint64 inode = 0;
    QByteArray previous, journal, manifest;
    QMap<QString, SyncFileInfo> sources;
    QMap<QString, QByteArray> before, desired;
    QStringList additions, updates, removals, conflicts, adopted;
    qint64 bytesToCopy = 0;
    qint64 available = 0;

    qint64 largestFileSize() const;
};

// Preview never creates directories or edits the destination. Both operations
// throw on unsafe paths, I/O failures, or cancellation for TaskRunner to report.
UsbExportPlan previewLibraryExport(const QString& root, core::ConsoleType target, const QString& libDir,
                                   const QSet<QString>& checked, const SyncOptions& opts, core::TaskContext& ctx);
UsbExportPlan previewUsbExport(const QString& root, core::ConsoleType target,
                               const QVector<SyncFileInfo>& files, core::TaskContext& ctx);
void applyUsbExport(const UsbExportPlan& plan, bool approveConflicts, core::TaskContext& ctx);

} // namespace hakchi::tasks
