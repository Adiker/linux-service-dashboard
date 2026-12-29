#include "SyncRequest.h"

#include <QSocketNotifier>
#include <QTimer>
#include <QUrlQuery>
#include <curl/curl.h>

namespace Sync {
namespace {
constexpr size_t maxHeaders = 16 * 1024;

class CurlRuntime {
  public:
    const bool ready = curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK;
    ~CurlRuntime() {
        if (ready)
            curl_global_cleanup();
    }
};

// One numeric IPv4 endpoint and one transfer per multi handle. No resolver,
// proxy, redirects, cookies, automatic authentication or connection sharing.
class Request final : public QObject {
  public:
    Request(QObject* owner, std::function<void(Response)> completed) : QObject(owner), m_completed(std::move(completed)) {
        m_timer.setSingleShot(true);
        m_timer.setTimerType(Qt::PreciseTimer);
        connect(&m_timer, &QTimer::timeout, this, [this]() { drive(CURL_SOCKET_TIMEOUT, 0); });
        connect(&m_read, &QSocketNotifier::activated, this, [this]() { drive(m_read.socket(), CURL_CSELECT_IN); });
        connect(&m_write, &QSocketNotifier::activated, this, [this]() { drive(m_write.socket(), CURL_CSELECT_OUT); });
    }
    ~Request() override {
        if (m_added)
            curl_multi_remove_handle(m_multi, m_easy);
        if (m_easy)
            curl_easy_cleanup(m_easy);
        curl_slist_free_all(m_headers);
        if (m_multi)
            curl_multi_cleanup(m_multi);
    }

    bool start(const Sample& sample, const QByteArray& secret, bool checkPaused, long timeoutMs) {
        static const CurlRuntime runtime;
        if (!runtime.ready || !(m_multi = curl_multi_init()) || !(m_easy = curl_easy_init()))
            return false;
        QUrl url;
        url.setScheme("http");
        url.setHost("127.0.0.1");
        url.setPort(sample.port);
        const bool rc = sample.source == Source::Transfers || sample.source == Source::Jobs;
        if (rc) {
            url.setPath(sample.source == Source::Transfers ? "/core/stats" : "/job/list");
            if (!header("Content-Type: application/json") || !header("Authorization: " + secret) ||
                curl_easy_setopt(m_easy, CURLOPT_POSTFIELDS, "{}"))
                return false;
        } else {
            url.setPath(sample.source == Source::Local && !checkPaused ? "/rest/db/status" : "/rest/db/completion");
            QUrlQuery query;
            query.addQueryItem("folder", sample.folder);
            if (!sample.device.isEmpty())
                query.addQueryItem("device", sample.device);
            url.setQuery(query);
            if (!header("X-API-Key: " + secret))
                return false;
        }
        if (!header("Accept: application/json") || !header("Accept-Encoding: identity") ||
            curl_easy_setopt(m_easy, CURLOPT_URL, url.toEncoded().constData()) || curl_easy_setopt(m_easy, CURLOPT_PROXY, "") ||
            curl_easy_setopt(m_easy, CURLOPT_FOLLOWLOCATION, 0L) || curl_easy_setopt(m_easy, CURLOPT_NOSIGNAL, 1L) ||
            curl_easy_setopt(m_easy, CURLOPT_TIMEOUT_MS, timeoutMs) || curl_easy_setopt(m_easy, CURLOPT_HTTPHEADER, m_headers) ||
            curl_easy_setopt(m_easy, CURLOPT_MAXFILESIZE_LARGE, curl_off_t(maxResponseBytes)) ||
            curl_easy_setopt(m_easy, CURLOPT_HEADERFUNCTION, receiveHeader) || curl_easy_setopt(m_easy, CURLOPT_HEADERDATA, this) ||
            curl_easy_setopt(m_easy, CURLOPT_WRITEFUNCTION, receiveBody) || curl_easy_setopt(m_easy, CURLOPT_WRITEDATA, this) ||
            curl_multi_setopt(m_multi, CURLMOPT_SOCKETFUNCTION, watch) || curl_multi_setopt(m_multi, CURLMOPT_SOCKETDATA, this) ||
            curl_multi_add_handle(m_multi, m_easy) != CURLM_OK)
            return false;
        m_added = true;
        m_timer.start(0);
        return true;
    }

    void finish(CURLcode code) {
        m_read.setEnabled(false);
        m_write.setEnabled(false);
        m_timer.stop();
        long status = 0;
        if (m_easy)
            curl_easy_getinfo(m_easy, CURLINFO_RESPONSE_CODE, &status);
        m_response.status = int(status);
        if (code == CURLE_FILESIZE_EXCEEDED)
            m_response.result = Read::TooLarge;
        else if (code == CURLE_OPERATION_TIMEDOUT)
            m_response.result = Read::Timeout;
        else if (code != CURLE_OK && m_response.result == Read::Fresh)
            m_response.result = Read::Unavailable;
        // Never dispose a notifier or start the next transfer inside socket_action.
        QMetaObject::invokeMethod(
            parent(), [callback = std::move(m_completed), response = std::move(m_response)]() mutable { callback(std::move(response)); },
            Qt::QueuedConnection);
        deleteLater();
    }

  private:
    CURLM* m_multi = nullptr;
    CURL* m_easy = nullptr;
    curl_slist* m_headers = nullptr;
    bool m_added = false;
    QSocketNotifier m_read{QSocketNotifier::Read}, m_write{QSocketNotifier::Write};
    QTimer m_timer;
    size_t m_headerBytes = 0;
    Response m_response;
    std::function<void(Response)> m_completed;

    bool header(const QByteArray& line) {
        auto* added = curl_slist_append(m_headers, line.constData());
        if (!added)
            return false;
        m_headers = added;
        return true;
    }
    static size_t receiveHeader(char* data, size_t size, size_t count, void* context) {
        auto* self = static_cast<Request*>(context);
        const auto n = size * count;
        self->m_headerBytes += n;
        auto& response = self->m_response;
        if (self->m_headerBytes > maxHeaders) {
            response.result = Read::TooLarge;
            return 0;
        }
        const auto line = QByteArray::fromRawData(data, qsizetype(n));
        const auto colon = line.indexOf(':');
        if (colon > 0) {
            const auto key = line.left(colon).toLower();
            const auto value = line.mid(colon + 1).trimmed();
            if (key == "content-encoding" && value.toLower() != "identity") {
                response.result = Read::Invalid;
                return 0;
            }
            if (key == "x-rclone-jobid")
                response.jobId = response.jobId.isNull() ? value : QByteArray("ambiguous");
        }
        return n;
    }
    static size_t receiveBody(char* data, size_t size, size_t count, void* context) {
        auto& response = static_cast<Request*>(context)->m_response;
        const auto n = size * count;
        if (n > size_t(maxResponseBytes - response.body.size())) {
            response.result = Read::TooLarge;
            return 0;
        }
        response.body.append(data, qsizetype(n));
        return n;
    }
    static int watch(CURL*, curl_socket_t fd, int action, void* context, void*) {
        auto* self = static_cast<Request*>(context);
        auto update = [fd](QSocketNotifier& notifier, bool enabled) {
            if (enabled && notifier.socket() != fd) {
                notifier.setEnabled(false);
                notifier.setSocket(fd);
            }
            notifier.setEnabled(enabled);
        };
        update(self->m_read, action == CURL_POLL_IN || action == CURL_POLL_INOUT);
        update(self->m_write, action == CURL_POLL_OUT || action == CURL_POLL_INOUT);
        return 0;
    }
    void drive(curl_socket_t socket, int flags) {
        int running = 0;
        if (curl_multi_socket_action(m_multi, socket, flags, &running) != CURLM_OK) {
            finish(CURLE_RECV_ERROR);
            return;
        }
        int queued = 0;
        if (const auto* message = curl_multi_info_read(m_multi, &queued); message && message->msg == CURLMSG_DONE) {
            finish(message->data.result);
            return;
        }
        long next = -1;
        if (curl_multi_timeout(m_multi, &next) != CURLM_OK || next < 0)
            finish(CURLE_RECV_ERROR);
        else
            m_timer.start(int(next));
    }
};
} // namespace

void request(QObject* owner, const Sample& sample, const QByteArray& credential, bool checkPaused, int timeoutMs,
             std::function<void(Response)> completed) {
    auto* transfer = new Request(owner, std::move(completed));
    if (!transfer->start(sample, credential, checkPaused, timeoutMs))
        transfer->finish(CURLE_FAILED_INIT);
}
} // namespace Sync
