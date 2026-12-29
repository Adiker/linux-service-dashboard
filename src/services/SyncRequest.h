#pragma once
#include "SyncProvider.h"

#include <functional>

namespace Sync {
struct Response {
    Read result = Read::Fresh;
    int status = 0;
    QByteArray body, jobId;
};

// Completion runs on the owner's event loop. Destroying the owner cancels the request.
void request(QObject* owner, const Sample& sample, const QByteArray& credential, bool checkPaused, int timeoutMs,
             std::function<void(Response)> completed);
} // namespace Sync
