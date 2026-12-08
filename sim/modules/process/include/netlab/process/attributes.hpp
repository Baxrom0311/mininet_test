#pragma once
// Object attribute store: the source for op_ima_obj_attr_* and op_ima_sim_attr_*.
// Interface so the model module can supply attributes from a loaded network later.
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "netlab/process/types.hpp"

namespace netlab::process {

// Toggle is a distinct type so "enabled"/"disabled" round-trips.
struct Toggle {
    bool on = false;
    constexpr bool operator==(const Toggle&) const = default;
};
struct ObjidRef {
    Objid id = kObjidInvalid;
    constexpr bool operator==(const ObjidRef&) const = default;
};
using AttrValue = std::variant<std::int64_t, double, std::string, Toggle, ObjidRef>;

class AttributeStore {
public:
    virtual ~AttributeStore() = default;
    virtual std::optional<AttrValue> get(Objid obj, std::string_view name) const = 0;
    virtual bool set(Objid obj, std::string_view name, AttrValue v) = 0;  // false if rejected
    virtual bool exists(Objid obj, std::string_view name) const { return get(obj, name).has_value(); }
    // Names of attributes of one object, sorted (deterministic).
    virtual std::vector<std::string> names(Objid obj) const = 0;
};

// In-memory store; thread-safe (processes in different partitions may read concurrently).
class MapAttributeStore final : public AttributeStore {
public:
    std::optional<AttrValue> get(Objid obj, std::string_view name) const override;
    bool set(Objid obj, std::string_view name, AttrValue v) override;
    std::vector<std::string> names(Objid obj) const override;

private:
    mutable std::mutex mu_;
    std::map<std::pair<Objid, std::string>, AttrValue, std::less<>> values_;
};

// Conversions used by the typed KPs (lenient: ints <-> doubles, "enabled"/"disabled" <-> toggle).
std::optional<double> attr_as_double(const AttrValue& v);
std::optional<std::int64_t> attr_as_int(const AttrValue& v);
std::optional<std::string> attr_as_string(const AttrValue& v);
std::optional<bool> attr_as_toggle(const AttrValue& v);
std::optional<Objid> attr_as_objid(const AttrValue& v);

}  // namespace netlab::process
