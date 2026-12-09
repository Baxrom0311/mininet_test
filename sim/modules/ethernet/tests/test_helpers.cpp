#include "test_helpers.hpp"

#include <utility>

namespace netlab::ethernet::testing {

using namespace process::kp;
using process::IntrptType;

const FsmDef& TestLlc::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = "eth_test_llc";
        d.initial = "init";
        d.states = {{"init", true, "init", "", "read the injector attributes"},
                    {"idle", false, "", "handle", "inject on a remote interrupt, record receptions"}};
        d.transitions = {{"init", "idle", "default", "", "tr_0"}, {"idle", "idle", "", "", "tr_1"}};
        d.attributes = {
            {"packet size", process::AttrValue{std::int64_t{1024}}, "bits", "size of an injected packet", {}},
            {"dest addr", process::AttrValue{std::int64_t{kBroadcastAddr}}, "", "destination address", {}},
            {"protocol type", process::AttrValue{std::int64_t{kProtoIp}}, "", "Ethertype", {}},
            {"vlan id", process::AttrValue{std::int64_t{0}}, "", "0 = untagged", {}},
        };
        d.intrpts.begsim = true;
        d.subqueue_count = 1;
        d.doc = "Test higher layer: injects frames and records what the MAC delivers.";
        return d;
    }();
    return def;
}

void TestLlc::bind(Binder& b) {
    b.exec("init", &TestLlc::init_enter);
    b.exec("handle", &TestLlc::idle_exit);
}

void TestLlc::init_enter() {
    self_ = op_id_self().value_or(process::kInvalidObjId);
    std::int64_t v = 1024;
    if (auto r = op_ima_obj_attr_get(self_, "packet size", v); r) size_bits_ = static_cast<std::uint64_t>(v);
    (void)op_ima_obj_attr_get(self_, "dest addr", dest_);
    (void)op_ima_obj_attr_get(self_, "protocol type", proto_);
    (void)op_ima_obj_attr_get(self_, "vlan id", vlan_);
    if (auto ici = create_ici(fmt_name::kMacRequest)) req_ = std::move(*ici);
}

void TestLlc::idle_exit() {
    const process::Interrupt& in = intrpt();
    if (in.type == IntrptType::Stream) {
        auto pk = op_pk_get(in.strm);
        if (!pk) return;
        Rx r;
        r.time = op_sim_time().value_or(SimTime{});
        r.bits = pk->size_bits();
        if (in.ici) {
            r.src = op_ici_attr_get_int64(*in.ici, "src_addr").value_or(0);
            r.dst = op_ici_attr_get_int64(*in.ici, "dest_addr").value_or(0);
            r.type = static_cast<int>(op_ici_attr_get_int64(*in.ici, "protocol_type").value_or(0));
            r.vlan = static_cast<int>(op_ici_attr_get_int64(*in.ici, "vlan_id").value_or(0));
        }
        rx_.push_back(r);
        (void)op_pk_destroy(*pk);
        return;
    }
    if (in.type == IntrptType::Remote) {
        // The latest attribute values are used, so a test may reconfigure between injections.
        std::int64_t v = static_cast<std::int64_t>(size_bits_);
        if (auto r = op_ima_obj_attr_get(self_, "packet size", v); r) size_bits_ = static_cast<std::uint64_t>(v);
        (void)op_ima_obj_attr_get(self_, "dest addr", dest_);
        (void)op_ima_obj_attr_get(self_, "protocol type", proto_);
        (void)op_ima_obj_attr_get(self_, "vlan id", vlan_);
        const int count = in.code > 0 ? in.code : 1;
        for (int i = 0; i < count; ++i) {
            auto pk = op_pk_create(size_bits_);
            if (!pk) return;
            if (req_) {
                (void)op_ici_attr_set_int64(*req_, "dest_addr", dest_);
                (void)op_ici_attr_set_int64(*req_, "protocol_type", proto_);
                (void)op_ici_attr_set_int64(*req_, "vlan_id", vlan_);
                (void)op_ici_install(*req_);
            }
            ++sent_;
            (void)op_pk_send(std::move(*pk), strm_to_mac_);
            (void)op_ici_install(std::nullopt);
        }
    }
}

void register_test_models(process::Network& net) { (void)net.models().add<TestLlc>("eth_test_llc"); }

Scenario::Scenario(std::uint64_t seed, std::uint32_t partitions, std::uint32_t threads) {
    cfg.seed = seed;
    cfg.partitions = partitions;
    cfg.threads = threads;
    net = std::make_unique<process::Network>(cfg);
    shared = std::make_unique<EthShared>();
    build = std::make_unique<EthBuilder>(*net, *shared);
    register_test_models(*net);
    // `ip_mac_req`-style ICIs carry `vlan_id`; the test injector uses the mac_request format and
    // needs that attribute too, so it is added to the format once here.
}

StationNode add_test_station(Scenario& s, const std::string& name, bool full_duplex, std::int64_t address,
                             kernel::PartitionId partition, bool promiscuous) {
    StationOptions opt;
    opt.full_duplex = full_duplex;
    opt.address = address;
    opt.promiscuous = promiscuous;
    opt.with_traffic_stack = false;
    opt.higher_model = "eth_test_llc";
    return s.build->add_station(name, opt, partition);
}

CoaxStation add_test_coax_station(Scenario& s, const std::string& name, const BusNode& bus, int tap,
                                  std::int64_t address) {
    StationOptions opt;
    opt.address = address;
    opt.with_traffic_stack = false;
    opt.higher_model = "eth_test_llc";
    return s.build->add_coax_station(name, bus, tap, opt);
}

void set_injector(process::Network& net, ObjId llc, std::uint64_t size_bits, std::int64_t dest, std::int64_t proto,
                  std::int64_t vlan) {
    net.set_attr(llc, "packet size", process::AttrValue{static_cast<std::int64_t>(size_bits)});
    net.set_attr(llc, "dest addr", process::AttrValue{dest});
    net.set_attr(llc, "protocol type", process::AttrValue{proto});
    net.set_attr(llc, "vlan id", process::AttrValue{vlan});
}

void inject(process::Network& net, ObjId llc, SimTime at, int count) {
    (void)net.post_remote(llc, at, count);
}

TestLlc* llc_of(process::Network& net, ObjId module) { return proc_of<TestLlc>(net, module); }
EthernetMac* mac_of(process::Network& net, ObjId module) { return proc_of<EthernetMac>(net, module); }

std::vector<process::Sample> stat(process::Network& net, ObjId module, std::string_view name) {
    const auto* s = net.local_stat(module, name);
    if (s == nullptr) return {};
    return *s;
}

std::vector<process::Sample> stat_at(process::Network& net, ObjId module, std::string_view name, int index) {
    const auto* s = net.local_stat(module, name, index);
    if (s == nullptr) return {};
    return *s;
}

double stat_sum(process::Network& net, ObjId module, std::string_view name) {
    double sum = 0;
    for (const auto& sm : stat(net, module, name)) sum += sm.value;
    return sum;
}

std::size_t stat_count(process::Network& net, ObjId module, std::string_view name, double value) {
    std::size_t n = 0;
    for (const auto& sm : stat(net, module, name))
        if (sm.value == value) ++n;
    return n;
}

}  // namespace netlab::ethernet::testing
