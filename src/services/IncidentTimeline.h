#pragma once

#include <QByteArray>
#include <QString>
#include <QVector>

namespace Incidents {
constexpr int RecordLimit = 4096;
constexpr int ByteLimit = 4 * 1024 * 1024;

enum class Kind {
    KernelOom,
    Oomd,
    GpuHang,
    GpuReset,
    GpuLost,
    IoError,
    Nvme,
    Ata,
    UsbReset,
    UsbDisconnect,
    NoSpace,
    MountFailure,
    ServiceFailure,
    ServiceRestart,
    ServiceExit,
    Segfault,
    Boot,
    UncleanShutdown,
    KernelStall,
    KernelPanic,
    Count
};

struct Group {
    Kind kind{};
    QString bootId, source, firstMessage, lastMessage, firstCursor, lastCursor;
    qint64 firstUs = 0, lastUs = 0, firstMonoUs = 0, lastMonoUs = 0;
    int count = 0;
};

struct Timeline {
    QVector<Group> groups; // ordered by first monotonic time within one boot
    int records = 0, skipped = 0, duplicates = 0, clipped = 0;
    bool truncated = false;
};

Timeline analyze(const QByteArray& lines, const QString& expectedBootId = {});
QVector<int> neighbors(const QVector<Group>& groups, int index);
QString code(Kind kind);
} // namespace Incidents
