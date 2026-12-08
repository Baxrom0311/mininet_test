#pragma once
// Validation, loading and canonical writing of .nlm files, plus the builder API.
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/model/model.hpp"

namespace netlab::model {

enum class ErrorCode : std::uint8_t {
    Io,                  // file could not be read/written
    TooLarge,            // buffer exceeds kMaxFileBytes
    NotNlm,              // too short or wrong file identifier
    UnsupportedVersion,  // format_major differs from kFormatMajor
    Malformed,           // FlatBuffers structural verification failed
    LimitExceeded,       // nesting / amplification limits
    Invalid,             // semantic validation failure
};

struct Error {
    ErrorCode code = ErrorCode::Invalid;
    std::string path;     // e.g. "nodes[12].attrs[3].value", empty when not attributable
    std::string message;
    std::string to_string() const;
};

// Semantic validation of an in-memory model (names, references, types, ranges, limits).
std::expected<void, Error> validate(const Model& m);

// Loads a model from a buffer: identifier + version check, structural verification, conversion
// and full semantic validation. Never throws on any input.
std::expected<Model, Error> load(std::span<const std::uint8_t> bytes);
std::expected<Model, Error> load_file(const std::string& path);

// Canonical writer: validates, then serialises deterministically. Same Model => identical bytes
// (named attribute assignment lists are emitted sorted by name; entity lists keep their order).
std::expected<std::vector<std::uint8_t>, Error> write(const Model& m);
std::expected<void, Error> write_file(const Model& m, const std::string& path);

// ---------------------------------------------------------------------------------------------
// Builder: accumulates parts and validates on build().
class ModelBuilder {
public:
    explicit ModelBuilder(std::string name);

    ModelBuilder& description(std::string d);
    ModelBuilder& node_model(NodeModel nm);
    ModelBuilder& process_model(ProcessModel pm);
    ModelBuilder& link_model(LinkModel lm);
    ModelBuilder& packet_format(PacketFormat pf);
    ModelBuilder& subnet(std::string name, std::string parent = {}, double x = 0, double y = 0);
    ModelBuilder& node(std::string name, std::string node_model, std::string subnet = {},
                       double x = 0, double y = 0);
    ModelBuilder& node_attr(const std::string& node, std::string attr, Value v);
    ModelBuilder& link(std::string name, std::string link_model, std::string a, std::string b);
    ModelBuilder& link_attr(const std::string& link, std::string attr, Value v);
    ModelBuilder& scenario(Scenario s);
    ModelBuilder& extension(std::string name, Value v);

    // Escape hatch for tests / bulk generation.
    Model& raw() { return m_; }

    std::expected<Model, Error> build() const;

private:
    Model m_;
    std::vector<Error> deferred_errors_;
};

// Value/AttrDef helpers.
NodeModel make_node_model(std::string name);

}  // namespace netlab::model
