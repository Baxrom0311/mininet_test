#pragma once
// Rate limit for the simulation-log entries the packet paths of this module write.
//
// `op_prg_log_entry_write` appends to one unbounded, network-wide vector under the network's own
// mutex, so a message written per packet - "no application bound to this port", "no session for
// this datagram", "the source host is not registered" - would grow memory linearly with the
// number of such packets and serialise every one of them on a global lock. None of those are
// error paths: a sender without TPAL, or traffic to a port nobody listens on, is normal network
// traffic. The reference's log subsystem collapses repeated messages the same way.
//
// Each *site* (one message in one process) keeps its own counter: the first `kMax` occurrences
// are written, the last of those carries a notice that the rest are suppressed, and nothing is
// written after that. The counters stay readable, so a test or a statistic can still see how
// often the path was taken. This is bookkeeping inside one process, never shared between
// processes, so it cannot make a result depend on the partitioning.
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <map>

namespace netlab::udp {

class LogLimiter {
public:
    static constexpr std::uint64_t kMax = 10;

    // Counts one occurrence of `site` and says what to write: the text as it stands, the text
    // plus the suppression notice, or nothing at all.
    std::optional<std::string> wrap(int site, std::string text) {
        const std::uint64_t n = ++n_[site];
        if (n < kMax) return text;
        if (n == kMax) return text + " (further occurrences of this message are not logged)";
        return std::nullopt;
    }
    std::uint64_t count(int site) const {
        auto it = n_.find(site);
        return it == n_.end() ? 0 : it->second;
    }

private:
    // Ordered, although it is only ever looked up by a small compile-time site id: the contract
    // keeps unordered containers out of anything a result could depend on, and a log line is a
    // result a test may assert on.
    std::map<int, std::uint64_t> n_;
};

}  // namespace netlab::udp
