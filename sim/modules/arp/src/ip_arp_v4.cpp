#include "netlab/arp/ip_arp_v4.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>
#include <utility>

namespace netlab::arp {

using namespace netlab::process;
using namespace netlab::process::kp;
using netlab::process::oms::oms_pr_attr_get;
using netlab::process::oms::oms_pr_process_discover;
using netlab::process::oms::oms_pr_process_register;

namespace {

std::optional<std::string> attr_str(const AttrValue& v) {
    if (const auto* s = std::get_if<std::string>(&v)) return *s;
    return std::nullopt;
}

std::optional<std::int64_t> attr_int(const AttrValue& v) {
    if (const auto* i = std::get_if<std::int64_t>(&v)) return *i;
    if (const auto* d = std::get_if<double>(&v)) return static_cast<std::int64_t>(*d);
    if (const auto* o = std::get_if<ObjId>(&v)) return static_cast<std::int64_t>(*o);
    return std::nullopt;
}

// `op_ima_obj_attr_get` with a documented fallback value.
std::int32_t read_int_attr(ObjId obj, std::string_view name, std::int32_t fallback) {
    int v = 0;
    if (auto r = op_ima_obj_attr_get(obj, name, v); !r) return fallback;
    return static_cast<std::int32_t>(v);
}
double read_dbl_attr(ObjId obj, std::string_view name, double fallback) {
    double v = 0;
    if (auto r = op_ima_obj_attr_get(obj, name, v); !r) return fallback;
    return v;
}

// A toggle sim attribute: "Enabled"/"Disabled" or a number. Missing -> `fallback`.
bool sim_toggle(std::string_view name, bool fallback) {
    auto v = op_ima_sim_attr_get(name);
    if (!v) return fallback;
    if (auto s = attr_str(*v)) {
        if (*s == "Enabled" || *s == "enabled" || *s == "TRUE" || *s == "true") return true;
        if (*s == "Disabled" || *s == "disabled" || *s == "FALSE" || *s == "false") return false;
        return fallback;
    }
    if (auto i = attr_int(*v)) return *i != 0;
    return fallback;
}

// The stream from `from` to `to`: its index at the sending end and at the receiving end.
struct StreamPair {
    std::int32_t out_at_from = -1;
    std::int32_t in_at_to = -1;
    bool found = false;
};
StreamPair neighbour_streams_find(ObjId from, ObjId to) {
    StreamPair r;
    const int n = op_topo_assoc_count(from, OPC_TOPO_ASSOC_OUT, OPC_OBJTYPE_STRM).value_or(0);
    for (int i = 0; i < n; ++i) {
        auto s = op_topo_assoc(from, OPC_TOPO_ASSOC_OUT, OPC_OBJTYPE_STRM, i);
        if (!s) continue;
        auto far = op_topo_connect(*s, from);
        if (!far || *far != to) continue;
        const auto src = op_ima_obj_attr_get_int32(*s, "src stream");
        const auto dst = op_ima_obj_attr_get_int32(*s, "dest stream");
        if (!src || !dst) continue;
        r.out_at_from = *src;
        r.in_at_to = *dst;
        r.found = true;
        return r;
    }
    return r;
}

// True when `a` and `b` are joined by a packet stream in either direction (or are the same
// module). This is the neighbour restriction the real registry discovery applies.
bool modules_adjacent(ObjId a, ObjId b) {
    if (a == b) return true;
    const int n = op_topo_assoc_count(a, OPC_TOPO_ASSOC_THROUGH, OPC_OBJTYPE_STRM).value_or(0);
    for (int i = 0; i < n; ++i) {
        auto s = op_topo_assoc(a, OPC_TOPO_ASSOC_THROUGH, OPC_OBJTYPE_STRM, i);
        if (!s) continue;
        auto far = op_topo_connect(*s, a);
        if (far && *far == b) return true;
    }
    return false;
}

}  // namespace

// ---- FSM table ---------------------------------------------------------------------------------

const FsmDef& IpArpV4::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = kModelName;
        d.initial = "INIT";
        // Six unforced states. The four holding states each schedule one self interrupt at the
        // current time, so ARP becomes operational only after IP has built its interface table
        // and the MACs have been given their addresses.
        d.states = {
            {"INIT", false, "init_enter", "init_exit",
             "registers the process, creates the ICI towards the MAC, reads the attributes"},
            {"WAIT", false, "", "wait_state_exit", "the operational state; every transition returns here"},
            {"arp_table", false, "wait_enter", "arp_table_exit", "last holding state; its exit runs arp_init"},
            {"wait", false, "wait_enter", "wait_state_exit", "holding state 1 of 3"},
            {"wait_0", false, "wait_enter", "wait_state_exit", "holding state 2 of 3"},
            {"wait_1", false, "wait_enter", "wait_state_exit", "holding state 3 of 3"},
        };
        // Declaration order is evaluation order; the five WAIT self-loops are in the order the
        // real model tests them.
        d.transitions = {
            {"INIT", "wait", "SELF_NOTIF", "", "tr_35"},
            {"wait", "wait_0", "SELF_NOTIF", "", "tr_57"},
            {"wait_0", "wait_1", "SELF_NOTIF", "", "tr_58"},
            {"wait_1", "arp_table", "SELF_NOTIF", "", "tr_59"},
            {"arp_table", "WAIT", "SELF_NOTIF", "", "tr_18"},
            {"WAIT", "WAIT", "IP_ARRIVAL", "IP_PACKET_HANDLE", "tr_9"},
            {"WAIT", "WAIT", "DLL_ARRIVAL", "MAC_PACKET_HANDLE", "tr_10"},
            {"WAIT", "WAIT", "TIMER_EXP", "ARP_TIMER_HANDLE", "tr_11"},
            {"WAIT", "WAIT", "NODE_FAILREC", "IPv6_ND_INVOKE", "tr_6"},
            {"WAIT", "WAIT", "UNKNOWN_PACKET", "DROP_PACKET", "tr_12"},
        };
        // The compound attribute and its one row. Only read when simulation efficiency is off.
        d.attributes = {
            {"Cache Size", AttrValue{static_cast<std::int64_t>(kDefaultCacheSize)}, "", "maximum cache entries",
             {{"5", 5}, {"10", 10}, {"25", 25}}},
            {"Request Retry Limit", AttrValue{static_cast<std::int64_t>(kDefaultRequestRetryLimit)}, "",
             "requests per pending entry before it is given up", {{"2", 2}, {"4", 4}, {"6", 6}}},
            {"Response Wait Time", AttrValue{kDefaultResponseWaitTime}, "sec",
             "age given to a pending entry (the retransmit period)", {{"2.0", 2.0}, {"5.0", 5.0}, {"10.0", 10.0}}},
            {"Age Timeout", AttrValue{kDefaultAgeTimeout}, "sec", "age given to a resolved entry",
             {{"300", 300.0}, {"600", 600.0}, {"1000", 1000.0}}},
            {"Timer Granularity", AttrValue{kDefaultTimerGranularity}, "sec", "period of the ageing sweep",
             {{"2.0", 2.0}, {"5.0", 5.0}, {"10.0", 10.0}}},
            {"Maximum Queue Size", AttrValue{static_cast<std::int64_t>(kDefaultMaximumQueueSize)}, "",
             "packets held per pending entry", {{"5", 5}, {"10", 10}, {"25", 25}}},
        };
        // Our own state, in our own names and types: what `IpArpV4` actually holds, not a
        // transliteration of the reference's declarations. The reference's state-variable block
        // is C in its header's identifiers and types, and sim/CONTRACT.md's clean-room rule does
        // not put declarations among the facts that may be taken (state names, transitions,
        // attributes, defaults, statistic names, field layouts, pipeline order do). This module's
        // state is the same state; how it is spelt and held is ours. See sim/docs/arp.md.
        d.state_vars = {"process::ObjId my_id_, my_node_id_",
                        "packet::Ici mac_ici_, ind_ici_",
                        "std::int32_t local_intf_index_",
                        "IpInterfaceTable* ip_table_",
                        "AddressTable* addr_table_",
                        "process::ProHandle ipv6_nd_",
                        "std::vector<VlanEntry> vlan_to_subintf_",
                        "std::vector<std::int32_t> subintf_to_vlan_",
                        "std::int32_t supported_vlan_count_",
                        "bool subinterfaces_configured_",
                        "bool arp_sim_eff_, cfg_ok_",
                        "bool warned_no_table_, warned_contested_",
                        "ArpCache cache_",
                        "ArpCounters counters_",
                        "std::int64_t hardware_addr_, hsrp_info_",
                        "std::int32_t instrm_from_ip_, outstrm_to_ip_, instrm_from_mac_, outstrm_to_mac_"};
        d.temp_vars = {"process::IntrptType intrpt_type_", "std::int32_t intrpt_strm_"};
        // Verified in the shipped process model: begsim enabled, endsim disabled, no regular
        // interrupts, priority 0.
        d.intrpts.begsim = true;
        d.intrpts.endsim = false;
        d.doc =
            "ARP: per-interface cache, request/reply, queueing of IP datagrams awaiting resolution, "
            "VLAN sub-interface mapping, and the simulation-efficiency shortcut that replaces ARP "
            "traffic with a network-wide address table.";
        return d;
    }();
    return def;
}

void IpArpV4::bind(Binder& b) {
    b.exec("init_enter", &IpArpV4::init_enter);
    b.exec("init_exit", &IpArpV4::init_exit);
    b.exec("wait_enter", &IpArpV4::wait_enter);
    b.exec("arp_table_exit", &IpArpV4::arp_table_exit);
    b.exec("wait_state_exit", &IpArpV4::wait_state_exit);
    b.cond("SELF_NOTIF", &IpArpV4::self_notif);
    b.cond("IP_ARRIVAL", &IpArpV4::ip_arrival);
    b.cond("DLL_ARRIVAL", &IpArpV4::dll_arrival);
    b.cond("TIMER_EXP", &IpArpV4::timer_exp);
    b.cond("NODE_FAILREC", &IpArpV4::node_failrec);
    b.cond("UNKNOWN_PACKET", &IpArpV4::unknown_packet);
    b.exec("IP_PACKET_HANDLE", &IpArpV4::ip_packet_handle);
    b.exec("MAC_PACKET_HANDLE", &IpArpV4::mac_packet_handle);
    b.exec("ARP_TIMER_HANDLE", &IpArpV4::arp_timer_handle);
    b.exec("IPv6_ND_INVOKE", &IpArpV4::ipv6_nd_invoke);
    b.exec("DROP_PACKET", &IpArpV4::drop_packet);
}

// ---- states ------------------------------------------------------------------------------------

void IpArpV4::init_enter() {
    my_id_ = op_id_self().value_or(kInvalidObjId);
    my_node_id_ = op_topo_parent(my_id_).value_or(kInvalidObjId);
    const std::string model = op_ima_obj_attr_get_str(my_id_, "process model").value_or(std::string(kModelName));
    // Register in the model-wide registry. No other process may publish protocol = "arp".
    if (auto h = oms_pr_process_register(my_node_id_, my_id_, self(), model); h) {
        (void)oms::oms_pr_attr_set(*h, "protocol", AttrValue{std::string("arp")});
        // Exactly the two attributes the reference model publishes; it publishes no
        // "module objid" of its own and nothing in this model reads one.
        (void)oms::oms_pr_attr_set(*h, "location", AttrValue{std::string("mac_if")});
    }
    // One self interrupt so that the MACs below and IP above can finish their own initialisation.
    (void)op_intrpt_schedule_self(op_sim_time().value_or(SimTime{}), 0);
    // The ICI towards the data link layer is created once and reused for every send.
    Network* net = op_kp_network();
    if (net) {
        mac_ici_ = make_ip_mac_req(net->formats());
        // The indication ICI towards IP is built once as well; only its `minor_port` changes.
        ind_ici_ = make_ip_arp_ind_v4(net->formats());
    }
    if (!mac_ici_.format()) fatal("the ICI towards the lower layer could not be built");
    hsrp_info_ = 0;
}

void IpArpV4::init_exit() {
    wait_state_exit();
    // A SITL gateway would force the efficient mode off; we have none, so the sim attribute
    // decides. It defaults to Enabled when the network does not carry it.
    arp_sim_eff_ = sim_toggle(kSimAttrSimEfficiency, true);
    if (arp_sim_eff_) return;
    CacheConfig cfg;
    // `ARP Parameters` is a compound attribute with exactly one row. Models that promote the six
    // attributes straight onto the module are accepted too (the row lookup simply fails).
    ObjId row = my_id_;
    if (auto comp = op_ima_obj_attr_get_objid(my_id_, kAttrCompound))
        if (auto child = op_topo_child(*comp, OPC_OBJTYPE_GENERIC, 0)) row = *child;
    cfg.cache_size = read_int_attr(row, "Cache Size", kDefaultCacheSize);
    cfg.response_wait_time = read_dbl_attr(row, "Response Wait Time", kDefaultResponseWaitTime);
    cfg.request_retry_limit = read_int_attr(row, "Request Retry Limit", kDefaultRequestRetryLimit);
    cfg.age_timeout = read_dbl_attr(row, "Age Timeout", kDefaultAgeTimeout);
    cfg.maximum_queue_size = read_int_attr(row, "Maximum Queue Size", kDefaultMaximumQueueSize);
    cfg.timer_granularity = read_dbl_attr(row, "Timer Granularity", kDefaultTimerGranularity);
    // Validation the reference model does not do. A non-positive or non-finite `Timer
    // Granularity` makes its sweep reschedule itself at the current instant for ever (the run
    // hangs with no diagnostic), and the other five attributes would silently produce a cache
    // that can hold nothing or ages backwards. A hang is not an observable simulation result,
    // so refusing the configuration costs no parity. See spec section 15 item 24.
    cfg_ok_ = true;
    auto refuse = [this](std::string_view what) {
        cfg_ok_ = false;
        fatal(what);
    };
    if (!(cfg.timer_granularity > 0.0) || !std::isfinite(cfg.timer_granularity))
        refuse("ARP Parameters: Timer Granularity must be a finite value greater than zero");
    else if (!(cfg.response_wait_time > 0.0) || !std::isfinite(cfg.response_wait_time))
        refuse("ARP Parameters: Response Wait Time must be a finite value greater than zero");
    else if (cfg.age_timeout < 0.0 || !std::isfinite(cfg.age_timeout))
        refuse("ARP Parameters: Age Timeout must be a finite value that is not negative");
    else if (cfg.cache_size < 0)
        refuse("ARP Parameters: Cache Size must not be negative");
    else if (cfg.maximum_queue_size < 0)
        refuse("ARP Parameters: Maximum Queue Size must not be negative");
    else if (cfg.request_retry_limit < 0)
        refuse("ARP Parameters: Request Retry Limit must not be negative");
    if (!cfg_ok_) return;
    cache_.set_config(cfg);
    cache_.set_drop_handler([](packet::Packet& pk) { (void)op_pk_destroy(pk); });
    cache_.set_request_handler(
        [this](netaddr::Ipv4Address ip, std::int32_t subintf) { request_bcast(ip, subintf); });
}

void IpArpV4::wait_enter() { (void)op_intrpt_schedule_self(op_sim_time().value_or(SimTime{}), 0); }

void IpArpV4::arp_table_exit() {
    wait_state_exit();
    arp_init();
}

void IpArpV4::wait_state_exit() {
    intrpt_type_ = op_intrpt_type().value_or(IntrptType::Invalid);
    intrpt_strm_ = intrpt_type_ == IntrptType::Stream ? static_cast<std::int32_t>(op_intrpt_strm().value_or(-1)) : -1;
}

// ---- conditions --------------------------------------------------------------------------------

bool IpArpV4::self_notif() const { return intrpt_type_ == IntrptType::Self; }
bool IpArpV4::timer_exp() const { return intrpt_type_ == IntrptType::Self; }
bool IpArpV4::node_failrec() const { return intrpt_type_ == IntrptType::Remote; }
bool IpArpV4::ip_arrival() const {
    return intrpt_type_ == IntrptType::Stream && instrm_from_ip_ >= 0 && intrpt_strm_ == instrm_from_ip_;
}
bool IpArpV4::dll_arrival() const {
    return intrpt_type_ == IntrptType::Stream && instrm_from_mac_ >= 0 && intrpt_strm_ == instrm_from_mac_;
}
bool IpArpV4::unknown_packet() const {
    return intrpt_type_ == IntrptType::Stream && intrpt_strm_ != instrm_from_ip_ && intrpt_strm_ != instrm_from_mac_;
}

// ---- initialisation ----------------------------------------------------------------------------

bool IpArpV4::connected_ip_find(IpInterfaceTable** table, ObjId* ip_module) {
    // Node-scoped (the real search passes no neighbour restriction for IP).
    auto hs = oms_pr_process_discover(my_node_id_, "", {{"protocol", AttrValue{std::string("ip")}}});
    if (!hs || hs->size() != 1) {
        fatal("this node does not hold exactly one ip process");
        return false;
    }
    const ProHandle h = (*hs)[0];
    auto objid = oms_pr_attr_get(h, "module objid");
    if (!objid) return false;
    const auto id = attr_int(*objid);
    if (!id) return false;
    *ip_module = static_cast<ObjId>(*id);
    Network* net = op_kp_network();
    // `ip_module_data` verifies the type tag beside the handle, so a process that publishes
    // something else as its "module data" is reported instead of being dereferenced.
    *table = net ? ip_module_data(*net, h) : nullptr;
    if (*table == nullptr) {
        if (oms_pr_attr_get(h, kRegAttrModuleData))
            fatal("the ip process of this node publishes a module data record this model does not know");
        return false;
    }
    return true;
}

bool IpArpV4::connected_mac_find(ObjId* mac_module, ObjId* mac_if, std::int64_t* phys_addr) {
    *mac_module = kInvalidObjId;
    *mac_if = kInvalidObjId;
    *phys_addr = kMacInvalid;

    // Neighbour-scoped discovery: of the processes of this node that publish the wanted
    // attributes, only those in a module joined to ours by a stream count.
    auto discover = [this](ObjId of_module, std::vector<std::pair<std::string, AttrValue>> match) {
        std::vector<ProHandle> out;
        auto hs = oms_pr_process_discover(my_node_id_, "", match);
        if (!hs) return out;
        for (const ProHandle h : *hs) {
            auto m = op_pro_mod_objid(h);
            if (!m) continue;
            if (modules_adjacent(of_module, *m)) out.push_back(h);
        }
        return out;
    };
    auto read_mac = [&](ProHandle h) {
        if (auto a = oms_pr_attr_get(h, "address"))
            if (auto v = attr_int(*a)) *phys_addr = *v;
        if (auto a = oms_pr_attr_get(h, "module objid"))
            if (auto v = attr_int(*a)) *mac_module = static_cast<ObjId>(*v);
    };

    // 1. a MAC process right below us.
    auto macs = discover(my_id_, {{"protocol", AttrValue{std::string("mac")}}});
    if (macs.size() > 1) {
        fatal("more than one mac process is adjacent to this arp process");
        return false;
    }
    if (macs.size() == 1) {
        read_mac(macs[0]);
        return false;
    }
    // 2. a generic lower-layer interface process, which publishes `mac_if` = "TRUE", with one or
    //    more MAC processes below it (only the first MAC's address is read).
    auto ifs = discover(my_id_, {{"mac_if", AttrValue{std::string("TRUE")}}});
    if (ifs.size() > 1) {
        fatal("more than one mac process is adjacent to this arp process");
        return false;
    }
    if (ifs.size() == 1) {
        if (auto a = oms_pr_attr_get(ifs[0], "module objid"))
            if (auto v = attr_int(*a)) *mac_if = static_cast<ObjId>(*v);
        if (*mac_if == kInvalidObjId) return true;
        auto below = discover(*mac_if, {{"protocol", AttrValue{std::string("mac")}}});
        if (below.empty()) return true;  // unconnected node
        read_mac(below[0]);
        return false;
    }
    // 3. a bridge process acting as the lower layer (the switch of an RSM device).
    auto bridges = discover(my_id_, {{"protocol", AttrValue{std::string("bridge")}},
                                     {"location", AttrValue{std::string("mac_if")}}});
    if (bridges.size() > 1) {
        fatal("more than one bridge process is adjacent to this arp process");
        return false;
    }
    if (bridges.size() == 1) {
        read_mac(bridges[0]);
        return false;
    }
    return true;  // unconnected node
}

void IpArpV4::vlan_tables_create(const Interface& intf) {
    supported_vlan_count_ = 0;
    vlan_to_subintf_.clear();
    subintf_to_vlan_.clear();
    subinterfaces_configured_ = !intf.subinterfaces.empty();
    if (!subinterfaces_configured_) return;
    subintf_to_vlan_.reserve(intf.subinterfaces.size());
    for (std::size_t i = 0; i < intf.subinterfaces.size(); ++i) {
        const std::int32_t vid = intf.subinterfaces[i].vid;
        subintf_to_vlan_.push_back(vid);
        if (vid != kVlanNullVid) {
            ++supported_vlan_count_;
        } else if (Network* net = op_kp_network()) {
            net->log_at(module(), "arp: sub-interface " + std::to_string(i) + " of " + intf.name +
                                      " has no VLAN identifier");
        }
    }
    if (supported_vlan_count_ == 0) return;
    for (std::size_t i = 0; i < subintf_to_vlan_.size(); ++i)
        if (subintf_to_vlan_[i] != kVlanNullVid)
            vlan_to_subintf_.push_back(VlanEntry{subintf_to_vlan_[i], static_cast<std::int32_t>(i)});
    // Sorted by VID so that the lookup can be a binary search. std::stable_sort gives the same
    // result as the model's bubble sort: both are stable and both order by VID only.
    std::stable_sort(vlan_to_subintf_.begin(), vlan_to_subintf_.end(),
                     [](const VlanEntry& a, const VlanEntry& b) { return a.vid < b.vid; });
}

void IpArpV4::arp_init() {
    ObjId ip_module = kInvalidObjId;
    if (!connected_ip_find(&ip_table_, &ip_module)) return;

    ObjId mac_module = kInvalidObjId;
    ObjId mac_if = kInvalidObjId;
    std::int64_t phys_addr = kMacInvalid;
    const bool unconnected = connected_mac_find(&mac_module, &mac_if, &phys_addr);
    if (unconnected) return;

    const StreamPair from_ip = neighbour_streams_find(ip_module, my_id_);
    const StreamPair to_ip = neighbour_streams_find(my_id_, ip_module);
    instrm_from_ip_ = from_ip.in_at_to;
    outstrm_to_ip_ = to_ip.out_at_from;
    // IP's own outgoing stream index towards us is the interface's port number.
    const std::int32_t ip_out_stream = from_ip.out_at_from;

    // "ip addr index" == -1 ("Not Used") on the stream from IP disables this ARP entirely.
    {
        bool not_used = false;
        for (int i = 0; i < 2; ++i) {
            auto s = op_topo_assoc(my_id_, OPC_TOPO_ASSOC_IN, OPC_OBJTYPE_STRM, i);
            if (!s) continue;
            if (!op_ima_obj_attr_exists(*s, "ip addr index").value_or(false)) continue;
            if (op_ima_obj_attr_get_int32(*s, "ip addr index").value_or(0) == -1) not_used = true;
            break;
        }
        if (not_used) return;
    }

    // The address of the MAC below is kept whether or not the interface turns out to be used,
    // but only past the "Not Used" gate: an ARP whose stream from IP is unused, and an
    // unconnected node, never reach this assignment and keep the initial value (the reference
    // model assigns it at the very end of the same block, where nothing before it reads it).
    hardware_addr_ = phys_addr;

    // Find the interface this ARP serves: the one whose port number is IP's outgoing stream
    // index. A shut-down interface is not a candidate - the reference model's IP leaves it out
    // of the table, so its ARP never becomes operational (it answers no request, resolves
    // nothing, ages nothing and claims none of its addresses). Group (aggregate) interfaces
    // match through their member streams; we keep the hook but have no member table yet, so a
    // group interface matches on its own port number too.
    local_intf_index_ = -1;
    for (std::size_t i = 0; i < ip_table_->interfaces.size(); ++i) {
        const Interface& intf = ip_table_->interfaces[i];
        if (intf.port_num != ip_out_stream || intf.shutdown) continue;
        local_intf_index_ = static_cast<std::int32_t>(i);
        break;
    }
    Interface* found = local_intf();
    if (!found) return;  // an interface that is not connected at the network level: never used
    vlan_tables_create(*found);

    // The streams towards the lower layer: either straight to the MAC or through the generic
    // interface module.
    const ObjId below = mac_if != kInvalidObjId ? mac_if : mac_module;
    if (below != kInvalidObjId) {
        const StreamPair from_below = neighbour_streams_find(below, my_id_);
        const StreamPair to_below = neighbour_streams_find(my_id_, below);
        instrm_from_mac_ = from_below.in_at_to;
        outstrm_to_mac_ = to_below.out_at_from;
    }

    // Spawn the IPv6 neighbour-discovery child when the *physical* interface has IPv6 enabled,
    // which is the one condition the reference model tests (its interface table guarantees the
    // physical flag whenever a sub-interface has IPv6). The handle is stored in the physical
    // interface and in every sub-interface, so other models can find the child that serves
    // them. `ipv6_nd` belongs to a later wave; without it the hand-off points simply destroy
    // IPv6 traffic.
    if (found->physical.ipv6_active)
        if (auto child = op_pro_create("ipv6_nd", nullptr)) {
            ipv6_nd_ = *child;
            found->physical.nd_prohandle = ipv6_nd_;
            for (auto& s : found->subinterfaces) s.nd_prohandle = ipv6_nd_;
            // The real model invokes the child once right after creating it, handing it the
            // initialisation record (interface, streams, the MAC ICI, the VLAN table), which is
            // what makes the child's first invocation its own initialisation rather than a
            // hand-off. The record is borrowed for the duration of the (synchronous) call.
            Ipv6NdInitInfo info;
            info.table = ip_table_;
            info.interface_index = local_intf_index_;
            info.strm_to_ip = outstrm_to_ip_;
            info.strm_to_mac = outstrm_to_mac_;
            info.mac_ici = &mac_ici_;
            info.subintf_to_vlan = &subintf_to_vlan_;
            (void)op_pro_invoke(ipv6_nd_, &info);
        }

    if (arp_sim_eff_) {
        Network* net = op_kp_network();
        addr_table_ = net ? find_address_table(*net) : nullptr;
        // The address table is the one piece of ARP state shared between nodes and it is written
        // here, at time 0, outside the event order. That is safe only while no partition may run
        // ahead of another, i.e. while the model's end lookahead is zero; with a run-ahead a
        // partition can reach its first datagram before another partition has registered, which
        // would make the result depend on the thread count. Refuse the combination instead.
        if (net && net->config().end_lookahead > SimTime{}) {
            fatal("ARP Sim Efficiency needs NetworkConfig::end_lookahead == 0; disable the "
                  "efficiency mode or run with a zero lookahead");
            return;
        }
        if (!addr_table_ && !warned_no_table_) {
            warned_no_table_ = true;
            warn("ARP Sim Efficiency is enabled but no lower layer address table is bound to this "
                 "network: every unicast datagram handed down will be destroyed");
        }
        // An aggregate interface is registered by the link-aggregation protocol, not by ARP, and
        // the reference model then writes no lower-layer address into the record either.
        if (!found->group) {
            found->lower_layer_addr = phys_addr;
            found->lower_layer_type = kLowerLayerLan;
            if (addr_table_) {
                auto claim = [&](const Subinterface& s, std::int32_t index) {
                    // An IPv4-inactive or unnumbered (sub-)interface has no IPv4 address to
                    // publish; registering its default 0.0.0.0 would create a live mapping.
                    if (!s.ipv4_active || s.unnumbered) return;
                    (void)addr_table_->register_address(s.primary.address, phys_addr, my_node_id_,
                                                        my_id_, kLowerLayerLan, index);
                    for (const auto& r : s.secondary)
                        (void)addr_table_->register_address(r.address, phys_addr, my_node_id_, my_id_,
                                                            kLowerLayerLan, index);
                };
                claim(found->physical, kSubintfPhysIntf);
                for (std::size_t i = 0; i < found->subinterfaces.size(); ++i)
                    claim(found->subinterfaces[i], static_cast<std::int32_t>(i));
            }
        }
        return;
    }
    // Efficiency off: the interface record learns the lower-layer address and the ageing sweep
    // starts now (not one granularity from now), so the sweeps fall on multiples of the
    // granularity from time 0.
    found->lower_layer_addr = phys_addr;
    found->lower_layer_type = kLowerLayerLan;
    if (!cfg_ok_) return;  // refused attributes: no sweep at all
    (void)op_intrpt_schedule_self(op_sim_time().value_or(SimTime{}), 0);
}

Interface* IpArpV4::local_intf() {
    if (!ip_table_ || local_intf_index_ < 0) return nullptr;
    const auto i = static_cast<std::size_t>(local_intf_index_);
    if (i >= ip_table_->interfaces.size()) return nullptr;
    return &ip_table_->interfaces[i];
}

const Interface* IpArpV4::local_intf() const {
    if (!ip_table_ || local_intf_index_ < 0) return nullptr;
    const auto i = static_cast<std::size_t>(local_intf_index_);
    if (i >= ip_table_->interfaces.size()) return nullptr;
    return &ip_table_->interfaces[i];
}

// ---- helpers -----------------------------------------------------------------------------------

std::int32_t IpArpV4::subinterface_of_vid(std::int32_t vid) const {
    // Binary search over the VID-sorted table, as the model does.
    std::size_t low = 0;
    std::size_t high = vlan_to_subintf_.size();
    while (low < high) {
        const std::size_t mid = low + (high - low) / 2;
        if (vlan_to_subintf_[mid].vid == vid) return vlan_to_subintf_[mid].subintf_index;
        if (vlan_to_subintf_[mid].vid < vid) {
            low = mid + 1;
        } else {
            high = mid;
        }
    }
    return kSubintfUndefined;
}

std::int32_t IpArpV4::vid_of_subinterface(std::int32_t index) const {
    if (index < 0) return kVlanNullVid;
    const auto i = static_cast<std::size_t>(index);
    if (i >= subintf_to_vlan_.size()) return kVlanNullVid;
    return subintf_to_vlan_[i];
}

bool IpArpV4::is_local_address(netaddr::Ipv4Address a) const {
    const Interface* intf = local_intf();
    if (!intf) return false;
    return intf->is_local_address(a);
}

void IpArpV4::fatal(std::string_view msg) {
    (void)op_sim_end("netlab arp (ip_arp_v4) error:", msg);
}

void IpArpV4::warn(std::string_view msg) {
    (void)op_sim_message("netlab arp (ip_arp_v4) warning:", msg);
}

bool IpArpV4::trace_data() const { return op_prg_odb_ltrace_active(kTraceData); }

// ---- sending -----------------------------------------------------------------------------------

void IpArpV4::packet_send(bool is_arp, packet::Packet pk, std::int64_t dest_phys_addr,
                          std::int32_t subintf_index) {
    (void)op_ici_attr_set_int64(mac_ici_, ici_attr::dest_addr, dest_phys_addr);
    // An ARP frame leaves with Ethertype 0x0806 on the frame while the `protocol type` field
    // inside the arp_v2 packet holds 0x0800; `hardware type` is 1 for Ethernet. Another MAC
    // technology would need its own hardware-type value.
    if (is_arp) {
        (void)op_ici_attr_set_int32(mac_ici_, ici_attr::protocol_type, kNetProtArp);
        (void)op_pk_nfd_set_int32(pk, fld::protocol_type, kNetProtIp);
        (void)op_pk_nfd_set_int32(pk, fld::hardware_type, static_cast<std::int32_t>(kHardwareEthernet));
    } else {
        (void)op_ici_attr_set_int32(mac_ici_, ici_attr::protocol_type, kNetProtIp);
    }
    const std::int32_t vid =
        (subintf_index != kSubintfPhysIntf && subintf_index != kSubintfUndefined) ? vid_of_subinterface(subintf_index)
                                                                                 : kVlanNullVid;
    (void)op_ici_attr_set_int32(mac_ici_, ici_attr::vlan_id, vid);
    (void)op_ici_install(mac_ici_);
    if (outstrm_to_mac_ >= 0) {
        (void)op_pk_send_forced(std::move(pk), outstrm_to_mac_);
        ++counters_.sent_to_mac;
    } else {
        (void)op_pk_destroy(pk);
    }
    (void)op_ici_install(std::nullopt);
}

void IpArpV4::request_bcast(netaddr::Ipv4Address target, std::int32_t subintf_index) {
    auto pk = op_pk_create_fmt(kFmtArpV2);
    if (!pk) {
        fatal("an arp request packet could not be created");
        return;
    }
    init_arp_v2_defaults(*pk);
    (void)op_pk_nfd_set_int64(*pk, fld::src_hw_addr, hardware_addr_);
    const Interface* intf = local_intf();
    const netaddr::Ipv4Address own = intf ? intf->physical.primary.address : netaddr::Ipv4Address{};
    (void)op_pk_nfd_set_int64(*pk, fld::src_protocol_addr, static_cast<std::int64_t>(own.value()));
    (void)op_pk_nfd_set_int64(*pk, fld::dest_hw_addr, kMacBroadcast);
    (void)op_pk_nfd_set_int64(*pk, fld::dest_protocol_addr, static_cast<std::int64_t>(target.value()));
    (void)op_pk_nfd_set_int64(*pk, fld::opcode, kOpRequest);
    ++counters_.requests_sent;
    if (trace_data())
        (void)op_prg_odb_print_minor("arp: broadcasting a request for " + target.to_string());
    packet_send(true, std::move(*pk), kMacBroadcast, subintf_index);
}

void IpArpV4::response_ucast(packet::Packet pk, std::int64_t src_phys_addr, netaddr::Ipv4Address src_ip,
                             netaddr::Ipv4Address dest_ip, std::int32_t subintf_index) {
    // The reply is the request packet with its addresses swapped - the same packet object, as the
    // real model does it, so the reply keeps the request's packet id.
    (void)op_pk_nfd_set_int64(pk, fld::opcode, kOpReply);
    (void)op_pk_nfd_set_int64(pk, fld::src_hw_addr, hardware_addr_);
    (void)op_pk_nfd_set_int64(pk, fld::src_protocol_addr, static_cast<std::int64_t>(dest_ip.value()));
    (void)op_pk_nfd_set_int64(pk, fld::dest_hw_addr, src_phys_addr);
    (void)op_pk_nfd_set_int64(pk, fld::dest_protocol_addr, static_cast<std::int64_t>(src_ip.value()));
    ++counters_.replies_sent;
    packet_send(true, std::move(pk), src_phys_addr, subintf_index);
}

void IpArpV4::enq_pkt_send(std::size_t index) {
    if (index >= cache_.size()) return;
    const std::int64_t dest = cache_.at(index).phys_addr;
    auto queued = cache_.take_queue(index);
    for (auto& q : queued) packet_send(false, std::move(q.pk), dest, q.subintf_index);
}

// ---- IP -> ARP ---------------------------------------------------------------------------------

void IpArpV4::ip_packet_handle() {
    auto got = op_pk_get(intrpt_strm_);
    if (!got) {
        fatal("no packet waiting on the stream from ip");
        return;
    }
    packet::Packet pk = std::move(*got);
    const packet::Ici* ici = op_intrpt_ici().value_or(nullptr);
    if (!ici) {
        fatal("the packet from ip arrived without an ICI");
        (void)op_pk_destroy(pk);
        return;
    }
    ++counters_.from_ip;
    // No interface record means this ARP serves an interface that is not connected at the
    // network level (or is shut down), so IP is not expected to send anything down here at all.
    // The real model would dereference the missing record; we destroy the packet and stay idle.
    const Interface* intf = local_intf();
    if (!intf) {
        (void)op_pk_destroy(pk);
        return;
    }

    const std::int32_t family =
        op_ici_attr_get_int32(*ici, ici_attr::next_addr_family).value_or(kAddrFamilyV4);
    if (family == kAddrFamilyV6) {
        // The IPv6 next hop belongs to the neighbour-discovery child process.
        if (ipv6_nd_.valid()) {
            ++counters_.ipv6_handoffs;
            (void)op_pro_invoke(ipv6_nd_, nullptr);
        } else {
            ++counters_.ipv6_dropped;
            (void)op_pk_destroy(pk);
        }
        return;
    }
    auto next = op_ici_attr_get_int64(*ici, ici_attr::next_addr_v4);
    if (!next) {
        fatal("the ip ICI carries no next-hop address");
        (void)op_pk_destroy(pk);
        return;
    }
    const netaddr::Ipv4Address next_addr{static_cast<std::uint32_t>(*next)};

    // The HSRP virtual MAC address, if any, and the matching HSRP record are copied into the ICI
    // towards the MAC. Without HSRP the field is -1 and the record is empty.
    const std::int64_t vmac = op_ici_attr_get_int64(*ici, ici_attr::src_mac_addr).value_or(kMacBroadcast);
    (void)op_ici_attr_set_int64(mac_ici_, ici_attr::src_mac_addr, vmac);
    (void)op_ici_attr_set(mac_ici_, ici_attr::hsrp_info, packet::Value{static_cast<std::uint64_t>(hsrp_info_)});

    // The sub-interface the packet came down on; only reported when the interface has any.
    std::int32_t subintf_index = kSubintfPhysIntf;
    if (subinterfaces_configured_) {
        auto mp = op_ici_attr_get_int32(*ici, ici_attr::minor_port);
        if (!mp) {
            fatal("the ip ICI carries no minor port");
            (void)op_pk_destroy(pk);
            return;
        }
        subintf_index = *mp;
    }

    // A broadcast or multicast next hop goes straight out, without touching the cache. The
    // directed-broadcast test covers the primary range of the sub-interface the packet came down
    // on *and* each of its secondary ranges, as the reference model's does.
    const Subinterface* sub = intf->subinterface(subintf_index);
    const bool is_ifc_broadcast = sub && is_interface_broadcast(*sub, next_addr);
    if (next_addr.is_limited_broadcast() || next_addr.is_multicast() || is_ifc_broadcast) {
        ++counters_.broadcast_sends;
        packet_send(false, std::move(pk), kMacBroadcast, subintf_index);
        return;
    }

    if (arp_sim_eff_) {
        std::optional<AddressTable::Record> rec;
        if (addr_table_) rec = addr_table_->record(next_addr);
        if (rec) {
            // The reference model writes a one-time log when the table reports the looked-up
            // address as a duplicate (two interfaces claimed it); so do we.
            if (rec->contested && !warned_contested_) {
                warned_contested_ = true;
                warn("the next hop " + next_addr.to_string() +
                     " is claimed by more than one interface in this network; the efficiency mode "
                     "resolves it to one of them");
            }
            packet_send(false, std::move(pk), rec->phys_addr, subintf_index);
        } else {
            // No interface in the network registered that address. The reference model records
            // the time, the module and the address in its address-error log before destroying
            // the packet; our equivalent channel is the network log.
            ++counters_.lookup_failures;
            if (Network* net = op_kp_network())
                net->log_at(module(), "arp: the next hop " + next_addr.to_string() +
                                          " maps to no lower-layer address; the datagram is destroyed");
            (void)op_pk_destroy(pk);
        }
        return;
    }

    if (auto idx = cache_.find(next_addr)) {
        const EntryState state = cache_.at(*idx).state;
        if (state == EntryState::Resolved || state == EntryState::Permanent) {
            if (state != EntryState::Permanent)
                (void)cache_.update(*idx, ArpCache::Update{.state = std::nullopt,
                                                           .ip_addr = std::nullopt,
                                                           .phys_addr = std::nullopt,
                                                           .age = cache_.resolved_age(),
                                                           .bump_attempts = false,
                                                           .enqueue = std::nullopt});
            packet_send(false, std::move(pk), cache_.at(*idx).phys_addr, subintf_index);
            return;
        }
        // A pending entry: queue the packet behind the ones already waiting.
        const bool kept = cache_.update(*idx, ArpCache::Update{.state = std::nullopt,
                                                               .ip_addr = std::nullopt,
                                                               .phys_addr = std::nullopt,
                                                               .age = std::nullopt,
                                                               .bump_attempts = false,
                                                               .enqueue = QueuedPacket{std::move(pk), subintf_index}});
        if (kept) {
            ++counters_.queued;
        } else {
            ++counters_.queue_drops;
        }
        return;
    }

    auto idx = cache_.create();
    if (!idx) {
        fatal("the cache is full and holds no entry that may be replaced");
        (void)op_pk_destroy(pk);
        return;
    }
    ++counters_.entries_created;
    const bool kept = cache_.update(*idx, ArpCache::Update{.state = EntryState::Pending,
                                                           .ip_addr = next_addr,
                                                           .phys_addr = std::nullopt,
                                                           .age = cache_.pending_age(),
                                                           .bump_attempts = true,
                                                           .enqueue = QueuedPacket{std::move(pk), subintf_index}});
    if (kept) {
        ++counters_.queued;
    } else {
        ++counters_.queue_drops;
    }
    request_bcast(next_addr, subintf_index);
}

// ---- lower layer -> ARP ------------------------------------------------------------------------

std::int32_t IpArpV4::mac_pkt_subintf_index_get(packet::Packet& pk, const packet::Ici* ici, bool* drop) {
    std::int32_t subintf_index = kSubintfUndefined;
    *drop = false;
    if (supported_vlan_count_ <= 0) return subintf_index;
    if (!ici || !op_ici_attr_exists(*ici, ici_attr::vlan_id).value_or(false)) return subintf_index;
    std::int32_t vid = op_ici_attr_get_int32(*ici, ici_attr::vlan_id).value_or(kVlanNullVid);
    bool untagged = false;
    if (vid == kVlanNullVid) {
        vid = kUntaggedVid;  // an untagged frame is assumed to belong to VLAN 1
        untagged = true;
    }
    subintf_index = subinterface_of_vid(vid);
    if (subintf_index == kSubintfUndefined && !untagged) {
        // A tagged frame whose VLAN maps to no sub-interface is dropped and logged. An untagged
        // one is passed up instead and left to IP.
        *drop = true;
        ++counters_.vlan_drops;
        if (Network* net = op_kp_network())
            net->log_at(module(), "arp: dropped a frame tagged with VLAN " + std::to_string(vid) +
                                      " that maps to no sub-interface of " +
                                      (local_intf() ? local_intf()->name : std::string("?")));
        (void)op_pk_destroy(pk);
    }
    return subintf_index;
}

void IpArpV4::ip_packet_from_mac(packet::Packet pk, std::int32_t subintf_index) {
    // No interface record (not connected at the network level, or shut down and therefore left
    // out of IP's table): everything arriving from below is destroyed.
    if (!local_intf()) {
        (void)op_pk_destroy(pk);
        return;
    }
    // The IPv6 hooks of the real model live here: an ICMPv6 datagram goes to the
    // neighbour-discovery child, and an IPv6 datagram on an interface without IPv6 is sunk
    // unless it rides on an MPLS label stack. Both need the ip module's datagram format, so they
    // are left to the wave that brings IPv6.
    if (outstrm_to_ip_ < 0) {
        (void)op_pk_destroy(pk);
        return;
    }
    if (subintf_index != kSubintfUndefined && ind_ici_.format()) {
        (void)op_ici_attr_set_int32(ind_ici_, ici_attr::minor_port, subintf_index);
        (void)op_ici_install(ind_ici_);
    }
    ++counters_.to_ip;
    (void)op_pk_send(std::move(pk), outstrm_to_ip_);
    (void)op_ici_install(std::nullopt);
}

void IpArpV4::mac_packet_handle() {
    auto got = op_pk_get(intrpt_strm_);
    if (!got) {
        fatal("no packet waiting on the stream from the lower layer");
        return;
    }
    packet::Packet pk = std::move(*got);
    const std::string format = op_pk_format(pk).value_or(std::string{});
    // A link-aggregation PDU is handed straight up without any ARP processing.
    if (format == "lac_pdu") {
        if (outstrm_to_ip_ >= 0) {
            ++counters_.to_ip;
            (void)op_pk_send(std::move(pk), outstrm_to_ip_);
        } else {
            (void)op_pk_destroy(pk);
        }
        return;
    }
    const packet::Ici* ici = op_intrpt_ici().value_or(nullptr);
    bool drop = false;
    const std::int32_t subintf_index = mac_pkt_subintf_index_get(pk, ici, &drop);
    if (drop) return;

    if (arp_sim_eff_ || format != kFmtArpV2) {
        ip_packet_from_mac(std::move(pk), subintf_index);
        return;
    }

    const std::int64_t op_code = op_pk_nfd_get_int64(pk, fld::opcode).value_or(0);
    const std::int64_t src_hw = op_pk_nfd_get_int64(pk, fld::src_hw_addr).value_or(kMacInvalid);
    const auto src_ip =
        netaddr::Ipv4Address{static_cast<std::uint32_t>(op_pk_nfd_get_int64(pk, fld::src_protocol_addr).value_or(0))};
    const auto dest_ip =
        netaddr::Ipv4Address{static_cast<std::uint32_t>(op_pk_nfd_get_int64(pk, fld::dest_protocol_addr).value_or(0))};
    if (op_code == kOpRequest) {
        ++counters_.requests_received;
    } else if (op_code == kOpReply) {
        ++counters_.replies_received;
    }

    // RFC 826's merge rule: any ARP frame refreshes an entry that already exists for its sender,
    // whoever the frame was meant for.
    auto idx = cache_.find(src_ip);
    EntryState state = EntryState::Free;
    if (idx) {
        state = cache_.at(*idx).state;
        if (state != EntryState::Permanent) {
            (void)cache_.update(*idx, ArpCache::Update{.state = std::nullopt,
                                                       .ip_addr = std::nullopt,
                                                       .phys_addr = src_hw,
                                                       .age = cache_.resolved_age(),
                                                       .bump_attempts = false,
                                                       .enqueue = std::nullopt});
            ++counters_.learned;
        }
    }

    // An HSRP virtual address of ours would answer with the virtual MAC; without HSRP only our
    // own addresses count and the reply carries our own MAC address.
    if (!is_local_address(dest_ip)) {
        ++counters_.arp_not_for_us;
        (void)op_pk_destroy(pk);
        return;
    }

    if (idx) {
        if (state == EntryState::Pending) {
            (void)cache_.update(*idx, ArpCache::Update{.state = EntryState::Resolved,
                                                       .ip_addr = std::nullopt,
                                                       .phys_addr = std::nullopt,
                                                       .age = std::nullopt,
                                                       .bump_attempts = false,
                                                       .enqueue = std::nullopt});
            ++counters_.resolutions;
            enq_pkt_send(*idx);
        }
    } else {
        auto created = cache_.create();
        if (!created) {
            fatal("the cache is full and holds no entry that may be replaced");
            (void)op_pk_destroy(pk);
            return;
        }
        ++counters_.entries_created;
        (void)cache_.update(*created, ArpCache::Update{.state = EntryState::Resolved,
                                                       .ip_addr = src_ip,
                                                       .phys_addr = src_hw,
                                                       .age = cache_.resolved_age(),
                                                       .bump_attempts = false,
                                                       .enqueue = std::nullopt});
    }

    if (op_code == kOpRequest) {
        response_ucast(std::move(pk), src_hw, src_ip, dest_ip, subintf_index);
        return;
    }
    // A reply has done its work: the entry is updated and the queue has been sent.
    (void)op_pk_destroy(pk);
}

// ---- timer -------------------------------------------------------------------------------------

void IpArpV4::arp_timer_handle() {
    const ArpCache::SweepReport r = cache_.sweep();
    ++counters_.sweeps;
    counters_.entries_expired += r.resolved_expired;
    counters_.entries_failed += r.pending_failed;
    // The give-up warning is written only while the `arp` trace label is active,
    // the way the real model gates it.
    if (trace_data())
        for (const auto& a : r.failed) warn("no reply for " + a.to_string() + ": giving up on that next hop");
    if (op_prg_odb_ltrace_active(kTraceTimer))
        (void)op_prg_odb_print_minor("arp_timer: cache holds " + std::to_string(cache_.size()) + " entries");
    const SimTime now = op_sim_time().value_or(SimTime{});
    const double granularity = cache_.config().timer_granularity;
    if (!(granularity > 0.0) || !std::isfinite(granularity)) {
        // init_exit refuses such a configuration, so this is unreachable unless the cache's
        // configuration was changed behind our back; stopping the sweep beats spinning on it.
        fatal("ARP Parameters: Timer Granularity must be a finite value greater than zero");
        return;
    }
    if (!op_intrpt_schedule_self(now + SimTime::from_seconds(granularity), 0))
        fatal("the ageing sweep could not be rescheduled");
}

// ---- remaining transition executives -----------------------------------------------------------

void IpArpV4::ipv6_nd_invoke() {
    if (!ipv6_nd_.valid()) return;
    ++counters_.ipv6_handoffs;
    (void)op_pro_invoke(ipv6_nd_, nullptr);
}

void IpArpV4::drop_packet() {
    auto pk = op_pk_get(intrpt_strm_);
    if (!pk) return;
    ++counters_.unknown_stream_drops;
    (void)op_pk_destroy(*pk);
}

}  // namespace netlab::arp
