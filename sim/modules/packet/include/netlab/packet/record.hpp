#pragma once
#include <cstdint>
#include <memory>
#include <memory_resource>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/packet/value.hpp"

namespace netlab::packet {

// Typed field storage for one Format: the shared core of Packet headers and ICIs.
class Record {
public:
    Record() = default;
    explicit Record(std::shared_ptr<const Format> fmt,
                    std::pmr::memory_resource* res = std::pmr::get_default_resource());
    Record(const Record& o)
        : fmt_(o.fmt_), values_(o.values_, o.values_.get_allocator()), set_(o.set_, o.set_.get_allocator()) {}
    Record(Record&&) = default;
    Record& operator=(const Record&) = default;
    Record& operator=(Record&&) = default;

    const std::shared_ptr<const Format>& format() const { return fmt_; }
    std::pmr::memory_resource* resource() const { return values_.get_allocator().resource(); }

    Status set_uint(std::string_view f, std::uint64_t v);
    Status set_int(std::string_view f, std::int64_t v);
    Status set_double(std::string_view f, double v);
    Status set_string(std::string_view f, std::string v);
    Status set_bytes(std::string_view f, Bytes v);
    Status set_packet(std::string_view f, const Packet& v);

    Result<std::uint64_t> get_uint(std::string_view f) const;
    Result<std::int64_t> get_int(std::string_view f) const;
    Result<double> get_double(std::string_view f) const;
    Result<std::string> get_string(std::string_view f) const;
    Result<Bytes> get_bytes(std::string_view f) const;
    Result<Packet> get_packet(std::string_view f) const;
    // The byte count of a `bytes` field without copying its value: a caller that only needs the
    // length (MPLS reads the shim header's depth on every forwarded packet) must not pay for a
    // copy of the whole field.
    Result<std::size_t> bytes_size(std::string_view f) const;

    const Value& at(std::size_t index) const { return values_[index]; }
    Status set_at(std::size_t index, Value v);  // validated against the field definition

    // `op_pk_fd_is_set`: whether this field has been set. The reference keeps a boolean PER FIELD,
    // initialised from the format's `set`/`unset` token, raised by any setter and lowered by a
    // strip -- it is NOT recomputed from the value, and that distinction is finding K3. A model
    // that writes a legal zero must read back as set: `x25/x25_funcs.ex.c:288-293` uses the flag
    // purely as "did the set succeed", so a clear or reset with cause 0 ("no additional
    // information") must not look like an absent field, and
    // `tcp/tcp_conn_v3.pr.c:3440-3447` enables window scaling on the peer only when the option
    // field is set -- which at the default receive buffer computes a shift of exactly 0.
    bool is_set(std::size_t index) const { return index < set_.size() && set_[index] != 0; }
    // What a strip does: the value goes back to the format's default and the field reads unset.
    void clear_set(std::size_t index) {
        if (index < set_.size()) set_[index] = 0;
    }

    // Sum of field sizes in bits (variable fields count their current value).
    std::uint64_t size_bits() const;

private:
    Result<std::size_t> locate(std::string_view f, FieldKind want) const;

    std::shared_ptr<const Format> fmt_;
    std::pmr::vector<Value> values_;
    std::pmr::vector<std::uint8_t> set_;  // parallel to values_; see is_set()
};

// Mixin giving Packet and Ici the same typed field API. D provides rec() / rec_mut().
template <class D>
struct FieldAccess {
    Status set_uint(std::string_view f, std::uint64_t v) { return self().rec_mut().set_uint(f, v); }
    Status set_int(std::string_view f, std::int64_t v) { return self().rec_mut().set_int(f, v); }
    Status set_double(std::string_view f, double v) { return self().rec_mut().set_double(f, v); }
    Status set_string(std::string_view f, std::string v) { return self().rec_mut().set_string(f, std::move(v)); }
    Status set_bytes(std::string_view f, Bytes v) { return self().rec_mut().set_bytes(f, std::move(v)); }
    Status set_packet(std::string_view f, const Packet& v) { return self().rec_mut().set_packet(f, v); }
    Result<std::uint64_t> get_uint(std::string_view f) const { return self().rec().get_uint(f); }
    Result<std::int64_t> get_int(std::string_view f) const { return self().rec().get_int(f); }
    Result<double> get_double(std::string_view f) const { return self().rec().get_double(f); }
    Result<std::string> get_string(std::string_view f) const { return self().rec().get_string(f); }
    Result<Bytes> get_bytes(std::string_view f) const { return self().rec().get_bytes(f); }
    Result<std::size_t> bytes_size(std::string_view f) const { return self().rec().bytes_size(f); }
    // Templated so Packet may be incomplete when the mixin is instantiated (Packet derives from it).
    template <class P = Packet>
    Result<P> get_packet(std::string_view f) const { return self().rec().get_packet(f); }

private:
    D& self() { return static_cast<D&>(*this); }
    const D& self() const { return static_cast<const D&>(*this); }
};

}  // namespace netlab::packet
