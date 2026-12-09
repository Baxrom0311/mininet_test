#pragma once
// Attribute store interface (op_ima_*). The model module can provide a .nlm-backed store later.
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "netlab/process/types.hpp"

namespace netlab::process {

// Implementations must be safe for concurrent get/set from different partitions.
class AttrStore {
public:
    virtual ~AttrStore() = default;
    virtual std::optional<AttrValue> get(ObjId obj, std::string_view name) const = 0;
    virtual bool exists(ObjId obj, std::string_view name) const = 0;
    virtual void set(ObjId obj, std::string_view name, AttrValue v) = 0;
};

class MapAttrStore final : public AttrStore {
public:
    std::optional<AttrValue> get(ObjId obj, std::string_view name) const override;
    bool exists(ObjId obj, std::string_view name) const override;
    void set(ObjId obj, std::string_view name, AttrValue v) override;

private:
    mutable std::mutex mu_;
    std::map<std::pair<ObjId, std::string>, AttrValue, std::less<>> m_;
};

// Conversions used by op_ima_obj_attr_get. Numeric kinds convert between each other (a string
// holding a number parses); strings are returned as-is (numbers are printed); ObjId only from
// ObjId or a non-negative integer.
std::optional<std::int64_t> attr_as_int(const AttrValue& v);
std::optional<double> attr_as_double(const AttrValue& v);
std::optional<std::string> attr_as_string(const AttrValue& v);
std::optional<ObjId> attr_as_objid(const AttrValue& v);
// enabled/disabled, true/false, yes/no, on/off or a number (0 = off).
std::optional<bool> attr_as_toggle(const AttrValue& v);
std::string attr_to_string(const AttrValue& v);

}  // namespace netlab::process
