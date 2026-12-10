#pragma once
// A tiny deterministic key/value codec for the contents of the LDP and RSVP structure fields.
//
// The reference model declares those fields as C structures and stores a *pointer* in the
// packet. We must not: a pointer value may never influence a result, and a packet may cross a
// partition. The contents are therefore encoded into a string field, while the field's declared
// *size* comes from the per-message constant table (spec-mpls.md 12.5, 14.4) exactly as the
// model's own `op_pk_fd_set` calls give it -- so the encoding is invisible to every size
// assertion and to the simulated bit count.
//
// The format is a flat list of records; a record is a key, a '=' and a value, records separated
// by '\n'. Backslash escapes '\\', '\n' and '='. A list is written as a repeated key. Reading is
// order-preserving, so a decode of an encode is the identity on every type below.
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace netlab::mpls::codec {

class Writer {
public:
    void put(std::string_view key, std::string_view value);
    void put_int(std::string_view key, std::int64_t value);
    void put_dbl(std::string_view key, double value);
    // Begins a nested record list: every following put belongs to element `index` of `key`
    // until the next open or close. Nesting is one level deep, which is all the two protocols
    // need (a list of hops, a list of FEC names).
    void open(std::string_view key, std::size_t index);
    void close();
    const std::string& str() const { return out_; }

private:
    std::string prefix_;
    std::string out_;
};

class Reader {
public:
    explicit Reader(std::string_view encoded);
    std::optional<std::string> get(std::string_view key) const;
    std::int64_t get_int(std::string_view key, std::int64_t fallback = 0) const;
    double get_dbl(std::string_view key, double fallback = 0) const;
    std::vector<std::string> get_all(std::string_view key) const;
    // Number of elements of the nested list `key` (the highest index seen plus one).
    std::size_t count(std::string_view key) const;
    // Key of element `index` of the nested list `key`, i.e. "<key>.<index>.<member>".
    static std::string element(std::string_view key, std::size_t index, std::string_view member);

private:
    std::vector<std::pair<std::string, std::string>> items_;
};

}  // namespace netlab::mpls::codec
