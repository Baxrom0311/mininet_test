#!/usr/bin/env sh
# Test double for sim/tools/opnet/fetch_reference.sh. Takes the same arguments and writes a
# staging file in the same format, with synthetic numbers that depend on the seed, so the capture
# path (fetch -> parse -> map -> reference file) can be exercised end to end without the VM.
#
# usage: fetch_reference.sh <net_name> <seed> <duration_s> <mode> <patterns> <out_file> \
#                           [timeout_s] [selection] [window]
set -u
net_name="$1"
seed="$2"
duration="$3"
mode="$4"
patterns="$5"
out_file="$6"
selection="${8:-}"

# The real script refuses a run without a statistic selection, because the batch runner would
# record no vectors at all; the double has to refuse it too, or the test would not notice.
case "$selection" in
  probe=?*|gstats) ;;
  *) echo "fake fetch: no statistic selection ('$selection')" >&2; exit 64 ;;
esac

[ "$mode" = "vector_data" ] || { echo "fake fetch: only vector_data is implemented" >&2; exit 64; }
case "$patterns" in
  *"Traffic Sink"*) ;;
  *) echo "fake fetch: unexpected patterns '$patterns'" >&2; exit 64 ;;
esac

# A deterministic wobble per seed: -2, -1, 0, +1, +2 parts per thousand.
off=$(( (seed % 5) - 2 ))
delay=$(awk -v o="$off" 'BEGIN { printf "%.12g", 0.4276666666666667 * (1 + o / 1000.0) }')
bits=$(awk -v o="$off" -v d="$duration" 'BEGIN { printf "%.12g", 7200 * (1 + o / 1000.0) * (d - 200) }')
pkts=$(awk -v o="$off" -v d="$duration" 'BEGIN { printf "%.12g", 7.03125 * (1 + o / 1000.0) * (d - 200) }')

mkdir -p "$(dirname -- "$out_file")" || exit 1
{
  printf '#!netlab-opnet-export 1\n'
  printf '#@tool     op_cvov\n'
  printf '#@mode     vector_data\n'
  printf '#@format   HOS#\n'
  printf '#@net_name %s\n' "$net_name"
  printf '#@seed     %s\n' "$seed"
  printf '#@date     2026-12-09T00:00:00Z\n'
  printf '#@selection %s\n' "$selection"
  printf '#@command  fake fetch_reference.sh (test double, no simulator involved)\n'
  printf 'top.srv.sink.Traffic Sink.End-to-End Delay (seconds)\nsink\nTraffic Sink.End-to-End Delay (seconds)\n2\n'
  printf '300\t%s\n1900\t%s\n' "$delay" "$delay"
  printf 'top.srv.sink.Traffic Sink.Traffic Received (bits/sec)\nsink\nTraffic Sink.Traffic Received (bits/sec)\n1\n'
  printf '1000\t%s\n' "$bits"
  printf 'top.srv.sink.Traffic Sink.Traffic Received (packets/sec)\nsink\nTraffic Sink.Traffic Received (packets/sec)\n1\n'
  printf '1000\t%s\n' "$pkts"
} > "$out_file" || exit 1
echo "wrote $out_file"
