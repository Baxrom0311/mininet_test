#include "netlab/process/topology.hpp"

namespace netlab::process {

Topology::Topology() {
    TopoObject top;
    top.id = 0;
    top.type = ObjType::SubnetFix;
    top.name = "top";
    objects_.push_back(std::move(top));
}

Objid Topology::add(ObjType type, Objid parent, std::string name) {
    TopoObject o;
    o.id = static_cast<Objid>(objects_.size());
    o.type = type;
    o.parent = parent;
    o.name = std::move(name);
    objects_.push_back(std::move(o));
    if (valid(parent)) objects_[static_cast<std::size_t>(parent)].children.push_back(objects_.back().id);
    return objects_.back().id;
}

void Topology::set_ends(Objid connection, Objid src, Objid dst) {
    if (!valid(connection)) return;
    auto& o = objects_[static_cast<std::size_t>(connection)];
    o.src = src;
    o.dst = dst;
}

Objid Topology::child(Objid parent, ObjType type, std::size_t index) const {
    if (!valid(parent)) return kObjidInvalid;
    std::size_t n = 0;
    for (Objid c : at(parent).children) {
        if (type != ObjType::Invalid && at(c).type != type) continue;
        if (n++ == index) return c;
    }
    return kObjidInvalid;
}

std::size_t Topology::child_count(Objid parent, ObjType type) const {
    if (!valid(parent)) return 0;
    std::size_t n = 0;
    for (Objid c : at(parent).children)
        if (type == ObjType::Invalid || at(c).type == type) ++n;
    return n;
}

Objid Topology::from_name(Objid parent, ObjType type, std::string_view name) const {
    if (!valid(parent)) return kObjidInvalid;
    for (Objid c : at(parent).children)
        if ((type == ObjType::Invalid || at(c).type == type) && at(c).name == name) return c;
    return kObjidInvalid;
}

std::size_t Topology::object_count(ObjType type) const {
    std::size_t n = 0;
    for (const auto& o : objects_)
        if (o.type == type) ++n;
    return n;
}

Objid Topology::object(ObjType type, std::size_t index) const {
    std::size_t n = 0;
    for (const auto& o : objects_)
        if (o.type == type && n++ == index) return o.id;
    return kObjidInvalid;
}

std::string Topology::hname(Objid id) const {
    if (!valid(id)) return {};
    std::string s = at(id).name;
    for (Objid p = at(id).parent; valid(p); p = at(p).parent) s = at(p).name + "." + s;
    return s;
}

Objid Topology::from_hname(std::string_view hname) const {
    Objid cur = kObjidInvalid;
    std::size_t start = 0;
    while (start <= hname.size()) {
        std::size_t dot = hname.find('.', start);
        std::string_view part = hname.substr(start, dot == std::string_view::npos ? std::string_view::npos : dot - start);
        if (cur == kObjidInvalid) {
            if (part != at(0).name) return kObjidInvalid;
            cur = 0;
        } else {
            cur = from_name(cur, ObjType::Invalid, part);
            if (cur == kObjidInvalid) return kObjidInvalid;
        }
        if (dot == std::string_view::npos) break;
        start = dot + 1;
    }
    return cur;
}

std::vector<Objid> Topology::assoc(Objid module, int direction, ObjType type) const {
    std::vector<Objid> out;
    for (const auto& o : objects_) {
        if (type != ObjType::Invalid && o.type != type) continue;
        if (o.type != ObjType::Strm && o.type != ObjType::Statwire) continue;
        if (direction == kTopoAssocOut && o.src == module) out.push_back(o.id);
        if (direction == kTopoAssocIn && o.dst == module) out.push_back(o.id);
    }
    return out;
}

std::vector<Objid> Topology::connections(Objid src, Objid dst, ObjType type) const {
    std::vector<Objid> out;
    for (const auto& o : objects_)
        if ((type == ObjType::Invalid || o.type == type) && o.src == src && o.dst == dst) out.push_back(o.id);
    return out;
}

}  // namespace netlab::process
