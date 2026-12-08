#pragma once
#include "netlab/model/io.hpp"

namespace nlmtest {

// A small model exercising every record kind and attribute type. Named lists are already sorted by
// name so that load(write(m)) == m.
netlab::model::Model make_sample_model();

// Generated topology: `nodes` routers in `subnets` subnets, ~2 links per node.
netlab::model::Model make_big_model(std::size_t nodes, std::size_t subnets);

}  // namespace nlmtest
