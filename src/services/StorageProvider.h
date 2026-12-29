#pragma once
#include "../core/CenterTypes.h"
#include "StorageIo.h"
#include "StorageWorker.h"

#include <QFutureWatcher>
#include <QTimer>
#include <functional>
class QProcess;

namespace Storage {
struct Discovery {
    MountList mounts;
    IoSample io;
};

enum class ReadingState { Waiting, Current, Stale, Failed, TimedOut };
struct Reading {
    ReadingState state = ReadingState::Waiting;
    Capacity capacity;
    QDateTime measured;
};

// Only the visible explorer owns sampling demand. Search/overview are projections.
class Provider : public QObject {
    Q_OBJECT
  public:
    using Discover = std::function<Discovery()>;
    explicit Provider(QObject* parent = nullptr, Discover discover = {}, QString executable = {});
    ~Provider() override;
    void setActive(bool visible);
    void refresh();
    void watch(const QString& id);
    void investigate(const QString& id, const QByteArray& relative, bool deleted);
    void cancel();
    void clearHistory();
    bool active() const;
    bool busy() const { return m_worker; }
    bool scanning() const { return busy() && !m_aborted && m_request == Request::Scan; }
    QString watching() const { return m_watch; }
    Mount mount(const QString& id) const;
    Reading reading(const QString& id) const { return m_readings.value(id); }
    const IoReport& io() const { return m_io; }
    const CapacityTrend& trend() const { return m_trend; }
    const ScanResult& result() const { return m_result; }
    QString scanId() const { return m_scanId; }
    QString scanPath() const { return QString::fromUtf8(m_path); }
    bool valid() const { return m_mounts.valid; }
  signals:
    void snapshotReady(const QStringList& headers, const QVector<CenterRecord>& rows, const QString& error);
    void detailsChanged();
    void cleared(bool success);

  private:
    void publish();
    void start(Request request, const QString& id, bool option);
    void abort(bool timeout);
    void finish(bool success);
    void consume();
    void stale();
    QTimer m_tick, m_deadline, m_discoveryDeadline;
    QDateTime m_started;
    bool m_active = false, m_aborted = false, m_persist = false;
    int m_generation = 0, m_pending = 0;
    Discover m_discover;
    QString m_executable, m_watch, m_scanId, m_jobId;
    QFutureWatcher<Discovery> m_discovery;
    MountList m_mounts;
    IoSample m_previous;
    IoReport m_io;
    QHash<QString, Reading> m_readings;
    CapacityHistory m_history;
    CapacityTrend m_trend;
    ScanResult m_result, m_baseline;
    quint64 m_scanGeneration = 0;
    QByteArray m_path, m_buffer;
    QProcess* m_worker = nullptr;
    Request m_request = Request::Measure;
    Reply m_reply;
};
} // namespace Storage
