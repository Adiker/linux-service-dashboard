#include "src/services/IncidentProvider.h"

#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

namespace {
const auto start = QDateTime::fromSecsSinceEpoch(1699999999);
const auto end = QDateTime::fromSecsSinceEpoch(1700000200);
const QString boot(32, '1');
const QByteArray entry =
    R"({"__CURSOR":"c1","_BOOT_ID":"11111111111111111111111111111111","__REALTIME_TIMESTAMP":"1700000000000000","__MONOTONIC_TIMESTAMP":"1000000","_TRANSPORT":"kernel","MESSAGE":"usb 1-3: USB disconnect, device number 2"})";

struct FakeJournal {
    QTemporaryDir dir;
    QByteArray path = qgetenv("PATH");
    FakeJournal() { qputenv("PATH", dir.path().toUtf8()); }
    ~FakeJournal() { qputenv("PATH", path); }
    bool install(const QByteArray& body) const {
        if (!dir.isValid())
            return false;
        QFile file(dir.filePath("journalctl"));
        const auto script = "#!/bin/sh\nset -eu\ncd \"" + dir.path().toUtf8() + "\"\n" + body + "\n";
        return file.open(QIODevice::WriteOnly) && file.write(script) == script.size() &&
               file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    }
    bool childRunning() const {
        QFile pid(dir.filePath("pid"));
        return pid.open(QIODevice::ReadOnly) && QFile::exists("/proc/" + QString::fromLatin1(pid.readAll().trimmed()) + "/status");
    }
};
} // namespace

class IncidentProviderTests : public QObject {
    Q_OBJECT
  private slots:
    void listBoots_data() {
        QTest::addColumn<QByteArray>("data");
        QTest::newRow("json") << QByteArray(R"([{"index":-1,"boot_id":"11111111111111111111111111111111","last_entry":1700000001010101}])");
        QTest::newRow("legacy") << QByteArray(
            "IDX BOOT ID FIRST ENTRY LAST ENTRY\n"
            " -1 11111111111111111111111111111111 Tue 2023-11-14 22:13:20 UTC—Tue 2023-11-14 22:13:21 UTC");
    }
    void listBoots() {
        QFETCH(QByteArray, data);
        FakeJournal fake;
        QVERIFY(fake.install("printf '%s\\n' '" + data + "'"));
        IncidentProvider provider;
        QSignalSpy spy(&provider, &IncidentProvider::bootsReady);
        provider.listBoots();
        QVERIFY(provider.busy());
        QVERIFY(spy.wait(3000));
        QVERIFY(!provider.busy());
        QVERIFY(spy.first()[1].toString().isEmpty());
        const auto boots = spy.first()[0].value<QVector<Incidents::Boot>>();
        QCOMPARE(boots.size(), 1);
        QCOMPARE(boots.first().index, -1);
        QCOMPARE(boots.first().id, boot);
        QCOMPARE(boots.first().end.toSecsSinceEpoch(), 1700000001);
    }
    void invalidRequestsAndMissingProgram() {
        FakeJournal fake;
        IncidentProvider provider;
        QSignalSpy spy(&provider, &IncidentProvider::timelineReady);
        provider.read({}, start, end);
        QVERIFY(spy.wait(3000));
        QVERIFY(spy.takeFirst()[1].toString().contains("start journalctl"));
        QVERIFY(fake.install(": >unexpected"));
        provider.read("--file=/invalid", start, end);
        QVERIFY(spy.wait(3000));
        QVERIFY(spy.takeFirst()[1].toString().contains("Invalid"));
        provider.read(boot, end, start);
        QVERIFY(spy.wait(3000));
        QVERIFY(spy.takeFirst()[1].toString().contains("Invalid"));
        QVERIFY(!QFile::exists(fake.dir.filePath("unexpected")));
    }
    void output_data() {
        QTest::addColumn<QByteArray>("body");
        QTest::addColumn<QString>("warning");
        QTest::addColumn<int>("groups");
        const auto evidence = "printf '%s\\n' '" + entry + "'\n";
        QTest::newRow("empty") << QByteArray("exit 0") << QString() << 0;
        QTest::newRow("permission") << QByteArray("echo 'Permission denied: /secret' >&2; exit 1") << QString("permissions") << 0;
        QTest::newRow("partial") << evidence + "echo 'Hint: You are currently not seeing messages from other users' >&2"
                                 << QString("permissions") << 1;
        QTest::newRow("malformed") << evidence + "echo '{broken'" << QString("skipped") << 1;
        QTest::newRow("missing-boot") << QByteArray("echo 'No journal boot entry found for the specified boot' >&2; exit 1")
                                      << QString("unavailable") << 0;
        QTest::newRow("crash") << evidence + "kill -KILL $$" << QString("failed") << 1;
        QTest::newRow("oversize") << evidence + "exec /usr/bin/head -c 8000000 /dev/zero" << QString("limit") << 1;
        QTest::newRow("stderr-flood") << QByteArray("exec /usr/bin/head -c 8000000 /dev/zero >&2") << QString("limit") << 0;
        QTest::newRow("record-limit") << evidence + "exec /usr/bin/yes '{}'" << QString("limit") << 1;
        QTest::newRow("legacy")
            << QByteArray("case \"$*\" in *--output-fields=*) echo 'unrecognized option --output-fields' >&2; exit 1;; esac\n"
                          "[ \"$LC_ALL\" = C.UTF-8 ]; if read line; then exit 1; fi\n"
                          "case \"$*\" in *--no-pager*--output=json*--reverse*--lines=4097*--boot=11111111111111111111111111111111*"
                          "--since=@1699999999*--until=@1700000200.999999) :;; *) exit 1;; esac\n") +
                   evidence
            << QString() << 1;
    }
    void output() {
        QFETCH(QByteArray, body);
        QFETCH(QString, warning);
        QFETCH(int, groups);
        FakeJournal fake;
        QVERIFY(fake.install(body));
        IncidentProvider provider;
        QSignalSpy spy(&provider, &IncidentProvider::timelineReady);
        provider.read(boot, start, end);
        QVERIFY(spy.wait(3000));
        const auto message = spy.first()[1].toString();
        QVERIFY2(warning.isEmpty() ? message.isEmpty() : message.contains(warning), qPrintable(message));
        QVERIFY(!message.contains("/secret"));
        const auto timeline = spy.first()[0].value<Incidents::Timeline>();
        QCOMPARE(timeline.groups.size(), groups);
        QCOMPARE(timeline.truncated, warning == "limit");
    }
    void timeoutKillsChildAndPreservesCompleteLines() {
        FakeJournal fake;
        QVERIFY(fake.install("echo $$ >pid; printf '%s\\n' '" + entry + "'; exec /bin/sleep 10"));
        IncidentProvider provider(nullptr, 250);
        QSignalSpy spy(&provider, &IncidentProvider::timelineReady);
        provider.read({}, start, end);
        QTRY_VERIFY_WITH_TIMEOUT(fake.childRunning(), 200);
        QTRY_COMPARE_WITH_TIMEOUT(spy.size(), 1, 2000);
        QVERIFY(!fake.childRunning());
        QVERIFY(spy.first()[1].toString().contains("timed out"));
        QCOMPARE(spy.first()[0].value<Incidents::Timeline>().groups.size(), 1);
    }
    void cancellationAndSupersession() {
        FakeJournal fake;
        QVERIFY(fake.install("case \"$*\" in *--list-boots*) echo $$ >pid; exec /bin/sleep 10;; esac\nprintf '%s\\n' '" + entry + "'"));
        IncidentProvider provider;
        QSignalSpy list(&provider, &IncidentProvider::bootsReady);
        QSignalSpy read(&provider, &IncidentProvider::timelineReady);
        provider.listBoots();
        QTRY_VERIFY(fake.childRunning());
        provider.cancel();
        QVERIFY(!provider.busy());
        QTRY_VERIFY(!fake.childRunning());
        provider.listBoots();
        QTRY_VERIFY(fake.childRunning());
        provider.read("invalid", start, end);
        provider.read(boot, start, end);
        QVERIFY(provider.busy());
        QVERIFY(read.wait(3000));
        QVERIFY(!fake.childRunning());
        QVERIFY(!provider.busy());
        QCOMPARE(list.size(), 0);
        QCOMPARE(read.size(), 1);
        QCOMPARE(read.first()[0].value<Incidents::Timeline>().groups.size(), 1);
    }
    void destructionStopsWorker() {
        FakeJournal fake;
        QVERIFY(fake.install("echo $$ >pid; exec /bin/sleep 10"));
        {
            IncidentProvider provider;
            provider.read({}, start, end);
            QTRY_VERIFY(fake.childRunning());
        }
        QTRY_VERIFY(!fake.childRunning());
    }
    void fullPageKeepsEventLoopResponsive() {
        FakeJournal fake;
        QFile file(fake.dir.filePath("data"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QByteArray line = entry;
        line.replace("device number 2", "device number 2\\n" + QByteArray(600, 'x'));
        for (int i = 0; i < Incidents::RecordLimit; ++i) {
            auto record = line;
            record.replace("c1", "c" + QByteArray::number(i));
            file.write(record + '\n');
        }
        file.close();
        QVERIFY(file.size() < Incidents::ByteLimit);
        QVERIFY(fake.install("exec /bin/cat data"));
        IncidentProvider provider;
        QSignalSpy spy(&provider, &IncidentProvider::timelineReady);
        int ticks = 0;
        QTimer timer;
        connect(&timer, &QTimer::timeout, &timer, [&] { ++ticks; });
        timer.start(1);
        QElapsedTimer elapsed;
        elapsed.start();
        provider.read(boot, start, end);
        QVERIFY(spy.wait(10000));
        qInfo() << file.size() << "bytes," << elapsed.elapsed() << "ms," << ticks << "event-loop ticks";
        QVERIFY(ticks > 0);
        QVERIFY2(spy.first()[1].toString().isEmpty(), qPrintable(spy.first()[1].toString()));
        const auto timeline = spy.first()[0].value<Incidents::Timeline>();
        QCOMPARE(timeline.records, Incidents::RecordLimit);
        QVERIFY(!timeline.truncated);
        QCOMPARE(timeline.groups.size(), 1);
        QCOMPARE(timeline.groups.first().count, Incidents::RecordLimit);
    }
    void syntheticJournal() {
        const auto file = qEnvironmentVariable("LSD_SYNTHETIC_JOURNAL");
        if (file.isEmpty())
            QSKIP("Run tests/incident_journal_smoke.sh to provide a synthetic journal");
        QVERIFY(QFileInfo::exists(file));
        QCOMPARE(QStandardPaths::findExecutable("journalctl"), QFileInfo(file).dir().filePath("journalctl"));
        IncidentProvider provider;
        QSignalSpy list(&provider, &IncidentProvider::bootsReady);
        QSignalSpy read(&provider, &IncidentProvider::timelineReady);
        provider.listBoots();
        QVERIFY(list.wait(3000));
        QVERIFY2(list.first()[1].toString().isEmpty(), qPrintable(list.first()[1].toString()));
        const auto boots = list.first()[0].value<QVector<Incidents::Boot>>();
        QCOMPARE(boots.size(), 2);
        QCOMPARE(boots.at(1).id, boot);
        QCOMPARE(boots.at(1).end.toSecsSinceEpoch(), 1700000001);
        provider.read(boot, start, boots.at(1).end);
        QVERIFY(read.wait(3000));
        QVERIFY2(read.first()[1].toString().isEmpty(), qPrintable(read.first()[1].toString()));
        auto groups = read.takeFirst()[0].value<Incidents::Timeline>().groups;
        QCOMPARE(groups.size(), 2);
        QCOMPARE(groups.at(0).kind, Incidents::Kind::KernelOom);
        QCOMPARE(groups.at(1).kind, Incidents::Kind::UsbDisconnect);
        QCOMPARE(groups.at(1).firstUs, 1700000001010101LL);
        QCOMPARE(groups.at(1).firstMonoUs, 2010101);
        provider.read(boot, start.addSecs(2), end);
        QVERIFY(read.wait(3000));
        groups = read.takeFirst()[0].value<Incidents::Timeline>().groups;
        QCOMPARE(groups.size(), 1);
        QCOMPARE(groups.first().kind, Incidents::Kind::UsbDisconnect);
        provider.read(boot, start.addSecs(3), end);
        QVERIFY(read.wait(3000));
        QVERIFY(read.first()[1].toString().isEmpty());
        QCOMPARE(read.takeFirst()[0].value<Incidents::Timeline>().records, 0);
        provider.read(boots.first().id, start, end);
        QVERIFY(read.wait(3000));
        groups = read.takeFirst()[0].value<Incidents::Timeline>().groups;
        QCOMPARE(groups.size(), 1);
        QCOMPARE(groups.first().kind, Incidents::Kind::GpuReset);
    }
};
QTEST_GUILESS_MAIN(IncidentProviderTests)
#include "test_incident_provider.moc"
