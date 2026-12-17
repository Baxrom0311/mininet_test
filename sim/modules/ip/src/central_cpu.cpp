#include <format>

#include "netlab/ip/processes.hpp"
#include "netlab/ip/stats.hpp"

namespace netlab::ip {

using namespace netlab::process;
using namespace netlab::process::kp;

const FsmDef& IpRteCentralCpu::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = std::string(kModelCentralCpu);
        d.initial = "init";
        d.states = {
            {"init", true, "", "init", "reads the processing attributes and creates the forwarding buffer"},
            {"ip_central_cpu_wait", false, "", "", "idle"},
            {"check_work", true, "", "", "start a service if the CPU is free"},
            {"start_proc", true, "", "start", "hands the head packet to the CPU"},
            {"check_next", true, "", "", "another packet waiting?"},
        };
        d.transitions = {
            {"init", "ip_central_cpu_wait", "default", "", "tr_init"},
            {"ip_central_cpu_wait", "check_next", "PROCESSING_DONE", "send_head", "tr_done"},
            {"ip_central_cpu_wait", "check_work", "INCOMING_FINITE", "arrival", "tr_arrival"},
            {"ip_central_cpu_wait", "ip_central_cpu_wait", "INCOMING_INFINITE", "arrival", "tr_arrival_fast"},
            {"ip_central_cpu_wait", "ip_central_cpu_wait", "", "", "tr_idle"},
            {"check_work", "start_proc", "CAN_START", "", "tr_start"},
            {"check_work", "ip_central_cpu_wait", "", "", "tr_wait"},
            {"start_proc", "ip_central_cpu_wait", "default", "", "tr_started"},
            {"check_next", "start_proc", "QUEUE_NOT_EMPTY", "", "tr_next"},
            {"check_next", "ip_central_cpu_wait", "", "", "tr_no_next"},
        };
        // Our own state, in our own names and types -- the convention is in
        // sim/docs/model-authoring.md: this field describes what the class actually holds,
        // never a transliteration of the reference's declarations.
        d.state_vars = {"ModuleData* md_",
                        "std::deque<packet::Packet> buffer_",
                        "std::uint64_t buffer_bytes_",
                        "bool cpu_busy_"};
        d.doc = "Central forwarding CPU: one FIFO memory buffer, one packet in service.";
        return d;
    }();
    return def;
}

void IpRteCentralCpu::bind(Binder& b) {
    b.exec("init", &IpRteCentralCpu::init_exit);
    b.exec("arrival", &IpRteCentralCpu::arrival_exit);
    b.exec("send_head", &IpRteCentralCpu::send_head_exit);
    b.exec("start", &IpRteCentralCpu::start_processing_exit);
    b.cond("PROCESSING_DONE", &IpRteCentralCpu::processing_done);
    b.cond("INCOMING_FINITE", [this] { return incoming_packet() && finite_rate(); });
    b.cond("INCOMING_INFINITE", [this] { return incoming_packet() && !finite_rate(); });
    b.cond("CAN_START", &IpRteCentralCpu::can_start);
    b.cond("QUEUE_NOT_EMPTY", &IpRteCentralCpu::buffer_not_empty);
}

bool IpRteCentralCpu::processing_done() const {
    return op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Process &&
           op_intrpt_code().value_or(0) == kCodeCpuServiceDone;
}

bool IpRteCentralCpu::incoming_packet() const { return argmem() != nullptr; }

bool IpRteCentralCpu::finite_rate() const { return md_ != nullptr && md_->processing.forwarding_rate >= 0; }

bool IpRteCentralCpu::can_start() const { return !cpu_busy_ && !buffer_.empty(); }

bool IpRteCentralCpu::buffer_not_empty() const { return !buffer_.empty(); }

void IpRteCentralCpu::init_exit() {
    md_ = static_cast<ModuleData*>(parmem());
    if (md_ == nullptr) return;
    IpStats& s = md_->stats;
    s.cpu_overflows = op_stat_reg(stat_name::cpu_overflows, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL).value_or(Stathandle{});
    s.cpu_free_bytes =
        op_stat_reg(stat_name::cpu_free_bytes, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL).value_or(Stathandle{});
    s.cpu_queue_bytes =
        op_stat_reg(stat_name::cpu_queue_bytes, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL).value_or(Stathandle{});
    s.cpu_queue_pkts =
        op_stat_reg(stat_name::cpu_queue_pkts, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL).value_or(Stathandle{});
    s.cpu_delay = op_stat_reg(stat_name::cpu_delay, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL).value_or(Stathandle{});
    if (!finite_rate()) {
        // Efficiency Mode: no buffer, no delay, and the processor statistics are not recorded.
        (void)op_sim_message(std::format("{}: IP runs in Efficiency Mode; CPU statistics are not recorded",
                                         md_->node_name));
    }
}

void IpRteCentralCpu::arrival_exit() {
    if (md_ == nullptr) return;
    auto* arg = static_cast<ChildArg*>(argmem());
    if (arg == nullptr || arg->pk == nullptr || !arg->pk->valid()) return;
    packet::Packet pk = std::move(*arg->pk);
    if (fwd::packet_arrival(*md_, pk, arg->instrm) != fwd::ArrivalResult::Accepted) return;
    if (!finite_rate()) {
        fwd::packet_send(*md_, std::move(pk));
        return;
    }
    const std::uint64_t bytes = pk.size_bits() / 8;
    // The limit is the NODE's pool against `Memory Size`: the forwarding buffer and the output
    // queues draw on one pool (correction 20.36).
    if (md_->buffers.bytes + bytes > md_->processing.memory_size) {
        (void)op_stat_write(md_->stats.cpu_overflows, 1.0);
        (void)op_sim_message(std::format("{}: IP forwarding memory overflow", md_->node_name));
        fwd::discard(*md_, pk, DropReason::BufferOverflow);
        return;
    }
    (void)op_pk_stamp(pk);
    buffer_bytes_ += bytes;
    md_->buffers.bytes += bytes;
    ++md_->buffers.packets;
    buffer_.push_back(std::move(pk));
    (void)op_stat_write(md_->stats.cpu_queue_bytes, static_cast<double>(buffer_bytes_));
    (void)op_stat_write(md_->stats.cpu_queue_pkts, static_cast<double>(buffer_.size()));
    (void)op_stat_write(md_->stats.cpu_free_bytes,
                        static_cast<double>(md_->processing.memory_size - buffer_bytes_));
}

void IpRteCentralCpu::start_processing_exit() {
    if (md_ == nullptr || buffer_.empty()) return;
    const SimTime service = fwd::cpu_service_time(*md_, buffer_.front());
    cpu_busy_ = true;
    // The job goes to the node's CPU resource manager, which with the default single processor
    // simply schedules the completion as a process interrupt (spec 12.1).
    (void)op_intrpt_schedule_process(self(), op_sim_time().value_or(SimTime{}) + service, kCodeCpuServiceDone);
}

void IpRteCentralCpu::send_head_exit() {
    if (md_ == nullptr || buffer_.empty()) return;
    packet::Packet pk = std::move(buffer_.front());
    buffer_.pop_front();
    const std::uint64_t bytes = pk.size_bits() / 8;
    buffer_bytes_ = buffer_bytes_ >= bytes ? buffer_bytes_ - bytes : 0;
    md_->buffers.bytes = md_->buffers.bytes >= bytes ? md_->buffers.bytes - bytes : 0;
    if (md_->buffers.packets > 0) --md_->buffers.packets;
    cpu_busy_ = false;
    if (auto wait = op_q_wait_time(pk); wait) {
        (void)op_stat_write(md_->stats.cpu_delay, wait->seconds());
    } else if (auto stamped = op_pk_stamp_time_get(pk); stamped) {
        (void)op_stat_write(md_->stats.cpu_delay, (op_sim_time().value_or(SimTime{}) - *stamped).seconds());
    }
    (void)op_stat_write(md_->stats.cpu_queue_bytes, static_cast<double>(buffer_bytes_));
    (void)op_stat_write(md_->stats.cpu_queue_pkts, static_cast<double>(buffer_.size()));
    fwd::packet_send(*md_, std::move(pk));
}

}  // namespace netlab::ip
