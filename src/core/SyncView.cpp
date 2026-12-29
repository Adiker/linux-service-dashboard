#include "SyncView.h"

#include <QLocale>

using namespace Sync;

namespace {
QString percent(double value) {
    if (value > 0 && value < 0.1)
        return "<" + QLocale().toString(0.1, 'f', 1) + "%";
    if (value < 100 && value > 99.9)
        return ">" + QLocale().toString(99.9, 'f', 1) + "%";
    return QLocale().toString(value, 'f', value == int(value) ? 0 : 1) + "%";
}

QString timestamp(const QDateTime& when) {
    return when.isValid() ? when.toString(Qt::ISODate) : QStringLiteral("—");
}
} // namespace

QString SyncView::state(const Sample& sample) {
    switch (sample.read) {
    case Read::Unconfigured:
        return tr("Not configured");
    case Read::Locked:
        return tr("Credentials required");
    case Read::Pending:
        return tr("Reading…");
    case Read::Denied:
        return tr("Access denied");
    case Read::Unavailable:
        return tr("Unavailable");
    case Read::Timeout:
        return tr("Timed out");
    case Read::Redirect:
        return tr("Redirect blocked");
    case Read::TooLarge:
        return tr("Response too large");
    case Read::Invalid:
        return tr("Invalid response");
    case Read::Missing:
        return tr("Resource not found");
    case Read::LocalPaused:
        return tr("Local folder paused");
    case Read::Fresh:
        break;
    }
    switch (sample.evidence.state) {
    case State::Idle:
        return tr("Idle");
    case State::Active:
        return sample.source == Source::Local ? tr("Syncing") : tr("Active");
    case State::Scanning:
        return tr("Scanning");
    case State::Paused:
        return tr("Paused");
    case State::Error:
        return tr("Folder error");
    case State::NotSharing:
        return tr("Not sharing");
    case State::Waiting:
        return tr("Waiting");
    case State::Sharing:
        return tr("Sharing");
    case State::Unknown:
        return tr("Unknown");
    }
    return {};
}

QString SyncView::details(const Sample& sample) {
    if (sample.read == Read::Unconfigured)
        return tr("Optional local monitoring");
    if (sample.read == Read::Locked || (sample.read == Read::Denied && !sample.stale()))
        return tr("Re-enter credentials to resume monitoring.");
    if (!sample.measuredAt.isValid())
        return {};
    QStringList fields;
    const auto& e = sample.evidence;
    const auto count = [&](const QString& label, std::optional<qint64> value) {
        if (value)
            fields << label.arg(QLocale().toString(*value));
    };
    if (sample.read == Read::Denied)
        fields << tr("Re-enter credentials to resume monitoring.");
    if (sample.stale()) {
        auto previous = sample;
        previous.read = Read::Fresh;
        fields << tr("Last sample: %1").arg(state(previous));
        if (e.percent)
            fields << tr("Previous byte match: %1").arg(percent(*e.percent));
    }
    if (sample.source == Source::Transfers) {
        count(tr("Active transfers: %1"), e.transfers);
        count(tr("Active checks: %1"), e.checks);
        count(tr("Cumulative bytes: %1"), e.bytes);
        count(tr("Cumulative errors: %1"), e.errors);
    } else if (sample.source == Source::Jobs) {
        if (e.jobs)
            count(tr("Other active RC calls: %1"), e.jobs);
        else
            fields << tr("No reliable running IDs");
    } else {
        count(tr("Global bytes: %1"), e.globalBytes);
        count(tr("Needed bytes: %1"), e.needBytes);
        count(tr("Needed items: %1"), e.needItems);
        count(tr("Pending deletions: %1"), e.needDeletes);
        count(tr("Receive-only changes: %1"), e.receiveOnlyItems);
        count(tr("Folder errors: %1"), e.errors);
        if (sample.source == Source::Peer && e.state == State::Unknown)
            fields << tr("Peer sharing unconfirmed");
    }
    return fields.join(" · ");
}

CenterRecord SyncView::record(const Sample& sample) {
    const bool local = sample.source == Source::Local;
    const bool folder = local || sample.source == Source::Peer;
    const QString provider = folder ? "Syncthing" : "rclone RC";
    QString name = provider, source = provider, group = provider;
    if (sample.port) {
        if (folder) {
            group = local ? tr("Syncthing · Local") : tr("Syncthing · Peer");
            name = local ? tr("%1 · local").arg(sample.folder) : tr("%1 · peer").arg(sample.folder);
            source += local ? " /db/status" : " /db/completion";
            if (local && sample.evidence.checkPaused)
                source += " + /db/completion";
            if (!sample.device.isEmpty())
                source += " · " + sample.device;
        } else {
            const bool transfers = sample.source == Source::Transfers;
            name = transfers ? tr("Transfer activity") : tr("RC calls");
            source += transfers ? " /core/stats" : " /job/list";
        }
        source += " · 127.0.0.1:" + QString::number(sample.port);
    }
    CenterRecord row;
    row.id = sample.id();
    row.groups = {group};
    const auto status = sample.stale() ? tr("Stale · %1").arg(state(sample)) : state(sample);
    const auto measured = sample.read == Read::Fresh ? sample.evidence.percent : std::nullopt;
    row.cells = {name, status, measured ? percent(*measured) : QStringLiteral("—"), timestamp(sample.measuredAt), source, details(sample)};
    if (measured)
        row.meta["bytePercent"] = *measured;
    row.attention = sample.read == Read::Fresh && sample.evidence.state == State::Error;
    return row;
}

CenterSnapshot SyncView::compose(const QList<Sample>& samples, const QVector<CenterRecord>& inventory, const CenterSnapshot& services,
                                 const CenterSnapshot& mounts, QDateTime previousSuccess) {
    CenterSnapshot result;
    result.headers = {tr("Name"), tr("State"), tr("Byte match"), tr("Last sample"), tr("Source"), tr("Details")};
    // A cached service refresh must never advance a folder's timestamp. The
    // summary can be no newer than the oldest contributing successful read.
    QStringList failures;
    QDateTime oldest;
    bool waiting = false;
    const auto include = [&](QDateTime time) {
        if (!time.isValid())
            waiting = true;
        else if (!oldest.isValid() || time < oldest)
            oldest = time;
    };
    for (const auto& sample : samples) {
        result.rows.append(record(sample));
        if (sample.read == Read::Unconfigured || sample.read == Read::LocalPaused)
            continue;
        if (sample.read == Read::Pending || sample.read == Read::Locked)
            waiting = true;
        else if (sample.read != Read::Fresh)
            failures << (sample.folder.isEmpty() ? QStringLiteral("rclone RC") : QStringLiteral("Syncthing"));
        else
            include(sample.measuredAt);
    }
    const bool useServices = centerModuleEnabled("systemd");
    const bool useMounts = centerModuleEnabled("mounts");
    for (const auto& id : {QStringLiteral("systemd"), QStringLiteral("mounts")}) {
        if (id == "systemd" ? !useServices : !useMounts)
            continue;
        const auto& snapshot = id == "systemd" ? services : mounts;
        if (!snapshot.error.isEmpty())
            failures << centerTitle(id);
        else
            include(snapshot.lastSuccess);
    }
    for (auto row : inventory) {
        const bool mount = row.meta.contains("path");
        if ((mount ? !useMounts : !useServices) || row.id == "sync-unknown")
            continue;
        const auto& snapshot = mount ? mounts : services;
        const auto status = snapshot.error.isEmpty() ? row.cells.value(1) : tr("Stale · %1").arg(row.cells.value(1));
        row.groups = {mount ? tr("Mounts") : tr("Services")};
        row.cells = {row.cells.value(0),
                     status,
                     "—",
                     timestamp(snapshot.lastSuccess),
                     mount ? row.cells.value(2) : "systemd · " + row.cells.value(2),
                     row.cells.value(3)};
        result.rows.append(row);
    }
    failures.removeDuplicates();
    if (!failures.isEmpty())
        result.error = tr("Incomplete readings from %1").arg(failures.join(", "));
    if (!waiting)
        result.lastSuccess = failures.isEmpty() ? oldest : previousSuccess;
    return result;
}
