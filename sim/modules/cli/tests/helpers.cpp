#include "helpers.hpp"

#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <fstream>
#include <iterator>
#include <sstream>
#include <system_error>

#include "json_codec.hpp"
#include "netlab/cli/format.hpp"

namespace netlab::cli::test {
namespace {

std::atomic<std::uint64_t> g_counter{0};

model::NodeModel station(std::string name, std::string process_model, std::vector<model::AttrDef> proc_attrs,
                         std::vector<model::NamedValue> proc_values) {
    model::NodeModel nm;
    nm.name = std::move(name);
    nm.modules.push_back(model::Module{"proc", model::ModuleKind::Processor, std::move(process_model),
                                        std::move(proc_values)});
    nm.modules.push_back(model::Module{"tx", model::ModuleKind::Transmitter, "", {}});
    nm.modules.push_back(model::Module{"rx", model::ModuleKind::Receiver, "", {}});
    nm.connections.push_back(model::Connection{"proc_tx", model::ConnKind::Stream, "proc", 0, "tx", 0, "", ""});
    nm.connections.push_back(model::Connection{"rx_proc", model::ConnKind::Stream, "rx", 0, "proc", 0, "", ""});
    (void)proc_attrs;
    return nm;
}

model::ProcessModel source_process(double interarrival_s, std::int64_t size_bits,
                                   std::int64_t packet_count = 0) {
    model::ProcessModel pm;
    pm.name = "builtin.source";
    pm.description = "periodic source";
    auto start = model::AttrDef::make("start time", model::ValueKind::Double, model::Value::real(0.0));
    start.promoted = true;
    auto gap = model::AttrDef::make("interarrival time", model::ValueKind::Double, model::Value::real(interarrival_s));
    gap.promoted = true;
    auto size = model::AttrDef::make("packet size", model::ValueKind::Int, model::Value::integer(size_bits));
    size.promoted = true;
    auto count = model::AttrDef::make("packet count", model::ValueKind::Int,
                                      model::Value::integer(packet_count));
    count.promoted = true;
    pm.attributes = {std::move(start), std::move(gap), std::move(size), std::move(count)};
    return pm;
}

model::ProcessModel simple_process(std::string name) {
    model::ProcessModel pm;
    pm.name = std::move(name);
    return pm;
}

// `simplex` is declared (and promoted) so the instance can set it: a chain of stations with one
// transmitter and one receiver each can only be wired with simplex links, since a duplex link
// claims a transceiver pair at both ends.
model::LinkModel ptp_link(bool simplex, double ber = 0.0) {
    model::LinkModel lm;
    lm.name = "demo_ptp";
    lm.kind = model::LinkKind::PointToPoint;
    lm.rate_bps = 1e6;
    lm.delay = SimTime::from_ms(1);
    if (ber > 0) {
        lm.error_kind = model::ErrorKind::BitErrorRate;
        lm.error_rate = ber;
    }
    auto sx = model::AttrDef::make("simplex", model::ValueKind::Bool, model::Value::boolean(simplex));
    sx.promoted = true;
    lm.attributes = {std::move(sx)};
    return lm;
}

}  // namespace

TempDir::TempDir(std::string_view tag) {
    const auto n = g_counter.fetch_add(1);
    std::string name = "netlab_cli_test_";
    name += tag;
    name += '_';
    name += std::to_string(static_cast<long long>(::getpid()));
    name += '_';
    name += std::to_string(n);
    path_ = std::filesystem::temp_directory_path() / name;
    std::error_code ec;
    std::filesystem::remove_all(path_, ec);
    std::filesystem::create_directories(path_, ec);
}

TempDir::~TempDir() {
    std::error_code ec;
    std::filesystem::remove_all(path_, ec);
}

CliResult run_cli(std::vector<std::string> args) { return run_cli(std::move(args), Registry::global()); }

CliResult run_cli(std::vector<std::string> args, const Registry& reg) {
    std::vector<std::string_view> views;
    views.reserve(args.size());
    for (const auto& a : args) views.emplace_back(a);
    std::ostringstream out, err;
    Streams io{out, err};
    CliResult r;
    r.code = dispatch(views, reg, io);
    r.out = out.str();
    r.err = err.str();
    return r;
}

model::Model chain_model(double interarrival_s, std::int64_t size_bits, std::uint64_t seed, double duration_s,
                         double ber, std::int64_t packet_count) {
    model::ModelBuilder b("chain");
    b.description("two stations, one point-to-point link");
    b.process_model(source_process(interarrival_s, size_bits, packet_count));
    b.process_model(simple_process("builtin.sink"));
    b.node_model(station("source_station", "builtin.source", {}, {}));
    b.node_model(station("sink_station", "builtin.sink", {}, {}));
    b.link_model(ptp_link(false, ber));
    b.node("n0", "source_station", {}, 0, 0);
    b.node("n1", "sink_station", {}, 1000, 0);
    b.link("l0", "demo_ptp", "n0", "n1");
    model::Scenario sc;
    sc.name = "base";
    sc.seed = seed;
    sc.duration = SimTime::from_seconds(duration_s);
    b.scenario(sc);
    auto m = b.build();
    return m ? *m : model::Model{};
}

model::Model line_model(std::size_t nodes, double interarrival_s, std::uint64_t seed, double duration_s,
                        double ber) {
    model::ModelBuilder b("line");
    b.process_model(source_process(interarrival_s, 1024));
    b.process_model(simple_process("builtin.sink"));
    b.process_model(simple_process("builtin.forwarder"));
    b.node_model(station("source_station", "builtin.source", {}, {}));
    b.node_model(station("relay_station", "builtin.forwarder", {}, {}));
    b.node_model(station("sink_station", "builtin.sink", {}, {}));
    b.link_model(ptp_link(true, ber));
    const std::size_t n = std::max<std::size_t>(nodes, 2);
    for (std::size_t i = 0; i < n; ++i) {
        const char* nm = i == 0 ? "source_station" : (i + 1 == n ? "sink_station" : "relay_station");
        b.node("n" + std::to_string(i), nm, {}, static_cast<double>(i) * 500.0, 0);
    }
    for (std::size_t i = 0; i + 1 < n; ++i)
        b.link("l" + std::to_string(i), "demo_ptp", "n" + std::to_string(i), "n" + std::to_string(i + 1));
    model::Scenario sc;
    sc.name = "base";
    sc.seed = seed;
    sc.duration = SimTime::from_seconds(duration_s);
    b.scenario(sc);
    auto m = b.build();
    return m ? *m : model::Model{};
}

std::string write_model(const model::Model& m, const std::filesystem::path& path) {
    if (path.extension() == ".json") {
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        f << model::json::to_json(m) << "\n";
        return path.string();
    }
    (void)model::write_file(m, path.string());
    return path.string();
}

std::vector<std::vector<std::string>> parse_csv(const std::string& text) {
    std::vector<std::vector<std::string>> rows;
    std::vector<std::string> row;
    std::string cur;
    bool quoted = false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (quoted) {
            if (c == '"' && i + 1 < text.size() && text[i + 1] == '"') {
                cur += '"';
                ++i;
            } else if (c == '"') {
                quoted = false;
            } else {
                cur += c;
            }
        } else if (c == '"') {
            quoted = true;
        } else if (c == ',') {
            row.push_back(cur);
            cur.clear();
        } else if (c == '\n') {
            row.push_back(cur);
            cur.clear();
            rows.push_back(row);
            row.clear();
        } else {
            cur += c;
        }
    }
    if (!cur.empty() || !row.empty()) {
        row.push_back(cur);
        rows.push_back(row);
    }
    return rows;
}

std::string read_text(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

std::vector<std::uint8_t> read_bytes(const std::filesystem::path& p) {
    const std::string s = read_text(p);
    return std::vector<std::uint8_t>(reinterpret_cast<const std::uint8_t*>(s.data()),
                                     reinterpret_cast<const std::uint8_t*>(s.data()) + s.size());
}

std::vector<std::string> list_files(const std::filesystem::path& dir) {
    std::vector<std::string> out;
    std::error_code ec;
    for (std::filesystem::recursive_directory_iterator it(dir, ec), end; it != end; it.increment(ec)) {
        if (ec) break;
        if (!it->is_regular_file(ec)) continue;
        out.push_back(std::filesystem::relative(it->path(), dir, ec).generic_string());
    }
    std::sort(out.begin(), out.end());
    return out;
}

bool dirs_identical(const std::filesystem::path& a, const std::filesystem::path& b, std::string& diff) {
    const auto fa = list_files(a);
    const auto fb = list_files(b);
    if (fa != fb) {
        diff = "file lists differ";
        return false;
    }
    for (const auto& rel : fa) {
        if (read_bytes(a / rel) != read_bytes(b / rel)) {
            diff = "contents differ: " + rel;
            return false;
        }
    }
    diff.clear();
    return true;
}

}  // namespace netlab::cli::test
