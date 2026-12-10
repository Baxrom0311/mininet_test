#pragma once
// A small scenario builder for the eight process models: one node carries an `mpls` module, an
// `ldp` module and an `rsvp` module, and a link connects two nodes' matching modules so that an
// LDP or RSVP send on the interface's stream reaches the peer's module.
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "netlab/mpls/processes.hpp"
#include "netlab/process/module.hpp"

namespace netlab::mpls::testing {

inline SimTime sec(double s) { return SimTime::from_seconds(s); }

struct Router {
    std::string name;
    process::ObjId node = process::kInvalidObjId;
    process::ObjId mpls = process::kInvalidObjId;
    process::ObjId ldp = process::kInvalidObjId;
    process::ObjId rsvp = process::kInvalidObjId;
    std::unique_ptr<NodeData> data;
    MplsSetup setup;
};

class Scenario {
public:
    explicit Scenario(process::NetworkConfig cfg = {}) : net_(cfg) {
        clear_mpls_setups();
        register_models(net_.models());
        register_all_formats(net_.formats());
    }
    ~Scenario() { clear_mpls_setups(); }

    process::Network& net() { return net_; }
    PathList& paths() { return paths_; }

    Router& add_router(const std::string& name, kernel::PartitionId part = 0, bool with_rsvp = true) {
        auto r = std::make_unique<Router>();
        r->name = name;
        r->node = *net_.add_node(name, part);
        r->data = std::make_unique<NodeData>();
        r->data->node_name = name;
        r->data->gateway = true;
        r->data->paths = &paths_;
        r->data->spaces.set_global(true);
        (void)r->data->spaces.handle_get(0);

        process::ModuleAttrs a;
        a.process_model = std::string(model::mpls_mgr);
        r->mpls = *net_.add_module(r->node, "mpls", process::ModuleKind::Processor, a);
        a.process_model = std::string(model::mpls_ldp_mgr);
        r->ldp = *net_.add_module(r->node, "ldp", process::ModuleKind::Processor, a);
        if (with_rsvp) {
            a.process_model = std::string(model::rsvp);
            r->rsvp = *net_.add_module(r->node, "rsvp", process::ModuleKind::Processor, a);
        }
        routers_.push_back(std::move(r));
        return *routers_.back();
    }

    Router& router(const std::string& name) {
        for (auto& r : routers_) {
            if (r->name == name) return *r;
        }
        throw std::runtime_error("no such router");
    }

    // A duplex link: `a`'s interface `ia` faces `b`'s interface `ib`. The stream indices are the
    // interface indices on both sides, which is the module's wiring convention.
    void connect(const std::string& a, std::int32_t ia, const std::string& b, std::int32_t ib,
                 SimTime delay = SimTime::from_ms(1)) {
        Router& ra = router(a);
        Router& rb = router(b);
        const std::string link_name = a + "<->" + b;
        process::StreamAttrs sa;
        sa.delay = delay;
        sa.src_index = ia;
        sa.dest_index = ib;
        (void)net_.add_stream(ra.ldp, rb.ldp, sa);
        if (ra.rsvp != process::kInvalidObjId && rb.rsvp != process::kInvalidObjId) {
            (void)net_.add_stream(ra.rsvp, rb.rsvp, sa);
        }
        process::StreamAttrs sb;
        sb.delay = delay;
        sb.src_index = ib;
        sb.dest_index = ia;
        (void)net_.add_stream(rb.ldp, ra.ldp, sb);
        if (ra.rsvp != process::kInvalidObjId && rb.rsvp != process::kInvalidObjId) {
            (void)net_.add_stream(rb.rsvp, ra.rsvp, sb);
        }

        LdpLink la;
        la.iface = ia;
        la.out_strm = ia;
        la.in_strm = ia;
        la.link_name = link_name;
        la.peer_name = b;
        la.local_addr = addr_of(a, ia);
        la.peer_addr = addr_of(b, ib);
        ra.setup.ldp_links.push_back(la);
        ra.data->ifaces[ia].status = true;
        ra.data->ifaces[ia].ldp_status = true;

        LdpLink lb;
        lb.iface = ib;
        lb.out_strm = ib;
        lb.in_strm = ib;
        lb.link_name = link_name;
        lb.peer_name = a;
        lb.local_addr = addr_of(b, ib);
        lb.peer_addr = addr_of(a, ia);
        rb.setup.ldp_links.push_back(lb);
        rb.data->ifaces[ib].status = true;
        rb.data->ifaces[ib].ldp_status = true;
    }

    // An LSP path object with a real topology object id, so its statistics can be registered.
    process::ObjId add_lsp(PathObject p) {
        auto obj = net_.add_compound(routers_.front()->node, "LSP " + p.lsp_name);
        if (obj) p.objid = *obj;
        return paths_.add(std::move(p));
    }

    // Publishes every router's setup. Call after the last connect() and before the run.
    void publish() {
        for (auto& r : routers_) {
            r->setup.data = r->data.get();
            r->setup.mpls_module = r->mpls;
            r->setup.ldp_module = r->ldp;
            r->setup.rsvp_module = r->rsvp;
            r->setup.mpls_status = true;
            for (const LdpLink& l : r->setup.ldp_links) r->setup.iface_out_strm[l.iface] = l.out_strm;
            set_mpls_setup(r->mpls, r->setup);
            set_mpls_setup(r->ldp, r->setup);
            if (r->rsvp != process::kInvalidObjId) set_mpls_setup(r->rsvp, r->setup);
        }
    }

    // Convenience: every router gets the same simulation attributes.
    template <class F>
    void configure(F&& f) {
        for (auto& r : routers_) f(*r);
    }

    static netaddr::Ipv4Address addr_of(const std::string& node, std::int32_t iface) {
        const auto last = static_cast<std::uint8_t>(node.empty() ? 1 : node.back());
        return netaddr::Ipv4Address{10, static_cast<std::uint8_t>(iface + 1), 0, last};
    }

    // The live root process of a module, so a test can read the state a process owns.
    template <class T>
    T* process_of(process::ObjId module) {
        process::ProcessorModule* m = net_.module(module);
        if (m == nullptr) return nullptr;
        return dynamic_cast<T*>(m->process(m->root()));
    }
    LdpShared* ldp_of(const std::string& name) {
        MplsLdpMgr* m = process_of<MplsLdpMgr>(router(name).ldp);
        return m == nullptr ? nullptr : &m->shared();
    }
    Rsvp* rsvp_of(const std::string& name) { return process_of<Rsvp>(router(name).rsvp); }
    MplsMgr* mgr_of(const std::string& name) { return process_of<MplsMgr>(router(name).mpls); }

    process::KpStatus run(SimTime end, bool final = true) { return net_.run_until(end, final); }

private:
    process::Network net_;
    PathList paths_;
    std::vector<std::unique_ptr<Router>> routers_;
};

}  // namespace netlab::mpls::testing
