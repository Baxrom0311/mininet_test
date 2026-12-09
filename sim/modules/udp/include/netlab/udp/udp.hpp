#pragma once
// The UDP socket layer as a process model on netlab::process: FSM table `rip_udp_v3` with the
// states init / idle / CREATE / SEND / ARRIVE, a table of transmission control blocks (one per
// bound local port), and the four UDP.* statistics. See sim/docs/spec-udp-apps.md section 4.
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "netlab/packet/ici.hpp"
#include "netlab/process/kp.hpp"
#include "netlab/process/process.hpp"
#include "netlab/udp/constants.hpp"
#include "netlab/udp/inet_address.hpp"
#include "netlab/udp/log_limit.hpp"

namespace netlab::udp {

using process::FsmDef;
using process::Binder;
using process::ObjId;
using process::Stathandle;

// One transmission control block: what a CREATE_PORT command leaves behind.
struct Tcb {
    ObjId app_objid = process::kInvalidObjId;  // module that asked for the port
    int strm_index = 0;                        // output stream of udp towards that module
    int local_port = UDPC_PORT_UNSPEC;
    bool inet_address_supported = false;  // udp_command_inet (text addresses) vs udp_command_v3
};

class UdpProcess final : public process::Process {
public:
    static const FsmDef& table();
    const FsmDef& fsm() const override { return table(); }
    void bind(Binder& b) override;

    // Introspection for tests.
    const std::vector<Tcb>& tcbs() const { return tcbs_; }
    const Tcb* tcb_from_port(int port) const;
    int next_port_counter() const { return port_id_new_; }
    int input_stream() const { return input_strm_; }
    int output_stream() const { return output_strm_; }
    std::uint64_t dropped_oversize() const { return dropped_oversize_; }
    std::uint64_t dropped_unknown_port() const { return dropped_unknown_port_; }

private:
    // states
    void init_enter();
    void init_exit();
    void idle_exit();
    void create_enter();
    void send_enter();
    void arrive_enter();
    // transition conditions
    bool cond_create() const;
    bool cond_send() const;
    bool cond_dgram_arrival() const;
    void log_write(int site, std::string text);

    std::vector<Tcb> tcbs_;
    int port_id_new_ = kUdpFirstPortCounter;
    int input_strm_ = -1;
    int output_strm_ = -1;
    ObjId own_mod_ = process::kInvalidObjId;
    ObjId own_node_ = process::kInvalidObjId;

    // The interrupt the idle state recorded for the forced state that follows.
    process::IntrptType intrpt_type_ = process::IntrptType::Invalid;
    int intrpt_code_ = 0;
    int intrpt_strm_ = -1;
    std::optional<packet::Ici> ici_;

    // Long-lived ICI objects, created on first use and reused for every datagram, exactly as the
    // reference model creates them once in `init`: a field that one send does not write keeps the
    // value the previous send left in it, which is observable (e.g. the multicast ports).
    std::optional<packet::Ici> net_ici_;       // inet_encap_req towards ip_encap
    std::optional<packet::Ici> app_ici_v3_;    // udp_command_v3 towards an IPv4-int application
    std::optional<packet::Ici> app_ici_inet_;  // udp_command_inet towards an inet application

    Stathandle sent_pk_sec_, sent_byte_sec_, recv_pk_sec_, recv_byte_sec_;
    process::ProcessorModule::LogHandle log_{};
    LogLimiter log_lim_;
    std::uint64_t dropped_oversize_ = 0;
    std::uint64_t dropped_unknown_port_ = 0;
};

}  // namespace netlab::udp
