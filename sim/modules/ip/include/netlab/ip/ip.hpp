#pragma once
// Public facade of the IP module: the process models, the attribute configuration, the FIB and
// the interface the wave-4 routing protocols use.
//
// The behaviour is specified in sim/docs/spec-ip-icmp.md; every deviation is listed in its
// section 20. Nothing here is derived from OPNET source code: the spec was written from
// observable behaviour, names, numbers and orderings only.
#include "netlab/ip/config.hpp"
#include "netlab/ip/fib.hpp"
#include "netlab/ip/forwarding.hpp"
#include "netlab/ip/formats.hpp"
#include "netlab/ip/iface.hpp"
#include "netlab/ip/module_data.hpp"
#include "netlab/ip/processes.hpp"
#include "netlab/ip/qos.hpp"
#include "netlab/ip/routing_api.hpp"
#include "netlab/ip/stats.hpp"
#include "netlab/ip/types.hpp"
