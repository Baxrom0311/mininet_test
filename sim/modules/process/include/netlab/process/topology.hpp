#pragma once
// Object tree for op_id_* / op_topo_*: network -> nodes -> modules / streams / statwires / subqueues.
// Objects are dense indices in creation order; children lists keep creation order (deterministic).
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/process/types.hpp"

namespace netlab::process {

struct TopoObject {
    Objid id = kObjidInvalid;
    ObjType type = ObjType::Invalid;
    Objid parent = kObjidInvalid;
    std::string name;
    std::vector<Objid> children;
    // Connections: for Strm/Statwire objects, the two ends (module ids).
    Objid src = kObjidInvalid;
    Objid dst = kObjidInvalid;
};

class Topology {
public:
    Topology();  // creates the network object 0 ("top", SubnetFix)

    Objid add(ObjType type, Objid parent, std::string name);
    void set_ends(Objid connection, Objid src, Objid dst);

    bool valid(Objid id) const { return id >= 0 && static_cast<std::size_t>(id) < objects_.size(); }
    const TopoObject& at(Objid id) const { return objects_[static_cast<std::size_t>(id)]; }
    std::size_t size() const { return objects_.size(); }

    ObjType type_of(Objid id) const { return valid(id) ? at(id).type : ObjType::Invalid; }
    Objid parent(Objid id) const { return valid(id) ? at(id).parent : kObjidInvalid; }
    // index-th child of the given type (children of any type if type == Invalid).
    Objid child(Objid parent, ObjType type, std::size_t index) const;
    std::size_t child_count(Objid parent, ObjType type) const;
    Objid from_name(Objid parent, ObjType type, std::string_view name) const;
    // All objects of a type, in id order.
    std::size_t object_count(ObjType type) const;
    Objid object(ObjType type, std::size_t index) const;
    // "top.node.module" style hierarchical name.
    std::string hname(Objid id) const;
    Objid from_hname(std::string_view hname) const;

    // Connections (streams/statwires) in which `module` is the source (direction OUT) or
    // destination (direction IN), in creation order.
    std::vector<Objid> assoc(Objid module, int direction, ObjType type) const;
    // Connection objects of `type` from src to dst, in creation order.
    std::vector<Objid> connections(Objid src, Objid dst, ObjType type) const;

private:
    std::vector<TopoObject> objects_;
};

}  // namespace netlab::process
