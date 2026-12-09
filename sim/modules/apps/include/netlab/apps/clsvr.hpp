#pragma once
// `gna_clsvr_mgr`: the root process of the `application` module (spec 7). It is both the client
// manager (it parses the node's Supported Profiles, spawns one profile manager per profile
// instance and dispatches interrupts to the client processes) and the generic server (it
// registers the node's Supported Services with TPAL, keeps one standing passive session per
// (protocol, port), answers requests after a CPU service time and segments its responses).
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "netlab/apps/common.hpp"
#include "netlab/apps/dist.hpp"
#include "netlab/apps/instance.hpp"
#include "netlab/process/process.hpp"

namespace netlab::apps {

const process::FsmDef& clsvr_table();

class ClsvrMgr final : public process::Process {
public:
    explicit ClsvrMgr(EnvPtr env);
    const process::FsmDef& fsm() const override { return clsvr_table(); }
    void bind(process::Binder& b) override;

    // interrupt codes (spec 7.1)
    static constexpr int kCodeConfigure = -3;
    static constexpr int kCodeRtrvComplete = -6;
    static constexpr int kCodeClientClosed = -7;
    static constexpr int kJobBase = 200000000;  // self interrupt code of a finished CPU job

    NodeInfo& info() { return info_; }
    AppsEnv& env() const { return *env_; }

    // Client children: a child asks for an opaque `Application ID` and the root routes every
    // TPAL interrupt that carries it to that child (spec 7.2).
    std::int64_t attach_client(ProHandle child);
    void detach_client(std::int64_t app_id);

    // A standing passive voice or video client: one is created per enabled Voice / Video
    // service, and the called party asks for a fresh one when a call connects (spec 7.6, 10.1).
    void spawn_passive_media(AppKind kind, const std::string& app_name);
    // The standing passive phase client of a custom application service (spec 11).
    void spawn_passive_phase(const std::string& app_name);

    // test/inspection
    std::size_t server_sessions() const { return sessions_.size(); }
    std::size_t profiles() const { return profiles_.size(); }
    // The services this node offers, after `All Services` expansion and the "tcp+udp" split.
    struct ServiceInfo {
        std::string name, protocol;
        std::int32_t port = 0;
        double popularity = 0;
    };
    std::vector<ServiceInfo> server_services() const;

private:
    struct ServerService {
        std::string name;
        AppKind kind = AppKind::Custom;
        std::string protocol;
        std::int32_t port = 0;
        double speed = kServerSpeedDefault;
        // `Overhead` as the attribute carries it, plus the normal(m, m^2/100) the service time
        // draws from (absent when the mean is not positive). Built once, in read_services().
        double overhead_mean = kServerOverheadDefault;
        DistAttr overhead;
        double popularity = kSelectionWeightDefault;
        std::int32_t tos = 0;
        TrafficStats traffic;
        StatPair load_sessions, load_requests, task_time;
    };
    struct ServerSession {
        std::int64_t id = tpal::kSessionNil;
        std::int64_t app_id = 0;
        std::size_t service = 0;  // index into services_
        bool close_received = false;
        int jobs = 0;
        packet::Ici ici;
    };
    struct Job {
        int id = 0;
        std::int64_t session = tpal::kSessionNil;
        std::size_t service = 0;
        int responses_left = 0;
        double response_bytes = 0;
        std::vector<double> sizes;
        std::size_t size_index = 0;
        std::int32_t command = kCmdNone;
        SimTime arrival{};
        std::optional<packet::Packet> response;
        bool last_of_session = false;
    };

    // states
    void init_enter();
    void start_enter();
    void start_exit();
    void wait_exit();
    void open_enter();
    void close_enter();
    void svc_compl_enter();
    void spawn_profile_enter();
    void destroy_profile_enter();
    void arrival_enter();

    // conditions
    bool is_ind_open() const { return event_ == Ev::IndOpen; }
    bool is_ind_close() const { return event_ == Ev::IndClose; }
    bool is_job_done() const { return event_ == Ev::JobDone; }
    bool is_spawn() const { return event_ == Ev::Spawn; }
    bool is_profile_end() const { return event_ == Ev::ProfileEnd; }
    bool is_arrival() const { return event_ == Ev::Arrival; }

    // server
    void read_services();
    void register_services();
    void open_passive(std::size_t service);
    void process_request(ServerSession& s, packet::Packet pk);
    double service_time_compute(const ServerService& svc, AppKind kind, double bytes, bool use_response_size);
    void send_close_confirm(ServerSession& s);
    ServerSession* session_by_app_id(std::int64_t app_id);
    ServerSession* session_by_id(std::int64_t id);
    std::string server_group(AppKind k) const;
    std::string server_global_group(AppKind k, std::int32_t type_of_request) const;

    // client
    void parse_profiles();
    void start_profiles();
    void next_profile_schedule(std::size_t i);
    void spawn_profile(std::size_t i);

    enum class Ev { None, IndOpen, IndClose, JobDone, Spawn, ProfileEnd, Arrival };

    EnvPtr env_;
    NodeInfo info_;
    Ev event_ = Ev::None;
    // the event being processed
    int ev_code_ = 0;
    int ev_strm_ = -1;
    std::int64_t ev_app_id_ = 0;
    std::optional<packet::Ici> ev_ici_;

    // server state
    std::vector<ServerService> services_;
    std::vector<ServerSession> sessions_;
    std::map<int, Job> jobs_;
    int next_job_ = 0;
    std::int64_t session_counter_ = 0;
    SegmentBuffer reassembly_;
    std::uint64_t open_server_sessions_ = 0;
    StatPair perf_load_tasks_, perf_load_requests_, perf_task_time_;

    // client state
    std::vector<NamProfile> profiles_;
    struct ProfileState {
        double rep_index = 0;  // repetitions left; < 0 = unlimited
        bool unlimited = false;
        double duration = -1;
        ProHandle manager{};
        ProfileMem* mem = nullptr;  // freed when the profile manager is gone
        bool running = false;
    };
    std::vector<ProfileState> profile_state_;
    InstanceStore<ProfileMem> profile_mem_;
    std::map<std::int64_t, ProHandle> clients_;
    std::int64_t next_app_id_ = 1;
    std::map<AppKind, std::string> transport_;
    std::map<std::string, std::vector<tpal::ActualServer>> destination_preferences_;
    std::map<AppKind, int> stat_dim_;
    double profile_duration_ = -1;  // handed to the profile manager as argmem
};

}  // namespace netlab::apps
