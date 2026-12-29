#include "CapacityHistory.h"

#include <QDataStream>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <QStandardPaths>
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <fcntl.h>
#include <limits>
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

namespace Storage {
namespace {

using Series = QVector<CapacityPoint>;
using History = QHash<QString, Series>;
constexpr int maxMounts = 16;
constexpr int maxPoints = 180;
constexpr qint64 retentionMs = 24 * 60 * 60 * 1000;
constexpr qint64 windowMs = 120000;
constexpr qint64 maxGapMs = 90000;
constexpr qint64 clockToleranceMs = 2000;
constexpr double maxRate = 64.0 * 1024 * 1024 * 1024;
constexpr auto fileName = "capacity-v1.dat";

bool validKey(const QString& key) {
    return key.size() == 64 && QByteArray::fromHex(key.toLatin1()).toHex() == key.toLatin1();
}

bool valid(const CapacityPoint& p) {
    return p.wallMs > 0 && p.monotonicMs >= 0 && p.total > 0 && p.total <= std::numeric_limits<qint64>::max() && p.available <= p.total;
}

qint64 growth(const CapacityPoint& previous, const CapacityPoint& current) {
    return qint64(previous.available) - qint64(current.available);
}

bool continuous(const CapacityPoint& previous, const CapacityPoint& current) {
    const auto elapsed = current.monotonicMs - previous.monotonicMs;
    const auto wall = current.wallMs - previous.wallMs;
    return current.total == previous.total && elapsed >= 1000 && elapsed <= maxGapMs && wall > 0 &&
           std::abs(wall - elapsed) <= clockToleranceMs && std::abs(growth(previous, current)) <= maxRate * elapsed / 1000.;
}

CapacityTrend append(History& history, const QString& id, const CapacityPoint& current) {
    for (auto it = history.begin(); it != history.end();) {
        auto& series = it.value();
        series.removeIf([&](const CapacityPoint& p) { return current.wallMs - p.wallMs > retentionMs; });
        if (series.isEmpty())
            it = history.erase(it);
        else
            ++it;
    }
    if (!history.contains(id) && history.size() >= maxMounts) {
        auto oldest = std::min_element(history.begin(), history.end(),
                                       [](const Series& a, const Series& b) { return a.last().wallMs < b.last().wallMs; });
        history.erase(oldest);
    }

    auto& points = history[id];
    const bool stale = !points.isEmpty() && !continuous(points.last(), current);
    if (!points.isEmpty() && (current.wallMs <= points.last().wallMs || current.monotonicMs <= points.last().monotonicMs))
        points.clear();
    points.append(current);
    if (points.size() > maxPoints)
        points.removeFirst();

    CapacityTrend trend;
    trend.points = points;
    trend.state = stale ? TrendState::Stale : TrendState::Insufficient;

    // Keep older observations for inspection but never bridge a resize, pause, clock jump or implausible step.
    qsizetype start = points.size() - 1;
    while (start > 0 && current.monotonicMs - points.at(start - 1).monotonicMs <= windowMs &&
           continuous(points.at(start - 1), points.at(start)))
        --start;
    if (start == points.size() - 1)
        return trend;

    const auto& first = points.at(start);
    trend.state = TrendState::Measured;
    trend.growthBytes = growth(first, current);
    trend.seconds = (current.monotonicMs - first.monotonicMs) / 1000.;
    trend.bytesPerSecond = trend.growthBytes / trend.seconds;
    if (!current.available || points.size() - start < 5 || trend.seconds < 30 || trend.bytesPerSecond <= 0 ||
        current.available / trend.bytesPerSecond > 7 * 86400)
        return trend;

    // A one-off allocation followed by small writes must not drive a countdown.
    for (auto i = start + 1; i < points.size(); ++i) {
        const auto& a = points.at(i - 1);
        const auto& b = points.at(i);
        const double rate = growth(a, b) * 1000. / (b.monotonicMs - a.monotonicMs);
        if (rate < trend.bytesPerSecond / 3 || rate > 3 * trend.bytesPerSecond)
            return trend;
    }
    trend.state = TrendState::Sustained;
    trend.secondsToFull = current.available / trend.bytesPerSecond;
    return trend;
}

// Serialize read-modify-write and explicit removal across processes without a persistent lock file.
class DirectoryLock {
  public:
    explicit DirectoryLock(const QString& directory)
        : fd(::open(QFile::encodeName(directory).constData(), O_DIRECTORY | O_NOFOLLOW | O_RDONLY | O_CLOEXEC)),
          missing(fd < 0 && errno == ENOENT) {}
    ~DirectoryLock() {
        if (fd >= 0)
            ::close(fd);
    }
    bool doesNotExist() const { return missing; }
    bool acquire() const {
        struct stat info {};
        return fd >= 0 && ::fstat(fd, &info) == 0 && info.st_uid == ::geteuid() && !(info.st_mode & 0022) &&
               ::flock(fd, LOCK_EX | LOCK_NB) == 0;
    }

  private:
    Q_DISABLE_COPY(DirectoryLock)
    int fd;
    bool missing;
};

// Fixed-width fields keep allocations bounded even if the cache is corrupt.
constexpr quint32 magic = 0x43504831; // CPH1
constexpr qint64 maxFileSize = 4 + maxMounts * (32 + 4 + maxPoints * 32);

bool load(const QString& path, History& history) {
    const int fd = ::open(QFile::encodeName(path).constData(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0)
        return errno == ENOENT;
    QFile file;
    if (!file.open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) {
        ::close(fd);
        return false;
    }
    struct stat info {};
    if (::fstat(fd, &info) || !S_ISREG(info.st_mode) || info.st_uid != ::geteuid() || (info.st_mode & 0077) || info.st_size > maxFileSize)
        return false;
    QDataStream stream(file.read(maxFileSize + 1));
    quint32 signature = 0;
    stream >> signature;
    if (signature != magic)
        return false;
    while (!stream.atEnd()) {
        QByteArray key(32, '\0');
        if (history.size() >= maxMounts || stream.readRawData(key.data(), 32) != 32)
            return false;
        const QString id = QString::fromLatin1(key.toHex());
        quint32 count = 0;
        stream >> count;
        if (!count || count > maxPoints || history.contains(id))
            return false;
        auto& series = history[id];
        for (quint32 i = 0; i < count; ++i) {
            CapacityPoint p;
            stream >> p.wallMs >> p.monotonicMs >> p.total >> p.available;
            if (stream.status() != QDataStream::Ok || !valid(p) ||
                (!series.isEmpty() && (p.wallMs <= series.last().wallMs || p.monotonicMs <= series.last().monotonicMs)))
                return false;
            series.append(p);
        }
    }
    return stream.status() == QDataStream::Ok;
}

bool save(const QString& path, const History& history) {
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || !file.setPermissions(QFile::ReadOwner | QFile::WriteOwner))
        return false;
    QDataStream stream(&file);
    stream << magic;
    for (auto it = history.cbegin(); it != history.cend(); ++it) {
        const auto key = QByteArray::fromHex(it.key().toLatin1());
        if (stream.writeRawData(key.constData(), 32) != 32)
            return false;
        stream << quint32(it->size());
        for (const auto& p : it.value())
            stream << p.wallMs << p.monotonicMs << p.total << p.available;
    }
    return stream.status() == QDataStream::Ok && file.commit();
}

} // namespace

CapacityHistory::CapacityHistory(QString directory)
    : m_directory(directory.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) : directory) {}

CapacityTrend CapacityHistory::record(const QString& id, quint64 total, quint64 available, bool persist) {
    timespec ts{};
    if (::clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return {};
    return recordAt(id, {QDateTime::currentMSecsSinceEpoch(), ts.tv_sec * 1000LL + ts.tv_nsec / 1000000, total, available}, persist);
}

CapacityTrend CapacityHistory::recordAt(const QString& id, CapacityPoint point, bool persist) {
    if (!validKey(id) || !valid(point))
        return {};
    if (!persist)
        return append(m_memory, id, point);

    // Keep opt-in data separate. Never flush earlier, unrecorded observations when enabling persistence.
    History disk;
    if (QDir::isAbsolutePath(m_directory) && QDir().mkpath(m_directory)) {
        const DirectoryLock lock(m_directory);
        const auto path = QDir(m_directory).filePath(fileName);
        if (lock.acquire() && load(path, disk)) {
            auto trend = append(disk, id, point);
            trend.storageError = !save(path, disk);
            return trend;
        }
    }
    CapacityTrend trend;
    trend.storageError = true;
    return trend;
}

bool CapacityHistory::clear() {
    m_memory.clear();
    if (!QDir::isAbsolutePath(m_directory))
        return false;
    const DirectoryLock lock(m_directory);
    if (!lock.acquire())
        return lock.doesNotExist();
    const auto path = QDir(m_directory).filePath(fileName);
    return ::unlink(QFile::encodeName(path).constData()) == 0 || errno == ENOENT;
}

} // namespace Storage
