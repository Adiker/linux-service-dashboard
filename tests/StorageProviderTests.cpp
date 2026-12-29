#include "src/services/StorageProvider.h"

#include <QSemaphore>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>
#include <atomic>
#include <memory>

using namespace Storage;

namespace {

Discovery fixture(int generation = 30) {
    Discovery d;
    d.mounts = parseMounts(QByteArray::number(generation) + " 22 259:1 / / rw - ext4 /dev/nvme0n1p1 rw\n"
                                                            "40 30 0:52 / /cloud rw - fuse.rclone cloud: rw\n",
                           "boot");
    d.io.some10 = 2.5;
    return d;
}

struct FakeWorker {
    QTemporaryDir directory;
    QString executable = directory.filePath("worker");

    bool prepare(const QByteArray& frame, bool stall = false) {
        QFile file(executable);
        if (!directory.isValid() || !file.open(QIODevice::WriteOnly | QIODevice::Truncate))
            return false;
        // Count actual launches. exec ensures cancellation never leaves an orphan sleeper.
        file.write("#!/bin/sh\n[ \"$#\" = 1 ] && [ \"$1\" = --storage-worker ] || exit 1\n"
                   "printf x >> \"${0%/*}/starts\"\n");
        if (!frame.isEmpty())
            file.write("printf '%s\\n' '" + frame.trimmed() + "'\n");
        if (stall)
            file.write("exec /bin/sleep 20\n");
        file.close();
        return file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    }

    qint64 starts() const { return QFileInfo(directory.filePath("starts")).size(); }
};

QByteArray measurement() {
    Reply reply;
    reply.ok = true;
    reply.capacity = {10000, 700, 200, 2000, 1000};
    return encodeReply(reply);
}

QByteArray progress() {
    Reply reply;
    reply.scan.state = ScanState::Partial;
    reply.scan.entries = 24;
    reply.scan.rows.append({"cache", 4096});
    return encodeReply(reply);
}

} // namespace

class StorageProviderTests : public QObject {
    Q_OBJECT
    QTemporaryDir settings;

  private slots:
    void initTestCase() {
        QVERIFY(settings.isValid());
        QCoreApplication::setOrganizationName("StorageTests");
        QCoreApplication::setApplicationName("Provider");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, settings.path());
    }

    void init() { QSettings().clear(); }

    void explicitSelectionAndStaleCache() {
        FakeWorker worker;
        QVERIFY(worker.prepare(measurement()));
        const auto data = fixture();
        const auto id = data.mounts.rows.first().id;
        const auto remote = data.mounts.rows.last().id;
        Provider provider(nullptr, [data] { return data; }, worker.executable);
        QSignalSpy snapshots(&provider, &Provider::snapshotReady);
        provider.setActive(true);
        QTRY_VERIFY(provider.valid());
        QVERIFY(provider.io().some10);
        provider.watch(remote);
        provider.investigate(remote, ".", false);
        provider.investigate(id, "", false);
        QVERIFY(!provider.busy());
        QCOMPARE(worker.starts(), 0);
        provider.watch(id);
        QTRY_COMPARE(provider.reading(id).state, ReadingState::Current);
        QCOMPARE(provider.reading(id).capacity.available, 200U);
        QVERIFY(snapshots.last()[1].value<QVector<CenterRecord>>().first().attention);
        provider.setActive(false);
        QVERIFY(provider.watching().isEmpty() && !provider.io().some10);
        QCOMPARE(provider.reading(id).state, ReadingState::Stale);
        QVERIFY(!snapshots.last()[1].value<QVector<CenterRecord>>().first().attention);
        provider.watch(id);
        provider.investigate(id, ".", false);
        provider.clearHistory();
        provider.refresh();
        QVERIFY(!provider.active() && !provider.busy());
        QCOMPARE(worker.starts(), 1);
    }

    void cancelAndDisable() {
        FakeWorker worker;
        QVERIFY(worker.prepare(progress(), true));
        const auto id = fixture().mounts.rows.first().id;
        Provider provider(nullptr, [] { return fixture(); }, worker.executable);
        provider.setActive(true);
        QTRY_VERIFY(provider.valid());
        provider.investigate(id, "scratch", false);
        QTRY_COMPARE(provider.result().entries, 24);
        for (int i = 0; i < 10; ++i) {
            provider.watch(id);
            provider.investigate(id, "other", true);
            provider.clearHistory();
        }
        QCOMPARE(provider.scanPath(), "scratch");
        provider.cancel();
        provider.investigate(id, "other", false);
        QTRY_VERIFY(!provider.busy());
        QCOMPARE(provider.result().state, ScanState::Cancelled);
        QCOMPARE(provider.result().rows.size(), 1);
        QCOMPARE(worker.starts(), 1);
        provider.investigate(id, "scratch", false);
        QTRY_COMPARE(provider.result().entries, 24);
        QSettings().setValue("modules/storage", false);
        provider.refresh();
        QTRY_VERIFY(!provider.busy());
        QVERIFY(!provider.active() && provider.scanId().isEmpty() && provider.scanPath().isEmpty());
        QVERIFY(provider.result().rows.isEmpty());
        provider.setActive(true);
        provider.refresh();
        provider.investigate(id, "other", false);
        QVERIFY(!provider.active() && !provider.busy());
        QCOMPARE(worker.starts(), 2);
    }

    void hungWorkerStopsAutomaticProbes() {
        FakeWorker worker;
        QVERIFY(worker.prepare({}, true));
        const auto id = fixture().mounts.rows.first().id;
        Provider provider(nullptr, [] { return fixture(); }, worker.executable);
        provider.setActive(true);
        QTRY_VERIFY(provider.valid());
        provider.watch(id);
        QTRY_COMPARE(worker.starts(), 1);
        QTRY_COMPARE_WITH_TIMEOUT(provider.reading(id).state, ReadingState::TimedOut, 5000);
        QTRY_VERIFY(!provider.busy());
        QVERIFY(provider.watching().isEmpty());
        QSignalSpy snapshots(&provider, &Provider::snapshotReady);
        provider.refresh();
        QTRY_VERIFY(!snapshots.isEmpty());
        QVERIFY(!provider.busy());
        QCOMPARE(worker.starts(), 1);
    }

    void failedDiscoveryKeepsStaleEvidence() {
        FakeWorker worker;
        QVERIFY(worker.prepare(measurement()));
        auto available = std::make_shared<std::atomic<bool>>(true);
        Provider provider(nullptr, [available] { return available->load() ? fixture() : Discovery{}; }, worker.executable);
        const auto id = fixture().mounts.rows.first().id;
        provider.setActive(true);
        QTRY_VERIFY(provider.valid());
        provider.watch(id);
        QTRY_COMPARE(provider.reading(id).state, ReadingState::Current);
        const auto measured = provider.reading(id).measured;
        QSignalSpy snapshots(&provider, &Provider::snapshotReady);
        available->store(false);
        provider.refresh();
        QTRY_VERIFY(!provider.valid());
        QCOMPARE(provider.reading(id).state, ReadingState::Stale);
        QCOMPARE(provider.reading(id).measured, measured);
        QVERIFY(provider.watching().isEmpty() && !provider.mount(id).local);
        QVERIFY(!snapshots.isEmpty() && !snapshots.last()[2].toString().isEmpty());
        available->store(true);
        provider.refresh();
        QTRY_VERIFY(provider.valid());
        QVERIFY(!provider.busy());
        QCOMPARE(worker.starts(), 1);
    }

    void replacementCancelsScan() {
        FakeWorker worker;
        QVERIFY(worker.prepare(measurement()));
        const auto generation = std::make_shared<std::atomic<int>>(30);
        Provider provider(nullptr, [generation] { return fixture(generation->load()); }, worker.executable);
        const auto id = fixture().mounts.rows.first().id;
        provider.setActive(true);
        QTRY_VERIFY(provider.valid());
        provider.watch(id);
        QTRY_COMPARE(provider.reading(id).state, ReadingState::Current);
        QVERIFY(worker.prepare(progress(), true));
        provider.investigate(id, "scratch", false);
        QTRY_COMPARE(provider.result().entries, 24);
        QVERIFY(provider.watching().isEmpty());
        QCOMPARE(provider.reading(id).state, ReadingState::Stale);
        generation->store(31);
        provider.refresh();
        const auto replacement = fixture(31).mounts.rows.first().id;
        QTRY_VERIFY(provider.mount(replacement).local && !provider.busy());
        QVERIFY(!provider.mount(id).local && provider.watching().isEmpty());
        QVERIFY(provider.scanId().isEmpty() && provider.result().rows.isEmpty());
        QCOMPARE(provider.reading(replacement).state, ReadingState::Waiting);
        QCOMPARE(provider.reading(id).state, ReadingState::Waiting);
        QCOMPARE(worker.starts(), 2);
    }

    void lateDiscoveryAfterHideAndReshow() {
        struct Gate {
            std::atomic<int> calls{0};
            QSemaphore release;
        };
        auto gate = std::make_shared<Gate>();
        FakeWorker worker;
        Provider provider(
            nullptr,
            [gate] {
                if (++gate->calls == 1) {
                    gate->release.tryAcquire(1, 4000);
                    return fixture(30);
                }
                return fixture(31);
            },
            worker.executable);
        provider.setActive(true);
        QTRY_COMPARE(gate->calls.load(), 1);
        for (int i = 0; i < 10; ++i)
            provider.refresh();
        QSignalSpy snapshots(&provider, &Provider::snapshotReady);
        provider.setActive(false);
        provider.refresh();
        QCOMPARE(snapshots.size(), 0);
        provider.setActive(true);
        gate->release.release();
        QTRY_VERIFY(provider.mount(fixture(31).mounts.rows.first().id).local);
        QCOMPARE(gate->calls.load(), 2);
        QCOMPARE(snapshots.size(), 1);
        QVERIFY(!provider.mount(fixture(30).mounts.rows.first().id).local);
        QCOMPARE(worker.starts(), 0);
    }
};

QTEST_GUILESS_MAIN(StorageProviderTests)
#include "StorageProviderTests.moc"
