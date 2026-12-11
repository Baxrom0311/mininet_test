// What is selected, in terms of the model rather than of a scene graph.
//
// A selection is named, not pointed at: an index into `Model::nodes` stops meaning what it meant
// the moment a command deletes an earlier node, and a pointer into the model is a dangling
// pointer after `File > Open`. Names are what the model itself uses to refer to objects
// (`Link::a`, `Override::target`, `StatSelection::scope`), they survive any edit that does not
// rename the object, and a rename is a command that rewrites the references - so a selection
// expressed in names is the only kind the frame can carry across an edit.
#pragma once

#include <cstdint>
#include <string>

namespace netlab::ui::frame {

struct Selection {
    enum class Kind : std::uint8_t {
        None = 0,
        Node,     // `object` is a Model::nodes name
        Link,     // `object` is a Model::links name
        Subnet,   // `object` is a Model::subnets name
        Module,   // `container` is a node model's name, `object` a Module in it
        State,    // `container` is a process model's name, `object` a state
        Field,    // `container` is a packet format's name, `object` a field
    };

    Kind kind = Kind::None;
    std::string object;
    // The model an inner object lives in; empty for Node, Link and Subnet, which are top-level.
    std::string container;

    bool operator==(const Selection&) const = default;
    bool empty() const { return kind == Kind::None; }
};

}  // namespace netlab::ui::frame
