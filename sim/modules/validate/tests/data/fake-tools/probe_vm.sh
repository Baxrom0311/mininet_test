#!/usr/bin/env sh
# Test double for sim/tools/opnet/probe_vm.sh: pretends the VM is up (or down, with
# NETLAB_FAKE_VM_DOWN=1) so the whole reference-capture path can be tested without a VM.
if [ "${NETLAB_FAKE_VM_DOWN:-0}" = "1" ]; then
  echo "fake vm: the poller is not running" >&2
  exit 3
fi
echo "fake vm ok"
exit 0
