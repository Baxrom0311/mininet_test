#pragma once
// Test scaffolding: a small "workstation" network of application + tpal modules, joined by
// Direct Delivery streams between the `tpal` modules, plus the configuration objects.
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "netlab/apps/clsvr.hpp"
#include "netlab/apps/config.hpp"
#include "netlab/apps/register.hpp"
#include "netlab/apps/tpal.hpp"
#include "netlab/process/kp.hpp"
#include "netlab/process/module.hpp"

namespace netlab::apps::testing {

struct Station {
    ObjId node = kInvalidObjId;
    ObjId app = kInvalidObjId;
    ObjId tpal = kInvalidObjId;
    std::string name;
};

class Scenario {
public:
    explicit Scenario(std::uint64_t seed = 1, std::uint32_t partitions = 1, std::uint32_t threads = 1)
        : env_(std::make_shared<AppsEnv>()),
          net_(process::NetworkConfig{.seed = seed, .partitions = partitions, .threads = threads}) {
        register_models(net_, env_);
    }

    process::Network& net() { return net_; }
    AppsEnv& env() { return *env_; }
    const EnvPtr& env_ptr() const { return env_; }

    // A station with an `application` module (process model `app_model`) and a `tpal` module.
    Station add_station(std::string name, const char* app_model, std::uint32_t partition = 0) {
        Station s;
        s.name = name;
        s.node = *net_.add_node(std::move(name), partition);
        process::ModuleAttrs a;
        a.process_model = app_model;
        s.app = *net_.add_module(s.node, "application", process::ModuleKind::Processor, a);
        process::ModuleAttrs t;
        t.process_model = "tpal_v3";
        s.tpal = *net_.add_module(s.node, "tpal", process::ModuleKind::Processor, t);
        (void)net_.add_stream(s.app, s.tpal, process::StreamAttrs{.src_index = 0, .dest_index = 0});
        (void)net_.add_stream(s.tpal, s.app, process::StreamAttrs{.src_index = 0, .dest_index = 0});
        stations_.push_back(s);
        return s;
    }

    // Direct Delivery path between two stations (both directions). The delay is the modelled
    // network latency and the kernel lookahead when the nodes are in different partitions.
    void link(const Station& a, const Station& b, SimTime delay = SimTime::from_ms(1)) {
        const int ai = next_peer_index(a.tpal);
        const int bi = next_peer_index(b.tpal);
        (void)net_.add_stream(a.tpal, b.tpal, process::StreamAttrs{.src_index = ai, .dest_index = bi, .delay = delay});
        (void)net_.add_stream(b.tpal, a.tpal, process::StreamAttrs{.src_index = bi, .dest_index = ai, .delay = delay});
    }

    const std::vector<Station>& stations() const { return stations_; }

private:
    int next_peer_index(ObjId tpal_module) {
        // stream 0 of a tpal module is the application; peers start at 1
        int& n = peer_count_[tpal_module];
        if (n == 0) n = 1;
        return n++;
    }

    EnvPtr env_;
    process::Network net_;
    std::vector<Station> stations_;
    std::map<ObjId, int> peer_count_;
};

// ---- a complete client/server scenario --------------------------------------------------------

struct Options {
    std::vector<AppDefinition> apps;
    std::vector<ProfileDef> profiles;
    std::vector<std::string> client_profiles;
    std::vector<ServiceRow> services{ServiceRow{"All Services"}};
    std::uint64_t seed = 1;
    std::uint32_t partitions = 1;
    std::uint32_t threads = 1;
    SimTime link_delay = SimTime::from_ms(1);
    double traffic_scaling = 1.0;
    double sim_duration = 1000;
    bool destination_preferences = true;  // map each symbolic server name to the server node
    std::string transport = "ddp";
    double segment_bits = static_cast<double>(kSegmentSizeDefault);
    std::string server_name = "server";
    std::string client_name = "client";
    // Selection Weight of each server station; one station per entry (default: one server).
    std::vector<double> server_weights{kSelectionWeightDefault};
    // Partition placement. By default the servers sit in partition 0 and the client in
    // partition 1 whenever there is more than one; a test that wants the reverse placement -
    // the one where the client's first session opens in the same window as the server's
    // initialisation - sets these explicitly. Both are taken modulo the partition count.
    std::optional<std::uint32_t> client_partition;
    std::optional<std::uint32_t> server_partition;
};

// One client workstation and one server, the configuration objects, Direct Delivery between the
// two `tpal` modules.
class AppScenario {
public:
    explicit AppScenario(const Options& o) : opt_(o), sc_(o.seed, o.partitions, o.threads) {
        process::Network& net = sc_.net();
        net.set_sim_attr("duration", process::AttrValue{o.sim_duration});
        net.set_sim_attr("Traffic Scaling Factor", process::AttrValue{o.traffic_scaling});
        sc_.env().set_sim_duration(o.sim_duration);

        appcfg_ = add_application_config(net);
        profcfg_ = add_profile_config(net);
        write_application_definitions(net, appcfg_, o.apps);
        write_voice_tables(net, appcfg_, all_encoder_schemes(), all_conversation_environments(),
                           default_advantage_factors());
        write_profiles(net, profcfg_, o.profiles);

        const std::uint32_t parts = o.partitions > 0 ? o.partitions : 1u;
        const std::uint32_t server_part = o.server_partition.value_or(0u) % parts;
        const std::uint32_t client_part = o.client_partition.value_or(parts > 1 ? 1u : 0u) % parts;
        for (std::size_t i = 0; i < o.server_weights.size(); ++i)
            servers.push_back(sc_.add_station(i == 0 ? o.server_name : o.server_name + std::to_string(i + 1),
                                              "gna_clsvr_mgr", server_part));
        server = servers.front();
        client = sc_.add_station(o.client_name, "gna_clsvr_mgr", client_part);
        for (const Station& s : servers) sc_.link(s, client, o.link_delay);

        for (std::size_t i = 0; i < servers.size(); ++i) {
            std::vector<ServiceRow> rows = o.services;
            for (ServiceRow& r : rows) r.selection_weight = o.server_weights[i];
            write_supported_services(net, servers[i].app, rows);
            write_transport_protocol(net, servers[i].app, std::nullopt, o.transport);
            net.set_attr(servers[i].app, "Segment Size", process::AttrValue{o.segment_bits});
        }
        write_supported_profiles(net, client.app, o.client_profiles);
        write_transport_protocol(net, client.app, std::nullopt, o.transport);
        net.set_attr(client.app, "Segment Size", process::AttrValue{o.segment_bits});
        if (o.destination_preferences)
            for (const AppDefinition& d : o.apps)
                if (!d.symbolic_server.empty())
                    write_destination_preference(net, client.app, d.symbolic_server, d.name,
                                                 {{o.server_name, 1.0}});
    }

    // Must be called after the last configuration attribute was written and before the run
    // (see load_configuration): `run()` does it, so a test only calls it when it inspects the
    // registries before running.
    void configure() {
        if (!sc_.env().configured()) load_configuration(sc_.net(), sc_.env());
    }

    process::Network& net() { return sc_.net(); }
    AppsEnv& env() { return sc_.env(); }
    void run(double seconds) {
        configure();
        (void)sc_.net().run_until(SimTime::from_seconds(seconds));
    }
    std::vector<process::Sample> stat(ObjId mod, std::string_view name, int dim = process::kStatIndexNone) {
        if (const auto* v = sc_.net().local_stat(mod, name, dim)) return *v;
        return {};
    }
    std::vector<process::Sample> global(std::string_view name) { return sc_.net().global_stat(name); }
    // The TPAL root process of a station (tests inspect its live session list).
    tpal::TpalRoot* tpal_root(const Station& st) {
        process::ProcessorModule* m = sc_.net().module(st.tpal);
        return m ? dynamic_cast<tpal::TpalRoot*>(m->process(m->root())) : nullptr;
    }
    // The client/server manager process of a station (tests inspect its service list).
    ClsvrMgr* clsvr(const Station& st) {
        process::ProcessorModule* m = sc_.net().module(st.app);
        return m ? dynamic_cast<ClsvrMgr*>(m->process(m->root())) : nullptr;
    }
    std::vector<double> times(ObjId mod, std::string_view name, int dim = process::kStatIndexNone) {
        std::vector<double> v;
        for (const auto& s : stat(mod, name, dim)) v.push_back(s.time.seconds());
        return v;
    }
    std::vector<double> values(ObjId mod, std::string_view name, int dim = process::kStatIndexNone) {
        std::vector<double> v;
        for (const auto& s : stat(mod, name, dim)) v.push_back(s.value);
        return v;
    }

    Station server, client;
    std::vector<Station> servers;

private:
    Options opt_;
    Scenario sc_;
    ObjId appcfg_ = kInvalidObjId, profcfg_ = kInvalidObjId;
};

// A one-application profile, as the scheduling tests need it.
inline ProfileDef one_app_profile(std::string profile, std::string app, std::string start_time,
                                  std::string offset = "constant (0)") {
    ProfileDef p;
    p.name = std::move(profile);
    p.start_time = std::move(start_time);
    p.mode = OperationMode::Simultaneous;
    ProfileAppRow r;
    r.name = std::move(app);
    r.start_offset = std::move(offset);
    r.repetitions = "constant (0)";
    p.apps.push_back(r);
    return p;
}

inline AppDefinition ftp_app(std::string name, std::string inter_request, std::string file_size,
                             double command_mix = 1.0) {
    AppDefinition d;
    d.name = std::move(name);
    d.kind = AppKind::Ftp;
    d.symbolic_server = default_symbolic_server(AppKind::Ftp);
    d.ftp.command_mix = command_mix;
    d.ftp.inter_request = std::move(inter_request);
    d.ftp.file_size = std::move(file_size);
    return d;
}

}  // namespace netlab::apps::testing
