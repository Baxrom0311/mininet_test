#!/usr/bin/env bash
# Is the reference simulator's VM reachable? Exit 0 yes, 3 no (with a reason on stderr).
#
# usage: probe_vm.sh [timeout_s]
#
# Three things have to be true: the winrun helper and the shared folder exist, the poller inside
# the VM is running (otherwise the batch file is simply never picked up and we would wait for
# ever), and the simulator is installed where we expect it. The check is bounded by `timeout_s`
# and prints what it found, so a failure tells a human which of the three is broken.
set -u
dir=$(cd -- "$(dirname -- "$0")" && pwd)
# shellcheck source=lib.sh
. "$dir/lib.sh"

timeout="${1:-20}"

if [ "$NETLAB_DRY_RUN" = "1" ]; then
  nl_vm "echo NETLAB_VM_OK && if exist \"$NETLAB_OPNET_BIN\\op_runsim.exe\" (echo NETLAB_OPNET_OK) else (echo NETLAB_OPNET_MISSING)" "$timeout"
  exit 0
fi

nl_need_winrun

out=$(nl_vm "echo NETLAB_VM_OK && if exist \"$NETLAB_OPNET_BIN\\op_runsim.exe\" (echo NETLAB_OPNET_OK) else (echo NETLAB_OPNET_MISSING)" "$timeout")
case "$out" in
  *NETLAB_VM_OK*) ;;
  *)
    printf 'netlab-opnet: the VM did not answer within %ss.\n' "$timeout" >&2
    printf 'The in-VM poller is probably not running. Open the VM console and start\n' >&2
    printf '  %s\\agent\\poller.bat\n' "$NETLAB_VM_SHARE_UNC" >&2
    printf 'then retry. Pending requests pile up in %s/agent/in.\n' "$NETLAB_WIN_SHARE" >&2
    exit 3
    ;;
esac
case "$out" in
  *NETLAB_OPNET_OK*)
    printf 'vm ok, simulator found in %s\n' "$NETLAB_OPNET_BIN"
    exit 0
    ;;
  *)
    printf 'netlab-opnet: the VM answered but op_runsim.exe is not in %s (set NETLAB_OPNET_BIN)\n' "$NETLAB_OPNET_BIN" >&2
    exit 3
    ;;
esac
