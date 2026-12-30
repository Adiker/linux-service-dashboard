#include "IncidentProvider.h"

#include <QDeadlineTimer>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QThreadPool>
#include <QTimeZone>
#include <QtConcurrentRun>
#include <algorithm>
#include <utility>

namespace {
constexpr int BootLimit = 32;
struct Result {
    QVector<Incidents::Boot> boots;
    Incidents::Timeline timeline;
    QString warning;
};
struct Output {
    QByteArray data, errors;
    bool started = false, timedOut = false, truncated = false, failed = false;
};

bool validId(const QString& id) {
    static const QRegularExpression pattern(R"(\A[0-9a-f]{32}\z)");
    return pattern.match(id).hasMatch();
}

// Worker thread only. Drain both pipes *during* waitForFinished, including stderr-only floods.
// The extra record distinguishes an exact fit from a cut-off page.
Output run(const QStringList& arguments, bool list, QDeadlineTimer deadline, const std::atomic_bool& cancelled) {
    Output out;
    if (cancelled || deadline.hasExpired()) {
        out.timedOut = true;
        return out;
    }
    QProcess process;
    auto env = QProcessEnvironment::systemEnvironment();
    env.insert("LC_ALL", "C.UTF-8");
    env.insert("SYSTEMD_COLORS", "0");
    env.insert("SYSTEMD_PAGER", "");
    process.setProcessEnvironment(env);
    process.setStandardInputFile(QProcess::nullDevice());

    int records = 0;
    auto drain = [&] {
        auto append = [&](QByteArray& target, const QByteArray& data, int limit) {
            const qsizetype remaining = limit - target.size();
            target += data.left(remaining);
            out.truncated |= data.size() > remaining;
        };
        auto bytes = process.readAllStandardOutput();
        if (out.truncated)
            bytes.clear();
        if (!list) {
            qsizetype offset = 0;
            while (records < Incidents::RecordLimit) {
                const auto newline = bytes.indexOf('\n', offset);
                if (newline < 0)
                    break;
                offset = newline + 1;
                ++records;
            }
            if (records == Incidents::RecordLimit && bytes.size() > offset) {
                out.truncated = true;
                bytes.truncate(offset);
            }
        }
        append(out.data, bytes, list ? 64 * 1024 : Incidents::ByteLimit);
        append(out.errors, process.readAllStandardError(), 16 * 1024);
        out.timedOut |= deadline.hasExpired();
        if (process.state() != QProcess::NotRunning && (cancelled || out.timedOut || out.truncated))
            process.kill();
    };
    QObject::connect(&process, &QProcess::readyReadStandardOutput, &process, drain);
    QObject::connect(&process, &QProcess::readyReadStandardError, &process, drain);
    process.start("journalctl", arguments);
    out.started = process.waitForStarted(int(deadline.remainingTime()));
    while (process.state() != QProcess::NotRunning) {
        out.timedOut |= deadline.hasExpired();
        if (cancelled || out.timedOut || out.truncated)
            process.kill();
        process.waitForFinished(25);
    }
    drain();
    out.failed = process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0;
    if (!list && (out.timedOut || out.truncated || out.failed))
        out.data.truncate(out.data.lastIndexOf('\n') + 1);
    return out;
}

QString status(const Output& out) {
    if (out.timedOut)
        return IncidentProvider::tr("Journal read timed out. Results may be incomplete.");
    if (!out.started)
        return IncidentProvider::tr("Cannot start journalctl. Check that it is installed.");
    if (out.truncated)
        return IncidentProvider::tr("Journal limit reached. Narrow the time range.");
    const auto errors = out.errors.toLower();
    if (errors.contains("permission") || errors.contains("access denied") || errors.contains("not seeing messages") ||
        errors.contains("insufficient privileges"))
        return IncidentProvider::tr("Limited journal permissions. Some or all entries may be hidden.");
    if (errors.contains("no journal files") || errors.contains("no journal boot") || errors.contains("no persistent journal") ||
        errors.contains("no such boot id") || errors.contains("failed to look up boot"))
        return IncidentProvider::tr("Journal or selected boot unavailable. Older boots may not have been retained.");
    if (out.failed)
        return IncidentProvider::tr("Journal read failed. Check the systemd version and boot availability.");
    if (!errors.trimmed().isEmpty())
        return IncidentProvider::tr("journalctl issued a warning. Results may be incomplete.");
    return {};
}

void parseBoots(const QByteArray& data, Result& result) {
    bool invalid = false;
    auto add = [&](int index, const QString& id, const QDateTime& end) {
        if (index > 0 || !validId(id) || !end.isValid() || end.toSecsSinceEpoch() <= 0 ||
            std::any_of(result.boots.cbegin(), result.boots.cend(),
                        [&](const auto& boot) { return boot.id == id || boot.index == index; })) {
            invalid = true;
            return;
        }
        if (index >= -BootLimit)
            result.boots.append({index, id, end});
    };
    if (data.trimmed().startsWith('[')) {
        const auto doc = QJsonDocument::fromJson(data);
        invalid = !doc.isArray();
        for (const auto& item : doc.array()) {
            const auto obj = item.toObject();
            const auto endUs = obj["last_entry"].toInteger();
            if (endUs <= 0 || endUs > 253402300799999999LL) {
                invalid = true;
                continue;
            }
            add(obj["index"].toInt(1), obj["boot_id"].toString(), QDateTime::fromMSecsSinceEpoch(endUs / 1000, QTimeZone::utc()));
        }
    } else {
        // Older systemd versions print the C locale table even with --output=json.
        static const QRegularExpression row(R"(^(-?\d+)\s+([0-9a-f]{32})\s+.*(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d) UTC$)");
        for (const auto& line : data.split('\n')) {
            const auto text = QString::fromUtf8(line.trimmed());
            if (text.isEmpty() || text.startsWith("IDX "))
                continue;
            const auto match = row.match(text);
            bool ok;
            const int index = match.captured(1).toInt(&ok);
            if (!match.hasMatch() || !ok) {
                invalid = true;
                continue;
            }
            add(index, match.captured(2), QDateTime::fromString(match.captured(3) + "Z", Qt::ISODate));
        }
    }
    std::sort(result.boots.begin(), result.boots.end(), [](const auto& a, const auto& b) { return a.index > b.index; });
    if (result.boots.size() > BootLimit) {
        result.boots.resize(BootLimit);
        if (result.warning.isEmpty())
            result.warning = IncidentProvider::tr("Showing only the %1 most recent boots.").arg(BootLimit);
    }
    if (result.warning.isEmpty() && (invalid || result.boots.isEmpty()))
        result.warning = IncidentProvider::tr("Some boot records are missing or unreadable.");
}

Result collect(bool list, const QString& id, const QDateTime& since, const QDateTime& until, int timeout,
               const std::atomic_bool& cancelled) {
    Result result;
    QStringList args{"--no-pager", "--output=json", "--reverse",
                     "--lines=" + QString::number((list ? BootLimit : Incidents::RecordLimit) + 1)};
    if (list) {
        args << "--list-boots" << "--utc";
    } else {
        if ((!id.isEmpty() && !validId(id)) || !since.isValid() || !until.isValid() || since > until || since.toSecsSinceEpoch() < 0) {
            result.warning = IncidentProvider::tr("Invalid boot or time range.");
            return result;
        }
        args << (id.isEmpty() ? QString("--boot") : "--boot=" + id) << "--since=@" + QString::number(since.toSecsSinceEpoch())
             << "--until=@" + QString::number(until.toSecsSinceEpoch()) + ".999999"
             << "--output-fields=MESSAGE,MESSAGE_ID,_TRANSPORT,_COMM,_PID,_UID,_SYSTEMD_UNIT,_SYSTEMD_USER_UNIT,UNIT,USER_UNIT,"
                "EXIT_CODE,EXIT_STATUS,ERRNO,COREDUMP_SIGNAL,COREDUMP_COMM,_EXE,SYSLOG_FACILITY";
    }
    const QDeadlineTimer deadline(timeout);
    auto out = run(args, list, deadline, cancelled);
    // Before systemd 236, the field projection option was not recognized.
    if (!list && out.failed && !out.timedOut && !out.truncated && out.data.isEmpty() && out.errors.contains("output-fields") &&
        (out.errors.contains("unrecognized option") || out.errors.contains("unknown option"))) {
        args.removeLast();
        out = run(args, false, deadline, cancelled);
    }
    if (cancelled)
        return {};
    result.warning = status(out);
    if (list) {
        parseBoots(out.data, result);
    } else {
        auto& timeline = result.timeline;
        timeline = Incidents::analyze(out.data, id);
        timeline.truncated |= out.truncated;
        if (result.warning.isEmpty() && (timeline.truncated || timeline.clipped || timeline.skipped))
            result.warning = IncidentProvider::tr("Some journal entries were skipped or shortened.");
    }
    return result;
}
} // namespace

IncidentProvider::IncidentProvider(QObject* parent, int timeoutMs) : QObject(parent), m_timeoutMs(qMax(1, timeoutMs)) {}
IncidentProvider::~IncidentProvider() {
    cancel();
}
bool IncidentProvider::busy() const {
    return m_pending.has_value() || (m_cancelled && !*m_cancelled);
}
void IncidentProvider::cancel() {
    m_pending.reset();
    if (m_cancelled)
        *m_cancelled = true;
}
void IncidentProvider::read(const QString& bootId, const QDateTime& since, const QDateTime& until) {
    submit({false, bootId, since, until});
}
void IncidentProvider::listBoots() {
    submit({true, {}, {}, {}});
}
void IncidentProvider::submit(const Request& request) {
    // At most one process and one replacement request. Even a finished worker may have a queued, now stale reply.
    if (m_cancelled) {
        cancel();
        m_pending = request;
        return;
    }
    m_cancelled = std::make_shared<std::atomic_bool>(false);
    auto* watcher = new QFutureWatcher<Result>(this);
    connect(watcher, &QFutureWatcher<Result>::finished, this, [this, watcher, list = request.list] {
        watcher->deleteLater();
        const auto cancelled = std::exchange(m_cancelled, {});
        if (const auto pending = std::exchange(m_pending, std::nullopt))
            return submit(*pending);
        if (*cancelled)
            return;
        const auto result = watcher->result();
        if (list)
            emit bootsReady(result.boots, result.warning);
        else
            emit timelineReady(result.timeline, result.warning);
    });
    // A slow storage discovery may occupy the entire global pool on a single-core host.
    // Share one dedicated slot. Destroying a page must never join a running journal process.
    static QThreadPool journalPool;
    journalPool.setMaxThreadCount(1);
    watcher->setFuture(QtConcurrent::run(&journalPool, [request, timeout = m_timeoutMs, cancelled = m_cancelled] {
        return collect(request.list, request.id, request.since, request.until, timeout, *cancelled);
    }));
}
