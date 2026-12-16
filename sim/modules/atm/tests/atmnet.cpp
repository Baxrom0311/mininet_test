#include "atmnet.hpp"

#include <format>

namespace netlab::atm::testing {

std::string ScenarioResult::signature() const {
    std::string s;
    for (const FlowResult& f : flows) {
        s += std::format("{}:{}/{}/{}/{}/{};", f.name, f.sdus_sent, f.sdus_delivered, f.cells_sent,
                         f.cells_received, f.reassembly_errors);
        // Every sample, exactly: a determinism claim about aggregate counts alone would miss a
        // reordering that leaves the totals intact.
        for (const process::Sample& v : f.sink_delays) s += std::format("d{}={:a};", v.time.ps(), v.value);
        for (const process::Sample& v : f.cell_delays) s += std::format("c{}={:a};", v.time.ps(), v.value);
    }
    for (std::size_t i = 0; i < switch_ports.size(); ++i) {
        for (std::size_t p = 0; p < switch_ports[i].size(); ++p) {
            const AtmSwitch::PortCounters& c = switch_ports[i][p];
            s += std::format("s{}p{}:{}/{}/{}/{}/{}/{}/{}/{}/{}/{};", i, p, c.cells_rcvd, c.bits_rcvd, c.cells_sent,
                             c.bits_sent, c.cells_dropped, c.bits_dropped, c.unknown_vc, c.released_vc,
                             c.upc_discards, c.upc_tags);
        }
    }
    for (std::size_t i = 0; i < kServiceCategoryCount; ++i) {
        s += std::format("clr{}={:a};", i, clr[i]);
        for (const process::Sample& v : class_cell_delay[i]) s += std::format("D{}@{}={:a};", i, v.time.ps(), v.value);
        for (const process::Sample& v : class_cell_cdv[i]) s += std::format("V{}@{}={:a};", i, v.time.ps(), v.value);
    }
    for (std::uint32_t b : switch_backlog) s += std::format("bl{};", b);
    s += std::format("err={};lf={};ev={};", errors, link_failures, events);
    return s;
}

std::string ScenarioResult::full_signature() const {
    std::string s = signature();
    for (std::size_t i = 0; i < clr_per_switch.size(); ++i) {
        for (std::size_t c = 0; c < kServiceCategoryCount; ++c) {
            s += std::format("S{}clr{}={:a};", i, c, clr_per_switch[i][c]);
        }
    }
    for (const auto& [key, samples] : all_stats) {
        s += std::format("[{}]n={};", key, samples.size());
        for (const process::Sample& v : samples) s += std::format("{}={:a};", v.time.ps(), v.value);
    }
    for (const std::string& v : vc_counters) s += v + ";";
    // `node_partitions` is deliberately NOT in here: which partition a node sits in is exactly
    // what the partition count changes. It is reported separately so a test can assert the
    // spread.
    s += std::format("lc={};", late_cancels);
    return s;
}

ScenarioResult run_scenario(const ScenarioConfig& cfg) {
    clear_atm_setups();
    process::Network net({.seed = cfg.seed,
                          .partitions = cfg.partitions,
                          .threads = cfg.threads,
                          .end_lookahead = cfg.end_lookahead});
    process::models::register_std_models(net.models());
    AtmBuilder b(net);

    // Partition assignment is a pure function of the node's place in the chain, so adding
    // partitions never moves a node to a different *logical* position.
    auto part = [&](std::uint32_t i) -> kernel::PartitionId {
        return cfg.partitions <= 1 ? 0u : static_cast<kernel::PartitionId>(i % cfg.partitions);
    };

    std::size_t link_failures = 0;
    auto link = [&](const AtmPort& x, const AtmPort& y) {
        if (!b.connect(x, y, cfg.link_delay)) ++link_failures;
    };

    SwitchOptions so;
    so.rate_bps = cfg.switch_rate;
    so.buffer_cells = cfg.switch_buffer_cells;
    so.scheme = cfg.scheme;
    so.thresholds = cfg.thresholds;
    so.delays = cfg.delays;

    // Switch 0 has one port per flow plus one uplink; the rest have two ports.
    std::vector<SwitchNode> sws;
    const int nflows = static_cast<int>(cfg.flows.size());
    for (int i = 0; i < cfg.switches; ++i) {
        const int ports = i == 0 ? nflows + 1 : 2;
        sws.push_back(b.add_switch(std::format("sw{}", i), ports, so, part(static_cast<std::uint32_t>(i + 1))));
    }
    for (int i = 0; i + 1 < cfg.switches; ++i) {
        const PortId up = i == 0 ? static_cast<PortId>(nflows) : 1;
        link(sws[static_cast<std::size_t>(i)].ports[static_cast<std::size_t>(up)],
             sws[static_cast<std::size_t>(i + 1)].ports[0]);
    }

    HostOptions ho;
    ho.rate_bps = cfg.link_rate;
    ho.buffer_cells = 10000;  // the host is never the bottleneck in these scenarios
    ho.thresholds.efci = 1.0;
    ho.thresholds.clp0_epd = 1.1;
    ho.thresholds.clp1_epd = 1.1;
    ho.thresholds.clp0_ppd = 1.1;
    ho.thresholds.clp1_ppd = 1.1;

    // The one destination host hangs off the last switch's last port.
    HostNode dst = b.add_host("dst", ho, part(static_cast<std::uint32_t>(cfg.switches + 1)));
    const PortId dst_port = cfg.switches == 1 ? static_cast<PortId>(nflows) : 1;
    link(dst.port, sws.back().ports[static_cast<std::size_t>(dst_port)]);

    process::ModuleAttrs ka;
    ka.process_model = "sink";
    const process::ObjId sink = *net.add_module(dst.node, "sink", process::ModuleKind::Processor, ka);
    (void)net.add_stream(dst.module, sink, process::StreamAttrs{.src_index = dst.higher_out_strm, .dest_index = 0});

    std::vector<HostNode> srcs;
    std::vector<process::ObjId> gens;
    for (int i = 0; i < nflows; ++i) {
        const Flow& f = cfg.flows[static_cast<std::size_t>(i)];
        HostNode h = b.add_host(std::format("src_{}", f.name), ho, part(static_cast<std::uint32_t>(i)));
        link(h.port, sws[0].ports[static_cast<std::size_t>(i)]);

        process::ModuleAttrs sa;
        sa.process_model = "simple_source";
        const process::ObjId gen = *net.add_module(h.node, "gen", process::ModuleKind::Processor, sa);
        net.set_attr(gen, "Packet Interarrival Time",
                     process::AttrValue{std::format("constant ({:.17g})", f.interarrival)});
        net.set_attr(gen, "Packet Size", process::AttrValue{std::format("constant ({})", f.sdu_bits)});
        net.set_attr(gen, "Start Time", process::AttrValue{f.start});
        net.set_attr(gen, "Stop Time", process::AttrValue{f.stop});
        (void)net.add_stream(gen, h.module,
                             process::StreamAttrs{.src_index = 0, .dest_index = h.higher_in_strm});

        // The PVC: host -> sw0 -> ... -> last switch -> dst. The VPI/VCI is rewritten at every
        // hop so the test really exercises translation rather than a pass-through.
        std::vector<PvcHop> hops;
        std::uint32_t vpi = f.vpi, vci = f.vci;
        for (int s = 0; s < cfg.switches; ++s) {
            PvcHop hop;
            hop.sw = &sws[static_cast<std::size_t>(s)];
            hop.in_port = s == 0 ? static_cast<PortId>(i) : 0;
            hop.out_port = (s + 1 == cfg.switches) ? dst_port : (s == 0 ? static_cast<PortId>(nflows) : 1);
            hop.in_vpi = vpi;
            hop.in_vci = vci;
            vpi = vpi + 1;
            vci = vci + 10;
            hop.out_vpi = vpi;
            hop.out_vci = vci;
            hops.push_back(hop);
        }
        if (!b.add_pvc(h, dst, hops, f.category, f.contract, nullptr, f.weight)) return {};
        srcs.push_back(h);
        gens.push_back(gen);
    }
    for (const auto& [name, value] : cfg.switch_attrs)
        for (const SwitchNode& sw : sws) net.set_attr(sw.module, name, value);
    for (const auto& [name, value] : cfg.host_attrs) {
        net.set_attr(dst.module, name, value);
        for (const HostNode& h : srcs) net.set_attr(h.module, name, value);
    }

    b.commit();

    (void)net.run_until(SimTime::from_seconds(cfg.horizon));

    ScenarioResult r;
    r.errors = net.errors().size();
    r.link_failures = link_failures;
    r.events = net.sim().events_executed();
    r.windows = net.sim().windows_executed();
    r.max_outbox = net.sim().max_outbox_events();
    r.late_cancels = net.late_cancels();
    for (int i = 0; i < nflows; ++i) {
        FlowResult fr;
        fr.name = cfg.flows[static_cast<std::size_t>(i)].name;
        if (const AtmUniProcess* p = uni_process_of(net, srcs[static_cast<std::size_t>(i)].module)) {
            fr.sdus_sent = p->sdus_sent();
            fr.cells_sent = p->cells_sent();
        }
        r.flows.push_back(std::move(fr));
    }
    if (const AtmUniProcess* p = uni_process_of(net, dst.module)) {
        // One destination host for every flow, so its totals belong to the scenario rather than
        // to one flow; they are recorded on the first flow's row.
        if (!r.flows.empty()) {
            r.flows.front().sdus_delivered = p->sdus_delivered();
            r.flows.front().cells_received = p->cells_received();
            r.flows.front().reassembly_errors = p->reassembly_errors();
        }
    }
    if (const auto* d = net.local_stat(sink, "Traffic Sink.End-to-End Delay (seconds)")) {
        if (!r.flows.empty()) r.flows.front().sink_delays = *d;
    }
    if (const auto* d = net.local_stat(dst.module, std::string(stat::cell_delay))) {
        if (!r.flows.empty()) r.flows.front().cell_delays = *d;
    }
    r.global_cell_delay = net.global_stat(stat::cell_delay);
    r.global_cell_cdv = net.global_stat(stat::cell_delay_variation);
    r.global_aal5_delay = net.global_stat(stat::aal5_delay);
    r.global_aal5_dv = net.global_stat(stat::aal5_delay_variation);
    for (std::size_t c = 0; c < kServiceCategoryCount; ++c) {
        if (const auto* d = net.local_stat(dst.module, std::string(stat::class_cell_delay[c])))
            r.class_cell_delay[c] = *d;
        if (const auto* d = net.local_stat(dst.module, std::string(stat::class_cell_delay_variation[c])))
            r.class_cell_cdv[c] = *d;
    }
    for (const SwitchNode& s : sws) {
        std::vector<AtmSwitch::PortCounters> ports;
        if (const AtmSwitchProcess* p = switch_process_of(net, s.module)) {
            for (std::size_t q = 0; q < p->fabric().port_count(); ++q) {
                ports.push_back(p->fabric().counters(static_cast<PortId>(q)));
            }
            for (std::size_t c = 0; c < kServiceCategoryCount; ++c) {
                r.clr[c] = p->fabric().clr().ratio(static_cast<ServiceCategory>(c));
            }
            // The fabric counts a cell as sent when the port takes it off the queue, so a cell
            // still being clocked out is already in cells_sent and must not be counted here.
            std::uint32_t backlog = 0;
            for (std::size_t q = 0; q < p->fabric().port_count(); ++q) {
                backlog += p->fabric().queues(static_cast<PortId>(q)).used_cells();
            }
            r.switch_backlog.push_back(backlog);
        }
        r.switch_ports.push_back(std::move(ports));
    }

    // Every statistic series of every switch and every host, by name and dimension index, plus
    // every global series. The hand-picked list above covers the host's cell-delay statistics
    // only; the eleven switch statistics were in no signature at all before this.
    auto collect = [&](process::ObjId mod, std::string_view owner, std::string_view name, int index) {
        if (const auto* d = net.local_stat(mod, name, index)) {
            r.all_stats.emplace_back(std::format("{}|{}|{}", owner, name, index), *d);
        }
    };
    for (std::size_t i = 0; i < sws.size(); ++i) {
        const std::string owner = std::format("sw{}", i);
        const AtmSwitchProcess* p = switch_process_of(net, sws[i].module);
        const int nports = p != nullptr ? static_cast<int>(p->fabric().port_count()) : 0;
        for (std::string_view name : stat::switch_statistics) {
            collect(sws[i].module, owner, name, process::kStatIndexNone);
            for (int q = 0; q < nports; ++q) collect(sws[i].module, owner, name, q);
        }
        if (p != nullptr) {
            std::array<double, kServiceCategoryCount> row{};
            for (std::size_t c = 0; c < kServiceCategoryCount; ++c) {
                row[c] = p->fabric().clr().ratio(static_cast<ServiceCategory>(c));
            }
            r.clr_per_switch.push_back(row);
            for (int q = 0; q < nports; ++q) {
                for (const auto& vc : p->fabric().queues(static_cast<PortId>(q)).vc_counters()) {
                    r.vc_counters.push_back(std::format("{}p{}c{}:{}/{}/{}/{}/{}", owner, q, vc.conn_ref,
                                                        vc.cells_in, vc.cells_out, vc.dropped, vc.peak_cells,
                                                        vc.delay_samples));
                }
            }
        }
    }
    const auto host_stats = [&](process::ObjId mod, std::string_view owner) {
        for (std::string_view name : {stat::cell_delay, stat::cell_delay_variation, stat::aal5_delay,
                                      stat::aal5_delay_variation}) {
            collect(mod, owner, name, process::kStatIndexNone);
        }
        for (std::size_t c = 0; c < kServiceCategoryCount; ++c) {
            collect(mod, owner, stat::class_cell_delay[c], process::kStatIndexNone);
            collect(mod, owner, stat::class_cell_delay_variation[c], process::kStatIndexNone);
        }
    };
    host_stats(dst.module, "dst");
    for (std::size_t i = 0; i < srcs.size(); ++i) host_stats(srcs[i].module, std::format("src{}", i));
    for (const std::string& name : net.global_stat_names()) {
        r.all_stats.emplace_back(std::format("(global)|{}|-1", name), net.global_stat(name));
    }
    for (const SwitchNode& sn : sws) r.node_partitions.push_back(net.partition_of_node(sn.node));
    r.node_partitions.push_back(net.partition_of_node(dst.node));
    for (const HostNode& hn : srcs) r.node_partitions.push_back(net.partition_of_node(hn.node));
    return r;
}

}  // namespace netlab::atm::testing
