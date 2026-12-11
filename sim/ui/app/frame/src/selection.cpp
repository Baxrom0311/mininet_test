#include "netlab/ui/frame/selection.hpp"

#include <charconv>
#include <cstddef>
#include <vector>

namespace netlab::ui::frame {
namespace {

// Reads "<list>[<index>]" off the front of `path`. Anything after it is the part of the
// complaint that is inside the object, which this function does not care about.
bool head(std::string_view path, std::string_view& list, std::size_t& index) {
    const std::size_t open = path.find('[');
    if (open == std::string_view::npos || open == 0) return false;
    const std::size_t close = path.find(']', open);
    if (close == std::string_view::npos || close == open + 1) return false;
    const std::string_view digits = path.substr(open + 1, close - open - 1);
    std::size_t value = 0;
    const char* const begin = digits.data();
    const char* const end = begin + digits.size();
    const std::from_chars_result r = std::from_chars(begin, end, value);
    if (r.ec != std::errc{} || r.ptr != end) return false;
    list = path.substr(0, open);
    index = value;
    return true;
}

template <class T>
Selection named(const std::vector<T>& v, std::size_t index, Selection::Kind kind) {
    // The index is positional and the model may have been edited since the validator ran, so a
    // stale one resolves to nothing rather than to the wrong object.
    if (index >= v.size()) return Selection{};
    Selection s;
    s.kind = kind;
    s.object = v[index].name;
    return s;
}

}  // namespace

Selection object_at_path(const model::Model& m, std::string_view path) {
    std::string_view list;
    std::size_t index = 0;
    if (!head(path, list, index)) return Selection{};
    if (list == "nodes") return named(m.nodes, index, Selection::Kind::Node);
    if (list == "links") return named(m.links, index, Selection::Kind::Link);
    if (list == "subnets") return named(m.subnets, index, Selection::Kind::Subnet);
    return Selection{};
}

}  // namespace netlab::ui::frame
