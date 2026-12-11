#include "netlab/atm/scenario.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <format>
#include <limits>
#include <set>
#include <type_traits>

#include "netlab/process/models.hpp"

namespace netlab::atm {

namespace {

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return s;
}

std::vector<std::string> words(std::string_view s) {
    std::vector<std::string> out;
    std::size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
        const std::size_t start = i;
        while (i < s.size() && s[i] != ' ' && s[i] != '\t') ++i;
        if (i > start) out.emplace_back(s.substr(start, i - start));
    }
    return out;
}

// A line as the parser sees it: the text with comments and continuations resolved, and the
// number of the line it started on.
struct Line {
    int number = 0;
    std::string text;
};

std::vector<Line> logical_lines(std::string_view text) {
    std::vector<Line> out;
    int number = 0;
    std::string pending;
    int pending_line = 0;
    std::size_t pos = 0;
    while (pos <= text.size()) {
        const std::size_t nl = text.find('\n', pos);
        std::string_view raw = text.substr(pos, nl == std::string_view::npos ? std::string_view::npos : nl - pos);
        ++number;
        // A comment runs to the end of the line, and takes any continuation marker with it.
        if (const std::size_t hash = raw.find('#'); hash != std::string_view::npos) raw = raw.substr(0, hash);
        raw = trim(raw);
        bool continues = false;
        if (!raw.empty() && raw.back() == '\\') {
            raw.remove_suffix(1);
            raw = trim(raw);
            continues = true;
        }
        if (!raw.empty()) {
            if (pending.empty()) pending_line = number;
            if (!pending.empty()) pending += ' ';
            pending += std::string(raw);
        }
        if (!continues && !pending.empty()) {
            out.push_back(Line{pending_line, pending});
            pending.clear();
        }
        if (nl == std::string_view::npos) break;
        pos = nl + 1;
    }
    if (!pending.empty()) out.push_back(Line{pending_line, pending});
    return out;
}

}  // namespace

std::string ScenarioError::str() const {
    if (line <= 0) return message;
    return std::format("line {}: {}", line, message);
}

// ---- the parser --------------------------------------------------------------------------------
// Kept in one class so every directive reports errors the same way and no directive can quietly
// accept a key another one rejects.
class ScenarioParser {
public:
    explicit ScenarioParser(Scenario& s) : s_(s) {}

    std::expected<void, ScenarioError> run(std::string_view text) {
        // Pass 1: the run parameters, so the network can be constructed with them.
        const std::vector<Line> lines = logical_lines(text);
        for (const Line& l : lines) {
            const std::vector<std::string> w = words(l.text);
            if (w.empty()) continue;
            if (w[0] == "seed" || w[0] == "partitions" || w[0] == "threads" || w[0] == "duration") {
                if (auto e = run_parameter(l, w); !e) return e;
            }
        }
        s_.net_ = std::make_unique<process::Network>(process::NetworkConfig{
            .seed = s_.seed_, .partitions = s_.partitions_, .threads = s_.threads_});
        process::models::register_std_models(s_.net_->models());
        register_models(*s_.net_);
        s_.builder_ = std::make_unique<AtmBuilder>(*s_.net_);

        // Pass 2: everything else, in file order. A directive may only refer backwards, which
        // keeps the file readable top to bottom and makes a forward reference an error rather
        // than an ordering surprise.
        for (const Line& l : lines) {
            const std::vector<std::string> w = words(l.text);
            if (w.empty()) continue;
            const std::string& d = w[0];
            std::expected<void, ScenarioError> e;
            if (d == "seed" || d == "partitions" || d == "threads" || d == "duration") continue;
            if (d == "switch") {
                e = do_switch(l, w);
            } else if (d == "host") {
                e = do_host(l, w);
            } else if (d == "link") {
                e = do_link(l, w);
            } else if (d == "vc") {
                e = do_vc(l, w);
            } else if (d == "xc") {
                e = do_xc(l, w);
            } else if (d == "term") {
                e = do_term(l, w);
            } else if (d == "source") {
                e = do_source(l, w);
            } else if (d == "sink") {
                e = do_sink(l, w);
            } else {
                e = err(l, std::format("unknown directive \"{}\"", d));
            }
            if (!e) return e;
        }
        s_.builder_->commit();
        return {};
    }

private:
    Scenario& s_;

    // Nodes go round the partitions in declaration order, so a scenario run with more than one
    // partition really is spread over them rather than all landing in partition 0 and making a
    // determinism claim that proves nothing. Every link in such a scenario needs a positive
    // delay, or the conservative kernel has no lookahead to work with.
    kernel::PartitionId next_partition() {
        if (s_.partitions_ <= 1) return 0;
        return static_cast<kernel::PartitionId>(nodes_created_++ % s_.partitions_);
    }

    std::uint32_t nodes_created_ = 0;

    static std::unexpected<ScenarioError> err(const Line& l, std::string m) {
        return std::unexpected(ScenarioError{l.number, std::move(m)});
    }

    // ---- scalars ------------------------------------------------------------------------------
    // `signed_number` is the only parser that admits a negative value, and only `start` and
    // `stop` use it (a stop time of -1 is the source model's "Infinity"). Everything else goes
    // through `number`, which refuses a negative, an infinity and a NaN - every one of which
    // would otherwise reach a narrowing cast or SimTime::from_seconds as undefined behaviour.
    //
    // Refusing those three is not enough on its own: a *finite* value too large for its
    // destination is the same undefined behaviour. `ports=1e20` used to be cast to a 32-bit
    // count out of range, which is undefined, and the switch then tried to build the number of
    // ports that fell out of it. So every key with an integer destination is bounded by that
    // destination's width (`checked`), the port count is bounded by something a machine can
    // build, and every time is bounded by what fits in SimTime's 64 signed picoseconds.

    // A simulated time no scenario needs and SimTime can hold with room to spare: SimTime runs
    // out at about 106 days, and this is one day.
    static constexpr double kMaxSeconds = 86400.0;
    // Far more ports than any ATM switch in the reference's library has, and still a cheap
    // allocation. A scenario asking for more has made a mistake.
    static constexpr std::uint32_t kMaxPorts = 1024;

    static std::optional<double> number(std::string_view t) {
        auto v = signed_number(t);
        if (!v || *v < 0) return std::nullopt;
        return v;
    }

    static std::optional<double> signed_number(std::string_view t) {
        if (t.empty()) return std::nullopt;
        // A single-letter multiplier, so a rate can be written 155.52M.
        double mult = 1.0;
        switch (t.back()) {
            case 'k':
            case 'K': mult = 1e3; break;
            case 'M': mult = 1e6; break;
            case 'G': mult = 1e9; break;
            default: break;
        }
        if (mult != 1.0) t.remove_suffix(1);
        double v = 0;
        const char* first = t.data();
        const char* last = t.data() + t.size();
        const auto r = std::from_chars(first, last, v);
        if (r.ec != std::errc{} || r.ptr != last) return std::nullopt;
        if (!std::isfinite(v)) return std::nullopt;
        return v * mult;
    }

    static std::optional<SimTime> duration_value(std::string_view t) {
        struct Suffix {
            std::string_view s;
            double scale;
        };
        static constexpr Suffix kSuffixes[] = {
            {"ps", 1e-12}, {"ns", 1e-9}, {"us", 1e-6}, {"ms", 1e-3}, {"s", 1.0}};
        for (const Suffix& suf : kSuffixes) {
            if (t.size() > suf.s.size() && t.ends_with(suf.s)) {
                auto v = number(t.substr(0, t.size() - suf.s.size()));
                if (!v || *v * suf.scale > kMaxSeconds) return std::nullopt;
                return SimTime::from_seconds(*v * suf.scale);
            }
        }
        auto v = number(t);
        if (!v || *v > kMaxSeconds) return std::nullopt;
        return SimTime::from_seconds(*v);
    }

    static std::optional<bool> boolean(std::string_view t) {
        if (t == "yes" || t == "true" || t == "1") return true;
        if (t == "no" || t == "false" || t == "0") return false;
        return std::nullopt;
    }

    static std::optional<ServiceCategory> category(std::string_view t) {
        if (t == "cbr") return ServiceCategory::Cbr;
        if (t == "rtvbr" || t == "rt-vbr") return ServiceCategory::RtVbr;
        if (t == "nrtvbr" || t == "nrt-vbr") return ServiceCategory::NrtVbr;
        if (t == "abr") return ServiceCategory::Abr;
        if (t == "ubr") return ServiceCategory::Ubr;
        return std::nullopt;
    }

    // ---- key=value handling -------------------------------------------------------------------
    // Collected once a directive, so an unknown key is always an error and a key given twice is
    // always an error, whichever directive it was on.
    struct Keys {
        std::map<std::string, std::string> kv;
        std::vector<std::string> positional;
        std::set<std::string> used;
    };

    static std::expected<Keys, ScenarioError> split(const Line& l, const std::vector<std::string>& w,
                                                   std::size_t first) {
        Keys k;
        for (std::size_t i = first; i < w.size(); ++i) {
            const std::size_t eq = w[i].find('=');
            if (eq == std::string::npos) {
                k.positional.push_back(w[i]);
                continue;
            }
            const std::string key = w[i].substr(0, eq);
            if (key.empty()) return err(l, std::format("\"{}\" has no key before the '='", w[i]));
            if (k.kv.contains(key)) return err(l, std::format("key \"{}\" given twice", key));
            k.kv.emplace(key, w[i].substr(eq + 1));
        }
        return k;
    }

    static std::expected<void, ScenarioError> no_leftovers(const Line& l, const Keys& k) {
        for (const auto& [key, value] : k.kv) {
            if (!k.used.contains(key)) return err(l, std::format("unknown key \"{}\"", key));
        }
        return {};
    }

    // Reads an optional key into `out`, reporting a bad value. Marks the key used. A value that
    // parsed but cannot be represented in `out` is refused rather than cast, because narrowing a
    // double that is out of range is undefined behaviour and not a wrong answer.
    template <typename T, typename Parse>
    static std::expected<void, ScenarioError> opt(const Line& l, Keys& k, const std::string& key, T& out,
                                                  Parse parse, std::string_view what) {
        auto it = k.kv.find(key);
        k.used.insert(key);
        if (it == k.kv.end()) return {};
        auto v = parse(std::string_view(it->second));
        if (!v) return err(l, std::format("{}=\"{}\" is not {}", key, it->second, what));
        if constexpr (std::is_same_v<std::remove_cvref_t<decltype(*v)>, double> && std::is_integral_v<T>) {
            if (!in_range<T>(*v)) {
                return err(l, std::format("{}=\"{}\" is too large to be {}", key, it->second, what));
            }
        }
        out = static_cast<T>(*v);
        return {};
    }

    // True when `v` can be cast to the integer type `T` without undefined behaviour.
    template <typename T>
    static bool in_range(double v) {
        return v >= 0 && v <= static_cast<double>(std::numeric_limits<T>::max());
    }

    static std::expected<std::string, ScenarioError> need(const Line& l, Keys& k, const std::string& key) {
        auto it = k.kv.find(key);
        k.used.insert(key);
        if (it == k.kv.end()) return err(l, std::format("\"{}\" requires {}=", words(l.text)[0], key));
        return it->second;
    }

    static std::expected<std::uint32_t, ScenarioError> need_uint(const Line& l, Keys& k, const std::string& key) {
        auto t = need(l, k, key);
        if (!t) return std::unexpected(t.error());
        auto v = number(*t);
        if (!v || *v < 0) return err(l, std::format("{}=\"{}\" is not a non-negative number", key, *t));
        if (!in_range<std::uint32_t>(*v)) {
            return err(l, std::format("{}=\"{}\" is too large to be a non-negative number", key, *t));
        }
        return static_cast<std::uint32_t>(*v);
    }

    std::expected<void, ScenarioError> contract(const Line& l, Keys& k, TrafficDescriptor& c) {
        if (auto e = opt(l, k, "pcr", c.pcr, number, "a rate in cells/s"); !e) return e;
        if (auto e = opt(l, k, "pcr0", c.pcr0, number, "a rate in cells/s"); !e) return e;
        if (auto e = opt(l, k, "scr", c.scr, number, "a rate in cells/s"); !e) return e;
        if (auto e = opt(l, k, "scr0", c.scr0, number, "a rate in cells/s"); !e) return e;
        if (auto e = opt(l, k, "mcr", c.mcr, number, "a rate in cells/s"); !e) return e;
        if (auto e = opt(l, k, "mbs", c.mbs, number, "a number of cells"); !e) return e;
        if (auto e = opt(l, k, "mbs0", c.mbs0, number, "a number of cells"); !e) return e;
        if (auto e = opt(l, k, "cdvt", c.cdvt, number, "a time in seconds"); !e) return e;
        return {};
    }

    // ---- directives ---------------------------------------------------------------------------
    std::expected<void, ScenarioError> run_parameter(const Line& l, const std::vector<std::string>& w) {
        if (w.size() != 2) return err(l, std::format("\"{}\" takes exactly one value", w[0]));
        // Signed here so that a negative value gets its own message rather than "not a number".
        auto v = signed_number(w[1]);
        if (!v) return err(l, std::format("\"{}\" is not a number", w[1]));
        if (w[0] == "seed") {
            if (*v < 0) return err(l, "seed must not be negative");
            if (!in_range<std::uint64_t>(*v)) return err(l, "seed is too large");
            s_.seed_ = static_cast<std::uint64_t>(*v);
        } else if (w[0] == "partitions") {
            if (*v < 1) return err(l, "partitions must be at least 1");
            // A partition per node would already be extravagant; a partition count that does not
            // fit in the kernel's own type is a mistake, and casting it would be undefined.
            if (*v > kMaxPorts) return err(l, "partitions must be at most 1024");
            s_.partitions_ = static_cast<std::uint32_t>(*v);
        } else if (w[0] == "threads") {
            if (*v < 1) return err(l, "threads must be at least 1");
            if (*v > kMaxPorts) return err(l, "threads must be at most 1024");
            s_.threads_ = static_cast<std::uint32_t>(*v);
        } else {
            if (*v <= 0) return err(l, "duration must be positive");
            if (*v > kMaxSeconds) return err(l, "duration must be at most 86400 seconds");
            s_.duration_ = *v;
        }
        return {};
    }

    std::expected<void, ScenarioError> do_switch(const Line& l, const std::vector<std::string>& w) {
        if (w.size() < 2) return err(l, "\"switch\" needs a name");
        const std::string& name = w[1];
        if (s_.switches_.contains(name) || s_.hosts_.contains(name)) {
            return err(l, std::format("\"{}\" is already the name of a node", name));
        }
        auto k = split(l, w, 2);
        if (!k) return std::unexpected(k.error());
        auto ports = need_uint(l, *k, "ports");
        if (!ports) return std::unexpected(ports.error());
        if (*ports == 0) return err(l, "a switch needs at least one port");
        if (*ports > kMaxPorts) return err(l, "a switch may have at most 1024 ports");
        SwitchOptions o;
        std::string scheme = "rr";
        SimTime vc_lookup{}, vp_lookup{};
        if (auto e = opt(l, *k, "rate", o.rate_bps, number, "a rate in bits/s"); !e) return e;
        if (auto e = opt(l, *k, "buffer", o.buffer_cells, number, "a number of cells"); !e) return e;
        if (auto e = opt(l, *k, "epd0", o.thresholds.clp0_epd, number, "a fraction"); !e) return e;
        if (auto e = opt(l, *k, "epd1", o.thresholds.clp1_epd, number, "a fraction"); !e) return e;
        if (auto e = opt(l, *k, "ppd0", o.thresholds.clp0_ppd, number, "a fraction"); !e) return e;
        if (auto e = opt(l, *k, "ppd1", o.thresholds.clp1_ppd, number, "a fraction"); !e) return e;
        if (auto e = opt(l, *k, "efci", o.thresholds.efci, number, "a fraction"); !e) return e;
        if (auto e = opt(l, *k, "vc_lookup", vc_lookup, duration_value, "a time"); !e) return e;
        if (auto e = opt(l, *k, "vp_lookup", vp_lookup, duration_value, "a time"); !e) return e;
        auto parse_scheme = [](std::string_view t) -> std::optional<std::string> {
            if (t == "rr" || t == "wrr") return std::string(t);
            return std::nullopt;
        };
        if (auto e = opt(l, *k, "scheme", scheme, parse_scheme, "rr or wrr"); !e) return e;
        o.scheme = scheme == "wrr" ? ServiceScheme::WeightedRoundRobin : ServiceScheme::RoundRobin;
        o.delays.vc_lookup = vc_lookup;
        o.delays.vp_lookup = vp_lookup;
        if (auto e = no_leftovers(l, *k); !e) return e;
        if (!k->positional.empty()) {
            return err(l, std::format("\"{}\" is not a key=value", k->positional.front()));
        }

        SwitchNode sw = s_.builder_->add_switch(name, static_cast<int>(*ports), o, next_partition());
        if (sw.module == process::kInvalidObjId) return err(l, "the switch could not be created");
        s_.switches_.emplace(name, sw);
        return {};
    }

    std::expected<void, ScenarioError> do_host(const Line& l, const std::vector<std::string>& w) {
        if (w.size() < 2) return err(l, "\"host\" needs a name");
        const std::string& name = w[1];
        if (s_.switches_.contains(name) || s_.hosts_.contains(name)) {
            return err(l, std::format("\"{}\" is already the name of a node", name));
        }
        auto k = split(l, w, 2);
        if (!k) return std::unexpected(k.error());
        HostOptions o;
        bool strict = false;
        if (auto e = opt(l, *k, "rate", o.rate_bps, number, "a rate in bits/s"); !e) return e;
        if (auto e = opt(l, *k, "buffer", o.buffer_cells, number, "a number of cells"); !e) return e;
        if (auto e = opt(l, *k, "epd0", o.thresholds.clp0_epd, number, "a fraction"); !e) return e;
        if (auto e = opt(l, *k, "epd1", o.thresholds.clp1_epd, number, "a fraction"); !e) return e;
        if (auto e = opt(l, *k, "ppd0", o.thresholds.clp0_ppd, number, "a fraction"); !e) return e;
        if (auto e = opt(l, *k, "ppd1", o.thresholds.clp1_ppd, number, "a fraction"); !e) return e;
        if (auto e = opt(l, *k, "efci", o.thresholds.efci, number, "a fraction"); !e) return e;
        if (auto e = opt(l, *k, "reassembly_timeout", o.reassembly_timeout, duration_value, "a time"); !e) return e;
        if (auto e = opt(l, *k, "strict_mapping", strict, boolean, "yes or no"); !e) return e;
        if (auto e = no_leftovers(l, *k); !e) return e;
        if (!k->positional.empty()) {
            return err(l, std::format("\"{}\" is not a key=value", k->positional.front()));
        }

        HostNode h = s_.builder_->add_host(name, o, next_partition());
        if (h.module == process::kInvalidObjId) return err(l, "the host could not be created");
        s_.builder_->set_host_strict_mapping(h, strict);
        s_.hosts_.emplace(name, h);
        return {};
    }

    // "NAME:PORT", where a host has only port 0.
    std::expected<AtmPort, ScenarioError> endpoint(const Line& l, const std::string& t) {
        const std::size_t colon = t.find(':');
        if (colon == std::string::npos) return err(l, std::format("\"{}\" is not NAME:PORT", t));
        const std::string name = t.substr(0, colon);
        auto port = number(t.substr(colon + 1));
        if (!port || *port < 0) return err(l, std::format("\"{}\" has no port number", t));
        const PortId p = static_cast<PortId>(*port);
        if (auto it = s_.switches_.find(name); it != s_.switches_.end()) {
            if (static_cast<std::size_t>(p) >= it->second.ports.size()) {
                return err(l, std::format("switch \"{}\" has no port {}", name, p));
            }
            return it->second.ports[static_cast<std::size_t>(p)];
        }
        if (auto it = s_.hosts_.find(name); it != s_.hosts_.end()) {
            if (p != 0) return err(l, std::format("host \"{}\" has only port 0", name));
            return it->second.port;
        }
        return err(l, std::format("no switch or host called \"{}\"", name));
    }

    std::expected<void, ScenarioError> do_link(const Line& l, const std::vector<std::string>& w) {
        if (w.size() < 3) return err(l, "\"link\" needs two endpoints");
        auto a = endpoint(l, w[1]);
        if (!a) return std::unexpected(a.error());
        auto b = endpoint(l, w[2]);
        if (!b) return std::unexpected(b.error());
        auto k = split(l, w, 3);
        if (!k) return std::unexpected(k.error());
        SimTime delay{};
        if (auto e = opt(l, *k, "delay", delay, duration_value, "a time"); !e) return e;
        if (auto e = no_leftovers(l, *k); !e) return e;
        if (!k->positional.empty()) {
            return err(l, std::format("\"{}\" is not a key=value", k->positional.front()));
        }
        // A link needs a strictly positive delay, whatever the partition count, and the reason is
        // the conservative kernel: it refuses a stream that crosses a partition boundary with no
        // lookahead to work with. Nodes go round the partitions in declaration order, so whether
        // a given link crosses a boundary depends on `partitions` - and the refusal used to be
        // discarded here, so a link written without a delay was silently NOT created at two
        // partitions while it existed at one. Cells on it vanished and the scenario's answers
        // changed with the partition count without a word. Requiring the delay unconditionally
        // keeps the file's meaning a property of the model rather than of the partitioning.
        if (delay <= SimTime{}) {
            return err(l, "a link needs delay>0: a link between two partitions has to give the "
                          "conservative kernel a positive lookahead, and which links cross a "
                          "partition boundary depends on \"partitions\"");
        }
        if (!s_.builder_->connect(*a, *b, delay)) {
            return err(l, std::format("link {} {} was refused by the kernel", w[1], w[2]));
        }
        return {};
    }

    std::expected<void, ScenarioError> do_vc(const Line& l, const std::vector<std::string>& w) {
        if (w.size() < 2) return err(l, "\"vc\" needs a name");
        const std::string& name = w[1];
        if (s_.vcs_.contains(name)) return err(l, std::format("\"{}\" is already the name of a vc", name));
        auto k = split(l, w, 2);
        if (!k) return std::unexpected(k.error());
        auto host_name = need(l, *k, "host");
        if (!host_name) return std::unexpected(host_name.error());
        auto it = s_.hosts_.find(*host_name);
        if (it == s_.hosts_.end()) return err(l, std::format("no host called \"{}\"", *host_name));
        auto vpi = need_uint(l, *k, "vpi");
        if (!vpi) return std::unexpected(vpi.error());
        auto vci = need_uint(l, *k, "vci");
        if (!vci) return std::unexpected(vci.error());
        ServiceCategory cat = ServiceCategory::Ubr;
        TrafficDescriptor c;
        std::uint32_t weight = 1;
        bool is_default = false;
        std::string next_hop;
        if (auto e = opt(l, *k, "category", cat, category, "a service category"); !e) return e;
        if (auto e = contract(l, *k, c); !e) return e;
        if (auto e = opt(l, *k, "weight", weight, number, "a number"); !e) return e;
        if (auto e = opt(l, *k, "default", is_default, boolean, "yes or no"); !e) return e;
        auto as_string = [](std::string_view t) -> std::optional<std::string> { return std::string(t); };
        if (auto e = opt(l, *k, "next_hop", next_hop, as_string, "an address"); !e) return e;
        if (auto e = no_leftovers(l, *k); !e) return e;

        netaddr::Ipv4Address hop{};
        if (!next_hop.empty()) {
            auto a = netaddr::Ipv4Address::parse(next_hop);
            if (!a) return err(l, std::format("next_hop=\"{}\" is not an IPv4 address", next_hop));
            hop = *a;
        }
        const std::int32_t ref =
            s_.builder_->add_host_connection(it->second, *vpi, *vci, cat, hop, is_default, c, weight);
        if (ref < 0) return err(l, "the connection could not be added (a duplicate, or a bad VPI/VCI)");
        // The index of the connection just added, for `source vc=`.
        std::size_t index = 0;
        if (const HostSetup* setup = s_.builder_->host_setup(it->second); setup != nullptr) {
            index = setup->connections.size() - 1;
        }
        s_.vcs_.emplace(name, std::make_pair(*host_name, index));
        return {};
    }

    // "PORT/VPI/VCI"
    struct Key3 {
        PortId port = kNoPort;
        std::uint32_t vpi = 0, vci = 0;
    };

    std::expected<Key3, ScenarioError> key3(const Line& l, const std::string& key, const std::string& t) {
        const std::size_t a = t.find('/');
        const std::size_t b = a == std::string::npos ? std::string::npos : t.find('/', a + 1);
        if (a == std::string::npos || b == std::string::npos) {
            return err(l, std::format("{}=\"{}\" is not PORT/VPI/VCI", key, t));
        }
        auto p = number(t.substr(0, a));
        auto vpi = number(t.substr(a + 1, b - a - 1));
        auto vci = number(t.substr(b + 1));
        if (!p || !vpi || !vci || *p < 0 || *vpi < 0 || *vci < 0) {
            return err(l, std::format("{}=\"{}\" is not PORT/VPI/VCI", key, t));
        }
        return Key3{static_cast<PortId>(*p), static_cast<std::uint32_t>(*vpi), static_cast<std::uint32_t>(*vci)};
    }

    std::expected<void, ScenarioError> do_xc(const Line& l, const std::vector<std::string>& w) {
        if (w.size() < 2) return err(l, "\"xc\" needs a switch name");
        auto sw = s_.switches_.find(w[1]);
        if (sw == s_.switches_.end()) return err(l, std::format("no switch called \"{}\"", w[1]));
        auto k = split(l, w, 2);
        if (!k) return std::unexpected(k.error());
        auto in_text = need(l, *k, "in");
        if (!in_text) return std::unexpected(in_text.error());
        auto out_text = need(l, *k, "out");
        if (!out_text) return std::unexpected(out_text.error());
        auto in = key3(l, "in", *in_text);
        if (!in) return std::unexpected(in.error());
        auto out = key3(l, "out", *out_text);
        if (!out) return std::unexpected(out.error());
        const std::size_t ports = sw->second.ports.size();
        if (static_cast<std::size_t>(in->port) >= ports || static_cast<std::size_t>(out->port) >= ports) {
            return err(l, std::format("switch \"{}\" has {} ports", w[1], ports));
        }
        ServiceCategory cat = ServiceCategory::Ubr;
        TrafficDescriptor c;
        std::uint32_t weight = 1;
        bool vp = false;
        if (auto e = opt(l, *k, "category", cat, category, "a service category"); !e) return e;
        if (auto e = contract(l, *k, c); !e) return e;
        if (auto e = opt(l, *k, "weight", weight, number, "a number"); !e) return e;
        if (auto e = opt(l, *k, "vp", vp, boolean, "yes or no"); !e) return e;
        if (auto e = no_leftovers(l, *k); !e) return e;

        const std::int32_t ref = s_.builder_->add_cross_connect(sw->second, in->port, in->vpi, in->vci, out->port,
                                                                out->vpi, out->vci, cat, c, nullptr, vp, weight);
        if (ref < 0) return err(l, "the cross-connect could not be added (a duplicate, or a bad VPI/VCI)");
        return {};
    }

    std::expected<void, ScenarioError> do_term(const Line& l, const std::vector<std::string>& w) {
        if (w.size() < 2) return err(l, "\"term\" needs a host name");
        auto h = s_.hosts_.find(w[1]);
        if (h == s_.hosts_.end()) return err(l, std::format("no host called \"{}\"", w[1]));
        auto k = split(l, w, 2);
        if (!k) return std::unexpected(k.error());
        auto vpi = need_uint(l, *k, "vpi");
        if (!vpi) return std::unexpected(vpi.error());
        auto vci = need_uint(l, *k, "vci");
        if (!vci) return std::unexpected(vci.error());
        ServiceCategory cat = ServiceCategory::Ubr;
        if (auto e = opt(l, *k, "category", cat, category, "a service category"); !e) return e;
        if (auto e = no_leftovers(l, *k); !e) return e;
        s_.builder_->add_host_termination(h->second, *vpi, *vci, cat);
        return {};
    }

    std::expected<void, ScenarioError> do_source(const Line& l, const std::vector<std::string>& w) {
        if (w.size() < 2) return err(l, "\"source\" needs a host name");
        auto h = s_.hosts_.find(w[1]);
        if (h == s_.hosts_.end()) return err(l, std::format("no host called \"{}\"", w[1]));
        if (s_.sources_.contains(w[1])) return err(l, std::format("host \"{}\" already has a source", w[1]));
        auto k = split(l, w, 2);
        if (!k) return std::unexpected(k.error());
        auto vc_name = need(l, *k, "vc");
        if (!vc_name) return std::unexpected(vc_name.error());
        auto vc = s_.vcs_.find(*vc_name);
        if (vc == s_.vcs_.end()) return err(l, std::format("no vc called \"{}\"", *vc_name));
        if (vc->second.first != w[1]) {
            return err(l, std::format("vc \"{}\" belongs to host \"{}\"", *vc_name, vc->second.first));
        }
        auto inter = need(l, *k, "interarrival");
        if (!inter) return std::unexpected(inter.error());
        auto size = need_uint(l, *k, "size");
        if (!size) return std::unexpected(size.error());
        auto gap = number(*inter);
        if (!gap || *gap <= 0) return err(l, std::format("interarrival=\"{}\" is not a positive time", *inter));
        if (*size == 0) return err(l, "size must be at least one bit");
        double start = 0.0, stop = -1.0;
        if (auto e = opt(l, *k, "start", start, number, "a time in seconds"); !e) return e;
        // The source model reads -1 as "Infinity", so a stop time alone may be negative.
        if (auto e = opt(l, *k, "stop", stop, signed_number, "a time in seconds"); !e) return e;
        if (auto e = no_leftovers(l, *k); !e) return e;

        // The VC a source feeds becomes that host's default, which is what makes a source on a
        // host with several VCs unambiguous without inventing a next-hop address.
        if (const HostSetup* setup = s_.builder_->host_setup(h->second); setup != nullptr) {
            if (vc->second.second < setup->connections.size()) {
                s_.builder_->set_host_connection_default(h->second, vc->second.second);
            }
        }
        process::ModuleAttrs a;
        a.process_model = "simple_source";
        auto gen = s_.net_->add_module(h->second.node, "gen", process::ModuleKind::Processor, a);
        if (!gen) return err(l, "the source module could not be created");
        s_.net_->set_attr(*gen, "Packet Interarrival Time",
                          process::AttrValue{std::format("constant ({:.17g})", *gap)});
        s_.net_->set_attr(*gen, "Packet Size", process::AttrValue{std::format("constant ({})", *size)});
        s_.net_->set_attr(*gen, "Start Time", process::AttrValue{start});
        s_.net_->set_attr(*gen, "Stop Time", process::AttrValue{stop});
        if (!s_.net_->add_stream(*gen, h->second.module,
                                 process::StreamAttrs{.src_index = 0, .dest_index = h->second.higher_in_strm})) {
            return err(l, "the source could not be connected to the AAL");
        }
        s_.sources_.emplace(w[1], *gen);
        return {};
    }

    std::expected<void, ScenarioError> do_sink(const Line& l, const std::vector<std::string>& w) {
        if (w.size() < 2) return err(l, "\"sink\" needs a host name");
        auto h = s_.hosts_.find(w[1]);
        if (h == s_.hosts_.end()) return err(l, std::format("no host called \"{}\"", w[1]));
        if (s_.sinks_.contains(w[1])) return err(l, std::format("host \"{}\" already has a sink", w[1]));
        auto k = split(l, w, 2);
        if (!k) return std::unexpected(k.error());
        if (auto e = no_leftovers(l, *k); !e) return e;
        if (!k->positional.empty()) {
            return err(l, std::format("\"{}\" is not a key=value", k->positional.front()));
        }
        process::ModuleAttrs a;
        a.process_model = "sink";
        auto sink = s_.net_->add_module(h->second.node, "sink", process::ModuleKind::Processor, a);
        if (!sink) return err(l, "the sink module could not be created");
        if (!s_.net_->add_stream(h->second.module, *sink,
                                 process::StreamAttrs{.src_index = h->second.higher_out_strm, .dest_index = 0})) {
            return err(l, "the sink could not be connected to the AAL");
        }
        s_.sinks_.emplace(w[1], *sink);
        return {};
    }
};

// ---- Scenario ---------------------------------------------------------------------------------
Scenario::Scenario() = default;

Scenario::~Scenario() {
    // The builder's setups are keyed by this network's address; give them back before the
    // network itself goes away.
    builder_.reset();
    if (net_ != nullptr) clear_atm_setups_for(*net_);
}

std::expected<std::unique_ptr<Scenario>, ScenarioError> Scenario::parse(std::string_view text) {
    auto s = std::unique_ptr<Scenario>(new Scenario());
    ScenarioParser p(*s);
    if (auto e = p.run(text); !e) return std::unexpected(e.error());
    return s;
}

std::expected<std::unique_ptr<Scenario>, ScenarioError> Scenario::load(const std::string& path) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (f == nullptr) return std::unexpected(ScenarioError{0, std::format("cannot open \"{}\"", path)});
    std::string text;
    char buf[4096];
    while (const std::size_t n = std::fread(buf, 1, sizeof buf, f)) text.append(buf, n);
    const bool bad = std::ferror(f) != 0;
    (void)std::fclose(f);
    if (bad) return std::unexpected(ScenarioError{0, std::format("cannot read \"{}\"", path)});
    return parse(text);
}

std::size_t Scenario::run() {
    if (net_ == nullptr) return 0;
    (void)net_->run_until(SimTime::from_seconds(duration_));
    return net_->errors().size();
}

const AtmSwitchProcess* Scenario::switch_process(const std::string& name) const {
    auto it = switches_.find(name);
    if (it == switches_.end() || net_ == nullptr) return nullptr;
    return switch_process_of(*net_, it->second.module);
}

const AtmUniProcess* Scenario::host_process(const std::string& name) const {
    auto it = hosts_.find(name);
    if (it == hosts_.end() || net_ == nullptr) return nullptr;
    return uni_process_of(*net_, it->second.module);
}

process::ObjId Scenario::sink_module(const std::string& name) const {
    auto it = sinks_.find(name);
    return it == sinks_.end() ? process::kInvalidObjId : it->second;
}

process::ObjId Scenario::source_module(const std::string& name) const {
    auto it = sources_.find(name);
    return it == sources_.end() ? process::kInvalidObjId : it->second;
}

std::vector<std::string> Scenario::switch_names() const {
    std::vector<std::string> v;
    for (const auto& [name, sw] : switches_) v.push_back(name);
    return v;
}

kernel::PartitionId Scenario::partition_of(const std::string& name) const {
    if (net_ == nullptr) return 0;
    if (auto it = switches_.find(name); it != switches_.end()) return net_->partition_of_node(it->second.node);
    if (auto it = hosts_.find(name); it != hosts_.end()) return net_->partition_of_node(it->second.node);
    return 0;
}

std::vector<std::string> Scenario::host_names() const {
    std::vector<std::string> v;
    for (const auto& [name, h] : hosts_) v.push_back(name);
    return v;
}

}  // namespace netlab::atm
