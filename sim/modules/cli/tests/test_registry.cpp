// The model registry and the plugin discovery mechanism.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

#include "helpers.hpp"
#include "netlab/cli/registry.hpp"
#include "netlab/rng/pdf_spec.hpp"

using namespace netlab;

namespace {

std::vector<std::string> process_names(const cli::Registry& r) {
    std::vector<std::string> out;
    for (const auto* p : r.process_models()) out.push_back(p->name);
    return out;
}

cli::ProcessModelInfo simple(std::string name) {
    cli::ProcessModelInfo p;
    p.name = std::move(name);
    p.provider = "test";
    return p;
}

}  // namespace

TEST_CASE("listings are sorted by name, whatever the registration order") {
    cli::Registry r;
    CHECK(r.add_process_model(simple("zebra")));
    CHECK(r.add_process_model(simple("alpha")));
    CHECK(r.add_process_model(simple("middle")));
    CHECK(process_names(r) == std::vector<std::string>{"alpha", "middle", "zebra"});
    CHECK(r.problems().empty());
}

TEST_CASE("a duplicate or empty registration is refused and recorded") {
    cli::Registry r;
    CHECK(r.add_process_model(simple("a")));
    CHECK_FALSE(r.add_process_model(simple("a")));
    CHECK_FALSE(r.add_process_model(simple("")));
    REQUIRE(r.problems().size() == 2);
    CHECK(r.problems()[0].find("registered twice") != std::string::npos);
    CHECK(r.problems()[1].find("empty name") != std::string::npos);
    CHECK(process_names(r) == std::vector<std::string>{"a"});
}

TEST_CASE("lookup by name") {
    cli::Registry r;
    r.add_process_model(simple("p"));
    cli::NodeModelInfo n;
    n.name = "nm";
    r.add_node_model(n);
    cli::LinkModelInfo l;
    l.name = "lm";
    r.add_link_model(l);
    CHECK(r.find_process_model("p") != nullptr);
    CHECK(r.find_process_model("q") == nullptr);
    CHECK(r.find_node_model("nm") != nullptr);
    CHECK(r.find_link_model("lm") != nullptr);
    CHECK(r.find_link_model("nm") == nullptr);
}

TEST_CASE("only registrations with a factory reach netmodel") {
    cli::Registry r;
    r.add_process_model(simple("no_factory"));
    cli::ProcessModelInfo with = simple("with_factory");
    with.factory = [](const netmodel::ProcessSpec&) {
        return std::make_unique<netmodel::ProcessBehaviour>();
    };
    r.add_process_model(std::move(with));
    const auto nm = r.netmodel_registry();
    CHECK(nm.find("with_factory") != nullptr);
    CHECK(nm.find("no_factory") == nullptr);
    CHECK(nm.find("Generator") == nullptr);
    const auto nm2 = r.netmodel_registry(true);
    for (const char* kind : {"Processor", "Queue", "Generator", "Sink", "Other"})
        CHECK(nm2.find(kind) != nullptr);
}

TEST_CASE("statistics are listed per process model") {
    cli::Registry r;
    cli::ProcessModelInfo p = simple("b");
    p.statistics = {{"S2", "u", "d"}, {"S1", "u", "d"}};
    r.add_process_model(std::move(p));
    cli::ProcessModelInfo q = simple("a");
    q.statistics = {{"S0", "u", "d"}};
    r.add_process_model(std::move(q));
    const auto stats = r.statistics();
    REQUIRE(stats.size() == 3);
    CHECK(stats[0].process_model == "a");
    CHECK(stats[0].stat.name == "S0");
    // Within one process model the declaration order is kept (it documents the model, not a set).
    CHECK(stats[1].stat.name == "S2");
    CHECK(stats[2].stat.name == "S1");
}

TEST_CASE("the built-in registry carries the reference models and every distribution") {
    const auto& g = cli::Registry::global();
    const auto names = process_names(g);
    CHECK(std::find(names.begin(), names.end(), "builtin.source") != names.end());
    CHECK(std::find(names.begin(), names.end(), "builtin.forwarder") != names.end());
    CHECK(std::find(names.begin(), names.end(), "builtin.sink") != names.end());
    CHECK(g.problems().empty());
    for (const char* n : {"builtin.source", "builtin.forwarder", "builtin.sink"})
        CHECK(g.find_process_model(n)->factory);
}

TEST_CASE("the distribution table matches what netlab::rng accepts") {
    // One probe per listed distribution. The probe set and the registry table must name exactly
    // the same distributions, and every probe must parse and build, so the table in
    // src/builtins.cpp cannot drift away from netlab::rng in either direction.
    static const std::vector<std::pair<std::string, std::string>> kProbes{
        {"constant", "constant(1)"},
        {"uniform", "uniform(0,1)"},
        {"uniform_int", "uniform_int(1,6)"},
        {"exponential", "exponential(0.5)"},
        {"normal", "normal(0,1)"},
        {"lognormal", "lognormal(0,1)"},
        {"gamma", "gamma(2,1)"},
        {"erlang", "erlang(3,1)"},
        {"weibull", "weibull(2,1)"},
        {"pareto", "pareto(2,1)"},
        {"triangular", "triangular(0,1,2)"},
        {"poisson", "poisson(4)"},
        {"binomial", "binomial(10,0.5)"},
        {"geometric", "geometric(0.25)"},
        {"bernoulli", "bernoulli(0.5)"},
        {"discrete", "discrete(1,2,3)"},
        {"empirical", "empirical(1:0.5,2:0.5)"},
    };
    std::vector<std::string> listed;
    for (const auto* d : cli::Registry::global().distributions()) listed.push_back(d->name);
    std::vector<std::string> probed;
    for (const auto& [name, probe] : kProbes) probed.push_back(name);
    std::sort(probed.begin(), probed.end());
    CHECK(listed == probed);

    for (const auto& [name, probe] : kProbes) {
        CAPTURE(probe);
        const auto spec = rng::PdfSpec::parse(probe);
        REQUIRE(spec.has_value());
        CHECK(rng::Distribution::create(*spec).has_value());
    }
    // Every distribution whose parameterisation differs from the reference tool's op_dist_load
    // table says so in its row, so `netlab info` warns on the spot instead of letting a parameter
    // order copied out of an OPNET model sample a different distribution silently.
    static const std::vector<std::string> kDiverging{"erlang", "gamma", "lognormal", "normal", "pareto",
                                                     "triangular"};
    for (const auto* d : cli::Registry::global().distributions()) {
        CAPTURE(d->name);
        const bool diverges = std::find(kDiverging.begin(), kDiverging.end(), d->name) != kDiverging.end();
        if (diverges) CHECK_FALSE(d->opnet_note.empty());
        if (d->name == "normal") CHECK(d->opnet_note.find("variance") != std::string::npos);
        if (d->name == "gamma") CHECK(d->opnet_note.find("(scale, shape)") != std::string::npos);
        // The ones that agree must not claim a divergence.
        if (d->name == "uniform" || d->name == "weibull" || d->name == "exponential")
            CHECK(d->opnet_note.empty());
    }

    // PdfSpec::parse only checks the grammar; a name outside the table is refused when the
    // distribution is built, which is what a model attribute goes through.
    CHECK_FALSE(rng::Distribution::parse("gauss(0,1)").has_value());
    CHECK_FALSE(rng::Distribution::parse("exponentialish(1)").has_value());
    CHECK_FALSE(rng::Distribution::parse("exponential(1,2)").has_value());
}

// The demo plugin lives in sim/modules/cli/tests/plugin and is linked only through the
// NETLAB_CLI_PLUGINS property: if the discovery mechanism breaks, these fail.
TEST_CASE("a plugin registers itself without the CLI knowing about it") {
    const auto& g = cli::Registry::global();
    const auto* p = g.find_process_model("demo.counter");
    REQUIRE(p != nullptr);
    CHECK(p->provider == "cli-demo-plugin");
    CHECK(p->factory);
    REQUIRE(p->fsm_json);
    CHECK(p->fsm_json().find("\"model\":\"demo.counter\"") != std::string::npos);

    const auto* n = g.find_node_model("demo.station");
    REQUIRE(n != nullptr);
    REQUIRE(n->make);
    const auto node_model = n->make();
    CHECK(node_model.name == "demo.station");
    CHECK(node_model.modules.size() == 3);

    const auto* l = g.find_link_model("demo.link");
    REQUIRE(l != nullptr);
    REQUIRE(l->make);
    CHECK(l->make().rate_bps == 1e6);
}

TEST_CASE("attribute helpers read the effective module attributes") {
    netmodel::ProcessSpec spec;
    spec.attrs = {
        model::NamedValue{"d", model::Value::real(1.5)},
        model::NamedValue{"i", model::Value::integer(7)},
        model::NamedValue{"b", model::Value::boolean(true)},
        model::NamedValue{"s", model::Value::string("text")},
        model::NamedValue{"e", model::Value::enumerated("Infinity")},
        model::NamedValue{"whole", model::Value::real(4.0)},
        model::NamedValue{"frac", model::Value::real(4.5)},
    };
    CHECK(cli::attr_number(spec, "d") == 1.5);
    CHECK(cli::attr_number(spec, "i") == 7.0);
    CHECK(cli::attr_number(spec, "b") == 1.0);
    CHECK_FALSE(cli::attr_number(spec, "s").has_value());
    CHECK_FALSE(cli::attr_number(spec, "missing").has_value());
    CHECK(cli::attr_int(spec, "i") == 7);
    CHECK(cli::attr_int(spec, "whole") == 4);
    CHECK_FALSE(cli::attr_int(spec, "frac").has_value());
    CHECK(cli::attr_text(spec, "s") == "text");
    CHECK(cli::attr_text(spec, "e") == "Infinity");
    CHECK_FALSE(cli::attr_text(spec, "d").has_value());
}
