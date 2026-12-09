#pragma once
// Test scaffolding: a small "workstation" network of application + tpal modules, joined by
// Direct Delivery streams between the `tpal` modules, plus the configuration objects.
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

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

}  // namespace netlab::apps::testing
