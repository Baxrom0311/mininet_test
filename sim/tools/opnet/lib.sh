# shellcheck shell=bash
# Shared helpers for the reference-simulator side of the validation harness.
#
# The reference simulator runs in a Windows VM on the build host. Everything we need from it is a
# batch command, which `winrun` executes inside the VM through a shared folder and whose output it
# prints. These scripts therefore only ever build command strings, hand them to winrun and read
# text back; they never parse a binary result container and never copy a file out of the VM.
#
# Environment (all optional, the defaults match the build host):
#   NETLAB_WINRUN        path to the winrun helper            (default $HOME/bin/winrun)
#   NETLAB_WIN_SHARE     the shared folder, Linux side        (default $HOME/windows_share)
#   NETLAB_VM_SHARE_UNC  the same folder as the VM sees it    (default \\172.30.0.1\Data)
#   NETLAB_OPNET_BIN     the simulator's bin directory in the VM
#   NETLAB_OPNET_MODEL_DIR  the VM directory the simulator looks for scenarios in, and the
#                        directory a run's result container is written to (its `mod_dirs`
#                        preference; a scenario outside it cannot be run at all)
#   NETLAB_DRY_RUN       1 = print the batch commands instead of running them

set -o pipefail

: "${NETLAB_WINRUN:=$HOME/bin/winrun}"
: "${NETLAB_WIN_SHARE:=$HOME/windows_share}"
: "${NETLAB_VM_SHARE_UNC:=\\\\172.30.0.1\\Data}"
: "${NETLAB_OPNET_BIN:=C:\\Program Files\\OPNET\\14.5.A\\sys\\pc_intel_win32\\bin}"
: "${NETLAB_OPNET_MODEL_DIR:=C:\\Users\\Docker\\op_models}"
: "${NETLAB_DRY_RUN:=0}"

# The staging directory inside the share, on both sides.
NETLAB_STAGE_LINUX="$NETLAB_WIN_SHARE/validate"
NETLAB_STAGE_UNC="$NETLAB_VM_SHARE_UNC\\validate"

nl_die() {
  printf 'netlab-opnet: %s\n' "$1" >&2
  exit "${2:-1}"
}

nl_need_winrun() {
  [ -x "$NETLAB_WINRUN" ] || nl_die "winrun helper not found or not executable at $NETLAB_WINRUN (set NETLAB_WINRUN)" 3
  [ -d "$NETLAB_WIN_SHARE/agent/in" ] || nl_die "the VM share has no agent/in directory under $NETLAB_WIN_SHARE (set NETLAB_WIN_SHARE)" 3
}

# nl_vm '<batch command line>' [timeout_s] - run one command inside the VM, print its output.
# A dry run prints the command instead, prefixed so a caller can tell the two apart.
nl_vm() {
  local cmd="$1" timeout="${2:-120}"
  if [ "$NETLAB_DRY_RUN" = "1" ]; then
    printf 'VM> %s\n' "$cmd"
    return 0
  fi
  nl_need_winrun
  "$NETLAB_WINRUN" "$cmd" "$timeout"
}

# The simulator's executables, quoted for cmd.exe.
nl_exe() { printf '"%s\\%s.exe"' "$NETLAB_OPNET_BIN" "$1"; }

# nl_stage_header <tool> <mode> <format> <net_name> <seed> <command> <selection> [window] [sim_attrs] [duration]
# Writes the provenance block that every staging file starts with; the parser in
# sim/modules/validate/src/opnet_export.cpp reads it to learn the column layout, how the run was
# told to record statistics at all, and - for a summary export - which simulated interval the
# numbers cover.
#
# `duration` is the `-duration` the run was given, in seconds, and it is NOT decoration: a
# measurement window is only as long as the run that filled it, and a run cut short produces a
# staging file that looks complete and silently lacks the end of the window. Every sample instant
# past the run's end is simply missing, so no reduction can notice. parse-export refuses a
# declared duration that does not reach the case's own, which is the only check that can see it.
nl_stage_header() {
  printf '#!netlab-opnet-export 1\n'
  printf '#@tool     %s\n' "$1"
  printf '#@mode     %s\n' "$2"
  [ -n "$3" ] && printf '#@format   %s\n' "$3"
  printf '#@net_name %s\n' "$4"
  printf '#@seed     %s\n' "$5"
  printf '#@date     %s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)"
  [ -n "${10:-}" ] && printf '#@duration %s\n' "${10}"
  [ -n "${7:-}" ] && printf '#@selection %s\n' "$7"
  [ -n "${8:-}" ] && printf '#@window   %s\n' "$8"
  [ -n "${9:-}" ] && printf '#@sim-attrs %s\n' "$9"
  printf '#@command  %s\n' "$6"
  printf '# Everything below this line is the converter'"'"'s own output, unmodified.\n'
}

# Column-format strings we pin. Pinning them is the whole point: the converter has defaults that
# differ between modes and releases, and the parser must never have to guess.
#   vector_data   one preamble line per letter, then tab-separated time/value pairs
#   vector_header one tab-separated row per statistic
NETLAB_FORMAT_VECTOR_DATA='HOS#'
NETLAB_FORMAT_VECTOR_HEADER='HOSF#tT-vsmM'
