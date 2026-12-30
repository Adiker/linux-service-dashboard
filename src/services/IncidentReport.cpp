#include "IncidentReport.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <iterator>

namespace Incidents {
QString code(Kind kind) {
    // Stable identifiers. No journal value becomes a key, label or identifier.
    static constexpr const char* names[] = {"kernel-oom",
                                            "systemd-oomd",
                                            "gpu-hang",
                                            "gpu-reset",
                                            "gpu-lost",
                                            "io-error",
                                            "nvme",
                                            "ata",
                                            "usb-reset",
                                            "usb-disconnect",
                                            "no-space",
                                            "mount-failure",
                                            "service-failure",
                                            "restart-scheduled",
                                            "service-exit",
                                            "segfault",
                                            "boot",
                                            "journal-unclean-or-corrupt",
                                            "kernel-stall",
                                            "kernel-panic"};
    static_assert(std::size(names) == static_cast<int>(Kind::Count));
    const auto index = static_cast<int>(kind);
    return index >= 0 && index < static_cast<int>(Kind::Count) ? QString::fromLatin1(names[index]) : QString();
}

Report::Report(const Timeline& timeline, bool partial) {
    // One read, one boot. Preserve ordering even when the real-time clock went backwards.
    QJsonArray groups;
    for (const auto& group : timeline.groups) {
        const auto type = code(group.kind);
        if (type.isEmpty()) {
            partial = true;
            continue;
        }
        groups.append(QJsonObject{{"type", type},
                                  {"firstUnixUs", group.firstUs},
                                  {"lastUnixUs", group.lastUs},
                                  {"firstMonotonicUs", group.firstMonoUs},
                                  {"lastMonotonicUs", group.lastMonoUs},
                                  {"count", group.count}});
    }
    m_json = QJsonDocument(QJsonObject{{"schema", "incident-timeline-v1"},
                                       {"partial", partial || timeline.truncated || timeline.skipped > 0 || timeline.clipped > 0},
                                       {"records", timeline.records},
                                       {"skipped", timeline.skipped},
                                       {"duplicates", timeline.duplicates},
                                       {"clipped", timeline.clipped},
                                       {"groups", groups}})
                 .toJson();
}

bool Report::save(const QString& path) const {
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner) &&
           file.write(m_json) == m_json.size() && file.commit();
}
} // namespace Incidents
