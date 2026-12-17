// `mpls_mgr`, the root MPLS process (spec-mpls.md section 3).
//
// Four states, two of which are pure one-event delays: the two zero-delay self interrupts let IP
// and the IGPs finish their own initialisation, and `wait` is then an absorbing state re-entered
// on every invocation. MPLS is *called* by IP, not interrupted, so `wait`'s exit executive reads
// an argument-memory block rather than a packet off a stream.
#include <algorithm>
#include <format>

#include "netlab/ip/routing_api.hpp"
#include "netlab/mpls/attributes.hpp"
#include "netlab/mpls/log.hpp"
#include "netlab/mpls/processes.hpp"

namespace netlab::mpls {

std::string encode_dynamic_lsps(const std::vector<std::pair<std::string, double>>& lsps);

using namespace netlab::process::kp;

const process::FsmDef& MplsMgr::fsm() const {
    static const process::FsmDef def = [] {
        process::FsmDef d;
        d.model = std::string(model::mpls_mgr);
        d.initial = "init";
        // Spec 18.3 `MPLS Parameters`, plus the seven simulation attributes of 18.2 (which the
        // reference declares in no model file and reads through op_ima_sim_attr_get).
        d.attributes = attr::mgr_attribute_defs();
        d.states = {
            {"init", true, "init", "", "state variables, the notification log and the static LSPs"},
            {"pre_init_wait", false, "pre_init_wait", "", "one zero-delay self interrupt"},
            {"init_wait", false, "init_wait", "init_wait_exit", "start the signalling protocol"},
            {"wait", false, "", "", "the absorbing state: every invocation lands here"},
        };
        d.transitions = {
            {"init", "pre_init_wait", "default", "", "tr_0"},
            {"pre_init_wait", "init_wait", "default", "", "tr_1"},
            {"init_wait", "wait", "default", "", "tr_2"},
            // The two conditions are evaluated in this order, so any interrupt code at or above
            // the IP-observer limit falls through to the forwarding path.
            {"wait", "wait", "FAIL_REC", "LSP_FAIL_REC", "tr_3"},
            {"wait", "wait", "default", "PACKET_PROCESS", "tr_4"},
        };
        d.intrpts.begsim = true;
        d.intrpts.failure = process::FailMode::NetworkWide;
        d.intrpts.recovery = process::FailMode::NetworkWide;
        // Our own state, in our own names and types -- the convention is in
        // sim/docs/model-authoring.md: this field describes what the class actually holds,
        // never a transliteration of the reference's declarations.
        d.state_vars = {"MplsSetup* setup_",
                        "NodeData* nd_",
                        "bool cr_ldp_invoked_, ingress_ler_",
                        "std::size_t static_lsps_parsed_",
                        "std::vector<std::string> config_errors_"};
        d.doc = "The node's MPLS forwarding plane and label information base.";
        return d;
    }();
    return def;
}

void MplsMgr::bind(process::Binder& b) {
    b.exec("init", &MplsMgr::init_enter);
    b.exec("pre_init_wait", &MplsMgr::pre_init_wait_enter);
    b.exec("init_wait", &MplsMgr::init_wait_enter);
    b.exec("init_wait_exit", &MplsMgr::init_wait_exit);
    b.cond("FAIL_REC", &MplsMgr::cond_fail_rec);
    b.exec("LSP_FAIL_REC", &MplsMgr::act_lsp_fail_rec);
    b.exec("PACKET_PROCESS", &MplsMgr::act_packet_process);
}

// ---- ForwardHost -----------------------------------------------------------------------------
SimTime MplsMgr::now() const { return module().now(); }

double MplsMgr::uniform() {
    // The one draw per forwarded packet comes from this process's own stream, so the sequence
    // depends only on how many packets this node forwarded (spec 24.5 item 1).
    return const_cast<MplsMgr*>(this)->rng().uniform01();
}

void MplsMgr::deliver_to_ip(packet::Packet pk, std::int32_t instrm) {
    if (setup_ == nullptr || setup_->ip_module == process::kInvalidObjId) {
        (void)op_pk_destroy(pk);
        return;
    }
    // The reference model self-delivers on the stream the packet came in on, so IP picks it up
    // as an ordinary arrival.
    const std::int32_t strm = instrm >= 0 ? instrm : 0;
    if (!op_pk_deliver(std::move(pk), setup_->ip_module, strm)) {
        // The packet was consumed by the failed call's argument; nothing more to do.
    }
}

void MplsMgr::forward_on_interface(packet::Packet pk, std::int32_t iface, netaddr::Ipv4Address next_hop,
                                   std::int32_t traffic_class) {
    (void)next_hop;
    (void)traffic_class;
    if (setup_ != nullptr) {
        auto it = setup_->iface_out_strm.find(iface);
        if (it != setup_->iface_out_strm.end()) {
            (void)op_pk_send(std::move(pk), it->second);
            return;
        }
    }
    (void)op_pk_destroy(pk);
}

void MplsMgr::discard(packet::Packet pk, std::string_view reason) {
    (void)reason;
    (void)op_pk_destroy(pk);
}

void MplsMgr::stats_in(const Nhlfe& n, std::uint64_t bits) {
    if (nd_ == nullptr) return;
    LspStatHandles* h = nd_->lsp_stats.find(n.lsp_objid);
    if (h == nullptr) return;
    // A rate statistic is the value followed by a zero at the same time, and a stale rate bucket
    // first gets a zero sample so the plotted rate falls to zero between bursts (spec 19.2).
    if (op_stat_valid(h->traffic_in_bits)) (void)op_stat_write(h->traffic_in_bits, static_cast<double>(bits));
    if (op_stat_valid(h->traffic_in_pkts)) (void)op_stat_write(h->traffic_in_pkts, 1.0);
}

void MplsMgr::stats_out(const Nhlfe& n, std::uint64_t bits, SimTime delay) {
    if (nd_ == nullptr) return;
    LspStatHandles* h = nd_->lsp_stats.find(n.lsp_objid);
    if (h == nullptr) return;
    if (op_stat_valid(h->traffic_out_bits)) (void)op_stat_write(h->traffic_out_bits, static_cast<double>(bits));
    if (op_stat_valid(h->traffic_out_pkts)) (void)op_stat_write(h->traffic_out_pkts, 1.0);
    if (op_stat_valid(h->delay)) (void)op_stat_write(h->delay, delay.seconds());
}

// ---- states ----------------------------------------------------------------------------------
void MplsMgr::init_enter() {
    setup_ = setup_of(module().objid());
    if (setup_ == nullptr) return;
    // Spec 18: the attribute interface the four MPLS models publish is read over the setup here,
    // once, before anything in it has been used. An attribute still at its declared default
    // changes nothing, which is what keeps every C++-configured scenario behaving as before.
    attr::apply_attribute_overrides(module().objid(), *setup_);
    nd_ = setup_->data;
    if (nd_ == nullptr) return;
    nd_->module = module().objid();
    nd_->node = module().node();
    if (nd_->node_name.empty()) nd_->node_name = module().network().object(module().node()).name;
    nd_->lsp_signaling_protocol = setup_->lsp_signaling_protocol;
    // One label space per interface, or one global one.
    (void)nd_->spaces.handle_get(0);
    (void)process::oms::oms_pr_process_register(module().node(), module().objid(), self(), "mpls");
    (void)process::oms::oms_pr_attr_set(self(), "protocol", std::string("mpls"));
    // The static LSPs that pass through this node, parsed from the LSP specification.
    (void)parse_static_lsps();
}

void MplsMgr::pre_init_wait_enter() { (void)op_intrpt_schedule_self(module().now(), 0); }

void MplsMgr::init_wait_enter() { (void)op_intrpt_schedule_self(module().now(), 0); }

void MplsMgr::init_wait_exit() {
    if (nd_ == nullptr || setup_ == nullptr) return;

    // 1. Start the dynamic-LSP signalling protocol.
    SignallingChoice choice;
    if (nd_->paths != nullptr) {
        choice = signalling_protocol_invoke(*nd_->paths, setup_->lsp_signaling_protocol, nd_->gateway);
    }
    if (choice.start_rsvp && setup_->rsvp_module != process::kInvalidObjId) {
        (void)op_intrpt_schedule_remote(module().now(), MplsC_Rsvp_TE_Intrpt, setup_->rsvp_module);
    }
    if (choice.start_cr_ldp && setup_->ldp_module != process::kInvalidObjId) {
        (void)op_intrpt_schedule_remote(module().now(), MplsC_LDP_Invoke_Intrpt, setup_->ldp_module);
        cr_ldp_invoked_ = true;
    }

    // 2. Topology-driven LDP is only started when CR-LDP did not already claim the LDP process.
    if (!cr_ldp_invoked_ && nd_->ldp_topo_enabled && setup_->ldp_module != process::kInvalidObjId) {
        (void)op_intrpt_schedule_remote(module().now(), MplsC_LDP_Invoke_Intrpt, setup_->ldp_module);
    }

    // 3. Count the LSP path objects that START at this node; a positive count makes the node an
    //    ingress LER and its traffic-engineering configuration is parsed.
    if (nd_->paths != nullptr && nd_->paths->count_starting_at(nd_->node_name) > 0) {
        ingress_ler_ = true;
        parse_te_lsps();
    }

    // 4. Register with the IP observer for all failure and recovery interrupts.
    ip::RouteApi api = ip::RouteApi::attach(module().node());
    if (api.attached()) api.subscribe_events(module().objid());
}

bool MplsMgr::cond_fail_rec() {
    // `(intrpt_code < IPC_OBSERVER_INTRPT_LIMIT)`, plus the invocation type the argument memory
    // carries, which is what distinguishes the two invocations our port is given.
    const auto* info = static_cast<const InvokeInfo*>(argmem());
    if (info != nullptr) return info->type == InvokeType::MplsC_Invoke_Fail_Rec;
    const process::Interrupt& in = intrpt();
    if (in.type == process::IntrptType::Fail || in.type == process::IntrptType::Recover) return true;
    return in.code < IPC_OBSERVER_INTRPT_LIMIT;
}

void MplsMgr::act_lsp_fail_rec() {
    if (nd_ == nullptr) return;
    const auto* info = static_cast<const InvokeInfo*>(argmem());
    std::int32_t iface = kNoOutgoingInterface;
    // Which of the two this is, is first of all what the interrupt says. The invocation's
    // argument memory and the IP observer's own event only refine it when one is actually there:
    // deriving it from the observer alone made a Recover interrupt look like a failure on every
    // node with no ip module attached, which re-failed the LSP, left it down for the rest of the
    // run and never wrote the recovery-time sample.
    bool recovery = intrpt().type == process::IntrptType::Recover;
    if (info != nullptr) recovery = info->recovery;
    ip::RouteApi api = ip::RouteApi::attach(module().node());
    if (api.attached()) {
        const ip::FailRecEvent& ev = api.last_event();
        iface = ev.iface_index;
        recovery = ev.code == ip::kCodeLinkRecover || ev.code == ip::kCodeNodeRecover;
    }
    // Every LSP whose recorded downstream hop is the failed object loses (or regains) its
    // mappings: lsp_status goes false and the weight of every FTN entry becomes -2, so the
    // weighted selector stops choosing it and falls to the backup (spec 22.4).
    const std::int32_t status = recovery ? MPLSC_LSP_RECOVERY : MPLSC_LSP_FAILURE;
    std::vector<std::string> affected;
    for (auto& [index, ls] : nd_->spaces.spaces()) {
        (void)index;
        for (const Nhlfe& n : ls.nhlfes()) {
            if (n.lsp_name.empty() || !n.in_use) continue;
            if (iface != kNoOutgoingInterface && n.outgoing_interface != iface) continue;
            affected.push_back(n.lsp_name);
        }
    }
    // One reset per LSP, not one per NHLFE: an LSP with k NHLFEs on this node used to be reset k
    // times, and each reset rescanned every table. The sort keeps the order deterministic.
    std::sort(affected.begin(), affected.end());
    affected.erase(std::unique(affected.begin(), affected.end()), affected.end());
    for (const std::string& name : affected) {
        lsp_mappings_reset(nd_->spaces, name, status);
        if (nd_->paths == nullptr) continue;
        const PathObject* p = nd_->paths->by_name(name);
        if (p == nullptr) continue;
        // This node's own view of the LSP. The path object itself is configuration shared by
        // every node of the scenario, so nothing learned during the run is written into it
        // (see `LspRuntime`).
        LspRuntime& rt = nd_->lsp_rt(p->objid);
        if (!recovery) {
            rt.fail_time = module().now();
            rt.failed = true;
            rt.lsp_active = false;
            continue;
        }
        rt.lsp_active = true;
        LspStatHandles* h = nd_->lsp_stats.find(p->objid);
        if (h != nullptr && op_stat_valid(h->recovery_time) && rt.failed) {
            (void)op_stat_write(h->recovery_time, (module().now() - rt.fail_time).seconds());
        }
        rt.failed = false;
    }
}

void MplsMgr::act_packet_process() {
    if (nd_ == nullptr) return;
    auto* info = static_cast<InvokeInfo*>(argmem());
    if (info == nullptr || info->type != InvokeType::MplsC_Invoke_Packet_Arrival) return;
    PacketArrival* a = info->arrival;
    if (a == nullptr || a->pkt == nullptr || !a->pkt->valid()) return;
    a->result = packet_process(*nd_, *this, std::move(*a->pkt), a->inv, a->dg);
}

// ---- 6.2 static LSP parsing -------------------------------------------------------------------
bool MplsMgr::parse_static_lsps() {
    if (nd_ == nullptr || nd_->paths == nullptr) return false;
    const std::vector<process::ObjId> ids = nd_->paths->associated_with(nd_->node_name);
    if (ids.empty()) return false;
    bool found_any = false;
    for (process::ObjId id : ids) {
        PathObject* path = nd_->paths->by_objid(id);
        if (path == nullptr) continue;
        // Only static E-LSPs and L-LSPs are parsed here.
        if (path->attrs.lsp_type != MplsC_Lsp_Type_Elsp && path->attrs.lsp_type != MplsC_Lsp_Type_Llsp) continue;
        found_any = true;
        bool name_found = false;
        const std::size_t n = path->hops.size();
        for (std::size_t j = 0; j < n; ++j) {
            const StaticHopInfo& hop = path->hops[j];
            if (hop.node_name != nd_->node_name) continue;
            name_found = true;
            // The directionality variable is initialised to One_Directional and never assigned,
            // so only the unidirectional walk exists (spec 6.2, 23 item 38).
            NodeType role = NodeType::MplsC_Node_Type_Transit;
            if (j == 0) {
                role = NodeType::MplsC_Node_Type_Ingress;
            } else if (j == n - 1) {
                role = NodeType::MplsC_Node_Type_Egress;
            }

            LabelSpace& ls = nd_->spaces.handle_get(hop.intf_in >= 0 ? hop.intf_in : 0);
            Nhlfe nhlfe;
            nhlfe.outgoing_label = hop.label_out;
            nhlfe.outgoing_interface = hop.intf_out;
            nhlfe.lsp_name = path->lsp_name;
            nhlfe.lsp_objid = path->objid;
            nhlfe.lsp_type = path->attrs.lsp_type;
            nhlfe.lsp_dest_address = path->attrs.dest_address;
            nhlfe.bw = path->attrs.constraints.bandwidth;
            if (j + 1 < n) nhlfe.next_hop_address = path->hops[j + 1].hop_ip_address;
            switch (role) {
                case NodeType::MplsC_Node_Type_Ingress:
                    nhlfe.label_operation = hop.label_out == MPLSC_NULL_LABEL
                                                ? LabelOperation::Label_Operation_Pop
                                                : LabelOperation::Label_Operation_Push;
                    break;
                case NodeType::MplsC_Node_Type_Egress:
                    nhlfe.label_operation = LabelOperation::Label_Operation_Pop;
                    break;
                case NodeType::MplsC_Node_Type_Transit:
                    nhlfe.label_operation = hop.label_out == MPLSC_NULL_LABEL
                                                ? LabelOperation::Label_Operation_Pop
                                                : LabelOperation::Label_Operation_Swap;
                    break;
            }
            const std::int32_t index = ls.nhlfe_add(nhlfe);
            register_lsp_statistics(path->objid);
            NhlfeInfo binding;
            binding.nhlfe_index = index;
            binding.weight = path->attrs.weight;
            binding.original_weight = path->attrs.weight;
            binding.lsp_name = path->lsp_name;
            binding.lsp_objid = path->objid;

            if (role == NodeType::MplsC_Node_Type_Ingress) {
                // Only the head end marks the LSP active, and it marks it in its own runtime
                // record: the path object is shared by every node of the scenario.
                nd_->lsp_rt(path->objid).lsp_active = true;
                // The FTN entries come from the LSP's traffic mapping.
                ftn_build(nd_->spaces, path->binding, index, path->attrs.weight, path->objid, path->lsp_name);
                nd_->registered_lsps.create(path->lsp_name, path->binding);
            } else {
                // A transit or egress hop builds the ILM entry for its incoming label. The
                // penultimate hop binds no FEC, because the packet leaves the domain there.
                const bool php = hop.label_out == MPLSC_NULL_LABEL;
                std::vector<std::string> fecs;
                if (!php) {
                    for (const FecInfo& f : path->binding.bound_fecs) fecs.push_back(f.fec_name);
                }
                ls.bind_nhlfe_to_label(hop.label_in, binding, fecs);
            }
            // The hop's incoming label is configuration and is already in the hop list; this
            // node only notes, in its own runtime record, that the label is now installed. The
            // hop list itself is shared by every node of the scenario and stays read-only.
            nd_->lsp_rt(path->objid).recorded_in_label = hop.label_in;
        }
        if (!name_found) {
            // A node that appears in an LSP's hop list but cannot find its own name ends the
            // simulation in the reference model; ours raises a configuration error.
            const std::string msg =
                std::format("node {} is in the hop list of LSP {} but cannot find itself; check the static "
                            "MPLS configuration",
                            nd_->node_name, path->lsp_name);
            config_errors_.push_back(msg);
            (void)op_sim_error(process::SimErrorKind::Recover, msg);
            continue;
        }
        ++static_lsps_parsed_;
    }
    return found_any;
}

void MplsMgr::parse_te_lsps() {
    if (nd_ == nullptr || nd_->paths == nullptr || setup_ == nullptr) return;
    std::vector<std::pair<std::string, double>> dynamic;
    for (PathObject& p : nd_->paths->all()) {
        if (!p.starts_at(nd_->node_name)) continue;
        if (!MPLS_IS_DYNAMIC_LSP(p.attrs.lsp_type)) continue;
        nd_->registered_lsps.create(p.lsp_name, p.binding);
        p.state.bindings = {p.binding};
        p.state.weights = {p.attrs.weight};
        dynamic.emplace_back(p.lsp_name, p.attrs.weight);
    }
    if (dynamic.empty()) return;
    // Hand the list to the signalling protocol with the ingress-LER notification.
    const process::ObjId target = setup_->lsp_signaling_protocol == MPLSC_LSP_SIGNALING_PROTOCOL_RSVP
                                      ? setup_->rsvp_module
                                      : setup_->ldp_module;
    if (target == process::kInvalidObjId) return;
    auto ici = op_ici_create("mpls_dyn_lsps");
    if (ici) {
        (void)op_ici_attr_set_str(*ici, "dynamic_lsps", encode_dynamic_lsps(dynamic));
        (void)op_ici_install(*ici);
    }
    (void)op_intrpt_schedule_remote(module().now(), MplsC_Ingress_Ler_Intrpt, target);
    (void)op_ici_install(std::nullopt);
}

void MplsMgr::register_lsp_statistics(process::ObjId lsp_objid) {
    if (nd_ == nullptr) return;
    // The six handles are registered together under the single guard that the LSP has a path
    // object behind it, i.e. that its objid names a real topology object (spec 19.1).
    const process::ObjId module_id = module().objid();
    (void)module_id;
    nd_->lsp_stats.ensure(lsp_objid, LspStatTable::kp_object_registrar());
}

}  // namespace netlab::mpls
