#pragma once
#include "core/ConsoleTypes.h"
#include <QStringList>

namespace hakchi::tasks {
QStringList listNumberedFoldersSorted(const QString& baseDir);
QString resolveUsbGamesBaseDir(const QString& usbRoot);
QString usbExportBase(const QString& usbRoot, core::ConsoleType target);
} // namespace hakchi::tasks
