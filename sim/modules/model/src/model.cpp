#include "netlab/model/io.hpp"
#include "netlab/model/model.hpp"

namespace netlab::model {

bool Value::operator==(const Value&) const = default;

Value Value::boolean(bool v) {
    Value r;
    r.kind = ValueKind::Bool;
    r.b = v;
    return r;
}
Value Value::integer(std::int64_t v) {
    Value r;
    r.kind = ValueKind::Int;
    r.i = v;
    return r;
}
Value Value::real(double v) {
    Value r;
    r.kind = ValueKind::Double;
    r.d = v;
    return r;
}
Value Value::string(std::string v) {
    Value r;
    r.kind = ValueKind::String;
    r.s = std::move(v);
    return r;
}
Value Value::enumerated(std::string v) {
    Value r;
    r.kind = ValueKind::Enum;
    r.s = std::move(v);
    return r;
}
Value Value::list(std::vector<Value> v) {
    Value r;
    r.kind = ValueKind::List;
    r.items = std::move(v);
    return r;
}
Value Value::compound(std::vector<NamedValue> v) {
    Value r;
    r.kind = ValueKind::Compound;
    r.fields = std::move(v);
    return r;
}

AttrDef AttrDef::make(std::string name, ValueKind kind, Value default_value) {
    AttrDef a;
    a.name = std::move(name);
    a.kind = kind;
    a.has_default = true;
    a.default_value = std::move(default_value);
    return a;
}

NodeModel make_node_model(std::string name) {
    NodeModel n;
    n.name = std::move(name);
    return n;
}

std::string Error::to_string() const {
    return path.empty() ? message : path + ": " + message;
}

}  // namespace netlab::model
