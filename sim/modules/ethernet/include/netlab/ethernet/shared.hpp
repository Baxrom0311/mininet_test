#pragma once
// Model-wide state the Ethernet processes share: the automatic MAC-address pool, the cells a
// hub writes inside its client MACs, and the bridge-address table.
//
// The studied model reaches into another module's state variables directly
// (`op_ima_obj_svar_get`). Our KP layer does not offer that, so a hub and the MACs it serves
// share `MacSvars` cells instead; a hub and its clients must live in one partition, which the
// hub checks at initialisation (sim/docs/spec-ethernet-arp.md, acceptance test 37).
//
// Address allocation deviates from the studied model in *where* the decision is made, not in
// what comes out: the registrations are collected before the run (the builder registers every
// MAC it creates; a MAC also registers itself when it initialises, which is a no-op if it is
// already there) and the pool resolves all of them in one deterministic pass over the
// registrations in module order, which is the module traversal order the real allocation walks.
// Resolving the pool up front matters for partitioned runs: the time-0 interrupts of different
// partitions execute concurrently, so an allocation that depended on how far each partition had
// got would depend on the partition count. Two rules keep that promise:
//   * the resolution reads every registered MAC's `MAC Parameters.Address` attribute at the
//     moment it resolves, so the values it works from are the ones the scenario configured, not
//     a snapshot taken when a link happened to be attached; the attribute is never written
//     during a run, so *when* the pool resolves cannot change the outcome;
//   * once resolved, the pool is frozen: a registration that would change a record (a new MAC,
//     a different configured address, a connection that appeared) is refused and reported by
//     `late_registration()`, which the MAC turns into a fatal error, instead of silently
//     re-resolving addresses that have already been handed out.
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string_view>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/ethernet/constants.hpp"
#include "netlab/process/module.hpp"
#include "netlab/process/types.hpp"

namespace netlab::ethernet {

using process::ObjId;

// The three cells a hub writes into each client MAC (and the burst status a direct half-duplex
// neighbour reads).
struct MacSvars {
    int hub_busy = -1;        // -1 = not on a hub, 0 = idle, 1 = busy
    SimTime time_def_chng{};  // time at which the deference state changes
    BurstStatus burst = BurstStatus::Off;
};

// Automatic MAC-address allocation for the category "MAC Addresses".
class AutoAddrPool {
public:
    struct Record {
        std::int64_t address = kUninitAddr;
        ObjId module = process::kInvalidObjId;
        bool valid_destination = true;
        bool dynamic = false;
    };

    // One call per MAC, before the run. `configured` is kAutoAssignAddr for "Auto Assigned"; an
    // unconnected MAC registers but receives no address. Repeated calls for the same module
    // keep the strongest values (connected / invalid destination), so a MAC may register itself
    // again when it initialises.
    void register_mac(ObjId module, std::int64_t configured, bool connected, bool invalid_destination = false);
    // True when a registration after the pool had been resolved would have changed a record.
    bool late_registration() const;

    // The network whose `MAC Parameters.Address` attributes the resolution re-reads. Set by
    // `EthShared::install`; without it the pool uses the values passed to `register_mac`.
    void bind_network(process::Network* net);

    // Resolves every registration (idempotent). Call after all MACs have registered.
    void finalize();

    std::optional<std::int64_t> address_of(ObjId module);
    // Valid destinations in index order: the array a traffic source draws from.
    std::vector<std::int64_t> destinations();
    void set_invalid_destination(std::int64_t address);
    // Set when two MACs claim the same explicit address (a fatal condition in the model).
    bool duplicate_static() const;
    std::size_t elem_count() const;

private:
    void finalize_locked();

    mutable std::mutex mu_;
    struct Reg {
        ObjId module = process::kInvalidObjId;
        std::int64_t configured = kAutoAssignAddr;
        bool connected = true;
        bool invalid_destination = false;
    };
    process::Network* net_ = nullptr;
    std::vector<Reg> regs_;
    std::vector<Record> records_;  // resolved, in index order
    std::vector<std::int64_t> invalid_;
    bool finalized_ = false;
    bool duplicate_ = false;
    bool late_ = false;
};

// Everything the Ethernet models share inside one process::Network.
class EthShared {
public:
    EthShared() = default;
    ~EthShared();
    EthShared(const EthShared&) = delete;
    EthShared& operator=(const EthShared&) = delete;

    AutoAddrPool& addresses() { return addrs_; }

    // Cell of `module`, created on first use. The pointer is stable for the life of EthShared.
    MacSvars* svars(ObjId module);

    // Bridge addresses already taken (uniqueness is a fatal condition in the studied model).
    bool claim_bridge_address(std::int64_t address);
    bool bridge_address_taken(std::int64_t address) const;

    // Installs `s` in `net` so that every process of the network can find it. The simulation
    // attribute holds a small integer handle into a private table, never an address: a model
    // state that carried a pointer would differ on every process start (and truncate for anyone
    // reading it as an int32).
    static void install(process::Network& net, EthShared& s);
    static EthShared* of(process::Network& net);

    static constexpr std::string_view kSimAttr = "ethernet shared state";

private:
    mutable std::mutex mu_;
    AutoAddrPool addrs_;
    std::map<ObjId, std::unique_ptr<MacSvars>> svars_;
    std::vector<std::int64_t> bridge_addrs_;
};

}  // namespace netlab::ethernet
