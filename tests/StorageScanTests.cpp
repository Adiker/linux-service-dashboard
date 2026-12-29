#include "src/services/StorageScan.h"

#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest>
#include <fcntl.h>
#include <linux/openat2.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

using namespace Storage;

namespace {
struct Tree {
    QTemporaryDir tmp;
    int fd = tmp.isValid() ? open(QFile::encodeName(tmp.path()), O_PATH | O_DIRECTORY | O_CLOEXEC) : -1;
    ~Tree() {
        if (fd >= 0)
            close(fd);
    }

    bool write(const QString& path, int bytes, qint64 offset = 0) {
        QFile file(tmp.filePath(path));
        return file.open(QIODevice::WriteOnly) && file.seek(offset) && file.write(QByteArray(bytes, 'x')) == bytes && file.flush();
    }
    quint64 allocated(const char* name) const {
        struct stat st {};
        return fstatat(fd, name, &st, AT_SYMLINK_NOFOLLOW) == 0 ? quint64(st.st_blocks) * 512 : 0;
    }
};
} // namespace

class StorageScanTests : public QObject {
    Q_OBJECT
  private slots:
    void initTestCase() {
        Tree tree;
        QVERIFY(tree.fd >= 0);
        open_how how{};
        how.flags = O_DIRECTORY | O_PATH;
        how.resolve = RESOLVE_NO_XDEV | RESOLVE_BENEATH | RESOLVE_NO_SYMLINKS;
        int check = int(syscall(SYS_openat2, tree.fd, ".", &how, sizeof(how)));
        if (check < 0) {
            QCOMPARE(scan(tree.fd, ".").state, ScanState::Unavailable);
            QSKIP("openat2 unavailable on this kernel or sandbox");
        }
        close(check);
    }

    void allocatedBytesAndLinks() {
        Tree tree;
        QVERIFY(mkdirat(tree.fd, "cache", 0700) == 0);
        QVERIFY(mkdirat(tree.fd, "other", 0700) == 0);
        QVERIFY(tree.write("cache/sparse", 4096, 1LL << 30));
        QVERIFY(tree.write("cache/remux", 65536));
        QVERIFY(tree.write("direct", 4096));
        QVERIFY(linkat(tree.fd, "cache/remux", tree.fd, "cache/second", 0) == 0);
        QVERIFY(symlinkat("../other", tree.fd, "cache/link") == 0);
        QVERIFY(mkfifoat(tree.fd, "pipe", 0600) == 0);
        const auto result = scan(tree.fd, ".");
        QCOMPARE(result.state, ScanState::Complete);
        QCOMPARE(result.rows.size(), 2);
        QCOMPARE(result.rows.first().name, QByteArray("cache"));
        QCOMPARE(result.rows.first().bytes, tree.allocated("cache") + tree.allocated("cache/sparse") + tree.allocated("cache/remux"));
        QCOMPARE(result.directBytes, tree.allocated("direct"));
        QCOMPARE(result.skipped, 3);
        QVERIFY(!result.deletedChecked);

        QVERIFY(tree.write("other/scratch", 256 * 1024));
        const auto grown = scan(tree.fd, ".", {.top = 1});
        QCOMPARE(grown.rows.size(), 1);
        QCOMPARE(grown.rows.first().name, QByteArray("other"));
        QCOMPARE(grown.rows.first().bytes, tree.allocated("other") + tree.allocated("other/scratch"));
        QCOMPARE(scan(tree.fd, "other").directBytes, tree.allocated("other/scratch"));
    }

    void repeatScanNeedsMatchingDirectoriesAndCompleteEvidence() {
        Tree tree;
        QVERIFY(mkdirat(tree.fd, "child", 0700) == 0);
        const auto first = scan(tree.fd, ".");
        QVERIFY(tree.write("child/chunk", 262144));
        auto second = scan(tree.fd, ".");
        compareScans(first, second);
        QVERIFY(second.rows[0].change);
        QCOMPARE(*second.rows[0].change, qint64(second.rows[0].bytes) - qint64(first.rows[0].bytes));
        QVERIFY(*second.rows[0].change > 0);
        auto previous = first;
        ++previous.rows[0].inode;
        compareScans(previous, second);
        QVERIFY(!second.rows[0].change);
        previous = first;
        previous.state = ScanState::Partial;
        compareScans(previous, second);
        QVERIFY(!second.rows[0].change);
        previous = first;
        ++previous.rootInode;
        compareScans(previous, second);
        QVERIFY(!second.rows[0].change);
    }

    void neverEscapeOrImplicitlyScanRoot() {
        Tree tree;
        QVERIFY(QDir(tree.tmp.path()).mkpath("ok/nested"));
        QVERIFY(symlinkat("ok", tree.fd, "link") == 0);
        const QList<QByteArray> bad = {"", "..", "/", "/tmp", "ok/../ok", "link", "link/nested", "missing", QByteArray("ok\0bad", 6)};
        for (const auto& path : bad)
            QCOMPARE(scan(tree.fd, path).state, ScanState::Unavailable);
        QCOMPARE(scan(AT_FDCWD, ".").state, ScanState::Unavailable);
        QCOMPARE(scan(tree.fd, "ok/nested").state, ScanState::Complete);

        // A real mount boundary with no mount privileges and no procfs enumeration.
        const int root = open("/", O_DIRECTORY | O_PATH | O_CLOEXEC);
        const auto release = qScopeGuard([&] { close(root); });
        struct statx a {
        }, b{};
        if (!statx(root, "", AT_EMPTY_PATH, STATX_MNT_ID, &a) && !statx(root, "proc", AT_NO_AUTOMOUNT, STATX_MNT_ID, &b) &&
            a.stx_mnt_id != b.stx_mnt_id)
            QCOMPARE(scan(root, "proc").state, ScanState::Unavailable);
    }

    void deniedAndDepthLimited() {
        Tree tree;
        QVERIFY(QDir(tree.tmp.path()).mkpath("parent/nested"));
        auto result = scan(tree.fd, ".", {.depth = 1});
        QCOMPARE(result.state, ScanState::Partial);
        QVERIFY(result.depthLimited);
        QCOMPARE(result.entries, 1);
        QVERIFY(fchmodat(tree.fd, "parent", 0000, 0) == 0);
        const auto restore = qScopeGuard([&] { fchmodat(tree.fd, "parent", 0700, 0); });
        if (faccessat(tree.fd, "parent", R_OK, AT_EACCESS) < 0) {
            result = scan(tree.fd, ".");
            QCOMPARE(result.state, ScanState::Partial);
            QCOMPARE(result.errors, 1);
            QCOMPARE(scan(tree.fd, "parent").state, ScanState::Unavailable);
        }
    }

    void boundedGrowingTree() {
        Tree tree;
        for (int i = 0; i < 80; ++i)
            QVERIFY(tree.write(QString::number(i), 4096));
        int calls = 0;
        auto limited = scan(tree.fd, ".", {.entries = 31}, [&] {
            tree.write("new-" + QString::number(++calls), 4096);
            return false;
        });
        QCOMPARE(limited.entries, 31);
        QCOMPARE(limited.state, ScanState::Partial);
        QVERIFY(limited.entryLimited);
        QVERIFY(calls > 30);

        int remaining = 20;
        auto cancelled = scan(tree.fd, ".", {}, [&] { return --remaining == 0; });
        QCOMPARE(cancelled.state, ScanState::Cancelled);
        QVERIFY(cancelled.entries > 0 && cancelled.entries < 20);
        auto timeout = scan(tree.fd, ".", {.milliseconds = 1}, [] {
            QThread::msleep(3);
            return false;
        });
        QVERIFY(timeout.timedOut);
        QVERIFY(timeout.state != ScanState::Complete);
    }

    void progressWhileInsideOneChild() {
        Tree tree;
        QVERIFY(mkdirat(tree.fd, "cache", 0700) == 0);
        for (int i = 0; i < 32; ++i)
            QVERIFY(tree.write("cache/" + QString::number(i), 4096));

        int checks = 0;
        ScanResult preview;
        const auto result = scan(
            tree.fd, ".", {},
            [&] {
                // Simulate a slow directory, then cancel on the first useful preview.
                if (++checks == 12)
                    QThread::msleep(260);
                return !preview.rows.isEmpty();
            },
            [&](const ScanResult& partial) { preview = partial; });
        QCOMPARE(preview.state, ScanState::Partial);
        QCOMPARE(preview.rows.size(), 1);
        QCOMPARE(preview.rows.first().name, QByteArray("cache"));
        QVERIFY(preview.entries < 33);
        QCOMPARE(result.state, ScanState::Cancelled);
        QCOMPARE(result.rows.size(), 1);
        QVERIFY(result.rows.first().bytes >= preview.rows.first().bytes);
    }

    void deletedOpenSameProcessOnly() {
        Tree tree;
        const auto baseline = scan(tree.fd, ".", {.deleted = true, .deletedSelfOnly = true});
        if (!baseline.deletedChecked)
            QSKIP("procfs unavailable");
        QVERIFY(tree.write("deleted", 32768));
        auto bytes = tree.allocated("deleted");
        QFile file(tree.tmp.filePath("deleted"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const int duplicate = dup(file.handle());
        const auto release = qScopeGuard([&] { close(duplicate); });
        QVERIFY(duplicate >= 0);
        QVERIFY(unlinkat(tree.fd, "deleted", 0) == 0);
        auto result = scan(tree.fd, ".", {.deleted = true, .deletedSelfOnly = true});
        QCOMPARE(result.entries, 0);
        QCOMPARE(result.deletedFiles, baseline.deletedFiles + 1);
        QCOMPARE(result.deletedBytes, baseline.deletedBytes + bytes);
    }
};
QTEST_GUILESS_MAIN(StorageScanTests)
#include "StorageScanTests.moc"
