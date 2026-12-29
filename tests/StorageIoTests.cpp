#include "../src/services/StorageIo.h"

#include <QTemporaryDir>
#include <QtTest>

using namespace Storage;

namespace {

void writeFixture(const QString& path, const QByteArray& data) {
    QVERIFY(QDir().mkpath(QFileInfo(path).path()));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QCOMPARE(file.write(data), data.size());
}

void deviceLink(const QString& root, const QString& number, const QString& device) {
    QVERIFY(QDir().mkpath(root + "/sys/dev/block"));
    const QString path = root + "/sys/devices/" + device;
    writeFixture(path + "/diskseq", "42\n");
    QVERIFY(QFile::link(path, root + "/sys/dev/block/" + number));
}

IoSample initial() {
    IoSample sample;
    sample.devices = {{"259:1", "nvme0n1p1", IoKind::Partition, 11, 42, {10, 0, 100, 8, 12, 0, 200, 8, 2, 20, 40}}};
    sample.monotonicMs = 1000;
    sample.bootMs = 5000;
    return sample;
}

IoSample later() {
    auto sample = initial();
    sample.monotonicMs += 2000;
    sample.bootMs += 2000;
    sample.devices[0].fields = {14, 0, 116, 10, 22, 0, 208, 30, 0, 520, 6040};
    return sample;
}

} // namespace

class StorageIoTests : public QObject {
    Q_OBJECT

  private slots:
    void layersAndPressure() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const auto dir = root.path();
        deviceLink(dir, "259:0", "pci/block/nvme0n1");
        deviceLink(dir, "259:1", "pci/block/nvme0n1/nvme0n1p1");
        writeFixture(dir + "/sys/devices/pci/block/nvme0n1/nvme0n1p1/partition", "1\n");
        deviceLink(dir, "253:0", "virtual/block/dm-0");
        deviceLink(dir, "252:0", "virtual/block/zram0");
        deviceLink(dir, "7:1", "virtual/block/loop1");

        const auto line = QByteArray(" 10 0 100 8 12 0 200 8 2 20 40 0 0 0 0 0 0\n");
        const auto stats =
            " 259 0 nvme0n1" + line + "259   1 nvme0n1p1" + line + "253 0 dm-0" + line + "252 0 zram0" + line + "7 1 loop1" + line;
        writeFixture(dir + "/proc/diskstats", stats);
        writeFixture(dir + "/proc/pressure/io",
                     "some avg10=9.51 avg60=4.00 avg300=0.11 total=44\nfull avg10=1.00 avg60=0.4 avg300=0.1 total=2\n");

        const auto sample = readIoFrom(dir + "/proc", dir + "/sys");
        const auto report = compareIo({}, sample);
        QVERIFY(!report.partial);
        QCOMPARE(report.rows.size(), 5);
        QCOMPARE(report.rows[0].kind, IoKind::Disk);
        QCOMPARE(report.rows[1].kind, IoKind::Partition);
        QCOMPARE(report.rows[1].device, "259:1");
        QCOMPARE(report.rows[2].kind, IoKind::Mapper);
        QCOMPARE(report.rows[3].kind, IoKind::Zram);
        QCOMPARE(report.rows[4].kind, IoKind::Virtual);
        QCOMPARE(report.rows[1].state, IoState::WarmingUp);
        QVERIFY(!report.rows[1].writeBps);
        QCOMPARE(sample.devices[1].diskSequence, 42U);
        QVERIFY(sample.devices[1].fields == initial().devices[0].fields);
        QCOMPARE(report.some10.value_or(-1), 9.51);
        QCOMPARE(report.full10.value_or(-1), 1.0);

        writeFixture(dir + "/sys/devices/pci/block/nvme0n1/diskseq", "43\n");
        auto after = readIoFrom(dir + "/proc", dir + "/sys");
        after.monotonicMs = sample.monotonicMs + 2000;
        after.bootMs = sample.bootMs + 2000;
        const auto changed = compareIo(sample, after);
        QCOMPARE(changed.rows[0].state, IoState::Reset);
        QCOMPARE(changed.rows[1].state, IoState::Reset);
        QCOMPARE(changed.rows[2].state, IoState::Ready);
    }

    void rates() {
        const auto row = compareIo(initial(), later()).rows.first();
        QCOMPARE(row.state, IoState::Ready);
        QCOMPARE(row.readBps.value_or(-1), 4096.0);
        QCOMPARE(row.writeBps.value_or(-1), 2048.0);
        QCOMPARE(row.readOps.value_or(-1), 2.0);
        QCOMPARE(row.writeOps.value_or(-1), 5.0);
        QCOMPARE(row.busyPercent.value_or(-1), 25.0);
        QCOMPARE(row.queueDepth.value_or(-1), 3.0);

        auto late = later();
        late.devices[0].fields[9] = 2021; // more busy ms than elapsed ms
        late.devices[0].fields[10] = 40;  // active with no weighted time
        const auto unsupported = compareIo(initial(), late).rows.first();
        QVERIFY(!unsupported.busyPercent && !unsupported.queueDepth);
        QVERIFY(unsupported.readBps);
    }

    void discontinuities() {
        auto check = [](const IoSample& sample, IoState state) {
            const auto row = compareIo(initial(), sample).rows.first();
            QCOMPARE(row.state, state);
            QVERIFY(!row.readBps && !row.writeBps && !row.busyPercent && !row.queueDepth);
        };
        auto current = later();
        current.bootMs += 3000;
        check(current, IoState::WarmingUp);
        current.monotonicMs += 60000;
        current.bootMs += 57000;
        check(current, IoState::WarmingUp);
        check(initial(), IoState::WarmingUp);
        current = later();
        current.devices[0].fields[0] = 1;
        check(current, IoState::Reset);
        current = later();
        current.devices[0].fields[6] = std::numeric_limits<quint64>::max();
        check(current, IoState::Reset);
        current = later();
        ++current.devices[0].inode;
        check(current, IoState::Reset);
    }

    void missingAndBounded() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const auto dir = root.path();
        auto collect = [&] { return readIoFrom(dir + "/proc", dir + "/sys"); };
        const auto absent = collect();
        QVERIFY(absent.devices.isEmpty() && !absent.some10 && !absent.full10);
        writeFixture(dir + "/proc/pressure/io", "some avg10=nan\nfull avg10=101.2\n");
        writeFixture(dir + "/proc/diskstats", "8 1 truncated\n8 1 sda1 0 0 0 0 0 0 0 0 0 0 0\n8 1 dup 0 0 0 0 0 0 0 0 0 0 0\n");
        const auto report = compareIo({}, collect());
        QVERIFY(report.partial && !report.some10 && !report.full10);
        QCOMPARE(report.rows.size(), 1);
        QCOMPARE(report.rows.first().state, IoState::Unavailable);

        QByteArray many;
        for (int i = 0; i < 4096; ++i)
            many += "8 " + QByteArray::number(i) + " vda 0 0 0 0 0 0 0 0 0 0 0\n";
        writeFixture(dir + "/proc/diskstats", many);
        const auto capped = collect();
        QVERIFY(capped.partial);
        QCOMPARE(capped.devices.size(), 512);
        writeFixture(dir + "/proc/diskstats", many.repeated(3));
        QVERIFY(collect().devices.isEmpty());
    }
};

QTEST_GUILESS_MAIN(StorageIoTests)
#include "StorageIoTests.moc"
