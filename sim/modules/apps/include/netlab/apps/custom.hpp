#pragma once
// The custom application framework (spec 11): `gna_custom_app_mgr` (task ordering and the
// application response time), `gna_task_mgr` (the phases of one task) and `gna_phase_cli` (the
// request/response traffic of one phase, in the source role and in the destination role).
//
// The destination side of a phase is a standing passive phase client the client/server manager
// creates for the custom service, exactly as the voice and video called parties are: every
// parameter it needs (packets per response, response packet size, interpacket and processing
// times) travels in the request packets.
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "netlab/apps/common.hpp"
#include "netlab/apps/config.hpp"
#include "netlab/apps/dist.hpp"
#include "netlab/apps/instance.hpp"
#include "netlab/process/process.hpp"

namespace netlab::apps {

const process::FsmDef& custom_app_mgr_table();
const process::FsmDef& task_mgr_table();
const process::FsmDef& phase_cli_table();

class CustomAppMgr final : public process::Process {
public:
    const process::FsmDef& fsm() const override { return custom_app_mgr_table(); }
    void bind(process::Binder& b) override;

    static constexpr int kCodeStart = -1;
    static constexpr int kCodeAbort = -2;
    static constexpr int kTaskDoneBase = 1000;  // task i reports kTaskDoneBase + i

private:
    void init_enter();
    void dispatch();
    void next_task_enter();
    void complete_enter();
    void abort_enter();
    bool is_next_task() const { return ev_ == Ev::NextTask; }
    bool is_complete() const { return ev_ == Ev::Complete; }
    bool is_abort() const { return ev_ == Ev::Abort; }

    void start_task(std::size_t index);
    void task_failed(std::size_t index);

    enum class Ev : std::uint8_t { None, NextTask, Complete, Abort };

    NamAppl* appl_ = nullptr;
    Ev ev_ = Ev::None;
    std::size_t ev_task_ = 0;
    SimTime start_{};
    std::size_t tasks_done_ = 0;
    std::size_t used_tasks_ = 0;
    std::vector<std::size_t> order_;
    std::vector<bool> started_;
    StatPair response_time_, instances_;
};

class TaskMgr final : public process::Process {
public:
    const process::FsmDef& fsm() const override { return task_mgr_table(); }
    void bind(process::Binder& b) override;

    static constexpr int kPhaseDoneBase = 2000;  // phase i reports kPhaseDoneBase + i

private:
    void init_enter();
    void dispatch();
    void next_phase_enter();
    void complete_enter();
    bool is_next_phase() const { return ev_ == Ev::NextPhase; }
    bool is_complete() const { return ev_ == Ev::Complete; }

    void start_phase(std::size_t index);
    void release_mem();

    enum class Ev : std::uint8_t { None, NextPhase, Complete };

    TaskMem* mem_ = nullptr;
    Ev ev_ = Ev::None;
    SimTime start_{};
    std::size_t ev_phase_ = 0;
    std::vector<bool> phase_started_, phase_done_;
    StatPair task_response_time_;
};

class PhaseCli final : public process::Process {
public:
    const process::FsmDef& fsm() const override { return phase_cli_table(); }
    void bind(process::Binder& b) override;

    static constexpr int kCodeStart = -1;
    static constexpr int kCodePacket = -2;    // the next packet of the current request
    static constexpr int kCodeRequest = -3;   // the next request
    // The destination side can have several responses in flight at once (the Concurrent
    // request/response pattern starts the next request while the previous response is still
    // being paced out), so the response a self interrupt refers to travels in its code:
    // -1000 - 2k starts response k, -1001 - 2k paces its next packet.
    static constexpr int kCodeRespondBase = -1000;
    static constexpr int respond_code(int token) { return kCodeRespondBase - 2 * token; }
    static constexpr int resp_packet_code(int token) { return kCodeRespondBase - 2 * token - 1; }

private:
    void open_enter();
    void dispatch();
    void send_enter();
    void receive_enter();
    void complete_enter();
    bool is_send() const { return ev_ == Ev::Send; }
    bool is_receive() const { return ev_ == Ev::Receive; }
    bool is_complete() const { return ev_ == Ev::Complete; }

    void start_phase();
    void send_request_packet();
    void send_response_packet();
    void finish_phase();
    void release_mem();

    enum class Ev : std::uint8_t { None, Send, Receive, Complete };

    PhaseMem* mem_ = nullptr;
    Ev ev_ = Ev::None;
    int ev_code_ = 0;
    std::int64_t app_id_ = 0;
    std::int64_t session_ = tpal::kSessionNil;
    std::optional<packet::Ici> ici_;
    bool established_ = false;
    bool done_ = false;
    // source role
    DistAttr init_time_, request_count_, interrequest_, request_size_, packets_per_request_, interpacket_;
    DistAttr response_size_, packets_per_response_, response_interpacket_, processing_time_;
    int total_requests_ = 0, request_index_ = 0;
    int request_packets_ = 0, packet_index_ = 0;
    double request_bytes_ = 0;
    SimTime request_start_{};
    int responses_received_ = 0, expected_responses_ = 0;
    // destination role
    // One record per request in flight, keyed by (session id, request index): with the
    // Concurrent pattern the packets of the next request arrive while the previous response is
    // still being sent, so a single per-peer record would be overwritten mid-response.
    struct Incoming {
        int packets = 0;
        int expected = 0;
        double processing = 0;
        int response_packets = 0;
        double response_bytes = 0;
        double interpacket = 0;
        SimTime first_arrival{};
    };
    // One record per response being paced out; it owns its own copy of the response
    // parameters and its own sent counter.
    struct Pending {
        int request_index = 0;
        int packets = 0;
        int sent = 0;
        double bytes = 0;
        double interpacket = 0;
    };
    std::map<std::pair<std::int64_t, int>, Incoming> incoming_;
    std::map<int, Pending> responses_;
    int next_response_token_ = 0;
    int ev_response_token_ = -1;
    bool ev_response_start_ = false;
    StatPair gen_time_, req_size_, resp_size_, req_delay_, resp_delay_, pkt_delay_, proc_time_, rtt_;
};

}  // namespace netlab::apps
