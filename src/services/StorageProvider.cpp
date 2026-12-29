#include "StorageProvider.h"

#include <QCoreApplication>
#include <QLocale>
#include <QProcess>
#include <QSettings>
#include <QtConcurrentRun>

namespace Storage {
Provider::Provider(QObject* parent, Discover discover, QString executable)
    : QObject(parent), m_discover(discover ? std::move(discover) : [] { return Discovery{readMounts(), readIo()}; }),
      m_executable(executable.isEmpty() ? QCoreApplication::applicationFilePath() : executable) {
    m_tick.setInterval(5000);
    connect(&m_tick, &QTimer::timeout, this, &Provider::refresh);
    m_discoveryDeadline.setSingleShot(true);
    m_discoveryDeadline.setInterval(10000);
    connect(&m_discoveryDeadline, &QTimer::timeout, this, [this] {
        // A delayed proc/sysfs read still owns its slot. Reject its eventual result.
        ++m_generation;
        m_previous = {};
        m_io = {};
        m_mounts.valid = false;
        if (scanning())
            cancel();
        watch({});
    });
    m_deadline.setSingleShot(true);
    connect(&m_deadline, &QTimer::timeout, this, [this] { abort(true); });
    connect(&m_discovery, &QFutureWatcher<Discovery>::finished, this, [this] {
        m_discoveryDeadline.stop();
        if (!active()) {
            setActive(false);
            return;
        }
        if (m_pending != m_generation) {
            refresh();
            return;
        }
        const auto age = m_started.msecsTo(QDateTime::currentDateTime());
        const auto d = age >= 0 && age <= m_discoveryDeadline.interval() ? m_discovery.result() : Discovery{};
        m_io = compareIo(m_previous, d.io);
        m_previous = d.io;
        if (d.mounts.valid) {
            m_mounts = d.mounts;
            m_readings.removeIf([this](auto it) { return !mount(it.key()).local; });
        } else {
            m_mounts.valid = false;
            stale();
        }
        if (!m_watch.isEmpty() && !mount(m_watch).local)
            watch({});
        if (!m_scanId.isEmpty() && !mount(m_scanId).local) {
            if (scanning())
                cancel();
            m_scanId.clear();
            m_result = {};
            m_baseline = {};
        }
        if (!m_watch.isEmpty() && !busy())
            start(Request::Measure, m_watch, QSettings().value("storage/keepHistory", false).toBool());
        publish();
    });
}

Provider::~Provider() {
    // QProcess destruction waits for exit. Never join a task stuck in uninterruptible kernel I/O.
    if (m_worker) {
        m_worker->disconnect(this);
        m_worker->kill();
    }
}

bool Provider::active() const {
    return m_active && centerModuleEnabled("storage");
}

Mount Provider::mount(const QString& id) const {
    if (m_mounts.valid)
        for (const auto& m : m_mounts.rows)
            if (m.id == id)
                return m;
    return {};
}

void Provider::stale() {
    for (auto& reading : m_readings)
        if (reading.state == ReadingState::Current)
            reading.state = ReadingState::Stale;
}

void Provider::setActive(bool visible) {
    visible = visible && centerModuleEnabled("storage");
    if (visible == m_active)
        return;
    m_active = visible;
    ++m_generation;
    if (visible) {
        m_tick.start();
        refresh();
    } else {
        m_tick.stop();
        m_discoveryDeadline.stop();
        cancel();
        m_watch.clear();
        m_scanId.clear();
        m_path.clear();
        m_result = {};
        m_baseline = {};
        m_trend = {};
        m_previous = {};
        m_io = {};
        stale();
        if (m_mounts.valid || !m_mounts.rows.isEmpty())
            publish();
    }
}

void Provider::refresh() {
    if (!active()) {
        setActive(false);
        return;
    }
    if (!m_watch.isEmpty()) {
        const auto last = reading(m_watch);
        const auto age = last.measured.msecsTo(QDateTime::currentDateTime());
        if (last.state == ReadingState::Current && (age < 0 || age > 15000))
            watch({});
    }
    if (m_discovery.isRunning())
        return;
    m_started = QDateTime::currentDateTime();
    m_discoveryDeadline.start();
    m_pending = m_generation;
    m_discovery.setFuture(QtConcurrent::run(m_discover));
}

void Provider::watch(const QString& id) {
    if (!id.isEmpty() && (!active() || busy() || !mount(id).local))
        return;
    if (busy() && m_request == Request::Measure)
        cancel();
    stale();
    m_watch = id;
    m_trend = {};
    if (!id.isEmpty())
        start(Request::Measure, id, QSettings().value("storage/keepHistory", false).toBool());
    publish();
}

void Provider::investigate(const QString& id, const QByteArray& relative, bool deleted) {
    if (!active() || busy() || !mount(id).local || relative.isEmpty() || relative.size() >= 4096)
        return;
    // Exclusive worker. Never resume an automatic probe after a blocked scan.
    if (!m_watch.isEmpty())
        watch({});
    m_baseline = id == m_scanId && relative == m_path ? m_result : ScanResult{};
    m_result = {};
    m_scanId = id;
    m_path = relative;
    start(Request::Scan, id, deleted);
}

void Provider::clearHistory() {
    if (active() && !busy()) {
        watch({});
        m_readings.clear();
        m_history = CapacityHistory();
        publish();
        start(Request::Clear, {}, false);
    }
}

void Provider::start(Request kind, const QString& id, bool option) {
    m_request = kind;
    m_jobId = id;
    m_persist = option;
    m_buffer.clear();
    m_reply = {};
    m_aborted = false;
    // Keep a single slot occupied until the OS has actually reaped the process,
    // even if kill() cannot wake a blocked filesystem driver.
    m_worker = new QProcess;
    connect(m_worker, &QProcess::finished, m_worker, &QObject::deleteLater);
    connect(m_worker, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        consume();
        finish(code == 0 && status == QProcess::NormalExit);
    });
    connect(m_worker, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            m_worker->deleteLater();
            finish(false);
        }
    });
    connect(m_worker, &QProcess::readyReadStandardOutput, this, &Provider::consume);
    m_worker->setStandardErrorFile(QProcess::nullDevice());
    m_deadline.start(kind == Request::Scan ? 6500 : 2500);
    m_worker->start(m_executable, {"--storage-worker"});
    if (m_worker) {
        m_worker->write(request(kind, id, kind == Request::Scan ? m_path : QByteArray{}, option));
        m_worker->closeWriteChannel();
    }
    emit detailsChanged();
}

void Provider::consume() {
    m_buffer += m_worker->readAllStandardOutput();
    while (m_buffer.contains('\n')) {
        auto n = m_buffer.indexOf('\n');
        m_reply = decodeReply(m_buffer.left(n));
        m_buffer.remove(0, n + 1);
        if (!m_aborted && active() && scanning()) {
            m_result = m_reply.scan;
            emit detailsChanged();
        }
    }
    if (m_buffer.size() > 32768)
        abort(true);
}

void Provider::cancel() {
    abort(false);
}

void Provider::abort(bool timeout) {
    if (!busy() || m_aborted)
        return;
    m_deadline.stop();
    m_aborted = true;
    m_worker->kill();
    if (m_request == Request::Scan) {
        m_result.state = timeout ? ScanState::Partial : ScanState::Cancelled;
        m_result.timedOut = timeout;
    } else if (m_request == Request::Measure) {
        if (timeout)
            m_readings[m_jobId].state = ReadingState::TimedOut;
        m_watch.clear();
        m_trend = {};
        stale();
        publish();
    } else {
        emit cleared(false);
    }
    emit detailsChanged();
}

void Provider::finish(bool success) {
    m_deadline.stop();
    m_worker = nullptr;
    success = success && m_reply.ok;
    if (!m_aborted && active()) {
        if (m_request == Request::Clear) {
            emit cleared(success);
        } else if (m_request == Request::Scan) {
            if (!success)
                m_result = {};
            else if (m_reply.mountGeneration == m_scanGeneration)
                compareScans(m_baseline, m_result);
            m_scanGeneration = m_reply.mountGeneration;
            m_baseline = {};
        } else if (m_jobId == m_watch && mount(m_watch).local) {
            auto& reading = m_readings[m_watch];
            if (success) {
                const auto c = m_reply.capacity;
                reading = {ReadingState::Current, c, QDateTime::currentDateTime()};
                m_trend = m_persist ? m_reply.trend : m_history.record(historyKey(m_watch, m_reply.mountGeneration), c.total, c.available);
            } else {
                reading.state = ReadingState::Failed;
                m_watch.clear();
                m_trend = {};
            }
            publish();
        }
    }
    emit detailsChanged();
}

void Provider::publish() {
    const auto bytes = [](quint64 n) { return QLocale().formattedDataSize(qint64(n), 2); };
    QVector<CenterRecord> rows;
    for (const auto& m : m_mounts.rows) {
        auto r = reading(m.id);
        const auto c = r.capacity;
        const bool current = r.state == ReadingState::Current;
        const bool low = current && m.writable && (c.lowBytes() || c.lowInodes());
        QString status = m.local ? tr("Select to watch") : tr("Unsupported");
        if (current)
            status = !m.writable ? tr("Read-only") : c.lowBytes() ? tr("Low space") : c.lowInodes() ? tr("Low inodes") : tr("Watching");
        else if (r.state == ReadingState::Stale)
            status = tr("Stale");
        else if (r.state == ReadingState::TimedOut)
            status = tr("Timed out");
        else if (r.state == ReadingState::Failed)
            status = tr("Unavailable");
        const QString dash = "—";
        const bool known = r.measured.isValid();
        const auto available = known ? bytes(c.available) : dash;
        const auto fraction = known ? QLocale().toString(100.0 * c.available / c.total, 'f', 1) + "%" : dash;
        const auto inodes = c.inodes ? QLocale().toString(100.0 * c.availableInodes / c.inodes, 'f', 1) + "%" : dash;
        rows.append(
            {m.id,
             {QString::fromUtf8(m.target), status, available, fraction, inodes, QString::fromLatin1(m.device), QString::fromLatin1(m.type),
              known ? bytes(c.total) : dash, known ? bytes(c.free) : dash, known ? bytes(c.free - c.available) : dash,
              QString::number(m.aliases), known ? QLocale().toString(r.measured, QLocale::ShortFormat) : dash},
             {},
             {},
             low});
    }
    emit snapshotReady({tr("Mount"), tr("State"), tr("Available"), tr("Space left"), tr("Inodes left"), tr("Device"), tr("Type"),
                        tr("Capacity"), tr("Free"), tr("Withheld"), tr("Aliases"), tr("Last read")},
                       rows, m_mounts.valid ? QString() : tr("Mount list unavailable"));
    emit detailsChanged();
}
} // namespace Storage
