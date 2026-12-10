#pragma once
// Shared fixtures: a recording ForwardHost and the one-node data-plane bench the push/pop/swap
// tests use. Nothing here models anything; it only stands in for the rest of the node.
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "netlab/ip/formats.hpp"
#include "netlab/mpls/forward.hpp"
#include "netlab/mpls/shim.hpp"
#include "netlab/packet/format.hpp"
#include "netlab/rng/generator.hpp"

namespace netlab::mpls::testing {

struct Sent {
    packet::Packet pk;
    std::int32_t iface = 0;
    netaddr::Ipv4Address next_hop{};
    std::int32_t traffic_class = 0;
};

struct Dropped {
    std::string reason;
};

class RecordingHost : public ForwardHost {
public:
    explicit RecordingHost(SimTime t = SimTime{}, std::uint64_t seed = 7) : now_(t), rng_(seed, 1, 0) {}

    SimTime now() const override { return now_; }
    void set_now(SimTime t) { now_ = t; }
    double uniform() override { return next_uniform.has_value() ? *next_uniform : rng_.uniform01(); }

    void deliver_to_ip(packet::Packet pk, std::int32_t instrm) override {
        to_ip.push_back(std::move(pk));
        to_ip_strm.push_back(instrm);
    }
    void forward_on_interface(packet::Packet pk, std::int32_t iface, netaddr::Ipv4Address next_hop,
                              std::int32_t traffic_class) override {
        sent.push_back(Sent{std::move(pk), iface, next_hop, traffic_class});
    }
    void discard(packet::Packet pk, std::string_view reason) override {
        (void)pk;
        drops.push_back(Dropped{std::string(reason)});
    }
    void stats_in(const Nhlfe& n, std::uint64_t bits) override {
        (void)n;
        in_bits += bits;
        ++in_pkts;
    }
    void stats_out(const Nhlfe& n, std::uint64_t bits, SimTime delay) override {
        (void)n;
        out_bits += bits;
        ++out_pkts;
        last_out_delay = delay;
    }

    std::optional<double> next_uniform;
    std::vector<Sent> sent;
    std::vector<packet::Packet> to_ip;
    std::vector<std::int32_t> to_ip_strm;
    std::vector<Dropped> drops;
    std::uint64_t in_bits = 0, out_bits = 0, in_pkts = 0, out_pkts = 0;
    SimTime last_out_delay{};

private:
    SimTime now_;
    rng::Rng rng_;
};

// A bench with one node, one label space and a packet factory. The packet carries the IP
// datagram format, because the shim header is a field of that format.
class Bench {
public:
    Bench() {
        ip::register_formats(formats_);
        dgram_ = formats_.find(ip::fmt_name::dgram_v4);
        nd.node_name = "R1";
        nd.spaces.set_global(true);
        nd.spaces.handle_get(0);
        nd.ifaces[0].status = true;
        nd.ifaces[1].status = true;
    }

    LabelSpace& ls() { return nd.spaces.handle_get(0); }
    PathList& paths() { return paths_; }
    void use_paths() { nd.paths = &paths_; }

    // An unlabelled datagram of `bits` own size.
    packet::Packet datagram(std::uint64_t bits = 1000) {
        packet::Packet pk = packet::Packet::create(ids_, host.now(), dgram_);
        pk.set_abstract_size(bits);
        return pk;
    }
    // A labelled datagram: `bits` own size plus 32 bits per entry.
    packet::Packet labelled(const LabelStack& stack, std::uint64_t bits = 1000) {
        packet::Packet pk = datagram(bits);
        shim_set(pk, stack);
        mpls_info_set(pk, host.now());
        return pk;
    }

    std::int32_t add_nhlfe(std::int32_t out_label, std::int32_t out_iface, std::string lsp = "L1",
                           netaddr::Ipv4Address next_hop = netaddr::Ipv4Address{10, 0, 0, 2}) {
        Nhlfe n;
        n.outgoing_label = out_label;
        n.outgoing_interface = out_iface;
        n.next_hop_address = next_hop;
        n.lsp_name = std::move(lsp);
        return ls().nhlfe_add(std::move(n));
    }

    NodeData nd;
    RecordingHost host;

private:
    packet::FormatRegistry formats_;
    std::shared_ptr<const packet::Format> dgram_;
    packet::PacketIdGenerator ids_{0};
    PathList paths_;
};

}  // namespace netlab::mpls::testing
