#pragma once
// The memory blocks the application layer hands down from the client/server manager to the
// profile managers, from those to the application managers and from those to their client
// processes: the equivalents of OPNET's `GnaT_Nam_Profile` / `GnaT_Nam_Appl` and of the global
// information block of spec 7.4.
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "netlab/apps/common.hpp"
#include "netlab/apps/config.hpp"
#include "netlab/apps/tpal.hpp"

namespace netlab::apps {

class ClsvrMgr;

// Statistic handle pair: the dimensioned local statistic of a client plus its global twin.
struct StatPair {
    Stathandle local, global;
    void write(double v) const;
    // "rate" statistics are written as the value followed by an extra 0.0 sample (spec 16).
    void write_rate(double v) const;
};

// The four traffic statistics every client and server keeps.
struct TrafficStats {
    StatPair sent_bytes, sent_packets, received_bytes, received_packets;
    void on_sent(std::uint64_t bits) const;
    void on_received(std::uint64_t bits) const;
};

// `dim` values for register_stat_pair: an index >= 0 registers a dimensioned local statistic,
// kNoDim an undimensioned one, and kNoLocalStat none at all (the per-type dimension limit of
// spec 9 was reached, so only the global statistic is written).
inline constexpr int kNoDim = process::kStatIndexNone;  // -1
inline constexpr int kNoLocalStat = -2;

// Registers "<group>.<name>" as a local statistic (dimension index `dim`, annotated with
// `annotation`) and "<global_group>.<name>" as a global one.
StatPair register_stat_pair(std::string_view group, std::string_view global_group, std::string_view name, int dim,
                           std::string_view annotation);
// `with_sent = false` is the Print server: `gna_clsvr_mgr_stat_initialize` deliberately skips
// the two `Traffic Sent` statistics for the Print application type (spec 7.6).
TrafficStats register_traffic_stats(std::string_view group, std::string_view global_group, int dim,
                                    std::string_view annotation, bool with_received = true,
                                    bool with_sent = true);

// Stable storage for the instance blocks a process hands to its children. A block lives until
// its last holder calls release(), so the footprint is the number of *concurrently live*
// instances and not one block per application instance for the whole run.
//
// release() really frees the block instead of recycling it: a missed release or a missed
// retain then shows up as a use-after-free under ASan rather than silently handing the same
// block to two owners. The map is keyed by pointer, which is fine for determinism because the
// store is never iterated - only add, release, clear and size.
template <class T>
class InstanceStore {
public:
    T* add(T v) {
        auto owned = std::make_unique<T>(std::move(v));
        T* raw = owned.get();
        items_.emplace(raw, std::move(owned));
        return raw;
    }
    void release(T* p) {
        if (p) items_.erase(p);
    }
    void clear() { items_.clear(); }
    std::size_t size() const { return items_.size(); }  // live blocks

private:
    std::map<T*, std::unique_ptr<T>> items_;
};

struct NamAppl;
struct PhaseMem;
struct TaskMem;

// The node-wide information block (spec 7.4 step 2): what every application instance of this
// node needs. Owned by the ClsvrMgr, handed down by pointer.
struct NodeInfo {
    EnvPtr env;
    ObjId app_module = kInvalidObjId;
    ObjId node = kInvalidObjId;
    ObjId tpal_module = kInvalidObjId;
    int tpal_out_stream = 0;  // output stream of the application module towards `tpal`
    std::uint64_t segment_bits = kSegmentSizeDefault;
    std::string node_name;
    double sim_duration = 1000;
    ClsvrMgr* root = nullptr;
    // The per-instance blocks the profile managers hand to their application managers live
    // here, in the root process, because a manager may still end after its profile manager has
    // destroyed itself. The same holds for the custom application's task and phase blocks: a
    // task manager or phase client can outlive the manager that created it (an application
    // `Duration` that expires aborts the manager without tearing the children down).
    InstanceStore<NamAppl> instances;
    // One reference to an application instance block; the block is freed by the last holder.
    NamAppl* retain(NamAppl* a);
    void release(NamAppl* a);
    // `Application: Destination Preferences` by symbolic name, for the HTTP page rows whose
    // `Location` is a symbolic server name of its own (spec 9.6).
    std::map<std::string, std::vector<tpal::ActualServer>, std::less<>> destinations;
    InstanceStore<PhaseMem> phase_instances;
    InstanceStore<TaskMem> task_instances;
};

// One application row of a profile, resolved for this node (`GnaT_Nam_Appl`).
struct NamAppl {
    std::string profile_name;
    std::string app_name;
    std::shared_ptr<const AppDefinition> def;
    std::string protocol;  // transport protocol for this application type
    std::vector<tpal::ActualServer> servers;
    std::string symbolic_server;
    int stat_dim = 0;             // dimension index of the dimensioned client statistics
    double application_duration = -1;  // seconds; < 0 = run to the end of the profile
    double scaling_factor = 1.0;
    NodeInfo* node = nullptr;
    ProHandle owner{};  // the profile manager
    int end_code = 0;   // process interrupt code that reports "this instance finished"
    // Holders of this block: the application manager plus every child block that points at it
    // (one per client process, task manager or phase client). The block is freed when the last
    // holder releases it.
    int refs = 1;
    // The statistic annotation OPNET uses: "profile name / application name".
    std::string annotation() const { return profile_name + " / " + app_name; }
};

// One profile instance of this node (`GnaT_Nam_Profile`).
struct NamProfile {
    std::shared_ptr<const ProfileDef> def;
    std::vector<NamAppl> apps;
    int index = 0;
};

inline NamAppl* NodeInfo::retain(NamAppl* a) {
    if (a) ++a->refs;
    return a;
}
inline void NodeInfo::release(NamAppl* a) {
    if (a && --a->refs <= 0) instances.release(a);
}

// What a custom-application task manager is created with (spec 11).
struct TaskMem {
    NamAppl* appl = nullptr;
    std::shared_ptr<const TaskDef> task;
    ProHandle manager{};
    int index = 0;
};

// What one phase client is created with. `phase` is null for the standing passive responder the
// client/server manager creates for a custom service: everything it needs travels in the
// request packets.
struct PhaseMem {
    NamAppl* appl = nullptr;
    std::shared_ptr<const TaskDef> task;  // keeps `phase` alive
    const PhaseDef* phase = nullptr;
    ProHandle task_mgr{};
    std::string task_name;
    int task_index = 0;
    int phase_index = 0;
    bool destination = false;
};

// What a profile manager is created with (spec 7.5 `gna_profile_spawn`).
struct ProfileMem {
    NamProfile* profile = nullptr;
    NodeInfo* node = nullptr;
    std::string node_name;
    int instance_index = 0;
    int end_code = 0;  // offset + profile index, the code the manager reports back with
    ProHandle clsvr{};
};

}  // namespace netlab::apps
