#pragma once
// Shared fixtures for the ATM tests: a format registry, a packet id generator and helpers that
// make an abstract SDU of a given octet count.
#include <memory>
#include <string>

#include "netlab/atm/aal5.hpp"
#include "netlab/atm/formats.hpp"
#include "netlab/packet/format.hpp"
#include "netlab/packet/packet.hpp"

namespace netlab::atm::test {

struct Fixture {
    packet::FormatRegistry reg;
    packet::PacketIdGenerator ids{0};
    SimTime now{};

    Fixture() { register_formats(reg); }

    std::shared_ptr<const packet::Format> cell_fmt() { return reg.find(fmt_name::cell); }
    std::shared_ptr<const packet::Format> pdu_fmt() { return reg.find(fmt_name::aal5_cpcs_pdu); }

    // An SDU with no format and an abstract size, which is what every higher layer of this tree
    // hands down.
    packet::Packet sdu(std::uint32_t octets) {
        return packet::Packet::abstract(ids, now, std::uint64_t{octets} * 8);
    }
};

// A format with one `bytes` field, so a test can build an SDU whose octets really exist and the
// CRC-32 path can be exercised.
inline std::shared_ptr<const packet::Format> byte_payload_format(packet::FormatRegistry& reg,
                                                                 const std::string& name,
                                                                 std::uint32_t octets) {
    if (auto f = reg.find(name)) return f;
    packet::FormatDef d;
    d.name = name;
    d.fields = {packet::FieldDef::bytes("data", octets * 8)};
    auto r = reg.add(std::move(d));
    return r ? *r : nullptr;
}

}  // namespace netlab::atm::test
