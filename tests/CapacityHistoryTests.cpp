#include "src/core/CapacityHistory.h"

#include <QTemporaryDir>
#include <QtTest>
#include <sys/stat.h>

using namespace Storage;

namespace {
constexpr quint64 MiB = 1024 * 1024;
const QString id(64, 'a');

CapacityPoint sample(int second, quint64 available = 1000 * MiB) {
    return {1700000000000 + second * 1000LL, 100000 + second * 1000LL, 2000 * MiB, available};
}
} // namespace

class CapacityHistoryTests : public QObject {
    Q_OBJECT

  private slots:
    void sustainedOnly() {
        CapacityHistory history;
        for (int i = 0; i <= 5; ++i) {
            const auto trend = history.recordAt(id, sample(6 * i, (1000 - 6 * i) * MiB));
            if (!i) {
                QCOMPARE(trend.state, TrendState::Insufficient);
                continue;
            }
            QCOMPARE(trend.bytesPerSecond, double(MiB));
            QCOMPARE(trend.growthBytes, qint64(i * 6 * MiB));
            QCOMPARE(trend.seconds, 6. * i);
            QCOMPARE(trend.state, i == 5 ? TrendState::Sustained : TrendState::Measured);
            QCOMPARE(trend.secondsToFull, i == 5 ? 970. : 0.);
        }
        auto trend = history.recordAt(id, sample(40, 970 * MiB));
        QCOMPARE(trend.state, TrendState::Measured); // plateau
        QCOMPARE(trend.secondsToFull, 0.);
        trend = history.recordAt(id, sample(50, 1100 * MiB));
        QCOMPARE(trend.bytesPerSecond, -2. * MiB);
        QCOMPARE(trend.state, TrendState::Measured);
    }

    void noCountdownForSpikesOrTinyChanges() {
        for (quint64 step : {quint64(1), MiB}) {
            CapacityHistory history;
            CapacityTrend trend;
            for (int i = 0; i <= 6; ++i) {
                const auto burst = (step == MiB && i > 0) ? 500 * MiB : 0;
                trend = history.recordAt(id, sample(10 * i, 1000 * MiB - burst - i * step));
            }
            QCOMPARE(trend.state, TrendState::Measured);
            QCOMPARE(trend.secondsToFull, 0.);
        }
    }

    void discontinuities() {
        auto resized = sample(10);
        resized.total *= 2;
        auto slept = sample(10);
        slept.wallMs += 60000;
        auto rollback = sample(10);
        rollback.wallMs -= 20000;
        auto reset = sample(10);
        reset.monotonicMs = 0;
        for (const auto& changed : {sample(91), resized, slept, rollback, reset}) {
            CapacityHistory history;
            history.recordAt(id, sample(0));
            const auto stale = history.recordAt(id, changed);
            QCOMPARE(stale.state, TrendState::Stale);
            QCOMPARE(stale.bytesPerSecond, 0.);
            auto next = changed;
            next.wallMs += 5000;
            next.monotonicMs += 5000;
            next.available -= MiB;
            QCOMPARE(history.recordAt(id, next).seconds, 5.);
        }

        CapacityHistory history;
        auto large = sample(0, 100000 * MiB);
        large.total = large.available;
        history.recordAt(id, large);
        large.monotonicMs += 1000;
        large.wallMs += 1000;
        large.available = 0;
        QCOMPARE(history.recordAt(id, large).state, TrendState::Stale);
        QCOMPARE(history.recordAt(id, sample(1, 2001 * MiB)).state, TrendState::Unavailable);
        QCOMPARE(history.recordAt("/path", sample(1), true).state, TrendState::Unavailable);
    }

    void retentionAndWindow() {
        CapacityHistory history;
        CapacityTrend trend;
        for (int i = 0; i < 200; ++i)
            trend = history.recordAt(id, sample(i * 5, (1000 - i) * MiB));
        QCOMPARE(trend.points.size(), 180);
        QCOMPARE(trend.seconds, 120.);
        QCOMPARE(trend.growthBytes, 24 * qint64(MiB));
        for (int i = 0; i < 16; ++i)
            history.recordAt(QString::number(i, 16).rightJustified(64, '0'), sample(1000 + i));
        QCOMPARE(history.recordAt(id, sample(1020)).points.size(), 1);
        QCOMPARE(history.recordAt(id, sample(1020 + 86401)).points.size(), 1);
    }

    void optInPrivateRestartAndRemoval() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        CapacityHistory history(dir.path());
        history.recordAt(id, sample(0));
        QVERIFY(QDir(dir.path()).isEmpty());
        auto first = history.recordAt(id, sample(10), true);
        QVERIFY(!first.storageError);
        QCOMPARE(first.points.size(), 1);
        const auto files = QDir(dir.path()).entryInfoList(QDir::Files);
        QCOMPARE(files.size(), 1);
        struct stat info {};
        QCOMPARE(::stat(QFile::encodeName(files.first().absoluteFilePath()).constData(), &info), 0);
        QCOMPARE(info.st_mode & 0777, 0600U);

        CapacityHistory restarted(dir.path());
        auto after = restarted.recordAt(id, sample(20, 990 * MiB), true);
        QVERIFY(!after.storageError);
        QCOMPARE(after.state, TrendState::Measured);
        QCOMPARE(after.bytesPerSecond, double(MiB));
        QCOMPARE(restarted.recordAt(QString(64, 'b'), sample(30), true).state, TrendState::Insufficient);
        QVERIFY(restarted.clear());
        QVERIFY(QDir(dir.path()).isEmpty());
        QCOMPARE(history.recordAt(id, sample(40), true).state, TrendState::Insufficient);
    }

    void malformedOrUnsafeFile() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        CapacityHistory history(dir.path());
        QFile file(dir.filePath("capacity-v1.dat"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.setPermissions(QFile::ReadOwner | QFile::WriteOwner));
        QCOMPARE(file.write("CPH1broken"), 10);
        file.close();
        QVERIFY(history.recordAt(id, sample(0), true).storageError);
        QCOMPARE(file.size(), 10);
        QVERIFY(file.resize(1024 * 1024));
        QVERIFY(history.recordAt(id, sample(0), true).storageError);
        QVERIFY(history.clear());
        QVERIFY(::mkfifo(QFile::encodeName(file.fileName()).constData(), 0600) == 0);
        QVERIFY(history.recordAt(id, sample(0), true).storageError);
        QVERIFY(history.clear());
    }
};

QTEST_GUILESS_MAIN(CapacityHistoryTests)
#include "CapacityHistoryTests.moc"
