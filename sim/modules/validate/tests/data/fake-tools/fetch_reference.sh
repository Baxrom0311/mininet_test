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
# The real script refuses a series export without a narrowing pattern, because the converter was
# measured to abort when asked for every vector; the double refuses it too.
case "$patterns" in
  "") echo "fake fetch: a vector_data export needs -vector_patterns" >&2; exit 64 ;;
  *"Traffic Sink"*) ;;      # the sink statistics of every case that uses this double
  *"Generator."*) ;;        # and the source ones the single-server-queue case added
  *) echo "fake fetch: unexpected patterns '$patterns'" >&2; exit 64 ;;
esac

# A deterministic wobble per seed: -2, -1, 0, +1, +2 parts per thousand.
off=$(( (seed % 5) - 2 ))
delay=$(awk -v o="$off" 'BEGIN { printf "%.12g", 0.4276666666666667 * (1 + o / 1000.0) }')
bits=$(awk -v o="$off" -v d="$duration" 'BEGIN { printf "%.12g", 7200 * (1 + o / 1000.0) * (d - 200) }')
pkts=$(awk -v o="$off" -v d="$duration" 'BEGIN { printf "%.12g", 7.03125 * (1 + o / 1000.0) * (d - 200) }')
iat=$(awk -v o="$off" 'BEGIN { printf "%.17g", 0.14222222222222222 * (1 - o / 1000.0) }')
size=$(awk -v o="$off" 'BEGIN { printf "%.17g", 1024.5000813802071 * (1 + o / 1000.0) }')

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
  # The layout measured on a real export (sim/docs/validation.md section 12): per statistic an
  # empty line, one '<label><TAB><value>' preamble line per letter of the declared format, the
  # 'Sim time'/'Value' column header, then the samples.
  preamble() {  # preamble <hierarchical> <object> <statistic> <count>
    printf '\n'
    printf 'Hierarchical name\t%s\n' "$1"
    printf 'Object\t%s\n' "$2"
    printf 'Statistic\t%s\n' "$3"
    printf 'Number of values\t%s\n' "$4"
    printf 'Sim time\tValue\n'
  }
  # The source's two per-draw statistics, which the single-server-queue case compares so that the
  # arrival process and the size distribution are pinned on both sides and not only their effect.
  preamble 'top.srv.gen.Generator.Packet Interarrival Time (secs)' gen \
           'Generator.Packet Interarrival Time (secs)' 2
  printf '300\t%s\n1900\t%s\n' "$iat" "$iat"
  preamble 'top.srv.gen.Generator.Packet Size (bits)' gen \
           'Generator.Packet Size (bits)' 2
  printf '300\t%s\n1900\t%s\n' "$size" "$size"
  preamble 'top.srv.sink.Traffic Sink.End-to-End Delay (seconds)' sink \
           'Traffic Sink.End-to-End Delay (seconds)' 2
  printf '300\t%s\n1900\t%s\n' "$delay" "$delay"
  preamble 'top.srv.sink.Traffic Sink.Traffic Received (bits/sec)' sink \
           'Traffic Sink.Traffic Received (bits/sec)' 1
  printf '1000\t%s\n' "$bits"
  preamble 'top.srv.sink.Traffic Sink.Traffic Received (packets/sec)' sink \
           'Traffic Sink.Traffic Received (packets/sec)' 1
  printf '1000\t%s\n' "$pkts"
} > "$out_file" || exit 1
echo "wrote $out_file"
