#include "src/services/StorageWorker.h"

#include <QtTest>
using namespace Storage;

class StorageMountsTests : public QObject {
    Q_OBJECT
  private slots:
    void mounts() {
        const QByteArray fixture = "30 22 259:1 / / rw - ext4 /dev/nvme0n1p1 rw\n"
                                   "32 30 8:16 /sub /link rw - ext4 /dev/sdb rw\n"
                                   "33 30 8:16 / /local\\040drive rw - ext4 /dev/sdb rw\n"
                                   "39 30 8:17 / /win ro - ntfs3 /dev/sdb1 ro\n"
                                   "40 30 0:52 / /cloud rw - fuse.rclone cloud: rw\n"
                                   "41 30 0:54 / /auto rw - autofs systemd-1 rw\n"
                                   "42 41 8:18 / /auto/data rw - ext4 /dev/sdb2 rw\n"
                                   "45 30 0:57 / /net rw - nfs4 host:/path rw\n";
        const auto m = parseMounts(fixture, "boot");
        QVERIFY(m.valid);
        QCOMPARE(m.rows.size(), 7);
        QVERIFY(m.rows[0].local && m.rows[1].local && m.rows[2].local);
        QVERIFY(m.rows[0].writable && !m.rows[2].writable);
        QCOMPARE(m.rows[1].aliases, 1);
        QCOMPARE(m.rows[1].target, "/local drive");
        for (int i = 3; i < 7; ++i) {
            QVERIFY(!m.rows[i].local);
            QCOMPARE(openMount(m.rows[i]), -1);
        }
        QCOMPARE(m.rows[0].id, parseMounts(fixture, "boot").rows[0].id);
        QVERIFY(m.rows[0].id != parseMounts(fixture, "new").rows[0].id);
        QVERIFY(m.rows[0].id != parseMounts(QByteArray(fixture).replace("30 22", "60 22"), "boot").rows[0].id);
        QVERIFY(m.rows[0].id != parseMounts(QByteArray(fixture).replace("rw - ext4", "ro - ext4"), "boot").rows[0].id);
        QVERIFY(historyKey(m.rows[0].id, 100) != historyKey(m.rows[0].id, 101));
        QCOMPARE(historyKey(m.rows[0].id, 0), m.rows[0].id);
        const auto overmounted = parseMounts(fixture + "46 30 0:58 / /local\\040drive rw - autofs systemd-1 rw\n", "boot");
        QVERIFY(!overmounted.rows[1].local);
        QVERIFY(!parseMounts(fixture + "truncated", "boot").valid);
        QVERIFY(!parseMounts(fixture + "malformed\n", "boot").valid);
        QVERIFY(!parseMounts(fixture, {}).rows[0].local);
    }
    void pressure() {
        auto c = capacity(4096, 1000, 60, 10, 5000, 3000);
        QVERIFY(c && c->lowBytes() && !c->lowInodes());
        QCOMPARE(c->free - c->available, 50 * 4096);
        c = capacity(512, 1000, 800, 700, 500, 0);
        QVERIFY(c && !c->lowBytes() && c->lowInodes());
        QVERIFY(!capacity(1, 1000, 800, 700, 0, 0)->lowInodes());
        QVERIFY(!capacity(1, 1000, 800, 900, 0, 0));
        QVERIFY(!capacity(4096, UINT64_MAX, 0, 0, 0, 0));
        QVERIFY(!decodeReply("broken").ok);
    }
};

QTEST_GUILESS_MAIN(StorageMountsTests)
#include "StorageMountsTests.moc"
