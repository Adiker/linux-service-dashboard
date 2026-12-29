#include "StorageMounts.h"

#include <QCryptographicHash>
#include <QFile>
#include <QSet>
#include <fcntl.h>
#include <linux/openat2.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace Storage {
namespace {
constexpr int MaxInput = 2 * 1024 * 1024;
QByteArray readBounded(const char* path, int limit) {
    QFile f(QString::fromLatin1(path));
    if (!f.open(QIODevice::ReadOnly))
        return {};
    auto bytes = f.read(limit + 1);
    return bytes.size() > limit || f.error() != QFile::NoError ? QByteArray{} : bytes;
}

QByteArray unescape(QByteArray s) {
    // Decode the literal backslash last: "\\134040" is not a space.
    return s.replace("\\040", " ").replace("\\011", "\t").replace("\\012", "\n").replace("\\134", "\\");
}

bool localType(const QByteArray& type) {
    static const QSet<QByteArray> local{"ext2", "ext3", "ext4", "xfs", "ntfs", "ntfs3", "vfat", "exfat", "f2fs"};
    return local.contains(type);
}
} // namespace

MountList parseMounts(const QByteArray& mountinfo, const QByteArray& boot) {
    if (mountinfo.isEmpty() || mountinfo.size() > MaxInput || !mountinfo.endsWith('\n') || mountinfo.count('\n') > 8192 ||
        mountinfo.contains('\0'))
        return {};
    MountList result;
    QHash<QByteArray, int> devices;
    QSet<QByteArray> unsafe, targets;
    for (auto line : mountinfo.split('\n')) {
        if (line.isEmpty())
            continue;
        if (line.size() > 32768)
            return {};
        const auto fields = line.split(' ');
        const int separator = fields.indexOf("-", 6);
        if (separator < 6 || fields.size() < separator + 4)
            return {};
        Mount m;
        m.whole = fields[3] == "/";
        m.number = fields[0].toULongLong();
        m.device = fields[2];
        m.target = unescape(fields[4]);
        m.type = fields[separator + 1];
        m.writable = fields[5].split(',').contains("rw") && fields[separator + 3].split(',').contains("rw");
        if (!m.number || !m.target.startsWith('/') || m.target.size() >= 4096 || !m.device.contains(':'))
            return {};
        const bool block = !m.device.startsWith("0:");
        m.local = block && localType(m.type) && !boot.isEmpty();
        if ((!m.local && m.type != "tmpfs" && m.type != "btrfs") || targets.contains(m.target))
            unsafe.insert(m.target);
        targets.insert(m.target);
        // Keep relevant unsupported filesystems visible. Never inspect their sources or paths.
        if (!block && m.target != "/" && !m.type.startsWith("fuse") && !m.type.startsWith("nfs") && m.type != "autofs" &&
            m.type != "cifs" && m.type != "smb3" && m.type != "btrfs")
            continue;
        m.id = QString::fromLatin1(QCryptographicHash::hash(boot + '\0' + line, QCryptographicHash::Sha256).toHex());
        if (block && devices.contains(m.device)) {
            auto& previous = result.rows[devices[m.device]];
            const int aliases = previous.aliases + 1;
            // Keep the filesystem root over a subtree bind, then the oldest equivalent mount.
            if (m.target == "/" ||
                (previous.target != "/" && ((m.whole && !previous.whole) || (m.whole == previous.whole && m.number < previous.number))))
                previous = m;
            previous.aliases = aliases;
            continue;
        }
        if (result.rows.size() >= 512)
            return {};
        if (block)
            devices.insert(m.device, result.rows.size());
        result.rows.append(m);
    }
    for (auto& m : result.rows) {
        // A local mount beneath autofs or an unsupported ancestor isn't safe to resolve by name.
        QByteArray path = m.target;
        while (true) {
            if (unsafe.contains(path))
                m.local = false;
            if (path == "/")
                break;
            path.truncate(qMax<qsizetype>(1, path.lastIndexOf('/')));
        }
    }
    result.valid = true;
    return result;
}

MountList readMounts() {
    return parseMounts(readBounded("/proc/self/mountinfo", MaxInput), readBounded("/proc/sys/kernel/random/boot_id", 64).trimmed());
}

int openMount(const Mount& mount) {
    if (!mount.local)
        return -1;
    // Do not fall back to a normal path walk on a cache miss. Fail closed on old kernels.
    open_how how{};
    how.flags = O_DIRECTORY | O_PATH | O_CLOEXEC;
    how.resolve = RESOLVE_NO_SYMLINKS | RESOLVE_NO_MAGICLINKS | RESOLVE_CACHED;
    int fd = int(syscall(SYS_openat2, AT_FDCWD, mount.target.constData(), &how, sizeof(how)));
    if (fd < 0)
        return -1;
    struct statx info {};
    if (statx(fd, "", AT_EMPTY_PATH | AT_NO_AUTOMOUNT | AT_STATX_DONT_SYNC, STATX_MNT_ID, &info) == 0 && (info.stx_mask & STATX_MNT_ID) &&
        info.stx_mnt_id == mount.number &&
        QByteArray::number(info.stx_dev_major) + ':' + QByteArray::number(info.stx_dev_minor) == mount.device)
        return fd;
    close(fd);
    return -1;
}

std::optional<Capacity> capacity(quint64 unit, quint64 blocks, quint64 free, quint64 available, quint64 inodes, quint64 availableInodes) {
    if (!unit || !blocks || free > blocks || available > free || blocks > INT64_MAX / unit)
        return {};
    Capacity result{unit * blocks, unit * free, unit * available};
    if (inodes && availableInodes <= inodes) {
        result.inodes = inodes;
        result.availableInodes = availableInodes;
    }
    return result;
}

std::optional<Capacity> measure(int fd, const QByteArray& type) {
    struct statvfs stats {};
    if (fstatvfs(fd, &stats) != 0)
        return {};
    // Report inode pressure only for filesystems with a fixed inode pool.
    return capacity(stats.f_frsize, stats.f_blocks, stats.f_bfree, stats.f_bavail, type.startsWith("ext") ? stats.f_files : 0,
                    stats.f_favail);
}
} // namespace Storage
