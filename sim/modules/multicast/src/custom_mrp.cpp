#include "netlab/multicast/custom_mrp.hpp"

#include <map>
#include <mutex>
#include <string>
#include <utility>

namespace netlab::multicast {

using namespace netlab::process;
using namespace netlab::process::kp;

namespace {

// Written while a run initialises, from the thread of the owning partition; see the note on the
// registries in node.cpp.
std::mutex& tables_mutex() {
    static std::mutex m;
    return m;
}
std::map<ObjId, CustomMrpTable*>& tables() {
    static std::map<ObjId, CustomMrpTable*> m;
    return m;
}

}  // namespace

bool CustomMrpTable::entry_add(McastPortInfo in, netaddr::Ipv4Address group, std::vector<McastPortInfo> out) {
    if (entry_exists(in, group)) return false;
    list_.push_back(CustomMrpEntry{in, group, std::move(out)});
    return true;
}

bool CustomMrpTable::entry_delete(McastPortInfo in, netaddr::Ipv4Address group) {
    for (auto it = list_.begin(); it != list_.end(); ++it) {
        if (!(it->in_port == in) || it->group != group) continue;
        list_.erase(it);
        return true;
    }
    return false;
}

bool CustomMrpTable::entry_update(McastPortInfo in, netaddr::Ipv4Address group, McastPortInfo out,
                                  UpdateAction action) {
    for (CustomMrpEntry& e : list_) {
        if (!(e.in_port == in) || e.group != group) continue;
        if (action == UpdateAction::Add) {
            for (const McastPortInfo& p : e.out_ports)
                if (p == out) return false;
            e.out_ports.push_back(out);
            return true;
        }
        for (auto it = e.out_ports.begin(); it != e.out_ports.end(); ++it) {
            if (!(*it == out)) continue;
            e.out_ports.erase(it);
            return true;
        }
        return false;
    }
    return false;
}

bool CustomMrpTable::entry_exists(McastPortInfo in, netaddr::Ipv4Address group) const {
    return lookup(group, in) != nullptr;
}

const CustomMrpEntry* CustomMrpTable::lookup(netaddr::Ipv4Address group, McastPortInfo in) const {
    for (const CustomMrpEntry& e : list_) {
        if (e.group == group && e.in_port == in) return &e;
    }
    return nullptr;
}

CustomMrpTable* custom_mrp_table_of(ObjId module) {
    const std::lock_guard<std::mutex> lk(tables_mutex());
    const auto it = tables().find(module);
    return it == tables().end() ? nullptr : it->second;
}

CustomMrp::~CustomMrp() {
    if (module_ == kInvalidObjId) return;
    const std::lock_guard<std::mutex> lk(tables_mutex());
    const auto it = tables().find(module_);
    if (it != tables().end() && it->second == table_.get()) tables().erase(it);
}

const FsmDef& CustomMrp::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = std::string(kModelCustomMrp);
        d.initial = "init";
        d.states = {
            {"init", true, "init_enter", "", "create the custom multicast route table"},
            {"idle", false, "", "idle_exit", "latches the datagram; every invocation is an arrival"},
            {"send", true, "send_enter", "", "replicate along the table"},
        };
        d.transitions = {
            {"init", "idle", "", "", "tr_0"},
            {"idle", "send", "", "", "tr_1"},
            {"send", "idle", "", "", "tr_2"},
        };
        d.doc = "the user-extension multicast forwarding hook (spec 21)";
        return d;
    }();
    return def;
}

void CustomMrp::bind(Binder& b) {
    b.exec("init_enter", &CustomMrp::init_enter);
    b.exec("idle_exit", &CustomMrp::idle_exit);
    b.exec("send_enter", &CustomMrp::send_enter);
}

void CustomMrp::init_enter() {
    node_ = static_cast<McastNode*>(parmem());
    if (node_ == nullptr) {
        (void)op_sim_end("ip_custom_mrp: no parent-to-child memory was installed");
        return;
    }
    module_ = node_->module;
    table_ = std::make_unique<CustomMrpTable>();
    {
        const std::lock_guard<std::mutex> lk(tables_mutex());
        tables()[module_] = table_.get();
    }
    (void)op_pro_registry_register("custom_mrp");
    (void)op_pro_registry_attr_set(self(), "protocol", AttrValue{std::string("custom_mrp")});
}

void CustomMrp::idle_exit() {
    // There is no event decoding at all: EVERY invocation is "a multicast datagram arrived".
    dgram_.reset();
    if (node_ == nullptr || !node_->ptc.child_pkptr.has_value()) return;
    dgram_ = std::move(*node_->ptc.child_pkptr);
    node_->ptc.child_pkptr.reset();
    in_port_.major_port = node_->ptc.major_port;
    in_port_.minor_port = node_->ptc.minor_port;
}

void CustomMrp::send_enter() {
    if (!dgram_.has_value()) return;
    packet::Packet dgram = std::move(*dgram_);
    dgram_.reset();
    const auto d = ip::dgram_get(dgram);
    if (!d) {
        (void)op_pk_destroy(dgram);
        return;
    }
    const CustomMrpEntry* e = table_ != nullptr ? table_->lookup(d->dest, in_port_) : nullptr;
    if (e == nullptr) {
        // A dropped packet is silent in a normal run: OPNET writes the log entry only when the
        // ODB trace tag is active (spec 21.3).
        ++dropped_;
        node_->count_discard(DiscardReason::NoMulticastRoute);
        write_rate(node_->stats.dropped_pkts, 1);
        write_rate(node_->stats.dropped_bits, static_cast<double>(dgram.size_bits()));
        if (op_prg_odb_ltrace_active("custom_mrp")) {
            node_->log.write(LogKind::PimPacketDrop, op_sim_time().value_or(SimTime{}),
                             "no custom multicast route for group " + d->dest.to_string() + " arriving on port (" +
                                 std::to_string(in_port_.major_port) + ", " + std::to_string(in_port_.minor_port) +
                                 "): the packet is dropped");
        }
        (void)op_pk_destroy(dgram);
        return;
    }
    const ProId me = op_pro_id(self()).value_or(kInvalidProId);
    for (const McastPortInfo& out : e->out_ports) {
        auto copy = op_pk_copy(dgram);
        if (!copy) continue;
        ++replicated_;
        // Unlike PIM-SM this process has a minor port to name, so both halves of the out port
        // travel with the copy. Writing `node_->ptc.minor_port` here instead did nothing at all:
        // the deferred send fills the shared memory later, and it used to write 0 over this
        // value unconditionally (spec 21.3). No model acts on an outgoing minor port while the
        // interface table has no subinterface rows (open item 5), but it now reaches the shared
        // memory with the datagram it belongs to rather than being left in a single-slot memory
        // that nothing resets.
        child_send_dgram(*node_, me, std::move(*copy), out.major_port, out.minor_port);
    }
    (void)op_pk_destroy(dgram);
}

}  // namespace netlab::multicast
