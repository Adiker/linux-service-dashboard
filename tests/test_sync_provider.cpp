#include "SyncHttpStub.h"
#include "src/services/SyncProvider.h"

#include <QTemporaryDir>
#include <QtTest>

using namespace Sync;

namespace {
const auto local = SyncHttpStub::http(R"({"state":"syncing","inSyncBytes":1,"globalBytes":4})");
const QString device = QString("AAAAAAA-").repeated(7) + "BBBBBBB";
} // namespace

class SyncProviderTests : public QObject {
    Q_OBJECT
  private slots:
    void init() { QSettings().clear(); }
    void optInAndRestart() {
        SyncHttpStub server;
        const auto port = server.serverPort();
        SyncthingConfig st{port, {"folder_1", "folder.2"}, device};
        {
            SyncProvider p;
            p.refresh();
            QVERIFY(!p.busy());
            QCOMPARE(p.samples().first().read, Read::Unconfigured);
            for (const auto& bad : {"", " ", "a&device=2", "a\n", "a/b", "http://example.org", "a#frag"})
                QVERIFY(!p.configureSyncthing({port, {bad}}, "test"));
            QVERIFY(!p.configureSyncthing({port, {"x", "x"}}, "test"));
            QVERIFY(!p.configureSyncthing({port, {"x"}, "device"}, "test"));
            QVERIFY(!p.configureSyncthing({0, {"x"}}, "test"));
            QVERIFY(!p.configureSyncthing(st, "test\r\na:1"));
            QVERIFY(!p.configureSyncthing(st, ""));
            QVERIFY(!p.configureRclone({port}, "user:pass", "pw"));
            QVERIFY(!p.configureRclone({port}, "user", ""));
            QVERIFY(!p.configureRclone({0}, "user", "pw"));
            QVERIFY(server.requests.isEmpty());
            QVERIFY(p.configureSyncthing(st, "session-key"));
            QVERIFY(p.configureRclone({port}, "session-user", "session-pw"));
            QTRY_COMPARE(server.requests.size(), 2);
            QVERIFY(p.busy());
        }
        SyncProvider p;
        p.refresh();
        QVERIFY(!p.busy());
        QCOMPARE(p.syncthing().folders, st.folders);
        QCOMPARE(p.syncthing().device, st.device);
        QCOMPARE(p.rclone().port, port);
        for (const auto& row : p.samples())
            QCOMPARE(row.read, Read::Locked);
        QSettings settings;
        settings.sync();
        QFile saved(settings.fileName());
        QVERIFY(saved.open(QIODevice::ReadOnly));
        const auto data = saved.readAll();
        QVERIFY(!data.contains("session-"));
        QVERIFY(!data.contains(QByteArray("session-user:session-pw").toBase64()));
        p.forgetRclone();
        p.forgetSyncthing();
        SyncProvider again;
        QCOMPARE(again.syncthing().port, 0);
        QCOMPARE(again.rclone().port, 0);
        QCOMPARE(server.requests.size(), 2);
    }
    void fixedRoutesAndPartialData() {
        SyncHttpStub server;
        server.response = [](int i) {
            switch (i) {
            case 0:
                return local;
            case 1:
                return SyncHttpStub::http(R"({"remoteState":"valid","completion":50,"globalBytes":10,"needBytes":5})");
            case 2:
                return SyncHttpStub::http(R"({"state":""})");
            case 3:
                return SyncHttpStub::http("folder is paused\n", 404);
            default:
                return SyncHttpStub::http("bad-json");
            }
        };
        SyncProvider p;
        QVERIFY(p.configureSyncthing({server.serverPort(), {"folder", "paused"}, device}, "only-in-header"));
        const auto ids = p.samples();
        p.refresh();
        QTRY_VERIFY(!p.busy());
        p.refresh();
        QVERIFY(!p.busy());
        QCOMPARE(server.requests.size(), 4);
        QVERIFY(server.requests.first().startsWith("GET /rest/db/status?folder=folder HTTP/1.1"));
        QVERIFY(server.requests[1].startsWith("GET /rest/db/completion?folder=folder&device=" + device.toUtf8() + " HTTP/1.1"));
        QVERIFY(server.requests[3].startsWith("GET /rest/db/completion?folder=paused HTTP/1.1"));
        for (const auto& request : server.requests) {
            QVERIFY(request.toLower().contains("\r\nx-api-key: only-in-header\r\n"));
            QCOMPARE(request.count("only-in-header"), 1);
            QVERIFY(!request.toLower().contains("authorization:"));
        }
        auto rows = p.samples();
        QVERIFY(rows[0].evidence.percent == 25.0);
        QVERIFY(rows[1].evidence.percent == 50.0);
        QCOMPARE(rows[2].evidence.state, State::Paused);
        QCOMPARE(rows[3].read, Read::LocalPaused);
        QVERIFY(!rows[3].measuredAt.isValid());
        QCOMPARE(ids[0].id(), rows[0].id());
        QVERIFY(ids[0].id() != ids[1].id());
        QVERIFY(ids[0].id() != ids[2].id());
    }
    void rcloneIsSequentialAndNeverFollowsRedirects() {
        SyncHttpStub server, target, proxy;
        server.response = [&](int i) {
            if (i == 0)
                return SyncHttpStub::http(R"({"bytes":10,"errors":0})", 200, "Set-Cookie: token=private\r\n");
            return SyncHttpStub::http("{}", 307, "Location: http://127.0.0.1:" + QByteArray::number(target.serverPort()) + "/\r\n");
        };
        qputenv("http_proxy", "http://127.0.0.1:" + QByteArray::number(proxy.serverPort()));
        qputenv("no_proxy", "");
        qunsetenv("NO_PROXY");
        const auto restore = qScopeGuard([] { qunsetenv("http_proxy"); });
        SyncProvider p;
        QVERIFY(p.configureRclone({server.serverPort()}, "user", "pw:rd"));
        QTRY_VERIFY(!p.busy());
        QCOMPARE(server.requests.size(), 2);
        QVERIFY(server.requests[0].startsWith("POST /core/stats HTTP/1.1"));
        QVERIFY(server.requests[1].startsWith("POST /job/list HTTP/1.1"));
        for (const auto& request : server.requests) {
            QVERIFY(request.endsWith("\r\n\r\n{}"));
            QVERIFY(request.contains("Basic " + QByteArray("user:pw:rd").toBase64()));
            QVERIFY(!request.contains("private"));
        }
        QVERIFY(target.requests.isEmpty());
        QVERIFY(proxy.requests.isEmpty());
        QCOMPARE(p.samples()[1].read, Read::Fresh);
        QCOMPARE(p.samples()[2].read, Read::Redirect);
    }
    void failedRead_data() {
        QTest::addColumn<QByteArray>("response");
        QTest::addColumn<int>("read");
        for (int status : {401, 403})
            QTest::newRow(status == 401 ? "401" : "403") << SyncHttpStub::http("denied", status) << int(Read::Denied);
        QTest::newRow("missing") << SyncHttpStub::http("folder is paused", 404) << int(Read::Missing);
        QTest::newRow("500") << SyncHttpStub::http("{}", 500) << int(Read::Unavailable);
        QTest::newRow("timeout") << QByteArray{} << int(Read::Timeout);
        QTest::newRow("malformed") << SyncHttpStub::http("{") << int(Read::Invalid);
        QTest::newRow("encoded") << SyncHttpStub::http("{}", 200, "Content-Encoding: gzip\r\n") << int(Read::Invalid);
        QTest::newRow("headers") << SyncHttpStub::http("{}", 200, "X-Padding: " + QByteArray(16384, 'a') + "\r\n") << int(Read::TooLarge);
        QTest::newRow("chunked") << QByteArray("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n20001\r\n") +
                                        QByteArray(maxResponseBytes + 1, ' ') + "\r\n0\r\n\r\n"
                                 << int(Read::TooLarge);
        QTest::newRow("oversize") << SyncHttpStub::http(QByteArray(maxResponseBytes + 1, ' ')) << int(Read::TooLarge);
        QTest::newRow("unbounded") << QByteArray("HTTP/1.1 200 OK\r\nConnection: close\r\n\r\n") + QByteArray(maxResponseBytes + 1, ' ')
                                   << int(Read::TooLarge);
    }
    void failedRead() {
        QFETCH(QByteArray, response);
        QFETCH(int, read);
        SyncHttpStub server;
        server.response = [&](int) { return response; };
        SyncProvider p;
        int ticks = 0;
        QTimer heartbeat;
        connect(&heartbeat, &QTimer::timeout, this, [&]() { ++ticks; });
        heartbeat.start(20);
        QVERIFY(p.configureSyncthing({server.serverPort(), {"folder"}}, "test"));
        QTRY_VERIFY_WITH_TIMEOUT(!p.busy(), 4000);
        const auto sample = p.samples().first();
        QCOMPARE(int(sample.read), read);
        QVERIFY(!sample.stale());
        QVERIFY(!sample.measuredAt.isValid());
        QVERIFY(!sample.evidence.percent);
        QCOMPARE(server.requests.size(), 1);
        if (sample.read == Read::Timeout)
            QVERIFY(ticks > 10);
    }
    void replacementDisableAndShutdown() {
        SyncHttpStub slow, fast;
        fast.response = [](int) { return local; };
        SyncProvider p;
        const SyncthingConfig config{slow.serverPort(), {"old"}};
        QVERIFY(p.configureSyncthing(config, "first"));
        QTRY_COMPARE(slow.requests.size(), 1);
        const auto oldId = p.samples().first().id();
        QVERIFY(p.configureSyncthing({fast.serverPort(), {"new"}}, "second"));
        QTRY_VERIFY(!p.busy());
        QVERIFY(oldId != p.samples().first().id());
        QCOMPARE(p.samples().first().folder, "new");
        QCOMPARE(p.samples().first().read, Read::Fresh);
        QVERIFY(!fast.requests.first().contains("first"));
        QVERIFY(p.configureSyncthing(config, "third"));
        QTRY_COMPARE(slow.requests.size(), 2);
        QVERIFY(!p.samples().first().measuredAt.isValid());
        p.setEnabled(false);
        QVERIFY(!p.busy());
        QVERIFY(!p.configureSyncthing(config, "disabled"));
        QVERIFY(p.samples().isEmpty());
        p.setEnabled(true);
        QCOMPARE(p.samples().first().read, Read::Locked);
        {
            SyncProvider closing;
            QVERIFY(closing.configureSyncthing(config, "fourth"));
            QTRY_COMPARE(slow.requests.size(), 3);
        }
        QTRY_VERIFY(slow.findChildren<QTcpSocket*>().isEmpty());
        QCOMPARE(p.samples().first().read, Read::Locked);
        slow.close();
        QVERIFY(p.configureSyncthing(config, "fifth"));
        QTRY_VERIFY(!p.busy());
        QCOMPARE(p.samples().first().read, Read::Unavailable);
    }
    void deniedMidBatchStopsWholeEndpoint() {
        SyncHttpStub server;
        server.response = [](int i) { return i == 0 ? local : SyncHttpStub::http("private", 403); };
        SyncProvider provider;
        QVERIFY(provider.configureSyncthing({server.serverPort(), {"first", "second", "third"}}, "secret"));
        QTRY_VERIFY(!provider.busy());
        QCOMPARE(server.requests.size(), 2);
        const auto rows = provider.samples();
        QCOMPARE(rows[0].read, Read::Denied);
        QVERIFY(rows[0].stale());
        QCOMPARE(rows[1].read, Read::Denied);
        QCOMPARE(rows[2].read, Read::Denied);
        QVERIFY(!rows[1].stale());
    }
    void independentTimeoutAndPauseFallback() {
        SyncHttpStub server;
        server.response = [](int i) {
            switch (i) {
            case 0:
                return QByteArray{};
            case 1:
                return SyncHttpStub::http(R"({"state":""})");
            case 2:
                return SyncHttpStub::http("bad");
            default:
                return local;
            }
        };
        SyncProvider provider;
        QVERIFY(provider.configureSyncthing({server.serverPort(), {"slow", "invalid", "healthy"}}, "secret"));
        QTRY_VERIFY_WITH_TIMEOUT(!provider.busy(), 4500);
        const auto rows = provider.samples();
        QCOMPARE(rows[0].read, Read::Timeout);
        QCOMPARE(rows[1].read, Read::Invalid);
        QCOMPARE(rows[2].read, Read::Fresh);
    }
    void previousSampleIsScopedToOneFolder() {
        SyncHttpStub server;
        server.response = [](int i) {
            if (i == 2)
                return SyncHttpStub::http("bad");
            if (i == 3)
                return SyncHttpStub::http(R"({"state":"idle","globalBytes":4,"inSyncBytes":4})");
            return local;
        };
        SyncProvider provider;
        QVERIFY(provider.configureSyncthing({server.serverPort(), {"a", "b"}}, "secret"));
        QTRY_VERIFY(!provider.busy());
        const auto previous = provider.samples()[0];
        QVERIFY(previous.measuredAt.isValid());
        // Exercise the real minimum interval, including repeated refresh requests.
        QTRY_VERIFY_WITH_TIMEOUT((provider.refresh(), provider.busy()), 12000);
        QTRY_VERIFY(!provider.busy());
        QCOMPARE(server.requests.size(), 4);
        const auto rows = provider.samples();
        QVERIFY(rows[0].stale());
        QCOMPARE(rows[0].read, Read::Invalid);
        QCOMPARE(rows[0].measuredAt, previous.measuredAt);
        QVERIFY(rows[0].evidence.percent == 25.0);
        QVERIFY(rows[1].evidence.percent == 100.0);
        QVERIFY(!rows[1].stale());
        QVERIFY(rows[1].measuredAt > previous.measuredAt);
    }
    void boundedCycle() {
        SyncHttpStub server;
        server.response = [](int) { return local; };
        SyncProvider p;
        QStringList folders;
        for (int i = 0; i < maxFolders; ++i)
            folders << QString("fixture-%1").arg(i);
        auto invalid = folders;
        invalid.append("extra");
        QVERIFY(!p.configureSyncthing({server.serverPort(), invalid}, "test"));
        QElapsedTimer timer;
        timer.start();
        QVERIFY(p.configureSyncthing({server.serverPort(), folders}, "test"));
        while (p.busy() && timer.elapsed() < 9000)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        qInfo() << folders.size() << "loopback folders in" << timer.elapsed() << "ms";
        QCOMPARE(server.requests.size(), maxFolders);
        for (const auto& row : p.samples())
            if (row.port)
                QCOMPARE(row.read, Read::Fresh);
    }
};
int main(int argc, char** argv) {
    QTemporaryDir directory;
    if (!directory.isValid())
        return 1;
    qputenv("XDG_CONFIG_HOME", directory.path().toUtf8());
    QCoreApplication app(argc, argv);
    app.setOrganizationName("DashboardTests");
    app.setApplicationName("SyncProvider");
    SyncProviderTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "test_sync_provider.moc"
