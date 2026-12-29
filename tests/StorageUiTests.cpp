#include "SyncHttpStub.h"
#include "src/core/SystemCenter.h"
#include "src/services/IncidentReport.h"
#include "src/ui/ThemeManager.h"
#include "src/widgets/IncidentPage.h"
#include "src/widgets/StoragePage.h"

#include <QApplication>
#include <QLabel>
#include <QLineEdit>
#include <QProcess>
#include <QPushButton>
#include <QScopeGuard>
#include <QSemaphore>
#include <QSettings>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QTranslator>
#include <QTreeWidget>
#include <QtTest>
#include <utility>

using namespace Storage;

namespace {
Discovery fixture() {
    Discovery data;
    data.mounts = parseMounts("30 22 259:1 / / rw - ext4 /dev/nvme0n1p1 rw\n"
                              "33 30 8:17 / /scratch-media rw - ntfs3 /dev/sdb1 rw\n"
                              "42 30 0:53 / /remote rw - fuse.rclone remote: rw\n",
                              "boot");
    data.io.some10 = 5;
    data.io.full10 = 1;
    data.io.devices = {
        {"259:1", "nvme0n1p1", IoKind::Partition, 2, 1}, {"8:17", "sdb1", IoKind::Partition, 3, 2}, {"252:0", "zram0", IoKind::Zram, 4, 3}};
    return data;
}

// The test process doubles as a worker so the page cannot touch a live filesystem.
int fixtureWorker() {
    QFile in, out;
    if (!in.open(stdin, QIODevice::ReadOnly) || !out.open(stdout, QIODevice::WriteOnly))
        return 1;
    const auto bytes = in.read(8193);
    const auto media = fixture().mounts.rows[1].id;
    Reply reply;
    if (bytes == request(Request::Measure, media, {}, false)) {
        reply.capacity = {100ULL << 30, 0, 0, 0, 0};
    } else if (bytes == request(Request::Scan, media, "slow", false)) {
        QThread::sleep(10);
        return 1;
    } else if (bytes == request(Request::Scan, media, "var/cache", false)) {
        reply.scan.state = ScanState::Partial;
        reply.scan.rows = {{"remux", 123456789}, {"small", 4096}};
        reply.scan.entries = 19;
        reply.scan.errors = 1;
    } else {
        return 1;
    }
    reply.ok = true;
    out.write(encodeReply(reply));
    return 0;
}
} // namespace

class StorageUiTests : public QObject {
    Q_OBJECT
  private slots:
    void explorer_data() {
        QTest::addColumn<QString>("language");
        QTest::addColumn<QString>("theme");
        for (auto lang : {"en", "pl"})
            for (auto name : {"System", "Dark", "Light", "OLED"})
                QTest::newRow(qPrintable(QString(lang) + "-" + name)) << QString(lang) << QString(name);
    }
    void explorer() {
        QFETCH(QString, language);
        QFETCH(QString, theme);
        QSettings().clear();
        QTranslator translator;
        if (language == "pl") {
            QVERIFY(translator.load(QStringLiteral(LSD_TEST_QM_PATH)));
            QVERIFY(qApp->installTranslator(&translator));
        }
        QLocale::setDefault(language == "pl" ? QLocale::Polish : QLocale::English);
        ThemeManager::applyToApplication(theme, QPalette());
        SystemCenter center(nullptr, fixture);
        StoragePage page(&center);
        page.resize(570, 510);
        auto* rows = page.findChild<QTreeWidget*>("storageMounts");
        auto* filter = page.findChild<QLineEdit*>("storageFilter");
        auto* watch = page.findChild<QPushButton*>("storageWatch");
        auto* pin = page.findChild<QPushButton*>("storagePin");
        auto* tabs = page.findChild<QTabWidget*>("storageTabs");
        auto* path = page.findChild<QLineEdit*>("storagePath");
        auto* scan = page.findChild<QPushButton*>("storageScan");
        auto* children = page.findChild<QTreeWidget*>("storageChildren");
        QVERIFY(rows && filter && watch && pin && tabs && path && scan && children);
        const auto capture = [&](int tab) {
            const auto dir = qEnvironmentVariable("LSD_CAPTURE_DIR");
            if (!dir.isEmpty()) {
                QDir().mkpath(dir);
                QVERIFY(page.grab().save(dir + "/" + language + "-" + theme + "-" + QString::number(tab) + ".png"));
            }
        };
        page.show();
        QTRY_COMPARE(rows->topLevelItemCount(), 3);
        QCOMPARE(rows->headerItem()->text(0), language == "pl" ? QString("Punkt montowania") : QString("Mount"));
        QVERIFY(!center.storage.busy());
        rows->sortItems(0, Qt::DescendingOrder);
        const auto media = fixture().mounts.rows[1].id;
        page.selectRecord(fixture().mounts.rows[2].id);
        QVERIFY(!watch->isEnabled() && !scan->isEnabled());
        page.selectRecord(media);
        QCOMPARE(rows->currentItem()->text(0), "/scratch-media");
        filter->setText("remote");
        QVERIFY(!watch->isEnabled() && !pin->isEnabled());
        page.selectRecord(media);
        QVERIFY(watch->isEnabled());
        pin->click();
        QVERIFY(center.isFavorite("storage", media));
        QCOMPARE(center.overview().rows.first().id, media);
        QCOMPARE(center.search("scratch-media").rows.first().meta.value("module").toString(), "storage");
        QTest::keyClick(watch, Qt::Key_Space);
        QTRY_COMPARE(center.storage.reading(media).state, ReadingState::Current);
        QCOMPARE(rows->currentItem()->data(0, Qt::UserRole).toString(), media);
        QTRY_VERIFY(rows->visualItemRect(rows->currentItem()).intersects(rows->viewport()->rect()));
        QCOMPARE(center.attentionCount(), 1);
        QVERIFY(!center.diagnosticReport().toJson().contains("scratch-media"));
        QFile log(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/events.json");
        QVERIFY(log.open(QIODevice::ReadOnly));
        const auto events = log.readAll();
        QVERIFY(events.contains("attention") && !events.contains("scratch-media") && !events.contains(media.toUtf8()));
        capture(0);
        tabs->setCurrentIndex(1);
        auto* devices = page.findChild<QTreeWidget*>("storageIoTable");
        QVERIFY(devices && devices->currentItem());
        QCOMPARE(devices->currentItem()->data(0, Qt::UserRole).toString(), "8:17");
        capture(1);
        tabs->setCurrentIndex(2);
        QVERIFY(!scan->isEnabled());
        path->setText("var/cache");
        QVERIFY(scan->isEnabled());
        scan->click();
        QTRY_VERIFY(!center.storage.busy());
        QCOMPARE(center.storage.result().state, ScanState::Partial);
        QCOMPARE(children->topLevelItemCount(), 2);
        QCOMPARE(children->topLevelItem(0)->text(0), "remux");
        QCOMPARE(center.attentionCount(), 0);
        capture(2);
        path->setText("unrelated");
        QCOMPARE(children->topLevelItemCount(), 0);
        page.hide();
        QVERIFY(!center.storage.active());
        QVERIFY(center.storage.scanId().isEmpty());
        QSettings().setValue("modules/storage", false);
        page.show();
        QVERIFY(!center.storage.active());
        QVERIFY(center.search("scratch-media").rows.isEmpty());
    }

    void fullDiskDuringSyncOutage() {
        QSettings settings;
        settings.clear();
        for (const auto& module : centerModules())
            settings.setValue("modules/" + module.id, module.id == "storage" || module.id == "sync" || module.id == "incidents");

        QTemporaryDir bin;
        QVERIFY(bin.isValid());
        QFile journal(bin.filePath("journalctl"));
        QVERIFY(journal.open(QIODevice::WriteOnly));
        journal.write(R"SH(#!/bin/sh
echo read >> "$PATH/called"
echo '{"__REALTIME_TIMESTAMP":"1700000000000000","__MONOTONIC_TIMESTAMP":"1000000","__CURSOR":"private-cursor","_BOOT_ID":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa","_SYSTEMD_UNIT":"private.service","MESSAGE":"private-write: ENOSPC"}'
)SH");
        QVERIFY(journal.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        journal.close();
        const auto path = qgetenv("PATH");
        const auto restore = qScopeGuard([path] { qputenv("PATH", path); });
        qputenv("PATH", bin.path().toUtf8());

        auto* pool = QThreadPool::globalInstance();
        const auto threads = pool->maxThreadCount();
        pool->setMaxThreadCount(1);
        auto gate = std::make_shared<QSemaphore>();
        auto entered = std::make_shared<QSemaphore>();
        const auto release = qScopeGuard([&] {
            gate->release();
            pool->setMaxThreadCount(threads);
        });
        SystemCenter center(nullptr, [gate, entered, first = std::make_shared<bool>(true)] {
            if (!std::exchange(*first, false)) {
                entered->release();
                gate->tryAcquire(1, 5000);
            }
            return fixture();
        });
        IncidentPage page(&center);
        page.show();
        center.refreshScheduled();
        center.refresh("incidents");
        auto& storage = center.storage;
        storage.setActive(true);
        const auto id = fixture().mounts.rows[1].id;
        QTRY_VERIFY(storage.valid());
        storage.watch(id);
        QTRY_COMPARE(storage.reading(id).state, ReadingState::Current);
        QCOMPARE(storage.reading(id).capacity.available, 0ULL);
        QVERIFY(center.snapshot("storage").rows.at(1).attention);
        QVERIFY(!QFile::exists(bin.filePath("called")));

        storage.investigate(id, "slow", false);
        storage.refresh();
        QTRY_VERIFY(entered->available());
        SyncHttpStub server; // Keep a request open until the provider times it out.
        QVERIFY(center.sync.configureSyncthing({server.serverPort(), {"private-folder"}}, "private-key"));
        QTRY_COMPARE(server.requests.size(), 1);
        QVERIFY(storage.scanning());
        QCOMPARE(storage.reading(id).state, ReadingState::Stale);

        auto* read = page.findChild<QPushButton*>("incidentRead");
        auto* open = page.findChild<QPushButton*>("incidentOpen");
        QVERIFY(read && open);
        QSignalSpy ready(&center.incidents, &IncidentProvider::timelineReady);
        QSignalSpy navigation(&page, &IncidentPage::navigate);
        read->click();
        QTRY_COMPARE_WITH_TIMEOUT(ready.size(), 1, 1500);
        QVERIFY(storage.scanning() && center.sync.busy());
        auto timeline = ready.first().first().value<Incidents::Timeline>();
        QCOMPARE(timeline.groups.size(), 1);
        QCOMPARE(timeline.groups.first().kind, Incidents::Kind::NoSpace);
        QVERIFY(!Incidents::Report(timeline, false).json().contains("private"));
        QTRY_VERIFY(!center.sync.busy());
        QCOMPARE(center.sync.samples().first().read, Sync::Read::Timeout);
        QVERIFY(!center.snapshot("sync").error.isEmpty());
        QVERIFY(!center.diagnosticReport().toJson().contains("private"));
        QVERIFY(open->isEnabled());
        open->click();
        QCOMPARE(navigation.size(), 1);
        QCOMPARE(navigation.first().first().toString(), "storage");
        QVERIFY(storage.scanning());
        storage.cancel();
        QTRY_VERIFY(!storage.busy());
        QCOMPARE(storage.result().state, ScanState::Cancelled);
        storage.setActive(false);
        page.hide();
        settings.setValue("modules/storage", false);
        page.show();
        QVERIFY(!open->isEnabled());
        settings.clear();
    }

    void applicationEntry() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto data = dir.filePath("LocalTools/Linux Service Dashboard");
        QVERIFY(QDir().mkpath(data));
        QFile file(data + "/capacity-v1.dat");
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("synthetic");
        file.close();
        QProcess p;
        auto env = QProcessEnvironment::systemEnvironment();
        env.insert("XDG_DATA_HOME", dir.path());
        env.insert("HOME", dir.path());
        env.insert("XDG_CONFIG_HOME", dir.path());
        env.remove("DISPLAY");
        env.remove("WAYLAND_DISPLAY");
        p.setProcessEnvironment(env);
        p.start(QStringLiteral(LSD_APP_PATH), {"--storage-worker"});
        QVERIFY(p.waitForStarted());
        p.write("malformed");
        p.closeWriteChannel();
        QVERIFY(p.waitForFinished(5000));
        QVERIFY(p.exitCode() != 0 && file.exists());
        p.start(QStringLiteral(LSD_APP_PATH), {"--storage-worker"});
        QVERIFY(p.waitForStarted());
        p.write(request(Request::Clear, {}, {}, false));
        p.closeWriteChannel();
        QVERIFY(p.waitForFinished(5000));
        QCOMPARE(p.exitCode(), 0);
        QVERIFY(decodeReply(p.readAllStandardOutput().trimmed()).ok);
        QVERIFY(!file.exists());
    }
};

int main(int argc, char** argv) {
    if (argc == 2 && QByteArray(argv[1]) == "--storage-worker")
        return fixtureWorker();
    QTemporaryDir tmp;
    if (!tmp.isValid())
        return 1;
    qputenv("XDG_CONFIG_HOME", tmp.path().toUtf8());
    qputenv("XDG_DATA_HOME", tmp.path().toUtf8());
    QApplication app(argc, argv);
    app.setStyle("Fusion");
    app.setOrganizationName("StorageTests");
    app.setApplicationName("StorageUiTests");
    StorageUiTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "StorageUiTests.moc"
