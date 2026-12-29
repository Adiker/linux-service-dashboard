#include "StorageIo.h"

#include <QDirIterator>
#include <QFile>
#include <QHash>
#include <QSet>
#include <cmath>
#include <sys/stat.h>
#include <time.h>

namespace Storage {
namespace {

constexpr int MaxDevices = 512;
constexpr int MaxDiskBytes = 256 * 1024;

qint64 clockMs(clockid_t id) {
    timespec ts{};
    return clock_gettime(id, &ts) == 0 ? 1000LL * ts.tv_sec + ts.tv_nsec / 1000000 : -1;
}

QByteArray readBounded(const QString& path, int limit) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    auto bytes = file.read(limit + 1);
    if (file.error() != QFileDevice::NoError || bytes.size() > limit)
        return {};
    return bytes;
}

void readPressure(IoSample& sample, const QByteArray& psi) {
    for (const auto& line : psi.split('\n')) {
        const auto fields = line.simplified().split(' ');
        if (fields.size() < 2 || (fields[0] != "some" && fields[0] != "full") || !fields[1].startsWith("avg10="))
            continue;
        bool ok = false;
        const double value = fields[1].mid(6).toDouble(&ok);
        if (ok && std::isfinite(value) && value >= 0 && value <= 100)
            (fields[0] == "some" ? sample.some10 : sample.full10) = value;
    }
    if (sample.some10 && sample.full10 && *sample.full10 > *sample.some10) {
        sample.some10.reset();
        sample.full10.reset();
    }
}

struct Identity {
    quint64 inode = 0, sequence = 0;
    IoKind kind = IoKind::Unknown;
    QString name;
    bool operator==(const Identity&) const = default;
};

// Only use kernel device-number links. Never resolve a name from diskstats under /dev.
Identity identify(const QString& path, const QString& sysRoot) {
    const auto target = QFileInfo(path).symLinkTarget();
    if (!target.startsWith(sysRoot + "/devices/"))
        return {};
    struct stat status {};
    if (::stat(QFile::encodeName(path).constData(), &status) != 0 || !S_ISDIR(status.st_mode))
        return {};
    Identity id;
    id.inode = status.st_ino;
    id.name = target.section('/', -1);
    const auto partition = readBounded(path + "/partition", 32).trimmed();
    QString disk = path;
    if (partition.toUInt() > 0) {
        id.kind = IoKind::Partition;
        disk = target.section('/', 0, -2);
    } else if (id.name.startsWith("zram")) {
        id.kind = IoKind::Zram;
    } else if (id.name.startsWith("dm-")) {
        id.kind = IoKind::Mapper;
    } else if (target.startsWith(sysRoot + "/devices/virtual/") || target.contains("/virtio")) {
        id.kind = IoKind::Virtual;
    } else {
        id.kind = IoKind::Disk;
    }
    // Older kernels have no diskseq. Keep the sysfs object inode as a weaker check.
    id.sequence = readBounded(disk + "/diskseq", 32).trimmed().toULongLong();
    return id;
}

bool parseDevice(const QByteArray& line, IoCounters& result) {
    if (line.size() > 1024)
        return false;
    const auto parts = line.simplified().split(' ');
    if (parts.size() < 14 || parts[2].size() > 128)
        return false;
    bool ok = false;
    const auto majorNumber = parts[0].toUInt(&ok);
    if (!ok)
        return false;
    const auto minorNumber = parts[1].toUInt(&ok);
    if (!ok)
        return false;
    result.device = QString::number(majorNumber) + ":" + QString::number(minorNumber);
    result.name = QString::fromLatin1(parts[2]);
    for (int i = 0; i < 11; ++i) {
        result.fields[i] = parts[3 + i].toULongLong(&ok);
        if (!ok)
            return false;
    }
    return true;
}

bool validInterval(const IoSample& before, const IoSample& current) {
    if (before.monotonicMs < 0 || before.bootMs < 0 || current.monotonicMs < 0 || current.bootMs < 0)
        return false;
    const auto ms = current.monotonicMs - before.monotonicMs;
    // BOOTTIME includes suspend. Discard gaps, rather than averaging across sleep.
    return ms >= 250 && ms <= 30000 && std::abs((current.bootMs - before.bootMs) - ms) <= 50;
}

void delta(IoRow& row, const IoCounters& old, const IoCounters& now, double ms) {
    row.state = IoState::Reset;
    if (old.inode != now.inode || old.diskSequence != now.diskSequence || old.name != now.name || old.kind != now.kind)
        return;
    const auto& a = old.fields;
    const auto& b = now.fields;
    for (size_t i = 0; i < a.size(); ++i) {
        if (i != 8 && b[i] < a[i]) // in-flight is a gauge, all others are counters
            return;
    }

    // Linux diskstats uses 512-byte sectors even for native 4K media.
    const double perSecond = 1000.0 / ms;
    const auto read = (b[2] - a[2]) * 512.0 * perSecond;
    const auto write = (b[6] - a[6]) * 512.0 * perSecond;
    const auto readOps = (b[0] - a[0]) * perSecond;
    const auto writeOps = (b[4] - a[4]) * perSecond;
    // Reject corrupt jumps well beyond plausible workstation rates.
    if (read > (1ULL << 50) || write > (1ULL << 50) || readOps > 1e9 || writeOps > 1e9)
        return;
    row.state = IoState::Ready;
    row.readBps = read;
    row.writeBps = write;
    row.readOps = readOps;
    row.writeOps = writeOps;

    // Kernel io_ticks is approximate. Never clamp impossible percentages to 100,
    // or claim 0% for active devices with sub-tick or unimplemented timers.
    const bool active = read || write || readOps || writeOps || a[8] || b[8];
    const auto busy = b[9] - a[9];
    const auto weighted = b[10] - a[10];
    if (busy <= ms && (busy || !active))
        row.busyPercent = 100.0 * busy / ms;
    if (weighted <= ms * 1e6 && (weighted || !active))
        row.queueDepth = weighted / ms;
}

} // namespace

IoSample readIo() {
    return readIoFrom("/proc", "/sys");
}

IoSample readIoFrom(const QString& procRoot, const QString& sysRoot) {
    IoSample sample;
    const auto root = sysRoot + "/dev/block/";
    QHash<QString, Identity> identities;
    QDirIterator entries(root, QDir::AllEntries | QDir::NoDotAndDotDot);
    while (entries.hasNext() && identities.size() < MaxDevices) {
        const auto path = entries.next();
        identities.insert(entries.fileName(), identify(path, sysRoot));
    }
    sample.partial = entries.hasNext();

    const auto stats = readBounded(procRoot + "/diskstats", MaxDiskBytes);
    sample.monotonicMs = clockMs(CLOCK_MONOTONIC);
    sample.bootMs = clockMs(CLOCK_BOOTTIME);
    readPressure(sample, readBounded(procRoot + "/pressure/io", 4096));

    QSet<QString> seen;
    for (const auto& line : stats.split('\n')) {
        if (line.isEmpty())
            continue;
        if (sample.devices.size() == MaxDevices) {
            sample.partial = true;
            break;
        }
        IoCounters device;
        if (!parseDevice(line, device) || seen.contains(device.device)) {
            sample.partial = true;
            continue;
        }
        seen.insert(device.device);
        // Bracket the counter read to avoid mixing replacement devices on hotplug.
        const auto identity = identities.value(device.device);
        if (identity.inode && identity.name == device.name && identity == identify(root + device.device, sysRoot)) {
            device.inode = identity.inode;
            device.diskSequence = identity.sequence;
            device.kind = identity.kind;
        } else {
            sample.partial = true;
        }
        sample.devices.push_back(device);
    }
    return sample;
}

IoReport compareIo(const IoSample& before, const IoSample& current) {
    IoReport result;
    result.some10 = current.some10;
    result.full10 = current.full10;
    result.partial = current.partial;
    QHash<QString, const IoCounters*> previous;
    for (const auto& device : before.devices)
        previous.insert(device.device, &device);
    const bool valid = validInterval(before, current);
    for (const auto& device : current.devices) {
        IoRow row;
        row.device = device.device;
        row.name = device.name;
        row.kind = device.kind;
        const auto old = previous.value(device.device);
        if (device.inode) {
            row.state = IoState::WarmingUp;
            if (old && old->inode && valid)
                delta(row, *old, device, current.monotonicMs - before.monotonicMs);
        }
        result.rows.push_back(row);
    }
    return result;
}

} // namespace Storage
