# The reference simulator's side of the validation harness

Three files, driven by `netlab-validate` (`probe-vm`, `capture-reference`) and runnable by hand:

| file | what it does |
|---|---|
| `lib.sh` | shared helpers: where the VM helper and the shared folder are, how a batch command is sent, the provenance block of a staging file, and the pinned column-format strings |
| `probe_vm.sh [timeout_s]` | exit 0 if the VM answers and the simulator is installed, 3 otherwise with a reason |
| `fetch_reference.sh <net_name> <seed> <duration_s> <mode> <patterns> <out_file> [timeout_s]` | run one scenario for one seed, export the chosen statistics as text, write a staging file |

## How it works

The simulator runs inside a Windows VM. `winrun '<cmd.exe command>' [timeout]` drops a batch file
into a shared folder, a poller inside the VM runs it and the output comes back as a text file. So
every step here is a command string:

1. `op_runsim -net_name <project>-<scenario> -duration <d> -seed <s> -ov_file ... -log_file ...`
   runs the scenario and writes its output-vector container.
2. `op_cvov -m <container> -vector_data -vector_data_format HOS# -output_file_path ...` converts
   that container to tab-separated text (or `-vector_header` with `-vector_header_format
   HOSF#tT-vsmM` for one summary row per statistic; or `op_cvov -scalar` for the scalars, which
   live in the same container - `op_cvos` reads a separate `.os` file that a batch run never
   produces; see sim/docs/validation.md).
3. `fetch_reference.sh` prepends our own provenance block and writes the result as a *staging
   file*, which `netlab-validate parse-export` turns into a reference file of numbers.

The column-format strings are pinned in `lib.sh` and recorded in the staging file's header, so the
parser never guesses a layout. `netlab-validate parse-export --case <id> --out <file> <staging
files...>` does the conversion offline, so a capture and its interpretation are separate steps and
a staging file can be re-parsed after a parser fix.

## Reproducing a capture by hand

```sh
export NETLAB_OPNET_TOOLS=$PWD/sim/tools/opnet
sim/tools/opnet/probe_vm.sh 20
for s in 1001 1002 1003; do
  sim/tools/opnet/fetch_reference.sh myproj-mm1 $s 2000 vector_data \
      '...sink.Traffic Sink.End-to-End Delay (seconds)' /tmp/stage/seed-$s.txt
done
netlab-validate parse-export --case mm1-queue --out sim/validation/reference/mm1-queue/opnet.ref \
    /tmp/stage/seed-*.txt
```

`NETLAB_DRY_RUN=1` makes both scripts print the batch commands instead of running them, which is
how the command construction is tested without a VM
(`sim/modules/validate/tests/test_vm.cpp`).

## Status and caveats

* The command lines are built from the batch tools' own built-in preference help, read on the real
  installation (see the table in `sim/docs/validation.md`). The **text layouts that the converters
  emit have not yet been observed**: at the time of writing the poller inside the VM is not
  running, so no scenario could be captured. The parsers are written against the documented column
  vocabulary and the pinned format strings, they are strict (a row whose column count does not
  match the declared format is an error with a line number), and they are tested against staging
  samples we wrote ourselves. Expect to adjust `parse_vector_data_body` once the first real export
  is in hand, and re-parse the staging files rather than re-run the VM.
* A scenario of ours has to exist in the reference simulator before a case can be captured. The
  case definitions carry the description of the scenario to build in their `opnet_note`.
* Nothing from the VM except numbers may enter this repository: no model, no project, no result
  container, no documentation text.
