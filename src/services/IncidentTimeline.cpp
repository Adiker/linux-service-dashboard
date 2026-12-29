#include "IncidentTimeline.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QStringDecoder>
#include <algorithm>
#include <utility>

namespace Incidents {
namespace {
constexpr qint64 Minute = 60'000'000;
constexpr int LineLimit = 64 * 1024;
constexpr int MessageLimit = 4096;

struct Match {
    Kind kind = Kind::Count;
    QString source;
};

// Only the first line is matched. A stack trace, quoted log or injected newline
// must not turn a message from another subsystem into kernel evidence.
Match kernelEvent(const QString& line) {
    static const QRegularExpression oom(R"(^(?:(?:memory cgroup )?out of memory: kill(?:ed)? process \d+\b|oom-kill:constraint=))");
    static const QRegularExpression fault(R"(^(.{1,32})\[\d+\]: segfault at [a-f0-9]+\b)");
    static const QRegularExpression stall(
        R"(^(?:(?:nmi )?watchdog: )?(?:bug: )?(?:soft lockup - cpu#\d+ stuck for \d+s\b|)"
        R"((?:watchdog detected )?hard lockup on cpu[# ]\d+\b|info: task .{1,32}:\d+ blocked for more than \d+ seconds))");
    static const QRegularExpression gpu(R"(^((?:amdgpu|i915|xe|nouveau|drm)\b(?: [a-f0-9]{4}:[a-f0-9]{2}:[a-f0-9]{2}\.\d)?|)"
                                        R"(nvrm: xid \(pci:[a-f0-9:.]+\)|\[drm(?:[: ][^\]]{0,80})?\]\]?)(?::)? (?:amdgpu: )?)"
                                        R"((?:\[drm(?:[: ][^\]]{0,80})?\]\]? )?(?:\*error\* )?(?:79, )?)");
    static const QRegularExpression hang(
        R"(^(?:gpu (?:hang|hung)(?:$|[,:.!]| detected\b)|ring [\w.-]+ timeout(?:$|[,:.!])|gpu job timed out\b))");
    static const QRegularExpression reset(
        R"(^(?:gpu reset(?:\(\d+\))?(?:$|[.!]| (?:begin|succeeded|failed|in progress|end|requested|done)\b)|resetting (?:the )?gpu\b))");
    static const QRegularExpression lost(R"(^(?:gpu has fallen off the bus|(?:gpu )?device lost|gpu lost)(?:$|[,:.!]))");
    static const QRegularExpression io(
        R"(^(?:(?:blk_update_request|end_request|print_req_error): )?(?:buffer )?i/o error(?:,| on)? dev(?:ice)? ([\w.-]+))");
    static const QRegularExpression nvme(
        R"(^(?:nvme )?(nvme\d+(?:n\d+)?): (?:i/o .{0,180}\btimeout|controller (?:is down|not ready)|device not ready|)"
        R"(resetting controller|disabling device after reset failure|removing after probe failure|controller reset failed|pci function removed))");
    static const QRegularExpression ata(R"(^(ata\d+(?:\.\d+)?): (?:hard resetting link|soft resetting link|sata link down|failed command:|)"
                                        R"((?:hard|soft)reset failed|link is slow to respond|detaching|exception emask))");
    static const QRegularExpression usb(R"(^(usb \d+-[\d.]+): (usb disconnect\b|reset [\w +.-]{1,60} usb device\b))");
    if (line.startsWith("linux version ") && line.size() > 14 && line[14].isDigit())
        return {Kind::Boot, "kernel"};
    if (line.startsWith("kernel panic - not syncing:"))
        return {Kind::KernelPanic, "kernel"};
    if (stall.match(line).hasMatch())
        return {Kind::KernelStall, "kernel"};
    if (oom.match(line).hasMatch())
        return {Kind::KernelOom, "kernel"};
    if (const auto m = fault.match(line); m.hasMatch())
        return {Kind::Segfault, "kernel: " + m.captured(1)};
    if (const auto m = gpu.match(line); m.hasMatch()) {
        const auto device = m.captured(1);
        const auto detail = line.mid(m.capturedEnd());
        if (hang.match(detail).hasMatch())
            return {Kind::GpuHang, device};
        if (reset.match(detail).hasMatch())
            return {Kind::GpuReset, device};
        if (lost.match(detail).hasMatch())
            return {Kind::GpuLost, device};
    }
    if (const auto m = io.match(line); m.hasMatch())
        return {Kind::IoError, m.captured(1)};
    if (const auto m = nvme.match(line); m.hasMatch())
        return {Kind::Nvme, m.captured(1)};
    if (const auto m = ata.match(line); m.hasMatch())
        return {Kind::Ata, m.captured(1)};
    if (const auto m = usb.match(line); m.hasMatch())
        return {m.captured(2).startsWith("reset") ? Kind::UsbReset : Kind::UsbDisconnect, m.captured(1)};
    return {};
}

// A journal field can be null (over the journalctl JSON threshold), binary,
// repeated or otherwise malformed. Never coerce an array into an identity.
QString field(const QJsonObject& entry, const QString& key, int limit = 256) {
    const auto value = entry.value(key).toString();
    if (value.size() > limit || std::any_of(value.cbegin(), value.cend(), [](QChar c) { return !c.isPrint(); }))
        return {};
    return value;
}

// MESSAGE_ID, UNIT and SYSLOG_IDENTIFIER are client-supplied. Recognize manager
// IDs (systemd/sd-messages.h) only in the sending manager's own context.
Match managerEvent(const QJsonObject& entry, const QString& message, bool system) {
    const auto id = field(entry, "MESSAGE_ID");
    if (system && (id == "b07a249cd024414a82dd00cd181378ff" || message.startsWith("Startup finished in ")))
        return {Kind::Boot, "systemd"};
    static const QRegularExpression prefix(R"(^([\w@.:\\-]+\.(?:service|mount|scope|slice)): )");
    const auto match = prefix.match(message);
    QString unit = field(entry, system ? "UNIT" : "USER_UNIT");
    if (unit.isEmpty())
        unit = match.captured(1);
    const auto source = (system ? QString("system:") : "user@" + field(entry, "_UID") + ":") + unit;
    const auto detail = match.hasMatch() && unit == match.captured(1) ? message.mid(match.capturedEnd()) : message;
    if (!unit.isEmpty() && id == "d989611b15e44c9dbf31e3c81256e4ed")
        return {Kind::Oomd, source};
    if (!unit.isEmpty() && id == "fe6faa94e7774663a0da52717891d8ef")
        return {Kind::KernelOom, source};
    const bool failed =
        id == "be02cf6855d2428ba40df7e9d022f03d" || id == "d9b373ed55a64feb8242e02dbe79a49c" || detail.startsWith("Failed with result '");
    static const QRegularExpression exit(R"(^(?:Main|Control|Mount) process exited, code=(?:exited|killed|dumped), status=[1-9]\d{0,2}\b)");
    const auto status = field(entry, "EXIT_STATUS").toInt();
    const bool exited = !detail.endsWith(" (success)") &&
                        (exit.match(detail).hasMatch() || (id == "98e322203f7a4ed290d09fe03c09fe15" && status > 0 && status < 256));
    if (unit.endsWith(".mount") && (failed || detail.startsWith("Failed to mount ") || exited))
        return {Kind::MountFailure, source};
    if (!unit.endsWith(".service"))
        return {};
    if (failed || detail.startsWith("Failed to start ") || detail.startsWith("Start request repeated too quickly"))
        return {Kind::ServiceFailure, source};
    if (id == "5eb03494b6584870a536b337290809b3" || detail.startsWith("Scheduled restart job"))
        return {Kind::ServiceRestart, source};

    if (exited)
        return {Kind::ServiceExit, source};
    return {};
}

Match classify(const QJsonObject& entry, const QString& message) {
    const auto first = message.section('\n', 0, 0).trimmed();
    const auto unit = field(entry, "_SYSTEMD_UNIT");
    const auto exe = field(entry, "_EXE");
    const bool kernel = field(entry, "_TRANSPORT") == "kernel";
    // journald can send its own journal-file warning via /dev/kmsg. Verify
    // its trusted unit before excluding non-kernel syslog facilities below.
    if (unit == "systemd-journald.service" && first.startsWith("File ") &&
        first.contains(" corrupted or uncleanly shut down, renaming and replacing"))
        return {Kind::UncleanShutdown, unit};
    if (kernel) {
        // journald also attaches _TRANSPORT=kernel to user writes to /dev/kmsg.
        if (entry.contains("SYSLOG_FACILITY") && field(entry, "SYSLOG_FACILITY") != "0")
            return {};
        const auto event = kernelEvent(first.toLower());
        if (event.kind != Kind::Count)
            return event;
    } else {
        const bool system = field(entry, "_PID") == "1" && field(entry, "_COMM") == "systemd";
        const bool user = (exe == "/usr/lib/systemd/systemd" || exe == "/lib/systemd/systemd") && !field(entry, "_UID").isEmpty() &&
                          unit == "user@" + field(entry, "_UID") + ".service" &&
                          (!entry.contains("_SYSTEMD_USER_UNIT") || field(entry, "_SYSTEMD_USER_UNIT") == "init.scope");
        if (system || user) {
            const auto event = managerEvent(entry, first, system);
            if (event.kind != Kind::Count)
                return event;
        }
        if (unit == "systemd-oomd.service" &&
            (first.startsWith("Killed /") || (first.startsWith("Marked /") && first.contains(" for killing due to "))) &&
            (first.contains(" due to memory pressure") || first.contains(" due to memory used (") ||
             first.contains(" due to memory and swap usage")))
            return {Kind::Oomd, unit};
        if (unit.startsWith("systemd-coredump@") && field(entry, "MESSAGE_ID") == "fc2e22bc6ee647b6b90729ab34a250b1" &&
            field(entry, "COREDUMP_SIGNAL") == "11")
            return {Kind::Segfault, "systemd-coredump: " + field(entry, "COREDUMP_COMM")};
    }

    // ENOSPC is a report (e.g. inode, allocation or inotify limits), not proof
    // of exhausted disk capacity. Avoid matching arbitrary mentions of ENOSPC.
    if ((kernel || !unit.isEmpty()) &&
        (field(entry, "ERRNO") == "28" || first.endsWith(": No space left on device") || first.endsWith(": ENOSPC")))
        return {Kind::NoSpace, kernel ? "kernel" : unit};
    return {};
}

bool timestamp(const QJsonValue& value, qint64& us) {
    const auto s = value.toString();
    if (s.isEmpty() || s.size() > 18 || !std::all_of(s.cbegin(), s.cend(), [](QChar c) { return c >= '0' && c <= '9'; }))
        return false;
    us = s.toLongLong();
    return us <= 253402300799999999LL; // at most 9999-12-31 UTC
}

QString readMessage(const QJsonValue& value) {
    if (value.isString())
        return value.toString();
    if (!value.isArray())
        return {};
    QByteArray bytes;
    const auto array = value.toArray();
    for (const auto byte : array) {
        const int n = byte.toInt(-1);
        if (n < 0 || n > 255)
            return {};
        bytes.append(char(n));
    }
    QStringDecoder decoder(QStringDecoder::Utf8, QStringDecoder::Flag::Stateless);
    const QString decoded = decoder(bytes);
    return decoder.hasError() ? QString() : decoded;
}

void addEntry(const QByteArray& data, QString& bootId, QSet<QString>& seen, Timeline& out) {
    const auto entry = QJsonDocument::fromJson(data).object();
    const auto boot = field(entry, "_BOOT_ID", 32);
    static const QRegularExpression validBoot("^[0-9a-f]{32}$");
    const auto cursor = field(entry, "__CURSOR", 1024);
    qint64 us, mono;
    if (!validBoot.match(boot).hasMatch() || (!bootId.isEmpty() && bootId != boot) || cursor.isEmpty() ||
        !timestamp(entry["__REALTIME_TIMESTAMP"], us) || us == 0 || !timestamp(entry["__MONOTONIC_TIMESTAMP"], mono)) {
        ++out.skipped;
        return;
    }
    if (seen.contains(cursor)) {
        ++out.duplicates;
        return;
    }
    auto message = readMessage(entry["MESSAGE"]);
    if (message.isEmpty()) {
        ++out.skipped;
        return;
    }
    seen.insert(cursor);
    bootId = boot;
    ++out.records;
    if (message.size() > MessageLimit) {
        message.truncate(MessageLimit - int(message.at(MessageLimit - 1).isHighSurrogate()));
        message.append(QChar(0x2026));
        ++out.clipped;
    }

    // Preserve tabs and line breaks in the plain-text viewer, neutralize
    // terminal controls and direction overrides in untrusted local evidence.
    for (auto& c : message)
        if ((c.category() == QChar::Other_Control && c != '\n' && c != '\t') || c.category() == QChar::Other_Format)
            c = QChar::ReplacementCharacter;

    const auto event = classify(entry, message);
    if (event.kind != Kind::Count)
        out.groups.append({event.kind, boot, event.source, message, message, cursor, cursor, us, us, mono, mono, 1});
}

void groupEvents(Timeline& out) {
    QVector<Group> entries;
    entries.swap(out.groups);
    std::stable_sort(entries.begin(), entries.end(), [](const Group& a, const Group& b) { return a.firstMonoUs < b.firstMonoUs; });
    QHash<std::pair<int, QString>, int> lastGroup;
    for (const auto& event : std::as_const(entries)) {
        const auto key = std::make_pair(int(event.kind), event.source);
        const auto index = lastGroup.value(key, -1);
        // Cap the whole burst, so a stream of repeated messages cannot pull a
        // much later incident into an old one or widen its correlation window.
        if (index < 0 || event.firstMonoUs - out.groups[index].firstMonoUs > Minute) {
            lastGroup.insert(key, out.groups.size());
            out.groups.append(event);
        } else {
            auto& group = out.groups[index];
            group.lastUs = event.firstUs;
            group.lastMonoUs = event.firstMonoUs;
            group.lastCursor = event.firstCursor;
            group.lastMessage = event.firstMessage;
            ++group.count;
        }
    }
}
} // namespace

Timeline analyze(const QByteArray& lines, const QString& expectedBootId) {
    Timeline result;
    QString bootId = expectedBootId;
    QSet<QString> seen;
    const auto data = QByteArrayView(lines).first(qMin<qsizetype>(lines.size(), ByteLimit));
    result.truncated = data.size() < lines.size();
    qsizetype start = 0;
    for (int count = 0; start < data.size(); ++count) {
        if (count >= RecordLimit) {
            result.truncated = true;
            break;
        }
        const auto newline = data.indexOf('\n', start);
        if (newline < 0 && result.truncated)
            break;
        const auto size = (newline < 0 ? data.size() : newline) - start;
        if (size > LineLimit)
            ++result.skipped;
        else
            addEntry(QByteArray::fromRawData(data.data() + start, size), bootId, seen, result);
        start += size + 1;
    }
    groupEvents(result);
    return result;
}

QVector<int> neighbors(const QVector<Group>& groups, int index) {
    if (index < 0 || index >= groups.size())
        return {};
    const auto& selected = groups[index];
    QVector<std::pair<qint64, int>> nearby;
    for (int i = 0; i < groups.size(); ++i) {
        const auto& other = groups[i];
        if (other.bootId != selected.bootId || other.kind == selected.kind)
            continue;
        const auto gap = std::max({qint64(0), selected.firstMonoUs - other.lastMonoUs, other.firstMonoUs - selected.lastMonoUs});
        if (gap <= 3 * Minute)
            nearby.append({gap, i});
    }
    const auto n = qMin<qsizetype>(6, nearby.size());
    std::partial_sort(nearby.begin(), nearby.begin() + n, nearby.end());
    QVector<int> result;
    for (int i = 0; i < n; ++i)
        result.append(nearby[i].second);
    return result;
}
} // namespace Incidents
