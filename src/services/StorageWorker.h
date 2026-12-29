#pragma once
#include "../core/CapacityHistory.h"
#include "StorageMounts.h"
#include "StorageScan.h"

namespace Storage {
enum class Request { Measure, Scan, Clear };
struct Reply {
    bool ok = false;
    quint64 mountGeneration = 0;
    Capacity capacity;
    CapacityTrend trend;
    ScanResult scan;
};
QString historyKey(const QString& id, quint64 generation);
QByteArray request(Request kind, const QString& id, const QByteArray& relativePath, bool option);
QByteArray encodeReply(const Reply& reply);
Reply decodeReply(const QByteArray& frame);
} // namespace Storage
