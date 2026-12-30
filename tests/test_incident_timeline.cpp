#include "src/services/IncidentTimeline.h"

#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtTest>

using namespace Incidents;

namespace {
const QString boot(32, 'a'), otherBoot(32, 'b');
const QJsonObject kernel{{"_TRANSPORT", "kernel"}, {"SYSLOG_FACILITY", "0"}};
const QJsonObject manager{{"_COMM", "systemd"}, {"_PID", "1"}};

QByteArray entry(const QJsonValue& message, qint64 mono = 1, QJsonObject fields = kernel) {
    QJsonObject row{{"_BOOT_ID", boot},
                    {"__CURSOR", "cursor-" + QString::number(mono)},
                    {"__REALTIME_TIMESTAMP", QString::number(1'700'000'000'000'000LL + mono)},
                    {"__MONOTONIC_TIMESTAMP", QString::number(mono)},
                    {"MESSAGE", message}};
    for (auto i = fields.constBegin(); i != fields.constEnd(); ++i)
        row.insert(i.key(), i.value());
    return QJsonDocument(row).toJson(QJsonDocument::Compact) + '\n';
}
} // namespace

class IncidentTimelineTests : public QObject {
    Q_OBJECT
  private slots:
    void kernelMarkers() {
        const QList<std::pair<QString, Kind>> cases = {
            {"Linux version 6.12.0-test", Kind::Boot},
            {"Kernel panic - not syncing: fatal exception", Kind::KernelPanic},
            {"watchdog: BUG: soft lockup - CPU#3 stuck for 22s! [task:11]", Kind::KernelStall},
            {"NMI watchdog: Watchdog detected hard LOCKUP on cpu 2", Kind::KernelStall},
            {"INFO: task worker:1034 blocked for more than 120 seconds.", Kind::KernelStall},
            {"Out of memory: Killed process 24 (build)", Kind::KernelOom},
            {"Memory cgroup out of memory: Killed process 99", Kind::KernelOom},
            {"oom-kill:constraint=CONSTRAINT_MEMCG", Kind::KernelOom},
            {"i915 0000:00:02.0: [drm] GPU HANG: ecode 3", Kind::GpuHang},
            {"[drm:amdgpu_job_timedout [amdgpu]] *ERROR* ring gfx_0.0.0 timeout, signaled seq=155", Kind::GpuHang},
            {"amdgpu 0000:01:00.0: amdgpu: GPU reset begin!", Kind::GpuReset},
            {"[drm] GPU reset succeeded, trying to resume", Kind::GpuReset},
            {"NVRM: Xid (PCI:0000:02:00): 79, GPU has fallen off the bus.", Kind::GpuLost},
            {"amdgpu: device lost", Kind::GpuLost},
            {"amdgpu 0000:01:00.0: amdgpu: GPU reset(1) failed with error -22", Kind::GpuReset},
            {"blk_update_request: I/O error, dev sda, sector 10", Kind::IoError},
            {"Buffer I/O error on dev dm-0, logical block 5", Kind::IoError},
            {"nvme nvme0: I/O 24 QID 1 timeout, resetting controller", Kind::Nvme},
            {"nvme nvme1: Disabling device after reset failure: -19", Kind::Nvme},
            {"ata1: hard resetting link", Kind::Ata},
            {"ata3.00: failed command: READ FPDMA QUEUED", Kind::Ata},
            {"ata2: SATA link down (SStatus 0 SControl 300)", Kind::Ata},
            {"usb 1-3.1: reset SuperSpeed USB device number 2 using xhci_hcd", Kind::UsbReset},
            {"usb 1-2: USB disconnect, device number 3", Kind::UsbDisconnect},
            {"app[3231]: segfault at 0 ip ff", Kind::Segfault}};
        for (const auto& [message, kind] : cases) {
            const auto result = analyze(entry(message));
            QVERIFY2(result.groups.size() == 1, qPrintable(message));
            QCOMPARE(result.groups.first().kind, kind);
            QCOMPARE(result.groups.first().firstMessage, message);
            // Userspace cannot claim a kernel marker by setting its tag.
            QVERIFY(analyze(entry(message, 1, {{"SYSLOG_IDENTIFIER", "kernel"}})).groups.isEmpty());
            QVERIFY(analyze(entry(message, 1, {{"_TRANSPORT", "kernel"}, {"SYSLOG_FACILITY", "1"}})).groups.isEmpty());
        }
    }

    void serviceEvidenceAndScope() {
        const QJsonObject user{{"_SYSTEMD_UNIT", "user@1001.service"},
                               {"_EXE", "/usr/lib/systemd/systemd"},
                               {"_UID", "1001"},
                               {"_SYSTEMD_USER_UNIT", "init.scope"}};
        auto failure = manager;
        failure.insert("UNIT", "web.service");
        failure.insert("MESSAGE_ID", "d9b373ed55a64feb8242e02dbe79a49c");
        const auto timeline = analyze(
            entry("Startup finished in 11s", 1, manager) + entry("web.service: Failed with result 'exit-code'.", 2, user) +
            entry("web.service: Main process exited, code=exited, status=2/INVALIDARGUMENT", 3, manager) +
            entry("web.service: Scheduled restart job, restart counter is at 2.", 4, manager) + entry("localized", 5, failure) +
            entry("var-data.mount: Failed with result 'timeout'.", 6, manager) +
            entry("Killed /user.slice/test due to memory pressure for /user.slice", 7, {{"_SYSTEMD_UNIT", "systemd-oomd.service"}}) +
            entry("File ... corrupted or uncleanly shut down, renaming and replacing.", 8,
                  {{"_SYSTEMD_UNIT", "systemd-journald.service"}}) +
            entry("Process terminated", 9,
                  {{"_SYSTEMD_UNIT", "systemd-coredump@1.service"},
                   {"MESSAGE_ID", "fc2e22bc6ee647b6b90729ab34a250b1"},
                   {"COREDUMP_SIGNAL", "11"}}) +
            entry("write: No space left on device", 10, {{"_SYSTEMD_UNIT", "backup.service"}}) +
            entry("localized", 11, {{"_SYSTEMD_UNIT", "other.service"}, {"ERRNO", "28"}}));
        const QList<Kind> expected{Kind::Boot,           Kind::ServiceFailure, Kind::ServiceExit, Kind::ServiceRestart,
                                   Kind::ServiceFailure, Kind::MountFailure,   Kind::Oomd,        Kind::UncleanShutdown,
                                   Kind::Segfault,       Kind::NoSpace,        Kind::NoSpace};
        QCOMPARE(timeline.groups.size(), expected.size());
        for (int i = 0; i < expected.size(); ++i)
            QCOMPARE(timeline.groups.at(i).kind, expected.at(i));
        QCOMPARE(timeline.groups.at(1).source, "user@1001:web.service");
        QCOMPARE(timeline.groups.at(4).source, "system:web.service");
    }

    void managerMarkers() {
        auto fields = manager;
        fields.insert("UNIT", "app.scope");
        fields.insert("MESSAGE_ID", "d989611b15e44c9dbf31e3c81256e4ed");
        auto data = entry("localized", 1, fields);
        fields.insert("MESSAGE_ID", "fe6faa94e7774663a0da52717891d8ef");
        data += entry("localized", 2, fields);
        fields.insert("MESSAGE_ID", "98e322203f7a4ed290d09fe03c09fe15");
        fields.insert("UNIT", "app.service");
        fields.insert("EXIT_STATUS", "0");
        QVERIFY(analyze(entry("localized", 3, fields)).groups.isEmpty());
        fields.insert("EXIT_STATUS", "1");
        data += entry("localized", 4, fields);
        data += entry("Marked /user.slice for killing due to memory used (excess)", 5, {{"_SYSTEMD_UNIT", "systemd-oomd.service"}});
        const auto timeline = analyze(data);
        QCOMPARE(timeline.groups.size(), 4);
        QCOMPARE(timeline.groups[0].kind, Kind::Oomd);
        QCOMPARE(timeline.groups[1].kind, Kind::KernelOom);
        QCOMPARE(timeline.groups[2].kind, Kind::ServiceExit);
        QCOMPARE(timeline.groups[3].kind, Kind::Oomd);
    }

    void trustedManagerAndJournalContext() {
        QJsonObject user{{"_SYSTEMD_UNIT", "user@1001.service"},
                         {"_EXE", "/usr/lib/systemd/systemd"},
                         {"_UID", "1001"},
                         {"_SYSTEMD_USER_UNIT", "init.scope"},
                         {"USER_UNIT", "app-test.scope"},
                         {"MESSAGE_ID", "d989611b15e44c9dbf31e3c81256e4ed"}};
        const auto scope = analyze(entry("localized", 1, user));
        QCOMPARE(scope.groups.size(), 1);
        QCOMPARE(scope.groups.first().kind, Kind::Oomd);
        QCOMPARE(scope.groups.first().source, "user@1001:app-test.scope");
        user.remove("USER_UNIT");
        const auto slice = analyze(entry("app.slice: systemd-oomd killed some process(es) in this unit.", 1, user));
        QCOMPARE(slice.groups.size(), 1);
        QCOMPARE(slice.groups.first().source, "user@1001:app.slice");
        user.insert("USER_UNIT", "app-test.scope");
        user.insert("_SYSTEMD_USER_UNIT", "app-test.scope");
        user.insert("_EXE", "/usr/bin/logger");
        QVERIFY(analyze(entry("localized", 1, user)).groups.isEmpty());

        const QString message = "File /var/log/journal/synthetic/system.journal corrupted or uncleanly shut down, renaming and replacing.";
        QJsonObject journal{{"_SYSTEMD_UNIT", "systemd-journald.service"}, {"_TRANSPORT", "kernel"}, {"SYSLOG_FACILITY", "3"}};
        const auto warning = analyze(entry(message, 1, journal));
        QCOMPARE(warning.groups.size(), 1);
        QCOMPARE(warning.groups.first().kind, Kind::UncleanShutdown);
        QVERIFY(analyze(entry("Linux version 6.12", 1, journal)).groups.isEmpty());
        journal.remove("_SYSTEMD_UNIT");
        QVERIFY(analyze(entry(message, 1, journal)).groups.isEmpty());
    }

    void misleadingLines() {
        const QStringList messages{"high load average: 120",
                                   "oom_score_adj=-1000",
                                   "systemd-oomd started",
                                   "oom_reaper: reaped process 12",
                                   "notes\nOut of memory: Killed process 123",
                                   "watchdog: hard lockup detector enabled",
                                   "Kernel panic timeout: 10",
                                   "amdgpu: GPU reset supported",
                                   "amdgpu: no GPU reset requested",
                                   "amdgpu: device lost handling supported",
                                   "[drm] GPU hang detection enabled",
                                   "amdgpu: no GPU hang detected",
                                   "amdgpu: ring gfx_0 timeout parameter",
                                   "drm: gpu_device_init()",
                                   "nvme nvme0: 8/0/0 default/read/poll queues",
                                   "ata1: SATA link up",
                                   "usb 1-2: new high-speed USB device number 2",
                                   "EXT4-fs: mounted filesystem",
                                   "testing ENOSPC handling",
                                   "reboot requested",
                                   "Shutdown finished"};
        for (const auto& message : messages)
            QVERIFY2(analyze(entry(message)).groups.isEmpty(), qPrintable(message));
        QVERIFY(analyze(entry("web.service: Main process exited, code=exited, status=0/SUCCESS", 1, manager)).groups.isEmpty());
        QVERIFY(analyze(entry("web.service: Main process exited, code=killed, status=15/TERM (success)", 1, manager)).groups.isEmpty());
        QVERIFY(analyze(entry("var-data.mount: Mount process exited, code=exited, status=0/SUCCESS", 1, manager)).groups.isEmpty());
        QVERIFY(analyze(entry("web.service: Failed with result 'exit-code'.", 1,
                              {{"_UID", "1001"}, {"_SYSTEMD_UNIT", "user@1001.service"}, {"_EXE", "/home/user/lib/systemd/systemd"}}))
                    .groups.isEmpty());
        QVERIFY(analyze(entry("web.service: Failed with result 'oom-kill'.", 1,
                              {{"_COMM", "systemd"},
                               {"_PID", "108"},
                               {"_SYSTEMD_UNIT", "web.service"},
                               {"UNIT", "web.service"},
                               {"MESSAGE_ID", "be02cf6855d2428ba40df7e9d022f03d"}}))
                    .groups.isEmpty());
        QVERIFY(analyze(entry("Killed /foo due to memory pressure", 1,
                              {{"SYSLOG_IDENTIFIER", "systemd-oomd"}, {"_SYSTEMD_UNIT", "test.service"}}))
                    .groups.isEmpty());
        QVERIFY(analyze(entry("Would have killed /foo due to memory pressure", 1, {{"_SYSTEMD_UNIT", "systemd-oomd.service"}}))
                    .groups.isEmpty());
    }

    void monotonicGroupingAndDeduplication() {
        const auto first = entry("I/O error, dev sda, sector 9", 0);
        const auto foreign = entry("I/O error, dev sda", 20, {{"_TRANSPORT", "kernel"}, {"_BOOT_ID", otherBoot}});
        const auto last = entry("I/O error, dev sda, sector 12", 60'000'000, {{"_TRANSPORT", "kernel"}, {"__REALTIME_TIMESTAMP", "10"}});
        const auto data = entry("I/O error, dev sda", 60'000'001) + last + entry("I/O error, dev sdb", 30) + foreign + first + first;
        const auto timeline = analyze(data);
        QCOMPARE(timeline.records, 4);
        QCOMPARE(timeline.skipped, 1);
        QCOMPARE(timeline.duplicates, 1);
        QCOMPARE(timeline.groups.size(), 3);
        const auto& group = timeline.groups.first();
        QCOMPARE(group.count, 2);
        QCOMPARE(group.firstCursor, "cursor-0");
        QCOMPARE(group.lastCursor, "cursor-60000000");
        QCOMPARE(group.firstMonoUs, 0);
        QCOMPARE(group.lastMonoUs, 60'000'000);
        QVERIFY(group.firstUs > group.lastUs);
        QCOMPARE(group.lastMessage, "I/O error, dev sda, sector 12");
        QCOMPARE(timeline.groups.at(1).source, "sdb");
        QCOMPARE(analyze(data, otherBoot).records, 1);
    }

    void nearbyOnly() {
        const auto timeline = analyze(entry("I/O error, dev sda", 0) + entry("I/O error, dev sdb", 1) + entry("Linux version 6.12", 2) +
                                      entry("usb 1-1: USB disconnect", 180'000'000) + entry("ata1: hard resetting link", 180'000'001));
        auto groups = timeline.groups;
        QCOMPARE(groups.size(), 5);
        QCOMPARE(neighbors(groups, 0), QVector<int>({2, 3}));
        groups[2].bootId = otherBoot;
        QCOMPARE(neighbors(groups, 0), QVector<int>({3}));
        QVERIFY(neighbors(groups, -1).isEmpty());
        for (int i = 0; i < 10; ++i)
            groups.append(groups.at(3));
        QCOMPARE(neighbors(groups, 0).size(), 6);
    }

    void malformedAndBinary() {
        QVERIFY(analyze({}).groups.isEmpty());
        for (const auto& field : {"_BOOT_ID", "__REALTIME_TIMESTAMP", "__MONOTONIC_TIMESTAMP", "__CURSOR"}) {
            QCOMPARE(analyze(entry("Linux version 6", 1, {{field, QJsonArray{"repeated", "field"}}})).skipped, 1);
            QCOMPARE(analyze(entry("Linux version 6", 1, {{field, QString(2048, '9')}})).skipped, 1);
        }
        QCOMPARE(analyze(entry("ok", 1, {{"__REALTIME_TIMESTAMP", "999999999999999999"}})).skipped, 1);
        const auto malformed = entry("broken").replace("broken", "\xff");
        const auto bad = "{bad}\n" + malformed + entry(QJsonValue::Null, 2) + entry(QJsonArray{65, 255}, 3) +
                         entry(QJsonArray{"a", "b"}, 4) + entry(QString(70'000, 'a'), 5);
        const auto message = QString("Linux version 6.12\nŁódź\t") + QChar(0x202e) + QChar(27);
        QJsonArray binary;
        for (unsigned char c : message.toUtf8())
            binary.append(int(c));
        const auto timeline = analyze(bad + entry(binary, 6) + entry("ata1: hard resetting link\n" + QString(5000, 'x'), 7));
        QCOMPARE(timeline.skipped, 6);
        QCOMPARE(timeline.clipped, 1);
        QCOMPARE(timeline.groups.size(), 2);
        QVERIFY(timeline.groups.first().firstMessage.contains("\nŁódź\t"));
        QVERIFY(!timeline.groups.first().firstMessage.contains(QChar(0x202e)));
        QVERIFY(!timeline.groups.first().firstMessage.contains(QChar(27)));
        QVERIFY(timeline.groups.last().firstMessage.size() < 5000);
    }

    void boundedReadCost() {
        QByteArray data;
        for (int i = RecordLimit; i > 0; --i) {
            const auto line = (i % 10 == 0 ? QString("I/O error, dev sda, sector ") : QString("ordinary record ")) + QString::number(i) +
                              " " + QString(650, 'x');
            data += entry(line, i * 1'000'000LL);
        }
        QVERIFY(data.size() > 3 * 1024 * 1024 && data.size() < ByteLimit);
        QElapsedTimer timer;
        timer.start();
        const auto result = analyze(data);
        qInfo() << result.records << "records," << data.size() << "bytes parsed in" << timer.elapsed() << "ms";
        QCOMPARE(result.records, RecordLimit);
        QVERIFY(!result.truncated);
        QCOMPARE(result.groups.size(), 59);
        const auto extra = analyze(data + entry("Linux version 6", 0));
        QVERIFY(extra.truncated);
        QCOMPARE(extra.records, RecordLimit);
        const auto oversized = analyze(entry("Linux version 6", 1) + QByteArray(ByteLimit, 'x'));
        QVERIFY(oversized.truncated);
        QCOMPARE(oversized.records, 1);
    }
};
QTEST_APPLESS_MAIN(IncidentTimelineTests)
#include "test_incident_timeline.moc"
