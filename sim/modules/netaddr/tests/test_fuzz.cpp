// Hostile-input loops. The goal is "never crashes under ASan/UBSan, never reads past the
// input, and whatever is accepted round-trips". All randomness is a fixed-seed SplitMix64
// so failures reproduce.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "netlab/netaddr/checksum.hpp"
#include "netlab/netaddr/headers.hpp"
#include "netlab/netaddr/ids.hpp"
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/netaddr/ipv6.hpp"
#include "netlab/netaddr/mac.hpp"

using namespace netlab::netaddr;

namespace {

struct Rng {
    std::uint64_t s;
    std::uint64_t next() {
        std::uint64_t z = (s += 0x9e3779b97f4a7c15ULL);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31);
    }
    std::uint32_t below(std::uint32_t n) { return static_cast<std::uint32_t>(next() % n); }
};

constexpr char k_alphabet[] = "0123456789abcdefABCDEF:.-/%xX gz+ ";

std::string random_text(Rng& rng, std::size_t max_len) {
    std::string s;
    const std::size_t n = rng.below(static_cast<std::uint32_t>(max_len + 1));
    for (std::size_t i = 0; i < n; ++i) {
        if (rng.below(16) == 0) {
            s.push_back(static_cast<char>(rng.next() & 0xFF));  // arbitrary byte, including NUL
        } else {
            s.push_back(k_alphabet[rng.below(sizeof(k_alphabet) - 1)]);
        }
    }
    return s;
}

void mutate(Rng& rng, std::string& s) {
    const unsigned n = 1 + rng.below(3);
    for (unsigned k = 0; k < n; ++k) {
        switch (rng.below(4)) {
            case 0:
                if (!s.empty()) s[rng.below(static_cast<std::uint32_t>(s.size()))] = k_alphabet[rng.below(sizeof(k_alphabet) - 1)];
                break;
            case 1: s.insert(s.begin() + rng.below(static_cast<std::uint32_t>(s.size() + 1)), k_alphabet[rng.below(sizeof(k_alphabet) - 1)]); break;
            case 2:
                if (!s.empty()) s.erase(s.begin() + rng.below(static_cast<std::uint32_t>(s.size())));
                break;
            default:
                if (s.size() > 1) {
                    const auto i = rng.below(static_cast<std::uint32_t>(s.size()));
                    const auto j = rng.below(static_cast<std::uint32_t>(s.size()));
                    std::swap(s[i], s[j]);
                }
                break;
        }
    }
}

// Every text parser, with its round-trip invariant.
void feed_text(const std::string& s, std::size_t& accepted) {
    if (auto r = MacAddress::parse(s)) {
        ++accepted;
        CHECK(MacAddress::parse(r->to_chars().view()) == *r);
    }
    if (auto r = Ipv4Address::parse(s)) {
        ++accepted;
        CHECK(Ipv4Address::parse(r->to_chars().view()) == *r);
    }
    if (auto r = Ipv4Prefix::parse(s)) {
        ++accepted;
        CHECK(Ipv4Prefix::parse(r->to_chars().view()) == *r);
        CHECK(r->contains(r->network()));
        CHECK(r->length() <= 32);
    }
    (void)Ipv4Prefix::parse_exact(s);
    if (auto r = Ipv6Address::parse(s)) {
        ++accepted;
        CHECK(Ipv6Address::parse(r->to_chars().view()) == *r);
        CHECK(r->to_chars().size() <= 45);
    }
    if (auto r = Ipv6Prefix::parse(s)) {
        ++accepted;
        CHECK(Ipv6Prefix::parse(r->to_chars().view()) == *r);
        CHECK(r->length() <= 128);
    }
    (void)Ipv6Prefix::parse_exact(s);
    if (auto r = Port::parse(s)) {
        ++accepted;
        CHECK(Port::parse(r->to_chars().view()) == *r);
    }
    if (auto r = VlanId::parse(s)) {
        ++accepted;
        CHECK(r->value() <= 4095);
        CHECK(VlanId::parse(r->to_chars().view()) == *r);
    }
    if (auto r = Asn::parse(s)) {
        ++accepted;
        CHECK(Asn::parse(r->to_chars().view()) == *r);
        CHECK(Asn::parse(r->to_chars_asdot().view()) == *r);
    }
    if (auto r = RouterId::parse(s)) {
        ++accepted;
        CHECK(RouterId::parse(r->to_chars().view()) == *r);
    }
}

std::string random_valid_text(Rng& rng) {
    switch (rng.below(8)) {
        case 0: return MacAddress::from_uint64(rng.next()).to_string(static_cast<MacAddress::Style>(rng.below(6)));
        case 1: return Ipv4Address{static_cast<std::uint32_t>(rng.next())}.to_string();
        case 2: return Ipv4Prefix{Ipv4Address{static_cast<std::uint32_t>(rng.next())}, rng.below(33)}.to_string();
        case 3: {
            Ipv6Address::Groups g{};
            for (auto& x : g) x = rng.below(4) == 0 ? std::uint16_t{0} : static_cast<std::uint16_t>(rng.next());
            return Ipv6Address::from_groups(g).to_string();
        }
        case 4: return Ipv6Prefix{Ipv6Address{rng.next(), rng.next()}, rng.below(129)}.to_string();
        case 5: return Port{static_cast<std::uint16_t>(rng.next())}.to_string();
        case 6: return Asn{static_cast<std::uint32_t>(rng.next())}.to_chars_asdot().str();
        default: return VlanId{static_cast<std::uint16_t>(rng.below(4096))}.to_string();
    }
}

Bytes random_bytes(Rng& rng, std::size_t max_len) {
    Bytes b(rng.below(static_cast<std::uint32_t>(max_len + 1)));
    for (auto& x : b) x = std::byte{static_cast<std::uint8_t>(rng.next())};
    return b;
}

ByteView view(const Bytes& b) { return ByteView{b}; }

// Every decoder, with "decode(encode(decode(x))) == decode(x)" and, where the codec has a
// single canonical encoding, "encode(decode(x)) == x[0:header]".
void feed_bytes(const Bytes& data, std::size_t& accepted) {
    const ByteView v = view(data);
    if (auto h = EthernetHeader::decode(v)) {
        ++accepted;
        auto enc = h->encode();
        REQUIRE(enc);
        REQUIRE(enc->size() == h->encoded_size());
        CHECK(std::equal(enc->begin(), enc->end(), data.begin()));
        CHECK(EthernetHeader::decode(view(*enc)) == *h);
    }
    if (auto h = ArpPacket::decode(v)) {
        ++accepted;
        auto enc = h->encode();
        REQUIRE(enc);
        CHECK(std::equal(enc->begin(), enc->end(), data.begin()));
    }
    if (auto h = Ipv4Header::decode(v, false)) {
        ++accepted;
        // Re-emitting the received checksum reproduces the input bytes exactly.
        auto same = h->encode(h->header_checksum);
        REQUIRE(same);
        REQUIRE(same->size() == h->header_length());
        CHECK(std::equal(same->begin(), same->end(), data.begin()));
        auto again = Ipv4Header::decode(view(*same), false);
        REQUIRE(again);
        CHECK(*again == *h);
        // Plain encode recomputes: the verifying decoder must accept it, and its stored checksum
        // is the field-wise computation.
        auto good = h->encode();
        REQUIRE(good);
        auto verified = Ipv4Header::decode(view(*good), true);
        REQUIRE(verified);
        CHECK(verified->header_checksum == h->compute_checksum());
        // The verifying decoder accepts the input iff the received checksum is the computed one.
        CHECK(Ipv4Header::decode(v, true).has_value() == (h->header_checksum == h->compute_checksum()));
    }
    (void)Ipv4Header::decode(v, true);
    if (auto h = Ipv6Header::decode(v)) {
        ++accepted;
        auto enc = h->encode();
        REQUIRE(enc);
        CHECK(std::equal(enc->begin(), enc->end(), data.begin()));
    }
    if (auto h = IcmpHeader::decode(v)) {
        ++accepted;
        netlab::packet::BitWriter w;
        REQUIRE(h->encode_into(w));
        const Bytes enc = w.take();
        CHECK(std::equal(enc.begin(), enc.end(), data.begin()));
    }
    (void)icmpv4_checksum_valid(v);
    (void)icmpv6_checksum_valid(v, Ipv6Address::loopback(), Ipv6Address::loopback());
    if (auto h = UdpHeader::decode(v)) {
        ++accepted;
        auto enc = h->encode();
        REQUIRE(enc);
        CHECK(std::equal(enc->begin(), enc->end(), data.begin()));
    }
    if (auto h = TcpHeader::decode(v)) {
        ++accepted;
        auto enc = h->encode();
        REQUIRE(enc);
        CHECK(enc->size() == h->encoded_size());
        CHECK(enc->size() % 4 == 0);
        auto again = TcpHeader::decode(view(*enc));
        REQUIRE(again);
        CHECK(*again == *h);
        // The wire header length is what the data offset says, never past the input, and the
        // canonical size never exceeds it (NOPs and early End-of-Options only shrink it).
        auto seg = TcpHeader::decode_segment(v);
        REQUIRE(seg);
        CHECK(seg->header == *h);
        CHECK(seg->header_length == (std::to_integer<std::size_t>(data[12]) >> 4) * 4);
        CHECK(seg->header_length <= data.size());
        CHECK(seg->header_length + seg->payload.size() == data.size());
        CHECK(h->encoded_size() <= seg->header_length);
        // The word-aligned layout decodes to the same header when it fits.
        if (h->options.raw_size(TcpOptionLayout::word_aligned) <= 40) {
            auto wa = h->encode(TcpOptionLayout::word_aligned);
            REQUIRE(wa);
            CHECK(wa->size() == h->encoded_size(TcpOptionLayout::word_aligned));
            CHECK(TcpHeader::decode(view(*wa)) == *h);
        }
    }
    (void)tcp_checksum_valid(v, Ipv4Address::loopback(), Ipv4Address::loopback());
    (void)udp_checksum_valid(v, Ipv4Address::loopback(), Ipv4Address::loopback());
    if (auto o = decode_tcp_options(v)) {
        if (o->raw_size() <= 40) {
            auto enc = encode_tcp_options(*o);
            REQUIRE(enc);
            CHECK(decode_tcp_options(view(*enc)) == *o);
        }
    }
    (void)ethernet_fcs_valid(v);
    (void)internet_checksum(v);
    (void)crc32_ieee(v);
}

Bytes random_valid_header(Rng& rng) {
    switch (rng.below(5)) {
        case 0: {
            TcpHeader h;
            h.src_port = Port{static_cast<std::uint16_t>(rng.next())};
            h.dst_port = Port{static_cast<std::uint16_t>(rng.next())};
            h.seq = static_cast<std::uint32_t>(rng.next());
            h.ack = static_cast<std::uint32_t>(rng.next());
            h.flags = static_cast<std::uint16_t>(rng.next() & 0x1FF);
            h.window = static_cast<std::uint16_t>(rng.next());
            if (rng.below(2)) h.options.mss = static_cast<std::uint16_t>(rng.next());
            if (rng.below(2)) h.options.sack_permitted = true;
            if (rng.below(2)) h.options.window_scale = static_cast<std::uint8_t>(rng.below(15));
            if (rng.below(2)) h.options.timestamps = TcpTimestamps{static_cast<std::uint32_t>(rng.next()), static_cast<std::uint32_t>(rng.next())};
            const unsigned nsack = rng.below(h.options.timestamps ? 3 : 4);
            for (unsigned i = 0; i < nsack; ++i) h.options.sack.push_back({static_cast<std::uint32_t>(rng.next()), static_cast<std::uint32_t>(rng.next())});
            auto e = h.encode();
            if (e) return *e;
            h.options.sack.clear();
            return *h.encode();
        }
        case 1: {
            Ipv4Header h;
            h.dscp = static_cast<std::uint8_t>(rng.below(64));
            h.ecn = static_cast<std::uint8_t>(rng.below(4));
            h.identification = static_cast<std::uint16_t>(rng.next());
            h.dont_fragment = rng.below(2) == 1;
            h.fragment_offset = static_cast<std::uint16_t>(rng.below(0x2000));
            h.ttl = static_cast<std::uint8_t>(rng.next());
            h.protocol = static_cast<std::uint8_t>(rng.next());
            h.src = Ipv4Address{static_cast<std::uint32_t>(rng.next())};
            h.dst = Ipv4Address{static_cast<std::uint32_t>(rng.next())};
            h.options = random_bytes(rng, 40);
            h.total_length = static_cast<std::uint16_t>(h.header_length() + rng.below(1400));
            return *h.encode();
        }
        case 2: {
            EthernetHeader h;
            h.dst = MacAddress::from_uint64(rng.next());
            h.src = MacAddress::from_uint64(rng.next());
            h.ethertype = static_cast<std::uint16_t>(rng.next());
            if (rng.below(2)) h.vlan = VlanTag{static_cast<std::uint8_t>(rng.below(8)), rng.below(2) == 1, VlanId{static_cast<std::uint16_t>(rng.below(4096))}};
            return *h.encode();
        }
        case 3: {
            Ipv6Header h;
            h.traffic_class = static_cast<std::uint8_t>(rng.next());
            h.flow_label = static_cast<std::uint32_t>(rng.next() & 0xFFFFF);
            h.payload_length = static_cast<std::uint16_t>(rng.next());
            h.next_header = static_cast<std::uint8_t>(rng.next());
            h.hop_limit = static_cast<std::uint8_t>(rng.next());
            h.src = Ipv6Address{rng.next(), rng.next()};
            h.dst = Ipv6Address{rng.next(), rng.next()};
            return *h.encode();
        }
        default: {
            ArpPacket p;
            p.opcode = static_cast<std::uint16_t>(rng.below(3));
            p.sender_mac = MacAddress::from_uint64(rng.next());
            p.sender_ip = Ipv4Address{static_cast<std::uint32_t>(rng.next())};
            p.target_mac = MacAddress::from_uint64(rng.next());
            p.target_ip = Ipv4Address{static_cast<std::uint32_t>(rng.next())};
            return *p.encode();
        }
    }
}

}  // namespace

TEST_CASE("fuzz: random text never crashes any parser and accepted values round-trip") {
    Rng rng{0x72616E646F6D7478ULL};
    std::size_t accepted = 0;
    for (int i = 0; i < 40000; ++i) feed_text(random_text(rng, 48), accepted);
    // Random text is almost never valid; the invariant checks above are what matter.
    CHECK(accepted < 4000);
}

TEST_CASE("fuzz: mutated valid text") {
    Rng rng{0x6D75746174656431ULL};
    std::size_t accepted = 0;
    for (int i = 0; i < 40000; ++i) {
        std::string s = random_valid_text(rng);
        feed_text(s, accepted);  // the unmutated form must be accepted by at least one parser
        mutate(rng, s);
        feed_text(s, accepted);
    }
    CHECK(accepted >= 40000);
}

TEST_CASE("fuzz: random bytes never crash any decoder") {
    Rng rng{0x6279746573000001ULL};
    std::size_t accepted = 0;
    for (int i = 0; i < 30000; ++i) feed_bytes(random_bytes(rng, 80), accepted);
    CHECK(accepted > 0);
}

TEST_CASE("fuzz: corrupted valid headers") {
    Rng rng{0x636F727275707431ULL};
    std::size_t accepted = 0;
    for (int i = 0; i < 30000; ++i) {
        Bytes b = random_valid_header(rng);
        feed_bytes(b, accepted);
        const unsigned flips = 1 + rng.below(4);
        for (unsigned k = 0; k < flips && !b.empty(); ++k) {
            switch (rng.below(4)) {
                case 0: b[rng.below(static_cast<std::uint32_t>(b.size()))] = std::byte{static_cast<std::uint8_t>(rng.next())}; break;
                case 1: b[rng.below(static_cast<std::uint32_t>(b.size()))] ^= std::byte{static_cast<std::uint8_t>(1u << rng.below(8))}; break;
                case 2: b.resize(rng.below(static_cast<std::uint32_t>(b.size() + 1))); break;  // truncate
                default: b.push_back(std::byte{static_cast<std::uint8_t>(rng.next())}); break;
            }
        }
        feed_bytes(b, accepted);
    }
    CHECK(accepted >= 30000);
}
