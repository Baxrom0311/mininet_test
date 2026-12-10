#include "netlab/atm/formats.hpp"

#include <string>

namespace netlab::atm {

namespace {
using packet::FieldDef;
using packet::FormatDef;

FormatDef cell_def() {
    FormatDef d;
    d.name = std::string(fmt_name::cell);
    d.fields = {
        FieldDef::uint_(std::string(cell_fd::gfc), 4),
        FieldDef::uint_(std::string(cell_fd::vpi), kVpiBits),
        FieldDef::uint_(std::string(cell_fd::vci), kVciBits),
        FieldDef::uint_(std::string(cell_fd::pt), 3),
        FieldDef::uint_(std::string(cell_fd::clp), 1),
        FieldDef::uint_(std::string(cell_fd::hec), 8),
        // Modelling fields: they carry where the cell came from and where it is going, and they
        // are declared with width 0 so they add nothing to the charged size.
        FieldDef::int_(std::string(cell_fd::port), 0),
        FieldDef::int_(std::string(cell_fd::input_vpi), 0),
        FieldDef::int_(std::string(cell_fd::input_vci), 0),
        FieldDef::int_(std::string(cell_fd::input_port), 0),
        FieldDef::packet(std::string(cell_fd::payload)),
    };
    return d;
}

FormatDef aal5_def() {
    FormatDef d;
    d.name = std::string(fmt_name::aal5_cpcs_pdu);
    d.fields = {
        FieldDef::packet(std::string(aal5_fd::payload)),
        FieldDef::uint_(std::string(aal5_fd::uu), 8),
        FieldDef::uint_(std::string(aal5_fd::cpi), 8),
        FieldDef::uint_(std::string(aal5_fd::length), 16),
        FieldDef::uint_(std::string(aal5_fd::crc), 32),
    };
    return d;
}

FormatDef rm_def() {
    FormatDef d;
    d.name = std::string(fmt_name::rm_cell);
    d.fields = {
        FieldDef::uint_(std::string(rm_fd::dir), 1), FieldDef::uint_(std::string(rm_fd::bn), 1),
        FieldDef::uint_(std::string(rm_fd::ci), 1),  FieldDef::uint_(std::string(rm_fd::ni), 1),
        FieldDef::real(std::string(rm_fd::er)),      FieldDef::real(std::string(rm_fd::ccr)),
        FieldDef::real(std::string(rm_fd::mcr)),
    };
    return d;
}

// Connection ICI: what the higher layer asks for, and what the AAL reports back.
FormatDef conn_ici_def() {
    FormatDef d;
    d.name = std::string(fmt_name::conn_ici);
    d.fields = {
        FieldDef::int_("conn_id", 0),   FieldDef::int_("vpi", 0),  FieldDef::int_("vci", 0),
        FieldDef::int_("category", 0),  FieldDef::int_("clp", 0),  FieldDef::int_("port", 0),
    };
    return d;
}

// AAL ICI: the CPCS-UU / CPI the sender wants, and the payload type of a segment.
FormatDef aal_ici_def() {
    FormatDef d;
    d.name = std::string(fmt_name::aal_ici);
    d.fields = {
        FieldDef::int_("uu", 0), FieldDef::int_("cpi", 0), FieldDef::int_("payload_type", 0),
        FieldDef::int_("conn_id", 0),
    };
    return d;
}

void add(packet::FormatRegistry& reg, FormatDef d) {
    if (reg.find(d.name) != nullptr) return;
    (void)reg.add(std::move(d));
}
}  // namespace

void register_formats(packet::FormatRegistry& reg) {
    add(reg, cell_def());
    add(reg, aal5_def());
    add(reg, rm_def());
    add(reg, conn_ici_def());
    add(reg, aal_ici_def());
}

packet::Packet make_cell(packet::PacketIdGenerator& ids, SimTime now,
                         const std::shared_ptr<const packet::Format>& fmt, const CellHeader& h,
                         packet::Packet segment) {
    packet::Packet pk = packet::Packet::create(ids, now, fmt);
    (void)write_cell(pk, h);
    if (segment.valid()) (void)pk.set_packet(cell_fd::payload, segment);
    // The cell is the charged unit: 424 bits, whatever the segment inside it declares.
    pk.set_abstract_size(kCellBits);
    return pk;
}

bool is_cell(const packet::Packet& pk) {
    return pk.valid() && pk.format() != nullptr && pk.format()->name() == fmt_name::cell;
}

std::optional<CellHeader> read_cell(const packet::Packet& pk) {
    if (!is_cell(pk)) return std::nullopt;
    CellHeader h;
    auto u = [&](std::string_view f, std::uint32_t& out) {
        if (auto v = pk.get_uint(f)) out = static_cast<std::uint32_t>(*v);
    };
    auto i = [&](std::string_view f, std::int32_t& out) {
        if (auto v = pk.get_int(f)) out = static_cast<std::int32_t>(*v);
    };
    u(cell_fd::gfc, h.gfc);
    u(cell_fd::vpi, h.vpi);
    u(cell_fd::vci, h.vci);
    u(cell_fd::pt, h.pt);
    std::uint32_t clp = 0;
    u(cell_fd::clp, clp);
    h.clp = clp != 0 ? Clp::Low : Clp::High;
    i(cell_fd::port, h.port);
    i(cell_fd::input_vpi, h.input_vpi);
    i(cell_fd::input_vci, h.input_vci);
    i(cell_fd::input_port, h.input_port);
    return h;
}

bool write_cell(packet::Packet& pk, const CellHeader& h) {
    if (!is_cell(pk)) return false;
    (void)pk.set_uint(cell_fd::gfc, h.gfc);
    (void)pk.set_uint(cell_fd::vpi, h.vpi);
    (void)pk.set_uint(cell_fd::vci, h.vci);
    (void)pk.set_uint(cell_fd::pt, h.pt);
    (void)pk.set_uint(cell_fd::clp, h.clp == Clp::Low ? 1u : 0u);
    (void)pk.set_int(cell_fd::port, h.port);
    (void)pk.set_int(cell_fd::input_vpi, h.input_vpi);
    (void)pk.set_int(cell_fd::input_vci, h.input_vci);
    (void)pk.set_int(cell_fd::input_port, h.input_port);
    return true;
}

std::string_view to_string(ServiceCategory c) {
    switch (c) {
        case ServiceCategory::Cbr: return "CBR";
        case ServiceCategory::RtVbr: return "rt-VBR";
        case ServiceCategory::NrtVbr: return "nrt-VBR";
        case ServiceCategory::Abr: return "ABR";
        case ServiceCategory::Ubr: return "UBR";
    }
    return "?";
}

std::string_view stat_tag(ServiceCategory c) {
    switch (c) {
        case ServiceCategory::Cbr: return "CBR";
        case ServiceCategory::RtVbr: return "RT_VBR";
        case ServiceCategory::NrtVbr: return "NRT_VBR";
        case ServiceCategory::Abr: return "ABR";
        case ServiceCategory::Ubr: return "UBR";
    }
    return "?";
}

}  // namespace netlab::atm
