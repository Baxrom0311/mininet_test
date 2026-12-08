#pragma once
// Build a Network from a loaded .nlm model (sim/docs/netmodel.md section 9).
#include <map>
#include <memory>
#include <string>

#include "netlab/model/model.hpp"
#include "netlab/netmodel/network.hpp"

namespace netlab::netmodel {

struct InstantiateOptions {
    std::string scenario;  // empty: first scenario if any, else no overrides
    // process-model name -> handler; unmapped processors/queues discard what they receive
    std::map<std::string, ProcessFn> process_models;
};

Result<std::unique_ptr<Network>> instantiate(const model::Model& m, const InstantiateOptions& opts = {});

}  // namespace netlab::netmodel
