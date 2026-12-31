#pragma once

#include "core/ConsoleTypes.h"
#include "core/TaskRunner.h"
#include <QMap>
#include <QStringList>

namespace hakchi::tasks {

struct UsbImportScan {
    QMap<QString, QString> directories;
    QStringList duplicates;
    QStringList invalid;
};

// Read-only discovery. The paths belong to the drive and must never be
// passed directly to a publisher that moves or removes staged directories.
UsbImportScan scanUsbGames(const QString& root, core::ConsoleType target, core::TaskContext* ctx = nullptr);

struct UsbImportResult {
    QStringList added, restored, kept, failed;
    int duplicates = 0;
    bool cancelled = false;

    QString summary() const;
    bool ok() const { return !cancelled && failed.isEmpty(); }
};

UsbImportResult importUsbGames(const QString& root, core::ConsoleType target,
                               const QString& libraryDir, core::TaskContext& ctx);

} // namespace hakchi::tasks
