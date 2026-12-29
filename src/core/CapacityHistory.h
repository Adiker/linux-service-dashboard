#pragma once

#include <QHash>
#include <QString>
#include <QVector>

namespace Storage {

struct CapacityPoint {
    qint64 wallMs = 0;
    qint64 monotonicMs = 0;
    quint64 total = 0;
    quint64 available = 0;
};

enum class TrendState { Unavailable, Insufficient, Stale, Measured, Sustained };

struct CapacityTrend {
    TrendState state = TrendState::Unavailable;
    QVector<CapacityPoint> points;
    // Measured / Sustained only. Positive growth means less space available to this user.
    qint64 growthBytes = 0;
    double seconds = 0;
    double bytesPerSecond = 0;
    double secondsToFull = 0; // Sustained only
    bool storageError = false;
};

// One serialized worker per instance. IDs are lowercase SHA-256 digests scoped to the boot and mount.
class CapacityHistory {
  public:
    explicit CapacityHistory(QString directory = {});
    CapacityTrend record(const QString& opaqueId, quint64 total, quint64 available, bool persist = false);
    CapacityTrend recordAt(const QString& opaqueId, CapacityPoint point, bool persist = false);
    bool clear();

  private:
    QString m_directory;
    QHash<QString, QVector<CapacityPoint>> m_memory;
};

} // namespace Storage
