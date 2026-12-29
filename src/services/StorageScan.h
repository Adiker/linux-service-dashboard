#pragma once

#include <QByteArray>
#include <QVector>
#include <functional>
#include <optional>

namespace Storage {
enum class ScanState { Complete, Partial, Cancelled, Unavailable };

struct ScanRow {
    QByteArray name;
    quint64 bytes = 0;
    quint64 inode = 0;
    std::optional<qint64> change; // Derived in the provider, never sent or persisted.
};

struct ScanResult {
    ScanState state = ScanState::Unavailable;
    QVector<ScanRow> rows;
    quint64 rootInode = 0;
    quint64 directBytes = 0;
    quint64 deletedBytes = 0;
    int entries = 0;
    int errors = 0;
    int skipped = 0;
    int deletedFiles = 0;
    bool depthLimited = false;
    bool entryLimited = false;
    bool timedOut = false;
    bool deletedChecked = false;
    bool deletedPartial = false;
};

struct ScanLimits {
    int depth = 8;
    int entries = 50000;
    int milliseconds = 5000;
    int top = 20;
    bool deleted = false;
    bool deletedSelfOnly = false;
};

// Caller must have matched the exact mount generation and relative path first.
void compareScans(const ScanResult& before, ScanResult& current);

// Borrow a verified local mount descriptor. Only "." requests the mount root.
// Run off the GUI thread with a process watchdog. Deadlines here are cooperative.
ScanResult scan(int mountFd, const QByteArray& relativePath, ScanLimits limits = {}, std::function<bool()> cancelled = {},
                std::function<void(const ScanResult&)> progress = {});
} // namespace Storage
