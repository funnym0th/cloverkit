#include "core/NandInfo.h"

#include <QRegularExpression>
#include <QStringList>

namespace hakchi::core {

NandInfo NandInfo::parse(const QString& partOutput, const QString& nandInfoOutput) {
    NandInfo info;
    const QString trimmedNand = nandInfoOutput.trimmed();
    if (trimmedNand.isEmpty()) {
        return info;
    }

    const QStringList parts = trimmedNand.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (parts.size() >= 3) {
        info.nandPageSize = parts[0].toLongLong();
        info.nandPagesPerBlock = parts[1].toLongLong();
        info.nandBlockCount = parts[2].toLongLong();
        info.nandSize = info.nandPageSize * info.nandPagesPerBlock * info.nandBlockCount;
    }

    static const QRegularExpression re(QStringLiteral(R"((mbr|nand[a-z]):(.*?):(\d+))"));
    auto it = re.globalMatch(partOutput);
    while (it.hasNext()) {
        auto m = it.next();
        PartitionInfo p;
        p.device = m.captured(1);
        p.label = m.captured(2);
        p.blockCount = m.captured(3).toLongLong();
        p.size = p.blockCount * 512;
        info.partitions.push_back(p);
    }

    return info;
}

std::optional<PartitionInfo> NandInfo::rootfsPartition() const {
    for (const auto& p : partitions) {
        if (p.label == QStringLiteral("rootfs")) {
            return p;
        }
    }
    return std::nullopt;
}

std::optional<PartitionInfo> NandInfo::dataPartition() const {
    for (const auto& p : partitions) {
        if (p.label == QStringLiteral("data") || p.label == QStringLiteral("rootfs_data")) {
            return p;
        }
    }
    return std::nullopt;
}

} // namespace hakchi::core
