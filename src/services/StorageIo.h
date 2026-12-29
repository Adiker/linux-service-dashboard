#pragma once

#include <QString>
#include <QVector>
#include <array>
#include <optional>

namespace Storage {

enum class IoKind { Disk, Partition, Mapper, Zram, Virtual, Unknown };
enum class IoState { Ready, WarmingUp, Reset, Unavailable };

struct IoCounters {
    QString device, name; // major:minor and kernel name
    IoKind kind = IoKind::Unknown;
    quint64 inode = 0, diskSequence = 0;
    std::array<quint64, 11> fields{};
};

struct IoSample {
    qint64 monotonicMs = -1, bootMs = -1;
    QVector<IoCounters> devices;
    std::optional<double> some10, full10;
    bool partial = false;
};

struct IoRow {
    QString device, name;
    IoKind kind = IoKind::Unknown;
    IoState state = IoState::Unavailable;
    std::optional<double> readBps, writeBps, readOps, writeOps, busyPercent, queueDepth;
};

struct IoReport {
    QVector<IoRow> rows;                  // independent layers, never additive
    std::optional<double> some10, full10; // system-wide PSI avg10, in percent
    bool partial = false;
};

IoSample readIo();
IoSample readIoFrom(const QString& procRoot, const QString& sysRoot);
IoReport compareIo(const IoSample& before, const IoSample& current);

} // namespace Storage
