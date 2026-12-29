#include "StorageWorker.h"

#include <QCryptographicHash>
#include <QDataStream>
#include <QFile>
#include <algorithm>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace Storage {
// Both ends are the same executable. Use a single bounded request over stdin, never argv.
// Reply frames are base64 lines, so embedded newlines in filenames cannot delimit frames.
QByteArray request(Request kind, const QString& id, const QByteArray& relativePath, bool option) {
    return QByteArray::number(int(kind)) + '\n' + id.toLatin1() + '\n' + relativePath.toBase64() + '\n' + (option ? "1" : "0");
}

QString historyKey(const QString& id, quint64 generation) {
    if (!generation)
        return id;
    return QString::fromLatin1(
        QCryptographicHash::hash(id.toLatin1() + ':' + QByteArray::number(generation), QCryptographicHash::Sha256).toHex());
}

QByteArray encodeReply(const Reply& r) {
    QByteArray bytes;
    QDataStream out(&bytes, QIODevice::WriteOnly);
    const auto& c = r.capacity;
    const auto& t = r.trend;
    const auto& s = r.scan;
    out << r.ok << r.mountGeneration << c.total << c.free << c.available << c.inodes << c.availableInodes;
    out << t.state << t.growthBytes << t.seconds << t.bytesPerSecond << t.secondsToFull << t.storageError << quint32(t.points.size());
    for (const auto& p : t.points)
        out << p.wallMs << p.monotonicMs << p.total << p.available;
    out << s.state << s.rootInode << s.directBytes << s.deletedBytes << s.entries << s.errors << s.skipped << s.deletedFiles
        << s.depthLimited << s.entryLimited << s.timedOut << s.deletedChecked << s.deletedPartial << quint32(s.rows.size());
    for (const auto& row : s.rows)
        out << row.name << row.bytes << row.inode;
    return bytes.toBase64() + '\n';
}

namespace {
void send(const Reply& r) {
    QFile output;
    if (output.open(STDOUT_FILENO, QIODevice::WriteOnly | QIODevice::Unbuffered))
        output.write(encodeReply(r));
}
} // namespace

Reply decodeReply(const QByteArray& frame) {
    if (frame.size() > 32768)
        return {};
    QDataStream in(QByteArray::fromBase64(frame));
    Reply r;
    auto& c = r.capacity;
    auto& t = r.trend;
    auto& s = r.scan;
    quint32 count = 0;
    in >> r.ok >> r.mountGeneration >> c.total >> c.free >> c.available >> c.inodes >> c.availableInodes;
    in >> t.state >> t.growthBytes >> t.seconds >> t.bytesPerSecond >> t.secondsToFull >> t.storageError >> count;
    if (count > 180)
        return {};
    t.points.resize(count);
    for (auto& p : t.points)
        in >> p.wallMs >> p.monotonicMs >> p.total >> p.available;
    in >> s.state >> s.rootInode >> s.directBytes >> s.deletedBytes >> s.entries >> s.errors >> s.skipped >> s.deletedFiles >>
        s.depthLimited >> s.entryLimited >> s.timedOut >> s.deletedChecked >> s.deletedPartial >> count;
    if (count > 20)
        return {};
    s.rows.resize(count);
    for (auto& row : s.rows)
        in >> row.name >> row.bytes >> row.inode;
    return in.status() == QDataStream::Ok && in.atEnd() ? r : Reply{};
}

int runWorker() {
    QFile input;
    if (!input.open(stdin, QIODevice::ReadOnly))
        return 1;
    const auto data = input.read(8193);
    const auto args = data.split('\n');
    if (data.size() > 8192 || args.size() != 4)
        return 1;
    const bool option = args[3] == "1";
    Reply reply;
    if (args[0] == QByteArray::number(int(Request::Clear))) {
        reply.ok = CapacityHistory().clear();
        send(reply);
        return 0;
    }
    const QString id = QString::fromLatin1(args[1]);
    const auto mounts = readMounts();
    for (const auto& m : mounts.rows) {
        if (m.id != id || !m.local)
            continue;
        const int fd = openMount(m);
        if (fd < 0)
            return 1;

            // Extended mount IDs cannot be recycled within a boot. Fall back to the
            // boot-scoped mountinfo identity on kernels which only expose the old ID.
#ifdef STATX_MNT_ID_UNIQUE
        struct statx identity {};
        if (statx(fd, "", AT_EMPTY_PATH | AT_NO_AUTOMOUNT | AT_STATX_DONT_SYNC, STATX_MNT_ID_UNIQUE, &identity) == 0 &&
            (identity.stx_mask & STATX_MNT_ID_UNIQUE))
            reply.mountGeneration = identity.stx_mnt_id;
#endif
        if (args[0] == QByteArray::number(int(Request::Measure))) {
            if (const auto c = measure(fd, m.type)) {
                reply.ok = true;
                reply.capacity = *c;
            }
        } else if (args[0] == QByteArray::number(int(Request::Scan))) {
            ScanLimits limits;
            limits.deleted = option;
            reply.scan = scan(fd, QByteArray::fromBase64(args[2], QByteArray::AbortOnBase64DecodingErrors), limits, {},
                              [](const ScanResult& partial) {
                                  Reply progress;
                                  progress.scan = partial;
                                  send(progress);
                              });
            reply.ok = true;
        }
        close(fd);
        // A pinned descriptor may outlive an unmount. Don't publish it as current.
        const auto after = readMounts();
        if (!std::any_of(after.rows.cbegin(), after.rows.cend(), [&](const Mount& row) { return row.id == id && row.local; }))
            return 1;
        if (reply.capacity.total && option)
            reply.trend =
                CapacityHistory().record(historyKey(id, reply.mountGeneration), reply.capacity.total, reply.capacity.available, true);
        send(reply);
        return 0;
    }
    return 1;
}
} // namespace Storage
