#pragma once

#include <QByteArray>
#include <QString>
#include <QVector>
#include <optional>

namespace Storage {
struct Mount {
    QString id; // opaque identity of this mount generation, never a path
    QByteArray target, device, type;
    quint64 number = 0;
    bool local = false, writable = false, whole = false;
    int aliases = 0;
};
struct MountList {
    QVector<Mount> rows;
    bool valid = false;
};
MountList parseMounts(const QByteArray& mountinfo, const QByteArray& boot);
MountList readMounts();

struct Capacity {
    quint64 total = 0, free = 0, available = 0, inodes = 0, availableInodes = 0;
    bool lowBytes() const { return total && available <= total / 20; }
    bool lowInodes() const { return inodes && availableInodes <= inodes / 20; }
};
std::optional<Capacity> capacity(quint64 unit, quint64 blocks, quint64 free, quint64 available, quint64 inodes, quint64 availableInodes);
std::optional<Capacity> measure(int fd, const QByteArray& type);
// Only in a killable worker. Caller owns the descriptor.
int openMount(const Mount& mount);
int runWorker();
} // namespace Storage
