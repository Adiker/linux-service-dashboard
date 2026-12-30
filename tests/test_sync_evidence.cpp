#include "src/services/SyncEvidence.h"

#include <QtTest>

using namespace Sync;

class SyncEvidenceTests : public QObject {
    Q_OBJECT
  private slots:
    void localCoverageUsesMatchingBytes() {
        const auto e = parse(Source::Local, R"({
            "state":"syncing","localBytes":4096,"globalBytes":1024,"inSyncBytes":256,
            "needBytes":768,"needTotalItems":8,"needDeletes":1,"receiveOnlyTotalItems":3,
            "version":100000,"stateChanged":"2020-01-01T00:00:00Z"
        })");
        QVERIFY(e);
        QCOMPARE(e->state, State::Active);
        QVERIFY(e->percent == 25.0);
        QVERIFY(e->needItems == 8);
        QVERIFY(e->needDeletes == 1);
        QVERIFY(e->receiveOnlyItems == 3);
        QVERIFY(!e->errors);
        const auto zero = parse(Source::Local, R"({"state":"idle","globalBytes":32,"inSyncBytes":0,"needBytes":32})");
        QVERIFY(zero);
        QCOMPARE(zero->state, State::Idle);
        QVERIFY(zero->percent == 0.0);
        const auto full = parse(Source::Local, R"({"state":"idle","globalBytes":8192,"inSyncBytes":8192,"needBytes":0})");
        QVERIFY(full);
        QCOMPARE(full->state, State::Idle);
        QVERIFY(full->percent == 100.0);
    }

    void stateAndMeasurementAreIndependent() {
        const auto check = [](const QByteArray& json, State state) {
            const auto e = parse(Source::Local, json);
            QVERIFY2(e, json);
            QCOMPARE(e->state, state);
            QVERIFY2(!e->percent, json);
            QVERIFY(!e->checkPaused);
        };
        check(R"({"state":"scanning","globalBytes":10,"localBytes":10})", State::Scanning);
        check(R"({"state":"sync-waiting"})", State::Waiting);
        check(R"({"state":"syncing","inSyncBytes":0})", State::Active);
        check(R"({"state":"idle","globalBytes":0,"inSyncBytes":0})", State::Idle);
        check(R"({"state":"idle","globalBytes":10,"inSyncBytes":10,"needDeletes":1})", State::Idle);
        check(R"({"state":"idle","globalBytes":10,"inSyncBytes":10,"needTotalItems":2})", State::Idle);
        check(R"({"state":"idle","globalBytes":10,"inSyncBytes":10,"receiveOnlyTotalItems":2})", State::Idle);
        check(R"({"state":"paused","globalBytes":10,"inSyncBytes":10})", State::Paused);
        const auto stopped = parse(Source::Local, R"({"state":"","globalBytes":0,"inSyncBytes":0})");
        QVERIFY(stopped && stopped->checkPaused && !stopped->percent);
        QCOMPARE(stopped->state, State::Unknown);
        check(R"({"state":"future","globalBytes":10,"inSyncBytes":10})", State::Unknown);
        check(R"({"state":"error","error":"private path"})", State::Error);
        check(R"({"state":"idle","globalBytes":10,"inSyncBytes":10,"pullErrors":1})", State::Error);
        check(R"({"state":"idle","globalBytes":10,"inSyncBytes":10,"pullErrors":1,"errors":0})", State::Error);
        check(R"({"state":"idle","globalBytes":9223372036854775807,"inSyncBytes":9223372036854775806,"needBytes":1})", State::Idle);
        const auto e = parse(Source::Local, R"({"state":"idle","errors":2,"pullErrors":2})");
        QVERIFY(e && e->errors == 2);
        QCOMPARE(e->state, State::Error);
    }

    void peerRequiresSharingAndARealDenominator() {
        const auto sharing = parse(Source::Peer, R"({"remoteState":"valid","globalBytes":80,"needBytes":20,"completion":75})");
        QVERIFY(sharing && sharing->percent == 75.0);
        QCOMPARE(sharing->state, State::Sharing);
        const auto check = [](const QByteArray& json, State state) {
            const auto e = parse(Source::Peer, json);
            QVERIFY2(e, json);
            QCOMPARE(e->state, state);
            QVERIFY2(!e->percent, json);
            if (state != State::Sharing)
                QVERIFY(!e->globalBytes && !e->needBytes);
        };
        check(R"({"globalBytes":10,"needBytes":0,"completion":100})", State::Unknown);
        check(R"({"remoteState":"unknown","globalBytes":10,"needBytes":0,"completion":100})", State::Unknown);
        check(R"({"remoteState":"future","globalBytes":10,"needBytes":0,"completion":100})", State::Unknown);
        check(R"({"remoteState":"paused","globalBytes":10,"needBytes":0,"completion":100})", State::Paused);
        check(R"({"remoteState":"notSharing","globalBytes":10,"needBytes":0,"completion":100})", State::NotSharing);
        check(R"({"remoteState":"valid","globalBytes":10,"needBytes":0})", State::Sharing);
        check(R"({"remoteState":"valid","globalBytes":10,"completion":100})", State::Sharing);
        check(R"({"remoteState":"valid","globalBytes":0,"needBytes":0,"completion":100})", State::Sharing);
        check(R"({"remoteState":"valid","globalBytes":10,"needBytes":0,"needDeletes":2,"completion":95})", State::Sharing);
        check(R"({"remoteState":"valid","globalBytes":10,"needBytes":0,"needItems":1,"completion":100})", State::Sharing);
    }

    void rcloneStatsAreActivityOnly() {
        auto e = parse(Source::Transfers, R"({
            "bytes":28672,"errors":0,"totalBytes":4194304,"transfers":0,
            "transferring":[{"name":"private path","percentage":-1,"size":-1}],"speed":0,"eta":null
        })");
        QVERIFY(e && !e->percent);
        QCOMPARE(e->state, State::Active);
        QVERIFY(e->transfers == 1 && e->checks == 0);
        QVERIFY(e->bytes == 28672 && e->errors == 0);
        e = parse(Source::Transfers, R"({"checking":["private","file"]})");
        QVERIFY(e && !e->percent && !e->transfers && e->checks == 2);
        QCOMPARE(e->state, State::Active);
        e = parse(Source::Transfers, R"({"bytes":1024,"totalBytes":1024,"errors":4,"lastError":"private","speed":8000,"transfers":6})");
        QVERIFY(e && !e->percent && e->errors == 4 && e->transfers == 0 && e->checks == 0);
        QCOMPARE(e->state, State::Idle);
    }

    void rcloneJobsExcludeThePoll() {
        auto e = parse(Source::Jobs, R"({"jobids":[1,2,3],"runningIds":[3],"finishedIds":[1,2]})", "3");
        QVERIFY(e && e->jobs == 0);
        QCOMPARE(e->state, State::Idle);
        e = parse(Source::Jobs, R"({"jobids":[1,2,3],"runningIds":[2,3],"finishedIds":[1]})", "3");
        QVERIFY(e && e->jobs == 1 && !e->percent);
        QCOMPARE(e->state, State::Active);
        e = parse(Source::Jobs, R"({"jobids":[1,2,3]})", "3");
        QVERIFY(e && !e->jobs);
        QCOMPARE(e->state, State::Unknown);
        for (const auto* header : {"", "0", "bogus", "2,3", "7"}) {
            e = parse(Source::Jobs, R"({"runningIds":[2,3]})", header);
            QVERIFY(e && !e->jobs);
            QCOMPARE(e->state, State::Unknown);
        }
    }

    void rejectsMalformedOrInconsistentSamples() {
        for (const auto source : {Source::Local, Source::Peer, Source::Transfers, Source::Jobs}) {
            QVERIFY(!parse(source, "[]"));
            QVERIFY(!parse(source, "{}"));
            QVERIFY(!parse(source, "{"));
        }
        QByteArray payload = R"({"state":"idle"})";
        payload.append(QByteArray(maxResponseBytes - payload.size(), ' '));
        QVERIFY(parse(Source::Local, payload));
        QVERIFY(!parse(Source::Local, payload + " "));
        for (const auto* bad : {"-1", "1.5", "1e90", "false", "null", "\"1\""})
            QVERIFY(!parse(Source::Local, QByteArray(R"({"state":"idle","globalBytes":)") + bad + "}"));
        QVERIFY(!parse(Source::Local, R"({"state":"idle","error":true,"globalBytes":10,"inSyncBytes":10})"));
        QVERIFY(!parse(Source::Local, R"({"state":"idle","globalBytes":10,"inSyncBytes":11})"));
        QVERIFY(!parse(Source::Local, R"({"state":"idle","globalBytes":10,"inSyncBytes":10,"needBytes":1})"));
        QVERIFY(!parse(Source::Peer, R"({"remoteState":"valid","globalBytes":10,"needBytes":12,"completion":0})"));
        QVERIFY(!parse(Source::Peer, R"({"remoteState":"valid","globalBytes":10,"needBytes":1,"completion":100})"));
        QVERIFY(!parse(Source::Peer, R"({"remoteState":"valid","completion":101})"));
        QVERIFY(!parse(Source::Peer, R"({"remoteState":"valid","globalBytes":1000000000,"needBytes":999999999,"completion":0})"));
        QVERIFY(!parse(Source::Transfers, R"({"bytes":0,"errors":0,"checking":null})"));
        QVERIFY(!parse(Source::Transfers, R"({"bytes":0,"errors":0,"transferring":[5]})"));
        QVERIFY(!parse(Source::Jobs, R"({"runningIds":[2,2]})", "2"));
        QVERIFY(!parse(Source::Jobs, R"({"runningIds":[2,"3"]})", "2"));
    }
};
QTEST_GUILESS_MAIN(SyncEvidenceTests)
#include "test_sync_evidence.moc"
