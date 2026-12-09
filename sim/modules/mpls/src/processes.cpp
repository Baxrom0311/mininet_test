// The setup registries, the ICI/packet formats and the model registration shared by the eight
// process models.
#include "netlab/mpls/processes.hpp"

#include <map>
#include <mutex>

#include "netlab/mpls/codec.hpp"

namespace netlab::mpls {

namespace {

// The configuration a module's processes pick up when they start. Written before the run and
// read-only while it runs, so nothing about it can vary with the thread or partition count.
std::map<process::ObjId, MplsSetup>& setups() {
    static std::map<process::ObjId, MplsSetup> m;
    return m;
}
std::map<process::ObjId, MplsConfigData>& configs() {
    static std::map<process::ObjId, MplsConfigData> m;
    return m;
}
std::map<process::ObjId, LdpShared*>& ldp_shared_registry() {
    static std::map<process::ObjId, LdpShared*> m;
    return m;
}

}  // namespace

void set_mpls_setup(process::ObjId module, MplsSetup setup) { setups()[module] = std::move(setup); }
void clear_mpls_setups() {
    setups().clear();
    configs().clear();
    ldp_shared_registry().clear();
}
MplsSetup* setup_of(process::ObjId module) {
    auto it = setups().find(module);
    return it == setups().end() ? nullptr : &it->second;
}

void set_mpls_config(process::ObjId module, MplsConfigData data) { configs()[module] = std::move(data); }
MplsConfigData* mpls_config_of(process::ObjId module) {
    auto it = configs().find(module);
    return it == configs().end() ? nullptr : &it->second;
}

LdpShared* ldp_shared_of(process::ObjId module) {
    auto it = ldp_shared_registry().find(module);
    return it == ldp_shared_registry().end() ? nullptr : it->second;
}

void ldp_shared_publish(process::ObjId module, LdpShared* s) { ldp_shared_registry()[module] = s; }
void ldp_shared_withdraw(process::ObjId module) { ldp_shared_registry().erase(module); }

std::uint64_t LdpShared::sent_count(LdpMessageType t) const {
    auto it = sent.find(static_cast<std::int32_t>(t));
    return it == sent.end() ? 0 : it->second;
}

std::uint64_t LdpShared::received_count(LdpMessageType t) const {
    auto it = received.find(static_cast<std::int32_t>(t));
    return it == received.end() ? 0 : it->second;
}

const LdpLink* LdpShared::link_of_iface(std::int32_t iface) const {
    if (setup == nullptr) return nullptr;
    for (const LdpLink& l : setup->ldp_links) {
        if (l.iface == iface) return &l;
    }
    return nullptr;
}

const LdpLink* LdpShared::link_of_instrm(std::int32_t instrm) const {
    if (setup == nullptr) return nullptr;
    for (const LdpLink& l : setup->ldp_links) {
        if (l.in_strm == instrm) return &l;
    }
    return nullptr;
}

const LdpLink* LdpShared::link_of_peer(std::string_view peer) const {
    if (setup == nullptr) return nullptr;
    for (const LdpLink& l : setup->ldp_links) {
        if (l.peer_name == peer) return &l;
    }
    return nullptr;
}

// ---- the dynamic-LSP ICI (spec 14.5) ---------------------------------------------------------
std::string encode_dynamic_lsps(const std::vector<std::pair<std::string, double>>& lsps) {
    codec::Writer w;
    w.put_int("count", static_cast<std::int64_t>(lsps.size()));
    for (std::size_t i = 0; i < lsps.size(); ++i) {
        w.open("lsp", i);
        w.put("name", lsps[i].first);
        w.put_dbl("weight", lsps[i].second);
        w.close();
    }
    return w.str();
}

std::vector<std::pair<std::string, double>> decode_dynamic_lsps(std::string_view encoded) {
    const codec::Reader r(encoded);
    std::vector<std::pair<std::string, double>> out;
    const auto n = static_cast<std::size_t>(r.get_int("count"));
    for (std::size_t i = 0; i < n; ++i) {
        out.emplace_back(r.get(codec::Reader::element("lsp", i, "name")).value_or(""),
                         r.get_dbl(codec::Reader::element("lsp", i, "weight")));
    }
    return out;
}

void register_all_formats(packet::FormatRegistry& reg) {
    register_formats(reg);        // ldp_pdu
    rsvp::register_formats(reg);  // rsvp
    packet::FormatDef ici;
    ici.name = "mpls_dyn_lsps";
    ici.fields = {packet::FieldDef::string("dynamic_lsps")};
    (void)reg.add(ici);
}

void register_models(process::ProcessModelRegistry& reg) {
    (void)reg.add<MplsMgr>(std::string(model::mpls_mgr));
    (void)reg.add<MplsLdpMgr>(std::string(model::mpls_ldp_mgr));
    (void)reg.add<MplsDiscoveryMgr>(std::string(model::mpls_discovery_mgr));
    (void)reg.add<MplsSessionMgr>(std::string(model::mpls_session_mgr));
    (void)reg.add<MplsLspMgr>(std::string(model::mpls_lsp_mgr));
    (void)reg.add<MplsLdpTopo>(std::string(model::mpls_ldp_topo));
    (void)reg.add<Rsvp>(std::string(model::rsvp));
    (void)reg.add<MplsConfig>(std::string(model::mpls_config));
}

// ---- mpls_config -----------------------------------------------------------------------------
const process::FsmDef& MplsConfig::fsm() const {
    static const process::FsmDef def = [] {
        process::FsmDef d;
        d.model = std::string(model::mpls_config);
        d.initial = "init";
        d.states = {{"init", false, "init", "", "hold the network-wide MPLS configuration"}};
        d.transitions = {};
        d.intrpts.begsim = true;
        d.doc = "The MPLS_Config utility node's single processor module.";
        return d;
    }();
    return def;
}

void MplsConfig::bind(process::Binder& b) { b.exec("init", &MplsConfig::init_enter); }

void MplsConfig::init_enter() {
    data_ = mpls_config_of(module().objid());
    // Publish the configuration so every node's MPLS process can find it, as the utility node's
    // promoted attributes do.
    (void)process::oms::oms_pr_process_register(module().node(), module().objid(), self(), "mpls_config");
    if (data_ != nullptr) {
        (void)process::oms::oms_pr_attr_set(self(), "protocol", std::string("mpls_config"));
        (void)process::oms::oms_pr_attr_set(self(), "FEC Specifications",
                                            static_cast<std::int64_t>(data_->fec_specifications.size()));
        (void)process::oms::oms_pr_attr_set(self(), "Traffic Trunk Definitions",
                                            static_cast<std::int64_t>(data_->traffic_trunk_profiles.size()));
        (void)process::oms::oms_pr_attr_set(self(), "LSP Specification File", data_->lsp_specification_file);
    }
}

}  // namespace netlab::mpls
