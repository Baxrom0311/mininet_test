#!/usr/bin/env bash
# Run one scenario of the reference simulator for one seed and export the chosen statistics as
# text, into a staging file our parser understands.
#
# usage: fetch_reference.sh <net_name> <seed> <duration_s> <mode> <patterns> <out_file> \
#                           [timeout_s] [selection] [window] [sim_attrs]
#
#   net_name    the scenario identifier the batch runner takes (<project>-<scenario>)
#   seed        the seed to run
#   duration_s  simulated seconds
#   mode        vector_data | vector_header | scalar_text
#   patterns    hierarchical statistic patterns, separated by ';'
#   out_file    where the staging file is written (on this machine)
#   timeout_s   how long the VM may take for the run (default 1800)
#   selection   how the run records statistics: 'probe=<probe-file NAME>' or 'gstats'.
#               Required: the batch runner collects vectors only for the probes of a probe file
#               ('probe' defaults to "") or for every global statistic ('record_gstats' defaults
#               to FALSE), so a run without either produces an empty result container and the
#               conversion step would fail after a full-length simulation.
#               MEASURED 2026-12-10: `-probe` is a result-set NAME resolved against the model
#               directory (mod_dirs), exactly like `-ov_file`, so it carries no directory, no
#               drive letter and no `.pb.m` extension. Given a path the run does not fail - it
#               prints "Recoverable Error - Unable to read result collection file (<path>)",
#               completes, and records nothing - which is the expensive failure this script
#               refuses up front. The probe route reaches the LOCAL statistics that
#               `-record_gstats TRUE` cannot see.
#   sim_attrs   simulation attributes for the batch runner's own command line, as
#               'name=value' items separated by ';'. Each becomes one -"name" "value" argument.
#               This is how a scenario property that is NOT in the model files is set: MEASURED
#               2026-12-10, a router interface's `Routing Protocol(s)` defaults to RIP, so a
#               scenario that wants OSPF has to pass `IP Dynamic Routing Protocol=OSPF` here -
#               the same four-router scenario runs 758 events without it and 5003 with it, and
#               `RIP Sim Efficiency=0` is the difference between a RIP run whose update chain
#               lasts the whole simulation and one that goes silent at 65 s. The items are
#               recorded in the staging header as `#@sim-attrs`, because a scenario whose
#               behaviour depends on one is not reproducible from the model files alone.
#   window      '<start>:<end>' in simulated seconds. A summary export (vector_header) and a
#               scalar export carry whole-file numbers, so they are clipped to this interval
#               (-vector_min_time/-vector_max_time) and the interval is recorded in the staging
#               header. The series export is deliberately *not* clipped: the harness reduces it
#               over the window itself and needs the sample before the window start for a
#               time average.
#
# NETLAB_DRY_RUN=1 prints the batch commands instead of running them, which is how the command
# construction is tested without a VM.
#
# The three steps are: run the scenario, convert its result container to text inside the VM (the
# converters write into the shared folder), then prepend our provenance block. Nothing binary ever
# leaves the VM and nothing of the simulator's own files enters the repository.
# -f (noglob) is load-bearing: the statistic patterns are split on ';' by word splitting,
# which also triggers pathname expansion. A pattern of '*' or '...*.*...' - exactly the
# patterns that must be refused - would otherwise expand to the file names in the current
# directory and be handed to the converter as a comma-separated list of them.
set -uf
dir=$(cd -- "$(dirname -- "$0")" && pwd)
# shellcheck source=lib.sh
. "$dir/lib.sh"

[ "$#" -ge 6 ] || nl_die "usage: fetch_reference.sh <net_name> <seed> <duration_s> <mode> <patterns> <out_file> [timeout_s] [selection] [window] [sim_attrs]" 64
net_name="$1"
seed="$2"
duration="$3"
mode="$4"
patterns="$5"
out_file="$6"
timeout="${7:-1800}"
selection="${8:-}"
window="${9:-}"
sim_attrs="${10:-}"

case "$selection" in
  probe=?*)
    # MEASURED 2026-12-10: `-probe` takes a result-set NAME, not a path (see the usage note). A
    # path is accepted by the command line and then silently collects nothing, so the shapes that
    # can only be a path are refused here - before a simulation is paid for.
    probe_file=${selection#probe=}
    case "$probe_file" in
      *\\*|*/*)   nl_die "probe '$probe_file' contains a directory separator: -probe is a result-set name resolved against the model directory ($NETLAB_OPNET_MODEL_DIR), not a path; pass the bare name" 64 ;;
      ?:*)        nl_die "probe '$probe_file' starts with a drive letter: -probe is a result-set name, not a path" 64 ;;
      *.pb.m)     nl_die "probe '$probe_file' carries the .pb.m extension: -probe is a result-set name, so pass '${probe_file%.pb.m}'" 64 ;;
    esac ;;
  gstats)   probe_file="" ;;
  "")       nl_die "no statistic selection: pass 'probe=<probe-file name>' or 'gstats' (a batch run records no vectors at all without one, so the export would be empty)" 64 ;;
  *)        nl_die "unknown selection '$selection' (probe=<probe-file name> | gstats)" 64 ;;
esac

# The attributes become part of a command line that cmd.exe parses, so the characters that could
# end an argument or start a second command are refused before anything runs. The same set is
# refused by ValidationCase::validate() and by fetch_opnet_exports(); this is the last of the three
# and the one that matters, because this is where the string becomes a command.
sim_attr_args=""
if [ -n "$sim_attrs" ]; then
  old_ifs="$IFS"
  IFS=';'
  for item in $sim_attrs; do
    [ -n "$item" ] || continue
    case "$item" in
      *=*) ;;
      *) IFS="$old_ifs"; nl_die "simulation attribute '$item' is not 'name=value'" 64 ;;
    esac
    a_name=${item%%=*}
    a_value=${item#*=}
    [ -n "$a_name" ] || { IFS="$old_ifs"; nl_die "a simulation attribute with an empty name" 64; }
    case "$a_name$a_value" in
      *'"'*|*'\'*|*'&'*|*'|'*|*'<'*|*'>'*|*'^'*|*'%'*|*'`'*|*'('*|*')'*|*"'"*)
        IFS="$old_ifs"
        nl_die "simulation attribute '$a_name' contains a character that cannot survive the batch runner's command line" 64 ;;
    esac
    sim_attr_args="$sim_attr_args -\"$a_name\" \"$a_value\""
  done
  IFS="$old_ifs"
fi

win_start=""
win_end=""
if [ -n "$window" ]; then
  case "$window" in
    *:*) win_start=${window%%:*}; win_end=${window##*:} ;;
    *)   nl_die "window must be '<start>:<end>' in seconds, got '$window'" 64 ;;
  esac
  [ -n "$win_start" ] && [ -n "$win_end" ] || nl_die "window must be '<start>:<end>' in seconds, got '$window'" 64
fi

# MEASURED 2026-12-09: `op_cvov -vector_data` aborts the same way ("Invalid Memory Access") when
# it is asked for every vector, and works only when -vector_patterns narrows the selection. So a
# series export without a pattern, or with a pattern that selects everything, is refused here -
# before a simulation is paid for - instead of crashing the converter at the end.
nl_selects_everything() {
  # Mirrors hierarchical_match(): a pattern is "everything" when, after the optional leading and
  # trailing '...', nothing but '*' items is left.
  local p="$1"
  p=${p# }
  p=${p% }
  case "$p" in ...*) p=${p#...} ;; esac
  case "$p" in *...) p=${p%...} ;; esac
  while :; do
    case "$p" in .*) p=${p#.} ;; *.) p=${p%.} ;; *) break ;; esac
  done
  [ -z "$p" ] && return 0
  local old_ifs="$IFS" item
  IFS='.'
  for item in $p; do
    if [ "$item" != "*" ]; then IFS="$old_ifs"; return 1; fi
  done
  IFS="$old_ifs"
  return 0
}

if [ "$mode" = "vector_data" ]; then
  [ -n "$patterns" ] || nl_die "a vector_data export needs at least one -vector_patterns value: the converter was measured to abort when asked for every vector" 64
  old_ifs="$IFS"
  IFS=';'
  for p in $patterns; do
    [ -n "$p" ] || continue
    if nl_selects_everything "$p"; then
      IFS="$old_ifs"
      nl_die "pattern '$p' selects every statistic, which was measured to abort the converter; name the statistic (a case may not fall back to '*')" 64
    fi
  done
  IFS="$old_ifs"
fi

case "$mode" in
  vector_data) format="$NETLAB_FORMAT_VECTOR_DATA" ;;
  vector_header) format="$NETLAB_FORMAT_VECTOR_HEADER" ;;
  scalar_text) format="" ;;
  *) nl_die "unknown mode '$mode' (vector_data|vector_header|scalar_text)" 64 ;;
esac

# One result set per (scenario, seed) so concurrent captures cannot collide.
tag="${net_name}-s${seed}"
# MEASURED: `-ov_file` is a result-set NAME resolved against the model directory, not a path. With a
# UNC path the run completes and writes no container at all, and the conversion fails afterwards
# with "Unable to find .ov file" - after a full-length simulation has been paid for. The same holds
# for the converter's `m` preference, which is in addition a *base* name: "names without
# -DES-<run#> refer to all matching files", so it carries neither a directory nor the extension and
# still picks up the -DES-<n> suffix the runner appends. Only the converter's -output_file_path
# takes a real path, and a UNC path into the shared folder works there.
vm_cd="cd /d \"$NETLAB_OPNET_MODEL_DIR\" &&"
vm_txt="$NETLAB_STAGE_UNC\\$tag.txt"

# --- step 1: the run -----------------------------------------------------------------------------
run_cmd="$vm_cd $(nl_exe op_runsim) -net_name \"$net_name\" -duration $duration -seed $seed"
run_cmd="$run_cmd -kernel_type optimized -ov_file \"$tag\" -log_file \"$tag\" -noprompt"
# Without one of these the run records nothing we could export: MEASURED 2026-12-09, a run with
# neither produced an output-vector container with no vectors at all (700 events, an export whose
# only line was the column header). `-record_gstats TRUE` records every global statistic
# regardless of probes and is the deliberate default of this harness: it costs one container per
# run and needs no probe file in the model directory. `-probe <name>` is the other route and the
# only one that reaches a LOCAL statistic (MEASURED 2026-12-10: a probe-collected container holds
# rows named <subnet>.<node>.<module>.<group>.<statistic> when the probe names a module, and
# <network>.<node>.<group>.<statistic> when it names none; -record_gstats TRUE produces neither).
if [ -n "$probe_file" ]; then
  run_cmd="$run_cmd -probe \"$probe_file\""
else
  run_cmd="$run_cmd -record_gstats TRUE"
fi
# Anything the case needs that is not in the model files, last so that nothing above can be
# overridden by accident. op_runsim turns an unknown -name value pair into a simulation attribute,
# which is what the models read with op_ima_sim_attr_get.
run_cmd="$run_cmd$sim_attr_args"

# --- step 2: the conversion ----------------------------------------------------------------------
# MEASURED 2026-12-10: `-vector_patterns` takes exactly ONE pattern per invocation of the
# converter. Every other form produces an EMPTY export - no error message, no rows:
#   * a comma-separated value ("a,b"), which is what a <string list> preference was assumed to
#     take, exports nothing at all (checked with and without a leading '...' in the second item);
#   * a repeated '-vector_patterns p' pair is a second assignment of the same preference, so only
#     the last pattern survives - that one does export, but only its own statistic;
#   * a pattern with BOTH a leading and a trailing '...' ("...Ethcoax...") exports nothing.
# A leading '...' alone and a fully qualified hierarchical name both work. So a capture of several
# statistics is several conversions of the SAME result container whose bodies are concatenated:
# the series layout is one block per statistic (an empty line, the preamble, the column header,
# then the rows), which is exactly what concatenating single-statistic exports produces.
pat_count=0
if [ -n "$patterns" ]; then
  old_ifs="$IFS"
  IFS=';'
  for p in $patterns; do
    [ -n "$p" ] || continue
    case "$p" in
      *,*) IFS="$old_ifs"; nl_die "pattern '$p' contains a comma; the converter takes one pattern per invocation and a comma-separated list was measured to export nothing" 64 ;;
    esac
    pat_count=$((pat_count + 1))
    eval "pat_$pat_count=\$p"
  done
  IFS="$old_ifs"
fi

# A summary or scalar export has to be clipped to the measurement window: its columns describe the
# whole file, so an unclipped export would answer with whole-run numbers that still contain the
# warm-up the case discards.
clip_args=""
if [ -n "$win_start" ]; then
  clip_args=" -vector_min_time $win_start -vector_max_time $win_end"
fi

# nl_conv_cmd <pattern> <vm output path> - the conversion command for one pattern.
nl_conv_cmd() {
  pat="$1"; out="$2"; args=""
  [ -n "$pat" ] && args=" -vector_patterns \"$pat\""
  case "$mode" in
    vector_data)
      # Not clipped on purpose (see the usage note): the harness reduces the series itself.
      printf '%s %s -m "%s" -vector_data -vector_data_format %s -output_file_path "%s" -time_precision 17 -data_precision 17%s' \
        "$vm_cd" "$(nl_exe op_cvov)" "$tag" "$format" "$out" "$args" ;;
    vector_header)
      printf '%s %s -m "%s" -vector_header -vector_header_format %s -output_file_path "%s" -time_precision 17 -data_precision 17%s%s' \
        "$vm_cd" "$(nl_exe op_cvov)" "$tag" "$format" "$out" "$clip_args" "$args" ;;
    *)
      # Scalars live *in the output-vector container* - no batch tool has an os_file/scalar_file
      # preference, and op_runsim's own help says it records scalars "in the .ov file". So the
      # batch route to scalars is op_cvov -scalar, not op_cvos: that converter reads the separate
      # .os container, which only the GUI's scalar collection produces.
      printf '%s %s -m "%s" -scalar -output_file_path "%s" -data_precision 17%s%s' \
        "$vm_cd" "$(nl_exe op_cvov)" "$tag" "$out" "$clip_args" "$args" ;;
  esac
}

conv_tool=op_cvov
case "$mode" in
  vector_data) stage_window="" ;;
  *)           if [ -n "$win_start" ]; then stage_window="$win_start $win_end"; else stage_window=""; fi ;;
esac

# One conversion per pattern, and at least one so that a pattern-less summary or scalar export
# still runs. Each writes its own text file inside the share.
conv_n=$pat_count
[ "$conv_n" -eq 0 ] && conv_n=1
conv_cmd=""
i=1
while [ "$i" -le "$conv_n" ]; do
  eval "this_pat=\${pat_$i:-}"
  if [ "$conv_n" -eq 1 ]; then part="$vm_txt"; else part="$NETLAB_STAGE_UNC\\$tag.$i.txt"; fi
  this_cmd=$(nl_conv_cmd "$this_pat" "$part")
  eval "conv_$i=\$this_cmd"
  if [ -z "$conv_cmd" ]; then conv_cmd="$this_cmd"; else conv_cmd="$conv_cmd ; $this_cmd"; fi
  i=$((i + 1))
done

# A run leaves its container, its log and its tables in the model directory - the only directory
# the simulator looks in. A capture over a seed list would fill it up, so each seed cleans up after
# its own text has been written. `del` is given each pattern separately: one missing file must not
# stop the others.
clean_cmd="$vm_cd (del /q \"$tag.ov\" 2>nul & del /q \"$tag-DES-*.ov\" 2>nul"
clean_cmd="$clean_cmd & del /q \"$tag.log\" 2>nul & del /q \"$tag*.ot\" 2>nul"
clean_cmd="$clean_cmd & rmdir /s /q \"$tag.olf.dir\" 2>nul) & echo CLEANED"

if [ "$NETLAB_DRY_RUN" = "1" ]; then
  nl_vm "mkdir \"$NETLAB_STAGE_UNC\" 2>nul" 10
  nl_vm "$run_cmd" "$timeout"
  i=1
  while [ "$i" -le "$conv_n" ]; do
    eval "this_cmd=\$conv_$i"
    nl_vm "$this_cmd" 300
    i=$((i + 1))
  done
  nl_vm "$clean_cmd" 60
  printf 'OUT> %s\n' "$out_file"
  printf 'HEADER>\n'
  nl_stage_header "$conv_tool" "$mode" "$format" "$net_name" "$seed" "$conv_cmd" "$selection" "$stage_window" "$sim_attrs" "$duration"
  exit 0
fi

nl_need_winrun
mkdir -p "$NETLAB_STAGE_LINUX" || nl_die "cannot create the staging directory $NETLAB_STAGE_LINUX"
nl_part_file() { if [ "$conv_n" -eq 1 ]; then printf '%s/%s.txt' "$NETLAB_STAGE_LINUX" "$tag"; else printf '%s/%s.%s.txt' "$NETLAB_STAGE_LINUX" "$tag" "$1"; fi; }
i=1
while [ "$i" -le "$conv_n" ]; do
  rm -f "$(nl_part_file "$i")"
  i=$((i + 1))
done

nl_vm "mkdir \"$NETLAB_STAGE_UNC\" 2>nul" 20 >/dev/null

run_out=$(nl_vm "$run_cmd" "$timeout")
case "$run_out" in
  *"not set"*|*rror*|*ERROR*|*Abort*)
    printf 'netlab-opnet: the run of %s (seed %s) failed:\n%s\n' "$net_name" "$seed" "$run_out" >&2
    exit 4
    ;;
esac
if [ -z "$run_out" ]; then
  printf 'netlab-opnet: the VM produced no output for the run of %s (seed %s); is the poller still alive?\n' \
    "$net_name" "$seed" >&2
  exit 3
fi

# Each conversion is checked on its own: an empty text means that one pattern matched nothing, and
# naming which pattern is the difference between a fixable mistake and a mystery.
i=1
while [ "$i" -le "$conv_n" ]; do
  eval "this_cmd=\$conv_$i"
  eval "this_pat=\${pat_$i:-}"
  conv_out=$(nl_vm "$this_cmd" 300)
  if [ ! -s "$(nl_part_file "$i")" ]; then
    printf 'netlab-opnet: the converter produced no text for %s (seed %s), pattern %s of %s (%s):\n%s\n' \
      "$net_name" "$seed" "$i" "$conv_n" "${this_pat:-<none>}" "$conv_out" >&2
    exit 5
  fi
  i=$((i + 1))
done

mkdir -p "$(dirname -- "$out_file")" || nl_die "cannot create the output directory for $out_file"
{
  nl_stage_header "$conv_tool" "$mode" "$format" "$net_name" "$seed" "$conv_cmd" "$selection" "$stage_window" "$sim_attrs" "$duration"
  # Strip the carriage returns the VM adds; keep everything else byte for byte. Several
  # single-statistic exports concatenate into exactly the layout of one multi-statistic export.
  i=1
  while [ "$i" -le "$conv_n" ]; do
    tr -d '\r' < "$(nl_part_file "$i")"
    i=$((i + 1))
  done
} > "$out_file" || nl_die "cannot write $out_file"

i=1
while [ "$i" -le "$conv_n" ]; do
  rm -f "$(nl_part_file "$i")"
  i=$((i + 1))
done
nl_vm "$clean_cmd" 120 >/dev/null
printf 'wrote %s\n' "$out_file"
