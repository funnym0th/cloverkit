#pragma once

#include <QStringList>
#include <functional>

namespace hakchi::games::archive {

using CancelCheck = std::function<bool()>;

void checkCancelled(const CancelCheck& cancel);
QStringList extract(const QString& source, const QString& tempRoot, const CancelCheck& cancel,
                    const QString& requiredName = {});
void compress(const QString& source, const QString& output, const CancelCheck& cancel);
QString sevenZipBinary();

} // namespace hakchi::games::archive
