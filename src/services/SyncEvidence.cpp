#include "SyncEvidence.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <algorithm>
#include <cmath>

namespace Sync {
namespace {
// Missing is distinct from an explicit zero and from a malformed counter.
bool counter(const QJsonValue& value, std::optional<qint64>& result) {
    if (value.isUndefined())
        return true;
    const auto n = value.toInteger(-1);
    if (n < 0)
        return false;
    result = n;
    return true;
}

bool folderCounts(const QJsonObject& o, Evidence& e) {
    return counter(o["globalBytes"], e.globalBytes) && counter(o["needBytes"], e.needBytes) && counter(o["needDeletes"], e.needDeletes) &&
           (!e.globalBytes || !e.needBytes || *e.needBytes <= *e.globalBytes);
}

State localState(const QString& state) {
    if (state == "idle")
        return State::Idle;
    if (state == "syncing")
        return State::Active;
    if (state == "scanning")
        return State::Scanning;
    if (state == "scan-waiting" || state == "sync-waiting" || state == "sync-preparing" || state == "clean-waiting")
        return State::Waiting;
    if (state == "paused")
        return State::Paused;
    if (state == "error")
        return State::Error;
    // The empty state can indicate a stopped or starting folder, including paused folders.
    return State::Unknown;
}

std::optional<Evidence> local(const QJsonObject& o) {
    Evidence e;
    std::optional<qint64> matching, pullErrors;
    if (!o["state"].isString() || (o.contains("error") && !o["error"].isString()) || (o.contains("invalid") && !o["invalid"].isString()) ||
        !folderCounts(o, e) || !counter(o["inSyncBytes"], matching) || !counter(o["needTotalItems"], e.needItems) ||
        !counter(o["receiveOnlyTotalItems"], e.receiveOnlyItems) || !counter(o["errors"], e.errors) ||
        !counter(o["pullErrors"], pullErrors))
        return std::nullopt;
    // Syncthing reports the same count under two names. Never add them
    // together or let a conflicting zero conceal an error.
    e.errors = std::max(e.errors, pullErrors);
    e.state = localState(o["state"].toString());
    if (!o["error"].toString().isEmpty() || !o["invalid"].toString().isEmpty() || e.errors.value_or(0) > 0)
        e.state = State::Error;
    e.checkPaused = e.state == State::Unknown && o["state"].toString().isEmpty();
    if (!matching || !e.globalBytes)
        return e;
    if (*matching > *e.globalBytes || (e.needBytes && *matching != *e.globalBytes - *e.needBytes))
        return std::nullopt;

    // /db/status: localBytes also counts divergent copies. Even a full byte
    // match can leave metadata, deletions or receive-only changes outstanding.
    if (*e.globalBytes == 0 || e.state == State::Unknown || e.state == State::Paused || e.state == State::Error)
        return e;
    if (*matching == *e.globalBytes && (e.needItems.value_or(0) || e.needDeletes.value_or(0) || e.receiveOnlyItems.value_or(0)))
        return e;
    const double ratio = double(*matching) / *e.globalBytes;
    if (ratio < 1.0 || *matching == *e.globalBytes)
        e.percent = 100.0 * ratio;
    return e;
}

std::optional<Evidence> peer(const QJsonObject& o) {
    Evidence e;
    const auto remote = o["remoteState"];
    const auto completion = o["completion"];
    if ((!remote.isUndefined() && !remote.isString()) || (remote.isUndefined() && completion.isUndefined()) || !folderCounts(o, e) ||
        !counter(o["needItems"], e.needItems))
        return std::nullopt;
    const double pct = completion.toDouble(-1);
    if (!completion.isUndefined() && (pct < 0 || pct > 100))
        return std::nullopt;

    // A disconnected device (or pre-1.20 API) can still report cached counts.
    // Expose neither those counts nor their percentage as current peer data.
    if (remote != "valid") {
        if (remote == "paused")
            return Evidence{State::Paused};
        if (remote == "notSharing")
            return Evidence{State::NotSharing};
        return Evidence{};
    }
    e.state = State::Sharing;
    if (completion.isUndefined() || !e.globalBytes.value_or(0) || !e.needBytes)
        return e;
    // Syncthing's setCompletionPct() substitutes 95 for pending deletions
    // when zero bytes remain. There is no byte progress to measure there.
    if (*e.needBytes == 0 && (e.needItems.value_or(0) || e.needDeletes.value_or(0)))
        return e;
    const double expected = 100.0 * (1.0 - double(*e.needBytes) / *e.globalBytes);
    if (std::abs(pct - expected) > 1e-6 || (pct == 100 && *e.needBytes != 0) || (pct == 0 && *e.needBytes != *e.globalBytes))
        return std::nullopt;
    e.percent = pct;
    return e;
}

std::optional<Evidence> transfers(const QJsonObject& o) {
    Evidence e;
    const auto transferring = o["transferring"], checking = o["checking"];
    if (!counter(o["bytes"], e.bytes) || !counter(o["errors"], e.errors) || (!transferring.isUndefined() && !transferring.isArray()) ||
        (!checking.isUndefined() && !checking.isArray()))
        return std::nullopt;
    const auto files = transferring.toArray(), checks = checking.toArray();
    for (const auto& file : files)
        if (!file.toObject()["name"].isString())
            return std::nullopt;
    for (const auto& check : checks)
        if (!check.isString())
            return std::nullopt;
    // Full /core/stats omits empty activity arrays. Validate its baseline
    // counters before treating omitted arrays as evidence of inactivity.
    const bool full = e.bytes && e.errors;
    if (!full && transferring.isUndefined() && checking.isUndefined())
        return std::nullopt;
    if (full || !transferring.isUndefined())
        e.transfers = files.size();
    if (full || !checking.isUndefined())
        e.checks = checks.size();
    if (!files.isEmpty() || !checks.isEmpty())
        e.state = State::Active;
    else if (e.transfers && e.checks)
        e.state = State::Idle;
    return e;
}

std::optional<Evidence> jobs(const QJsonObject& o, const QByteArray& jobId) {
    Evidence e;
    // Legacy jobids includes completed calls. Only runningIds (1.72+)
    // can identify activity, and the poll itself is one of those calls.
    const auto running = o["runningIds"];
    if (running.isUndefined() && o["jobids"].isArray())
        return e;
    if (!running.isArray())
        return std::nullopt;
    QSet<qint64> ids;
    const auto list = running.toArray();
    for (const auto& value : list) {
        const auto id = value.toInteger(-1);
        if (id <= 0 || ids.contains(id))
            return std::nullopt;
        ids.insert(id);
    }
    const auto ownId = jobId.toLongLong();
    if (jobId != QByteArray::number(ownId) || !ids.remove(ownId))
        return e;
    e.jobs = ids.size();
    e.state = ids.isEmpty() ? State::Idle : State::Active;
    return e;
}
} // namespace

std::optional<Evidence> parse(Source source, const QByteArray& json, const QByteArray& jobId) {
    if (json.size() > maxResponseBytes)
        return std::nullopt;
    const auto doc = QJsonDocument::fromJson(json);
    if (!doc.isObject())
        return std::nullopt;
    switch (source) {
    case Source::Local:
        return local(doc.object());
    case Source::Peer:
        return peer(doc.object());
    case Source::Transfers:
        return transfers(doc.object());
    case Source::Jobs:
        return jobs(doc.object(), jobId);
    }
    return std::nullopt;
}
} // namespace Sync
