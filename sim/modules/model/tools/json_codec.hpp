#pragma once
// JSON view of a model, used by the nlmdump/nlmpack CLIs and tests (not part of netlab_model).
#include <expected>
#include <string>
#include <string_view>

#include "netlab/model/io.hpp"

namespace netlab::model::json {

// Deterministic pretty-printed JSON; every field is emitted so the mapping is lossless.
std::string to_json(const Model& m, int indent = 2);

// Strict parser: unknown keys and wrong types are errors with a JSON path. Missing keys take the
// struct default. The result is NOT yet validated (nlmpack validates through write()).
std::expected<Model, Error> from_json(std::string_view text);

}  // namespace netlab::model::json
