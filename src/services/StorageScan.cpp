#include "StorageScan.h"

#include <QElapsedTimer>
#include <QSet>
#include <algorithm>
#include <cerrno>
#include <dirent.h>
#include <fcntl.h>
#include <limits>
#include <linux/magic.h>
#include <linux/openat2.h>
#include <memory>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/vfs.h>
#include <unistd.h>
#include <utility>

namespace Storage {
namespace {
struct Fd {
    int value;
    explicit Fd(int fd) : value(fd) {}
    Fd(const Fd&) = delete;
    ~Fd() {
        if (value >= 0)
            close(value);
    }
};
struct Closer {
    void operator()(DIR* dir) const { closedir(dir); }
};
using Directory = std::unique_ptr<DIR, Closer>;

int beneath(int parent, const char* name, int flags) {
    open_how how{};
    how.flags = flags | O_CLOEXEC | O_NOFOLLOW;
    how.resolve = RESOLVE_NO_XDEV | RESOLVE_BENEATH | RESOLVE_NO_SYMLINKS;
    return int(syscall(SYS_openat2, parent, name, &how, sizeof(how)));
}

Directory directory(int parent, const char* name = ".") {
    const int fd = beneath(parent, name, O_RDONLY | O_DIRECTORY);
    Directory dir(fd < 0 ? nullptr : fdopendir(fd));
    if (fd >= 0 && !dir)
        close(fd);
    return dir;
}

bool metadata(int fd, struct statx& info) {
    constexpr unsigned required = STATX_TYPE | STATX_INO | STATX_BLOCKS | STATX_NLINK | STATX_MNT_ID;
    return statx(fd, "", AT_EMPTY_PATH | AT_NO_AUTOMOUNT | AT_STATX_DONT_SYNC, required, &info) == 0 &&
           (info.stx_mask & required) == required && !(info.stx_attributes & STATX_ATTR_AUTOMOUNT);
}

Directory openSelection(int mountFd, const QByteArray& path, quint64 mountId) {
    if (path == ".")
        return directory(mountFd);
    if (path.isEmpty() || path.size() > 4095 || path.contains('\0'))
        return {};
    // Pin one component at a time. O_PATH avoids triggering terminal automounts,
    // and NO_XDEV also rejects bind mounts of this same filesystem.
    Fd current(-1);
    for (const auto& name : path.split('/')) {
        if (name.isEmpty() || name == "." || name == "..")
            return {};
        Fd next(beneath(current.value < 0 ? mountFd : current.value, name.constData(), O_PATH | O_DIRECTORY));
        struct statx info {};
        if (next.value < 0 || !metadata(next.value, info) || info.stx_mnt_id != mountId)
            return {};
        std::swap(current.value, next.value);
    }
    return directory(current.value);
}

bool addBlocks(quint64& bytes, quint64 blocks) {
    if (blocks > (std::numeric_limits<quint64>::max() - bytes) / 512)
        return false;
    bytes += blocks * 512;
    return true;
}

bool dot(const char* name) {
    return name[0] == '.' && (!name[1] || (name[1] == '.' && !name[2]));
}

// Never readlink or follow /proc/PID/fd entries. Filter by kernel mount ID
// before inspecting a file, including after obtaining a pinned descriptor.
quint64 descriptorMount(int fdInfo, const QByteArray& number) {
    Fd file(beneath(fdInfo, number.constData(), O_RDONLY | O_NONBLOCK));
    char buf[256];
    const auto len = file.value < 0 ? -1 : read(file.value, buf, sizeof(buf));
    if (len <= 0)
        return 0;
    for (const auto& line : QByteArray(buf, len).split('\n'))
        if (line.startsWith("mnt_id:"))
            return line.mid(7).trimmed().toULongLong();
    return 0;
}

struct Walker {
    ScanLimits limits;
    std::function<bool()> cancelled;
    std::function<void(const ScanResult&)> progress;
    ScanResult result{};
    QElapsedTimer timer{};
    ScanRow active{};
    int nextReport = 250;
    bool stopped = false;
    quint64 mountId = 0;
    QSet<quint64> seen{};

    bool stop() {
        if (stopped)
            return true;
        if (cancelled && cancelled()) {
            result.state = ScanState::Cancelled;
            return stopped = true;
        }
        if (timer.elapsed() >= limits.milliseconds) {
            result.timedOut = true;
            return stopped = true;
        }
        if (progress && timer.elapsed() >= nextReport) {
            // Keep the active subtree visible even if a single child consumes
            // the entire time budget and the watchdog ends the worker.
            auto partial = result;
            if (!active.name.isEmpty())
                rank(partial.rows, active);
            progress(partial);
            nextReport = int(timer.elapsed()) + 250;
        }
        return false;
    }

    void rank(QVector<ScanRow>& rows, ScanRow row) const {
        auto at = std::lower_bound(rows.begin(), rows.end(), row,
                                   [](const auto& a, const auto& b) { return a.bytes == b.bytes ? a.name < b.name : a.bytes > b.bytes; });
        if (at != rows.end() || rows.size() < limits.top)
            rows.insert(at, std::move(row));
        if (rows.size() > limits.top)
            rows.removeLast();
    }

    void visit(DIR* dir, int level, quint64& total) {
        while (!stop()) {
            errno = 0;
            const auto* entry = readdir(dir);
            if (!entry) {
                if (errno)
                    ++result.errors;
                return;
            }
            if (dot(entry->d_name))
                continue;
            if (result.entries >= limits.entries) {
                result.entryLimited = true;
                stopped = true;
                return;
            }
            ++result.entries;
            Fd pin(beneath(dirfd(dir), entry->d_name, O_PATH));
            if (pin.value < 0 && (errno == EXDEV || errno == ELOOP)) {
                ++result.skipped;
                continue;
            }
            struct statx info {};
            if (pin.value < 0 || !metadata(pin.value, info) || info.stx_mnt_id != mountId) {
                ++result.errors;
                continue;
            }
            if ((!S_ISDIR(info.stx_mode) && !S_ISREG(info.stx_mode)) || seen.contains(info.stx_ino)) {
                ++result.skipped;
                continue;
            }
            seen.insert(info.stx_ino);
            const bool child = level == 0 && S_ISDIR(info.stx_mode);
            if (child)
                active = {entry->d_name, 0, info.stx_ino, std::nullopt};
            auto& destination = child ? active.bytes : total;
            if (!addBlocks(destination, info.stx_blocks))
                ++result.errors;
            if (S_ISDIR(info.stx_mode)) {
                if (level + 1 >= limits.depth) {
                    result.depthLimited = true;
                } else if (auto sub = directory(pin.value)) {
                    visit(sub.get(), level + 1, destination);
                } else {
                    ++result.errors;
                }
            }
            if (child)
                rank(result.rows, std::exchange(active, ScanRow{}));
        }
    }

    void deleted() {
        Fd proc(open("/proc", O_PATH | O_CLOEXEC | O_DIRECTORY | O_NOFOLLOW));
        struct statfs fs {};
        if (proc.value < 0 || fstatfs(proc.value, &fs) != 0 || fs.f_type != PROC_SUPER_MAGIC)
            return;
        const auto self = QByteArray::number(getpid());
        auto processes = directory(proc.value);
        auto ownInfo = directory(proc.value, (self + "/fdinfo").constData());
        if (!processes || !ownInfo)
            return;
        result.deletedChecked = true;
        int budget = 8192;
        auto next = [&](DIR* dir) -> QByteArray {
            while (!stop()) {
                errno = 0;
                const auto* item = readdir(dir);
                if (!item) {
                    result.deletedPartial |= errno != 0;
                    return {};
                }
                if (--budget <= 0) {
                    result.deletedPartial = true;
                    return {};
                }
                QByteArray name(item->d_name);
                bool number;
                name.toUInt(&number);
                if (number)
                    return name;
            }
            result.deletedPartial = true;
            return {};
        };
        while (budget > 0) {
            const auto pid = next(processes.get());
            if (pid.isEmpty())
                return;
            if (limits.deletedSelfOnly && pid != self)
                continue;
            Fd process(beneath(proc.value, pid.constData(), O_PATH | O_DIRECTORY));
            struct stat owner {};
            if (process.value < 0 || fstat(process.value, &owner) != 0 || owner.st_uid != geteuid())
                continue;
            auto descriptors = directory(process.value, "fdinfo");
            Fd pidfd(pid == self ? -1 : int(syscall(SYS_pidfd_open, pid.toInt(), 0)));
            if (!descriptors || (pid != self && pidfd.value < 0)) {
                result.deletedPartial = true;
                continue;
            }
            while (budget > 0) {
                const auto number = next(descriptors.get());
                if (number.isEmpty())
                    break;
                const auto id = descriptorMount(dirfd(descriptors.get()), number);
                if (!id)
                    result.deletedPartial = true;
                if (id != mountId)
                    continue;
                // pidfd_getfd is permission checked. Never bypass ptrace policy.
                Fd copy(pid == self ? -1 : int(syscall(SYS_pidfd_getfd, pidfd.value, number.toInt(), 0)));
                const int fd = pid == self ? number.toInt() : copy.value;
                struct statx info {};
                if (fd < 0 || descriptorMount(dirfd(ownInfo.get()), QByteArray::number(fd)) != mountId || !metadata(fd, info) ||
                    info.stx_mnt_id != mountId) {
                    result.deletedPartial = true;
                    continue;
                }
                if (S_ISREG(info.stx_mode) && !info.stx_nlink && !seen.contains(info.stx_ino)) {
                    seen.insert(info.stx_ino);
                    if (addBlocks(result.deletedBytes, info.stx_blocks))
                        ++result.deletedFiles;
                    else
                        result.deletedPartial = true;
                }
            }
        }
    }
};
} // namespace

void compareScans(const ScanResult& before, ScanResult& current) {
    for (auto& row : current.rows) {
        row.change.reset();
        if (before.state != ScanState::Complete || current.state != ScanState::Complete || !before.rootInode ||
            before.rootInode != current.rootInode || !row.inode || row.bytes > INT64_MAX)
            continue;
        for (const auto& old : before.rows) {
            if (old.inode == row.inode && old.name == row.name && old.bytes <= INT64_MAX) {
                row.change = qint64(row.bytes) - qint64(old.bytes);
                break;
            }
        }
    }
}

ScanResult scan(int mountFd, const QByteArray& relativePath, ScanLimits limits, std::function<bool()> cancelled,
                std::function<void(const ScanResult&)> progress) {
    limits.depth = std::clamp(limits.depth, 1, 16);
    limits.entries = std::clamp(limits.entries, 1, 100000);
    limits.milliseconds = std::clamp(limits.milliseconds, 0, 10000);
    limits.top = std::clamp(limits.top, 1, 50);
    Walker walker{limits, std::move(cancelled), std::move(progress)};
    walker.timer.start();
    auto& result = walker.result;
    struct statx info {};
    if (mountFd < 0 || walker.stop() || !metadata(mountFd, info) || !S_ISDIR(info.stx_mode))
        return result;
    walker.mountId = info.stx_mnt_id;
    auto root = openSelection(mountFd, relativePath, walker.mountId);
    if (!root || !metadata(dirfd(root.get()), info) || info.stx_mnt_id != walker.mountId)
        return result;
    result.rootInode = info.stx_ino;
    result.state = ScanState::Partial;
    walker.visit(root.get(), 0, result.directBytes);
    if (limits.deleted) {
        if (!walker.stop())
            walker.deleted();
        if (!result.deletedChecked)
            result.deletedPartial = true;
    }
    if (!walker.stop() && !result.errors && !result.depthLimited && !result.deletedPartial)
        result.state = ScanState::Complete;
    return result;
}
} // namespace Storage
