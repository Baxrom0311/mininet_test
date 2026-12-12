# results module

Statistics collection and result storage (`netlab_results`, namespace `netlab::results`).
Headers: `netlab/results/{common,format,stats,ci,writer,reader,mapped_file,aggregate,series_bounds}.hpp`.
CLI: `results_dump`.

## What a series writes at the start and the end of a run (`series_bounds.hpp`)

A statistic's *series* is not only its samples. **MEASURED** on the reference install
(`sim/docs/validation.md` section 22): every statistic attached to an object - a module's own
local statistic, or a link or channel statistic the kernel maintains - opens with **exactly one row
at the run's start instant**, carrying the value the statistic has there or *no value* when it has
none; a **global** statistic opens with nothing. Neither row is a sample.

`SeriesBounds` is that rule, and it is carried by the **registration** rather than by the writer,
so a module cannot get it wrong by forgetting it:

| factory | meaning | where it is used |
|---|---|---|
| `SeriesBounds::attached_undefined()` | object-attached, no value before anything has happened | every statistic a model writes (`op_stat_reg` local/object, `ModuleSetup::stat`) |
| `SeriesBounds::attached_value(v)` | object-attached, defined and idle at the start | kernel link/channel levels and rates (`kernel_series_bounds`) |
| `SeriesBounds::global()` | attached to no object: no opening row | `op_stat_reg` with `OPC_STAT_GLOBAL` |

`kNoValue` is a quiet NaN - "the statistic has no value at this instant", which the reference's own
converter prints as the word `Undefined`. A reader must not treat it as a sample: `validate::reduce`
drops every no-value row before it reduces anything (on both sides, so the same arithmetic runs
over the same rows), and `SeriesPlot` already skipped non-finite values before this existed. An
*infinity* is not a no-value row: it is a value, a wrong one, and it is reduced so that it reaches
`validate::summarize`, which refuses a non-finite per-seed number by name rather than quietly
dropping it.

`VectorSummary` counts no-value rows in its own `no_value` field and reduces only the rows that
carry a value, so a registered-but-never-written statistic reads `count=1 no_value=1` with zeros
rather than a row of NaNs; `results_dump` prints `n=1 (1 without a value)` for it.

`write_series(recorder, bounds, run_start, run_end, emit_samples)` is the one place either
statistic system writes a bound row. `bounds.closing`, a row at the run's **end** instant, exists
and is tested but is **off everywhere**: no measurement settles one for any statistic, and the one
model that does write at that instant (the non-coax Ethernet MAC's two rate groups, issue E-V8 in
`sim/docs/ethernet.md`) writes it from its own model code, per rate group rather than per module.

## Probe / accumulator API (`stats.hpp`, `ci.hpp`)

| Type | Purpose |
|---|---|
| `SampleStat` | count/sum/min/max/mean/variance (Welford, mergeable) |
| `TimeAverage` | integral of a step function over `SimTime`; `average(t_end)`, `integral(t_end)` |
| `Histogram` | uniform or custom bin edges, under/overflow, `pdf(bin)`, `cdf(bin)`, `quantile(p)` |
| `BucketCollector` | per-time-bucket capture: max/min/sum/count/sample_mean/time_average/sum_per_time, emits to a sink (e.g. `VectorWriter::record`) |
| `student_t_cdf/quantile`, `confidence_interval`, `batch_means_ci` | Student-t CI; batch means for autocorrelated series |

Time-average accumulates `value * picoseconds` in a double; deterministic given the same update sequence.
Time arguments must be non-decreasing. Nothing here reads a clock or uses unordered containers.

Writing: `RunWriter::write_scalar/write_int/write_stat/write_histogram` and
`RunWriter::open_vector(owner, name)` returning a `VectorWriter*` whose `record(SimTime, double)` is the hot path
(two array stores; one `fwrite` + `fflush` per chunk). I/O errors are sticky and reported by `flush()`/`close()`.
Errors never throw; APIs return `std::expected<T, Error>`.

## On-disk format (version 1, little-endian)

A run directory:

```
<run_dir>/meta.bin
<run_dir>/scalars.bin
<run_dir>/vectors/<escape(owner)>@<escape(name)>.bin
```
`escape` percent-encodes every byte outside `[a-z0-9_.-]` (upper-case letters are escaped too, so names stay distinct on case-insensitive file systems). If the result exceeds 200 bytes it is truncated to 183 bytes followed by `~` and the 16-hex-digit FNV-1a-64 hash over owner then name, each followed by a 0xFF byte; the mapping is then injective up to hash collisions. The authoritative
owner/name are stored inside each file; file names are only a convenience.
All CRCs are CRC-32/IEEE (poly 0xEDB88320, init/xorout 0xFFFFFFFF; check value of "123456789" is 0xCBF43926).

### meta.bin (48 bytes)
| off | size | field |
|---|---|---|
| 0 | 8 | magic `NLRMETA\0` |
| 8 | 4 | schema_version (=1) |
| 12 | 4 | reserved (0) |
| 16 | 8 | run_id |
| 24 | 8 | seed |
| 32 | 8 | config_hash |
| 40 | 4 | CRC of bytes [0,40) |
| 44 | 4 | reserved |

### scalars.bin
Header (16 bytes): magic `NLRSCAL\0`, u32 schema_version, u32 reserved. Followed by a sequence of records,
append-only, written in call order:

```
u32 payload_len, u32 crc32(payload), payload
payload = u8 kind, u8 0, u16 owner_len, u16 name_len, u16 0, owner bytes, name bytes, value blob
```
Value blob by kind: `0 f64` = 8 bytes; `1 i64` = 8 bytes; `2 summary` = u64 count, f64 sum, min, max, mean, m2
(sum of squared deviations; variance = m2/(n-1)); `3 histogram` = u32 nbins, u32 0, u64 underflow, u64 overflow,
(nbins+1) f64 edges, nbins u64 counts.
There is no footer: the reader parses sequentially, builds an in-memory index sorted by (owner, name) and returns
the last write for duplicate keys. A short or CRC-failing record ends parsing; the good prefix is kept and
`ScalarReader::complete()` is false.

### vectors/<name>.bin
Header (512 bytes): magic `NLRVEC\0\0`, u32 schema_version, u32 chunk_capacity (samples per full chunk),
u16 owner_len @16, u16 name_len @18, u32 0 @20, owner bytes then name bytes from @24 (max 480 total),
CRC of bytes [0,508) at @508.

Then a sequence of chunks, each:
```
u32 magic 0x4B4E4843, u32 count (1..chunk_capacity), u32 crc32(times ++ values), u32 0
int64  time_ps[count]     (SimTime picoseconds)
float64 value[count]
```
Every offset is a multiple of 8, so a memory map yields aligned `int64`/`double` columns. Full chunks have
`count == chunk_capacity`; a short chunk appears when `flush()`/`close()` is called mid-chunk, so chunks are located
by walking headers (one header per `chunk_capacity` samples). A chunk is written and flushed only when complete, so a
crash loses at most one in-memory chunk, and a torn trailing chunk is detected (size or CRC) and dropped.
Times are expected non-decreasing but the format does not require it.

### Forward compatibility
Readers reject unknown `schema_version` (`Errc::bad_version`). New fields must bump the version or use the reserved
words.

## Reading (`reader.hpp`, `mapped_file.hpp`)
- `MappedFile`: read-only mmap behind a small interface; POSIX implementation in `mapped_file_posix.cpp`, add a
  `mapped_file_win32.cpp` (CreateFileMapping) and switch in CMake for Windows.
- `VectorReader`: zero-copy spans `chunk_times_ps(i)` / `chunk_values(i)`, `at(i)`, `for_each`, `summary()`, `verify()`.
  `OpenOptions{verify_crc=true}` checks CRCs while indexing (stops at the first bad chunk). Spans are valid while
  the reader is alive. Do not modify a file while it is mapped.
- `ScalarReader`, `RunReader` (meta + scalars + sorted vector list), `read_meta`.
- Damaged header = error; damaged/truncated tail = prefix is returned and `complete()` is false.

## Aggregation (`aggregate.hpp`)
`aggregate_scalars(run_dirs)` gives per (owner,name): runs, min, max, mean, stddev, Student-t CI (`level` default 0.95,
df = n-1). Per-run value is the f64/i64 value or the mean of a summary record. Runs with damaged scalars fail the
call unless `allow_incomplete`. Intended for comparing N-seed runs against N real-tool runs.

## results_dump
```
results_dump [--json] [--verify] [--samples N] <run_dir>
results_dump [--json] --aggregate [--level L] <run_dir>...
```

## Performance (10M-sample vector, `test_throughput.cpp`)
Release, no sanitizers (Apple M-series): write ~30 Msamples/s, zero-copy scan ~430 Msamples/s, full CRC verify 0.16 s.
With ASan+UBSan the test only asserts loose floors (write > 0.3 M/s, scan > 2 M/s).
