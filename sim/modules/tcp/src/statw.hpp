#pragma once
// Small statistic-writing helpers shared by the manager and the connection process.
#include <string_view>

#include "netlab/process/kp.hpp"
#include "netlab/process/types.hpp"

namespace netlab::tcp::detail {

inline process::Stathandle reg_stat(std::string_view name, int index, process::StatScope scope) {
    auto h = process::kp::op_stat_reg(name, index, scope);
    return h ? *h : process::Stathandle{};
}
inline process::Stathandle reg_local(std::string_view name, int index = process::kStatIndexNone) {
    return reg_stat(name, index, process::StatScope::Local);
}
inline process::Stathandle reg_global(std::string_view name) {
    return reg_stat(name, process::kStatIndexNone, process::StatScope::Global);
}
inline void stat_write(const process::Stathandle& h, double v) {
    if (h.valid()) (void)process::kp::op_stat_write(h, v);
}
// The models write an extra zero sample right after the value so that the "sum divided by
// elapsed time" capture mode yields a rate (sim/docs/spec-tcp.md section 10).
inline void stat_write_rate(const process::Stathandle& h, double v) {
    if (!h.valid()) return;
    (void)process::kp::op_stat_write(h, v);
    (void)process::kp::op_stat_write(h, 0.0);
}

}  // namespace netlab::tcp::detail
