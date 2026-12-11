#pragma once
// A text scenario file, so an ATM scenario can be written and run without C++.
//
// One directive a line, `#` to the end of the line is a comment, blank lines are ignored, and a
// line ending in `\` continues on the next. Every directive maps onto exactly one AtmBuilder
// call, which is deliberate: there is no hidden routing, no PVC built behind the caller's back
// and no implied reverse direction. See sim/docs/atm.md section 12.
//
//   seed N | partitions N | threads N | duration SECONDS
//   switch NAME ports=N [rate=BPS] [buffer=CELLS] [scheme=rr|wrr]
//                       [epd0=F] [epd1=F] [ppd0=F] [ppd1=F] [efci=F] [vc_lookup=T] [vp_lookup=T]
//   host NAME [rate=BPS] [buffer=CELLS] [reassembly_timeout=T] [strict_mapping=yes|no]
//   link A:PORT B:PORT [delay=T]
//   vc NAME host=NAME vpi=V vci=V [category=C] [CONTRACT] [weight=N] [next_hop=A.B.C.D]
//                      [default=yes|no]
//   xc SWITCH in=PORT/VPI/VCI out=PORT/VPI/VCI [category=C] [CONTRACT] [weight=N] [vp=yes|no]
//   term HOST vpi=V vci=V [category=C]
//   source HOST vc=NAME interarrival=T size=BITS [start=T] [stop=T]
//   sink HOST
//
// A category is cbr, rtvbr, nrtvbr, abr or ubr. A contract is any of pcr, pcr0, scr, scr0, mcr,
// mbs, mbs0, cdvt, in cells/s, cells and seconds. A time is a bare number of seconds or a
// number with the suffix s, ms, us, ns or ps. A rate may be written 155.52e6 or 155.52M.
//
// Nothing here is guessed: an unknown key, an unknown name, a port out of range or a missing
// required key is an error naming the line, never a default quietly filled in.
#include <cstdint>
#include <expected>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/atm/builder.hpp"
#include "netlab/process/module.hpp"

namespace netlab::atm {

struct ScenarioError {
    int line = 0;  // 1-based; 0 when the error is not about one line
    std::string message;

    std::string str() const;
};

// A parsed and instantiated scenario: the process network, the modules it holds and the names
// the file gave them.
class Scenario {
public:
    ~Scenario();
    Scenario(const Scenario&) = delete;
    Scenario& operator=(const Scenario&) = delete;

    // Parses the text and builds the network. On success the network is ready to run.
    static std::expected<std::unique_ptr<Scenario>, ScenarioError> parse(std::string_view text);
    // The same, reading the file first. A file that cannot be read is an error with line 0.
    static std::expected<std::unique_ptr<Scenario>, ScenarioError> load(const std::string& path);

    process::Network& net() { return *net_; }
    const process::Network& net() const { return *net_; }

    std::uint64_t seed() const { return seed_; }
    std::uint32_t partitions() const { return partitions_; }
    std::uint32_t threads() const { return threads_; }
    double duration() const { return duration_; }

    // Runs to the scenario's own duration. Returns the number of kernel errors.
    std::size_t run();

    const AtmSwitchProcess* switch_process(const std::string& name) const;
    const AtmUniProcess* host_process(const std::string& name) const;
    // The sink module of a host, for its received-traffic statistics; kInvalidObjId when the
    // scenario gave that host no sink.
    process::ObjId sink_module(const std::string& name) const;
    process::ObjId source_module(const std::string& name) const;

    std::vector<std::string> switch_names() const;
    std::vector<std::string> host_names() const;
    // The partition a named switch or host landed in; nodes go round the partitions in
    // declaration order. kInvalidPartition-free: an unknown name gives 0.
    kernel::PartitionId partition_of(const std::string& name) const;

private:
    Scenario();

    std::unique_ptr<process::Network> net_;
    std::unique_ptr<AtmBuilder> builder_;
    std::map<std::string, SwitchNode> switches_;
    std::map<std::string, HostNode> hosts_;
    std::map<std::string, process::ObjId> sinks_, sources_;
    // vc name -> (host name, index in that host's connection list)
    std::map<std::string, std::pair<std::string, std::size_t>> vcs_;
    std::uint64_t seed_ = 1;
    std::uint32_t partitions_ = 1, threads_ = 1;
    double duration_ = 1.0;

    friend class ScenarioParser;
};

}  // namespace netlab::atm
