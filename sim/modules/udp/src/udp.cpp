#include "netlab/udp/udp.hpp"

#include <algorithm>
#include <string>
#include <utility>

#include "netlab/udp/formats.hpp"
#include "topo_util.hpp"

namespace netlab::udp {

using namespace process::kp;
using process::IntrptType;
using process::ObjType;

namespace {
// `op_ici_attr_get` on a pseudo-integer ICI field, with the field's declared default as fallback.
std::int64_t ici_int(const packet::Ici& ici, std::string_view f, std::int64_t fallback = 0) {
    auto v = op_ici_attr_get_int64(ici, f);
    return v ? *v : fallback;
}
std::string ici_str(const packet::Ici& ici, std::string_view f) {
    auto v = op_ici_attr_get_str(ici, f);
    return v ? *v : std::string{};
}
// Log sites of this process (see netlab/udp/log_limit.hpp).
enum : int { kLogPortInUse = 1, kLogNoAppStream, kLogOversize, kLogUnknownPort };
}  // namespace

// ---- FSM table ---------------------------------------------------------------------------------

const FsmDef& UdpProcess::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = kUdpModel;
        d.initial = "init";
        d.states = {
            {"init", false, "init", "init_exit",
             "create the TCB table and the statistics; find the ip_encap module of this node"},
            {"idle", false, "", "idle_exit", "record the interrupt and its ICI"},
            {"CREATE", true, "create", "", "bind a local port (CREATE_PORT command)"},
            {"SEND", true, "send", "", "encapsulate one datagram and hand it to ip_encap"},
            {"ARRIVE", true, "arrive", "", "demultiplex one datagram to the owning application"},
        };
        d.transitions = {
            {"init", "idle", "default", "", "tr_1"},
            {"idle", "CREATE", "CREATE", "", "tr_4"},
            {"idle", "SEND", "SEND", "", "tr_6"},
            {"idle", "ARRIVE", "DGRAM_ARRIVAL", "", "tr_16"},
            {"CREATE", "idle", "default", "", "tr_5"},
            {"SEND", "idle", "default", "", "tr_7"},
            {"ARRIVE", "idle", "default", "", "tr_17"},
        };
        // Our own state, in our own names and types -- the convention is in
        // sim/docs/model-authoring.md: this field describes what the class actually holds,
        // never a transliteration of the reference's declarations.
        d.state_vars = {"std::vector<Tcb> tcbs_",
                        "int port_id_new_",
                        "int input_strm_, output_strm_",
                        "ObjId own_mod_, own_node_",
                        "std::optional<packet::Ici> net_ici_, app_ici_v3_, app_ici_inet_",
                        "Stathandle sent_pk_sec_, sent_byte_sec_, recv_pk_sec_, recv_byte_sec_",
                        "process::ProcessorModule::LogHandle log_",
                        "LogLimiter log_lim_",
                        "std::uint64_t dropped_oversize_, dropped_unknown_port_"};
        d.temp_vars = {"Packet dgram, payload", "Tcb* tcb", "double pk_size"};
        // `init` runs on a begsim interrupt; it then schedules a self interrupt at the same time
        // so that the ip_encap process of the node has registered before it is looked up.
        d.intrpts.begsim = true;
        d.doc =
            "UDP socket layer: a port table, encapsulation into udp_dgram_v2 and demultiplexing "
            "to the stream of the application that owns the destination port.";
        return d;
    }();
    return def;
}

void UdpProcess::bind(Binder& b) {
    b.exec("init", &UdpProcess::init_enter);
    b.exec("init_exit", &UdpProcess::init_exit);
    b.exec("idle_exit", &UdpProcess::idle_exit);
    b.exec("create", &UdpProcess::create_enter);
    b.exec("send", &UdpProcess::send_enter);
    b.exec("arrive", &UdpProcess::arrive_enter);
    b.cond("CREATE", &UdpProcess::cond_create);
    b.cond("SEND", &UdpProcess::cond_send);
    b.cond("DGRAM_ARRIVAL", &UdpProcess::cond_dgram_arrival);
}

// ---- helpers -----------------------------------------------------------------------------------

const Tcb* UdpProcess::tcb_from_port(int port) const {
    for (const Tcb& t : tcbs_)
        if (t.local_port == port) return &t;
    return nullptr;
}

// ---- init --------------------------------------------------------------------------------------

void UdpProcess::log_write(int site, std::string text) {
    if (auto line = log_lim_.wrap(site, std::move(text))) (void)op_prg_log_entry_write(log_, *line);
}

void UdpProcess::init_enter() {
    own_mod_ = op_id_self().value_or(process::kInvalidObjId);
    own_node_ = op_topo_parent(own_mod_).value_or(process::kInvalidObjId);
    port_id_new_ = kUdpFirstPortCounter;
    log_ = op_prg_log_handle_create(0, "UDP", "Datagram").value_or(process::ProcessorModule::LogHandle{});

    // Publish this process so that the layers above and below can find it, and register the
    // higher-layer protocol label "udp" with its IPv4 protocol number.
    (void)op_pro_registry_register(kUdpModel);
    if (auto self = op_pro_self()) {
        (void)op_pro_registry_attr_set(*self, "protocol", process::AttrValue{std::string(kProtocolUdp)});
        (void)op_pro_registry_attr_set(*self, "node objid", process::AttrValue{static_cast<std::int64_t>(own_node_)});
        (void)op_pro_registry_attr_set(*self, "module objid", process::AttrValue{static_cast<std::int64_t>(own_mod_)});
        (void)op_pro_registry_attr_set(*self, "higher layer protocol",
                                       process::AttrValue{static_cast<std::int64_t>(kIpProtocolUdp)});
    }

    // Give ip_encap time to register: a self interrupt at the current time, code 0.
    (void)op_intrpt_schedule_self(op_sim_time().value_or(SimTime{}), 0);

    sent_pk_sec_ =
        op_stat_reg("UDP.Traffic Sent (Packets/Sec)", OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL).value_or(Stathandle{});
    sent_byte_sec_ =
        op_stat_reg("UDP.Traffic Sent (Bytes/Sec)", OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL).value_or(Stathandle{});
    recv_pk_sec_ =
        op_stat_reg("UDP.Traffic Received (Packets/Sec)", OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL).value_or(Stathandle{});
    recv_byte_sec_ =
        op_stat_reg("UDP.Traffic Received (Bytes/Sec)", OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL).value_or(Stathandle{});
}

void UdpProcess::init_exit() {
    // Discover the ip_encap process of this node and remember the stream indices to it.
    auto found = process::oms::oms_pr_process_discover(
        own_node_, "", {{"protocol", process::AttrValue{std::string(kProtocolIpEncap)}}});
    if (!found || found->empty()) return;  // no IP below: a UDP-only test node
    auto entry = op_kp_network()->registry().entry(found->front());
    if (!entry) return;
    const auto streams = detail::neighbour_streams(own_mod_, entry->module);
    input_strm_ = streams.in_index;
    output_strm_ = streams.out_index;
}

// ---- idle --------------------------------------------------------------------------------------

void UdpProcess::idle_exit() {
    intrpt_type_ = op_intrpt_type().value_or(IntrptType::Invalid);
    intrpt_strm_ = -1;
    intrpt_code_ = 0;
    if (intrpt_type_ == IntrptType::Stream) {
        intrpt_strm_ = op_intrpt_strm().value_or(-1);
    } else {
        intrpt_code_ = op_intrpt_code().value_or(0);
    }
    ici_.reset();
    if (auto p = op_intrpt_ici(); p && *p) ici_ = **p;
}

bool UdpProcess::cond_create() const {
    return intrpt_type_ == IntrptType::Remote && intrpt_code_ == UDPC_COMMAND_CREATE_PORT;
}
bool UdpProcess::cond_send() const { return intrpt_type_ == IntrptType::Stream && intrpt_strm_ != input_strm_; }
bool UdpProcess::cond_dgram_arrival() const {
    return intrpt_type_ == IntrptType::Stream && intrpt_strm_ == input_strm_;
}

// ---- CREATE ------------------------------------------------------------------------------------

void UdpProcess::create_enter() {
    if (!ici_) return;  // a CREATE_PORT command without an ICI carries no arguments
    const int strm_index = static_cast<int>(ici_int(*ici_, "strm_index", UDPC_STRM_INDEX_UNSPEC));
    int local_port = static_cast<int>(ici_int(*ici_, "local_port", UDPC_PORT_UNSPEC));
    const bool inet_support = ici_int(*ici_, "inet_support", 0) != 0;

    // The requester reads `status` back out of the ICI it installed as soon as its forced remote
    // interrupt returns, so the answer is written into that live ICI rather than into our
    // snapshot of it. A command that arrived as a scheduled interrupt has no live ICI to answer
    // in (nobody is waiting); it still binds the port.
    const auto live = op_intrpt_ici_mut();
    const auto answer = [&live](std::string_view field, std::int64_t v) {
        if (live && *live) (void)op_ici_attr_set_int64(**live, field, v);
    };

    if (tcb_from_port(local_port) != nullptr) {
        // A port with that id is already bound: report the error and create nothing.
        log_write(kLogPortInUse, "UDP port assignment already exists for local port " + std::to_string(local_port));
        answer("status", UDPC_IND_EADDRINUSE);
        return;
    }

    if (local_port == UDPC_PORT_UNSPEC) {
        // The counter is post-incremented inside the test, so the port handed out is one past
        // the first free counter value: 256, 258, 260, ... on an otherwise empty UDP.
        while (tcb_from_port(port_id_new_++) != nullptr) {
        }
        local_port = port_id_new_;
    }

    int tcb_strm = strm_index;
    if (strm_index == UDPC_STRM_INDEX_UNSPEC) {
        const ObjId src = op_intrpt_source().value_or(process::kInvalidObjId);
        tcb_strm = detail::out_stream_to(own_mod_, src);
        if (tcb_strm < 0) {
            log_write(kLogNoAppStream,
                      "CREATE_PORT refused: this UDP module has no stream back to the requesting module");
            (void)op_sim_end("UDP cannot bind a port:",
                             "the requesting module is not connected to this UDP module by a stream.");
            return;
        }
        answer("strm_index", tcb_strm);
    }

    Tcb t;
    t.app_objid = op_intrpt_source().value_or(process::kInvalidObjId);
    t.strm_index = tcb_strm;
    t.local_port = local_port;
    t.inet_address_supported = inet_support;
    tcbs_.push_back(t);
    answer("status", UDPC_IND_SUCCESS);
}

// ---- SEND --------------------------------------------------------------------------------------

void UdpProcess::send_enter() {
    auto payload = op_pk_get(intrpt_strm_);
    if (!payload) return;
    const std::uint64_t pk_size = payload->size_bits();

    if (pk_size > UDPC_MAX_PAYLOAD) {
        // Above (65535 - 8) bytes the datagram cannot carry the payload: drop it and log.
        ++dropped_oversize_;
        log_write(kLogOversize, "UDP payload too large (" + std::to_string(pk_size) +
                                    " bits); datagram not sent, packet destroyed");
        (void)op_pk_destroy(*payload);
        return;
    }
    if (!ici_) {
        (void)op_pk_destroy(*payload);
        return;
    }
    const packet::Ici& cmd = *ici_;

    const bool inet_support = ici_int(cmd, "inet_support", 0) != 0;
    InetAddress rem_addr, src_addr;
    if (inet_support) {
        rem_addr = InetAddress::parse(ici_str(cmd, "rem_addr")).value_or(InetAddress::invalid());
        src_addr = InetAddress::parse(ici_str(cmd, "src_addr")).value_or(InetAddress::invalid());
    } else {
        rem_addr = InetAddress::from_ipv4_int(static_cast<std::int32_t>(ici_int(cmd, "rem_addr", 0)));
        src_addr = InetAddress::from_ipv4_int(static_cast<std::int32_t>(ici_int(cmd, "src_addr", kIpv4AddrInvalid)));
    }
    const int rem_port = static_cast<int>(ici_int(cmd, "rem_port", UDPC_PORT_UNSPEC));
    const int local_port = static_cast<int>(ici_int(cmd, "local_port", UDPC_PORT_UNSPEC));
    const int local_minor_port = static_cast<int>(ici_int(cmd, "local_minor_port", 0));
    const int conn_class = static_cast<int>(ici_int(cmd, "connection_class", 0));
    const int tos = static_cast<int>(ici_int(cmd, "Type of Service", 0));
    const std::int64_t vmac = ici_int(cmd, "src_mac_addr", -1);
    const int vrf_index = static_cast<int>(ici_int(cmd, "routing instance", -1));
    // The application reuses `strm_index` as the outgoing interface index for multicast / DHCP.
    const int intf_num = static_cast<int>(ici_int(cmd, "strm_index", 0));

    auto dgram = op_pk_create_fmt(formats::udp_dgram_v2_name);
    if (!dgram) {
        (void)op_pk_destroy(*payload);
        return;
    }
    const std::int64_t length = static_cast<std::int64_t>(UDPC_DGRAM_HEADER_LEN_BYTES + pk_size / 8);
    (void)op_pk_nfd_set_int64(*dgram, formats::fd_src_port, local_port);
    (void)op_pk_nfd_set_int64(*dgram, formats::fd_src_minor_port, local_minor_port);
    (void)op_pk_nfd_set_int64(*dgram, formats::fd_dest_port, rem_port);
    (void)op_pk_nfd_set_int64(*dgram, formats::fd_length, length);
    (void)op_pk_nfd_set_int64(*dgram, formats::fd_checksum, 0);  // never computed, never verified
    (void)op_pk_nfd_set_pkt(*dgram, formats::fd_data, std::move(*payload));

    // Each rate statistic is written as the value followed by 0.0 so that a sum/time capture
    // over the samples yields the rate.
    (void)op_stat_write(sent_pk_sec_, 1.0);
    (void)op_stat_write(sent_byte_sec_, static_cast<double>(length));
    (void)op_stat_write(sent_pk_sec_, 0.0);
    (void)op_stat_write(sent_byte_sec_, 0.0);

    // One ICI object is created at init and reused for every send, so a field that this send
    // does not write keeps the value the previous send left in it.
    if (!net_ici_) {
        // Created with every default the format declares (TTL 32, ECN 0, out_intf_index -50,
        // version 6, multicast_minor_port 0, src_mac_addr -1, vrf_index -1, src_addr NIL).
        auto created = formats::create_ici(formats::inet_encap_req_name);
        if (!created) {
            (void)op_pk_destroy(*dgram);
            return;
        }
        net_ici_ = std::move(*created);
    }
    (void)op_ici_attr_set_str(*net_ici_, "dest_addr", rem_addr.to_string());
    (void)op_ici_attr_set_str(*net_ici_, "src_addr", src_addr.to_string());
    (void)op_ici_attr_set_int64(*net_ici_, "connection_class", conn_class);
    (void)op_ici_attr_set_int64(*net_ici_, "Type of Service", tos);
    (void)op_ici_attr_set_int64(*net_ici_, "src_mac_addr", vmac);
    if (vrf_index != -1) (void)op_ici_attr_set_int64(*net_ici_, "vrf_index", vrf_index);

    if ((rem_port == kPortRip || rem_port == kPortRipng || rem_port == kPortHsrp || rem_port == kPortOlsr) &&
        rem_addr.is_multicast()) {
        (void)op_ici_attr_set_int64(*net_ici_, "multicast_major_port", intf_num);
        (void)op_ici_attr_set_int64(*net_ici_, "multicast_minor_port", local_minor_port);
    } else if (rem_port == kPortDhcpv6Client) {
        // A DHCPv6 reply goes to a link-local address, so the interface must be named explicitly.
        (void)op_ici_attr_set_int64(*net_ici_, "out_intf_index", intf_num);
    }

    (void)op_ici_install(*net_ici_);
    (void)op_pk_send_forced(std::move(*dgram), output_strm_);
}

// ---- ARRIVE ------------------------------------------------------------------------------------

void UdpProcess::arrive_enter() {
    auto dgram = op_pk_get(input_strm_);
    if (!dgram) return;
    const std::uint64_t pk_size = dgram->size_bits();

    (void)op_stat_write(recv_pk_sec_, 1.0);
    (void)op_stat_write(recv_byte_sec_, static_cast<double>(pk_size) / 8.0);
    (void)op_stat_write(recv_pk_sec_, 0.0);
    (void)op_stat_write(recv_byte_sec_, 0.0);

    InetAddress rem_addr, intf_addr;
    int tos = 0;
    int incoming_intf_index = -50;
    if (ici_) {
        const packet::Ici& ind = *ici_;
        const std::string fmt = op_ici_format(ind).value_or(std::string{});
        if (fmt == formats::ip_encap_ind_v4_name) {
            rem_addr = InetAddress::from_ipv4_int(static_cast<std::int32_t>(ici_int(ind, "src_addr", 0)));
            intf_addr =
                InetAddress::from_ipv4_int(static_cast<std::int32_t>(ici_int(ind, "interface_received", 0)));
        } else {
            rem_addr = InetAddress::parse(ici_str(ind, "src_addr")).value_or(InetAddress::invalid());
            intf_addr = InetAddress::parse(ici_str(ind, "interface_received")).value_or(InetAddress::invalid());
        }
        tos = static_cast<int>(ici_int(ind, "Type of Service", 0));
        incoming_intf_index = static_cast<int>(ici_int(ind, "incoming_intf_index", -50));
    }

    const int rem_port = static_cast<int>(op_pk_nfd_get_int64(*dgram, formats::fd_src_port).value_or(-1));
    const int local_port = static_cast<int>(op_pk_nfd_get_int64(*dgram, formats::fd_dest_port).value_or(-1));

    const Tcb* tcb = tcb_from_port(local_port);
    if (tcb == nullptr) {
        // Nothing is bound to the port. The datagram is dropped silently: no ICMP port
        // unreachable is generated (a deliberate simplification of the reference model).
        ++dropped_unknown_port_;
        log_write(kLogUnknownPort,
                  "UDP datagram discarded: no application bound to local port " + std::to_string(local_port));
        (void)op_pk_destroy(*dgram);
        return;
    }

    const bool inet = tcb->inet_address_supported;
    auto& slot = inet ? app_ici_inet_ : app_ici_v3_;
    if (!slot) {
        // Both application ICIs are created with their declared defaults, the same way the
        // request ICI towards IP is: a field the ARRIVE state never writes (`src_addr`,
        // `src_mac_addr`, `routing instance`, `status`, `connection_class`, `strm_index`,
        // `local_minor_port`) must read as the reference's default, not as 0.
        auto created = formats::create_ici(inet ? formats::udp_command_inet_name : formats::udp_command_v3_name);
        if (!created) {
            (void)op_pk_destroy(*dgram);
            return;
        }
        slot = std::move(*created);
        (void)op_ici_attr_set_int64(*slot, "inet_support", inet ? 1 : 0);
    }
    if (inet) {
        (void)op_ici_attr_set_str(*slot, "rem_addr", rem_addr.to_string());
        (void)op_ici_attr_set_str(*slot, "interface received", intf_addr.to_string());
    } else {
        (void)op_ici_attr_set_int64(*slot, "rem_addr", rem_addr.to_ipv4_int());
        (void)op_ici_attr_set_int64(*slot, "interface received", intf_addr.to_ipv4_int());
    }
    (void)op_ici_attr_set_int64(*slot, "Type of Service", tos);
    (void)op_ici_attr_set_int64(*slot, "rem_port", rem_port);
    (void)op_ici_attr_set_int64(*slot, "local_port", local_port);
    (void)op_ici_attr_set_int64(*slot, "incoming_intf_index", incoming_intf_index);

    auto payload = op_pk_nfd_get_pkt(*dgram, formats::fd_data);
    if (!payload) {
        (void)op_pk_destroy(*dgram);
        return;
    }
    (void)op_ici_install(*slot);
    (void)op_pk_send_forced(std::move(*payload), tcb->strm_index);
    (void)op_pk_destroy(*dgram);  // the UDP header is thrown away once the payload is delivered
}

}  // namespace netlab::udp
