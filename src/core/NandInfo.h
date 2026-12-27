#pragma once

#include <QString>
#include <QVector>
#include <cstdint>
#include <optional>

namespace hakchi::core {

struct PartitionInfo {
    QString device;
    QString label;
    int64_t size = 0;
    int64_t blockCount = 0;
};

struct NandInfo {
    int64_t nandSize = 0;
    int64_t nandPageSize = 0;
    int64_t nandPagesPerBlock = 0;
    int64_t nandBlockCount = 0;
    QVector<PartitionInfo> partitions;

    static NandInfo parse(const QString& partOutput, const QString& nandInfoOutput);

    std::optional<PartitionInfo> rootfsPartition() const;
    std::optional<PartitionInfo> dataPartition() const;
};

} // namespace hakchi::core
