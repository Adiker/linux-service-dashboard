#pragma once

#include <QByteArray>
#include <optional>

namespace Sync {
inline constexpr qsizetype maxResponseBytes = 128 * 1024;

enum class Source { Local, Peer, Transfers, Jobs };
enum class State { Unknown, Idle, Active, Scanning, Paused, Error, NotSharing, Waiting, Sharing };

// Deliberately excludes remote paths, filenames, error strings and raw API output.
struct Evidence {
    State state = State::Unknown;
    std::optional<double> percent;
    std::optional<qint64> globalBytes, needBytes, needItems, needDeletes, receiveOnlyItems;
    std::optional<qint64> errors, bytes;           // Folder errors or cumulative RC counters.
    std::optional<qint64> transfers, checks, jobs; // Active counts only.
    bool checkPaused = false;                      // Empty local state requires a separate pause check.
};

// nullopt means an invalid response. A valid sample may lack a state or measurement.
std::optional<Evidence> parse(Source source, const QByteArray& json, const QByteArray& jobId = {});
} // namespace Sync
