#pragma once
// The attribute interface of `atm_switch` and `atm_uni` (sim/docs/atm.md section 15).
//
// Both models take their configuration from `SwitchSetup` / `HostSetup`, which a scenario fills
// in C++. That reaches neither the CLI nor the interface, so the scalars of those structs are
// also published here as declared attributes.
//
// What is published and what is not. The tables -- ports, connections, terminations, per
// connection weights -- and the stream indices stay `SwitchSetup` / `HostSetup` only: the stream
// indices are module wiring rather than user configuration, and a table's semantics would have
// to be invented rather than observed. What is published is every scalar: the two lookup delays,
// the port queue block, and the host's own AAL5 and mapping switches.
//
// Names. `atm_switch` and `atm_uni` are this port's own split of the reference's ATM layer, so
// neither has a `.pr.m` counterpart of its own and there is no model whose attribute list could
// be matched row for row. The individual leaves do exist, on the reference's ATM layer model,
// and every name here that the reference also uses is spelled exactly as the reference spells it
// (`VP Lookup Delay`, `VC Lookup Delay`, `Queuing Scheme`, `Size`, `EFCI Threshold`, the four
// CLP thresholds); the four that the reference has no counterpart for are spelled in this port's
// own lower-case style, as `write isis traffic stats` and `rsvp jitter` are elsewhere.
//
// Defaults. A declared default is the value THIS PORT falls back to, never the reference's,
// because a user who leaves an attribute alone must get the behaviour the module has always had.
// Where the reference's own default differs, the doc string says so.
//
// The override rule, the same one every other module in this tree uses: an attribute whose
// current value differs from the default its model declared wins over the C++ setup struct; an
// attribute that is absent, or still at its declared default, leaves the setup alone. It is
// therefore idempotent and changes no existing scenario.
#include <string_view>
#include <vector>

#include "netlab/process/fsm.hpp"
#include "netlab/process/types.hpp"

namespace netlab::atm {

struct SwitchSetup;
struct HostSetup;

namespace attr {

// The reference's own leaf names.
inline constexpr std::string_view vp_lookup_delay = "VP Lookup Delay";
inline constexpr std::string_view vc_lookup_delay = "VC Lookup Delay";
inline constexpr std::string_view queuing_scheme = "Queuing Scheme";
inline constexpr std::string_view queue_size = "Size";
inline constexpr std::string_view efci_threshold = "EFCI Threshold";
inline constexpr std::string_view clp0_epd_threshold = "CLP0EPD Threshold";
inline constexpr std::string_view clp1_epd_threshold = "CLP1EPD Threshold";
inline constexpr std::string_view clp0_ppd_threshold = "CLP0PPD Threshold";
inline constexpr std::string_view clp1_ppd_threshold = "CLP1PPD Threshold";
// The symbols of `Queuing Scheme`. `Priority Queuing` is the reference's third setting and this
// port does not implement it, so it is not declared.
inline constexpr std::string_view scheme_round_robin = "Round Robin";
inline constexpr std::string_view scheme_weighted_round_robin = "Weighted Round Robin";
// This port's own, for settings the reference has no attribute for.
inline constexpr std::string_view strict_vc_mapping = "strict vc mapping";
inline constexpr std::string_view reassembly_timeout = "reassembly timeout";
inline constexpr std::string_view aal5_cpcs_uu = "aal5 cpcs uu";
inline constexpr std::string_view aal5_cpi = "aal5 cpi";

const std::vector<process::AttrDef>& switch_attribute_defs();
const std::vector<process::AttrDef>& uni_attribute_defs();

// Both need an active process context: they read through `op_ima_obj_attr_get*`.
void apply_switch_overrides(process::ObjId module, SwitchSetup& setup);
void apply_uni_overrides(process::ObjId module, HostSetup& setup);

}  // namespace attr
}  // namespace netlab::atm
