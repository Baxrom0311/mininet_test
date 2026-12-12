# Case notes: `mm1-queue`

The case itself is **data in code** (`mm1_queue()` in `sim/modules/validate/src/cases.cpp`),
because the harness reads a `ValidationCase` and nothing else; this file is the long form of its
justification, which does not fit in a comment, plus the recipe for the reference side.

## What the case is

The textbook single-server queue, and the cleanest three-way check in the catalogue: a closed form,
the reference simulator, and us.

```
gen (simple_source)  --->  queue (acb_fifo)  --->  sink
  exponential gaps          service = size/9600        counts bits, packets
  exponential sizes         one unlimited subqueue     and the sojourn time
  rounded UP to bits        FIFO, one server
```

Arrivals are Poisson with rate `lambda` = 7.03125 /s. The source draws a packet size from an
exponential distribution of mean 1024 bits, the server works at 9600 bit/s and the service time is
`size / 9600`, so the offered load is about 75 % of the server. The sink reports the sojourn time
of every packet and the bits and packets it received; the harness also derives the mean number in
the system from the two counting processes.

Runner: `run_mm1` in `sim/modules/validate/src/runner.cpp`. Two nodes, `src` (the generator) and
`srv` (the queue and the sink), on two partitions and two threads, so the validation gate runs this
stochastic model on the parallel engine.

## It is M/G/1, not M/M/1, and that is measured on both sides

The case's id and its history say M/M/1. The model is not quite that, and the reason is one line of
the source model:

    pksize = ceil (<exponential outcome>);    packet of pksize BITS

Both source models round the drawn size **up to a whole number of bits** - the installed
`simple_source` does it in `ss_packet_generate`, and `netlab::process::models::SimpleSource` does
the same `std::ceil`. So the size on the wire is `N = ceil(X)` with `X` exponential of mean
`m` = 1024, which is **geometric** on {1, 2, ...} with `p = 1 - exp(-1/m)`:

| quantity | closed form | value |
|---|---|---|
| `p` | `1 - exp(-1/1024)` | 0.00097608581802433774 |
| `E[N]` | `1/p` | 1024.5000813802071 bits |
| `E[N^2]` | `(2-p)/p^2` | 2098176.3334147218 bits^2 |
| `E[S]` | `E[N]/R` | 0.10671875847710491 s |
| `rho` | `lambda E[S]` | 0.75036627054214389 |
| `Wq` | `lambda E[S^2] / (2 (1 - rho))` (Pollaczek-Khinchine) | 0.32062604437544445 s |
| `W` | `E[S] + Wq` | 0.42734480285254939 s |
| `L` | `lambda W` (Little) | 3.0047681450640189 packets |

The M/M/1 idealisation, `W = 1/(mu - lambda)` with `mu = 9600/1024 = 9.375`, gives 0.42666666666666669 s
and `L = rho/(1-rho) = 3` exactly. It is **0.159 % below** the true closed form, and `E[N]` is
0.0488 % above 1024. Those are the whole effect of the rounding.

Why bother, when 0.159 % is below what sixty replications can resolve (see "How the bands were
sized")? Because a closed form that is only approximately the model's is not a third opinion, it is
a fourth guess - and because the `Generator.Packet Size (bits)` statistic measures the rounding
directly, on both sides, so the case can show that both simulators round the same way rather than
assume it. The previous `analytic.ref` carried the M/M/1 numbers; the case now carries the exact
ones and says in the file how far apart they are.

## The source-to-queue stream delay is 1 picosecond, and why it is not zero

Our model has a stream delay between the generator and the queue, and it is not a modelled
quantity: it is the **lookahead** that the conservative parallel kernel requires on a stream whose
endpoints are in different partitions (`Simulation::connect` returns `ZeroLookahead` for a
cross-partition link with no delay, and `Network::add_stream` refuses one). The generator and the
queue are on different partitions on purpose, so that the validation gate cuts a *stochastic* model
in two.

It used to be 1 ms. That is 0.234 % of the compared sojourn time, and the reference simulator
cannot reproduce it at all: **a node-level packet stream there has no delay attribute of any kind.**
MEASURED by generating the EMA code of an installed node model: a packet stream object's whole
attribute set is `name`, `src stream`, `dest stream`, `color`, `intrpt method`, `src module`,
`dest module`, `path`. A delay is expressed by the sending call, not by the stream, so no scenario
can put one there.

So a case that keeps 1 ms is comparing two different quantities and hiding the difference inside a
5 % band. The delay is now **1 ps**, the smallest positive value `SimTime` can hold, which keeps
the partition cut and moves the compared sojourn time by 2.3e-12 of itself - eleven orders of
magnitude below what sixty replications resolve. It is still carried in the closed form
(`W + 1e-12`, `lambda (W + 1e-12)`) rather than dropped, so the number in `analytic.ref` is the
number the model produces.

MEASURED after the change, so that 1 ps is not merely assumed to be enough lookahead:
`netlab-validate determinism mm1-queue` gives identical numbers over all six effective
configurations - 1 partition with 1 and 2 threads, 2 partitions with 1, 2, 4 and 8 - over the full
sixty-seed list. The cut survives at 1 ps and the case keeps every bit of the determinism coverage
it had at 1 ms.

Two structural differences remain and are declared rather than bounded away:

* **our generator is in its own node, the reference's is not.** The reference scenario is one node
  holding all three modules, because that is what a packet stream can connect; ours is two nodes so
  that the stream can cross a partition. No compared statistic depends on the node boundary - it
  changes the statistic's *owner*, which is why the case's own keys say `src.gen` and `srv.sink`
  while the reference-side patterns say `srv.gen` and `srv.sink`.
* **the reference's sink is a repaired copy of the installed one.** `std/base/sink.pr.m` of this
  installation has a second unconditional transition out of its `DISCARD` state and aborts on the
  first packet any sink receives; the generator program writes a repaired copy and never touches
  the installation (the same repair `eth-coax-bus-csmacd` needed). The sink only discards packets,
  so the repair cannot move a compared number.

## The six numbers

| statistic | reduction | closed form | band | what it pins |
|---|---|---|---|---|
| `src.gen\|Generator.Packet Interarrival Time (secs)` | mean | `1/lambda` = 0.14222222222222222 s | 1 % rel | the arrival process, where it is drawn |
| `src.gen\|Generator.Packet Size (bits)` | mean | `E[N]` = 1024.5000813802071 bits | 1 % rel | the service-time distribution, and the `ceil` |
| `srv.sink\|Traffic Sink.End-to-End Delay (seconds)` | mean | `W + 1e-12` = 0.42734480285354937 s | 5 % rel | the queue itself |
| `srv.sink\|Traffic Sink.Traffic Received (bits/sec)` | sum-per-time | `lambda E[N]` = 7203.5161972045817 | 1 % rel | carried bit rate = offered |
| `srv.sink\|Traffic Sink.Traffic Received (packets/sec)` | sum-per-time | `lambda` = 7.03125 | 1 % rel | carried packet rate = offered |
| `mm1\|Harness.Mean number in system (packets)` | time-average | `lambda (W + 1e-12)` = 3.0047681450640189 | 4 % rel | Little's law, from two counting processes |

Six comparisons are not six independent facts. They carry four quantities that can move
independently - the arrival rate, the size distribution, the sojourn time, and the losslessness of
the queue (the carried rates equal the offered ones) - cross-checked six ways, with Little's law
tying the occupancy to the sojourn time and the arrival rate. The occupancy is the one statistic
that stays analytic-only: no single module publishes it (it is the difference of two counting
processes in different modules), so it is `derived` and the capture step skips it.

**Every compared statistic has a closed form**, so the reference file declares no
`meta no-closed-form` keys and `no_closed_form()` in `tests/test_cases.cpp` has no entry for this
case. That is the point of the case: it is the one place in the catalogue where theory, the
reference simulator and we can all be put beside each other.

## The result (2026-12-10): all six agree

```
summary: 6 pass, 0 fail, 0 inconclusive, 0 without reference, 0 error
verdict: PASS
```

Sixty runs a side over the same sixty seeds. `+-` is the standard error of the sixty-run mean.

| statistic | closed form | the reference | ours | ours vs ref | band |
|---|---|---|---|---|---|
| mean interarrival time, s | 0.14222222222222222 | 0.14194695106045999 +- 0.122 % | 0.14203986603054519 +- 0.117 % | +0.065 % | 1 % |
| mean packet size, bits | 1024.5000813802071 | 1023.3678149515320 +- 0.131 % | 1026.6294031597265 +- 0.100 % | +0.319 % | 1 % |
| mean sojourn time, s | 0.42734480285354937 | 0.42864283668150871 +- 0.880 % | 0.43080515048474249 +- 0.842 % | +0.504 % | 5 % |
| carried bit rate, bit/s | 7203.5161972045817 | 7209.9971296296299 +- 0.177 % | 7227.4122037037014 +- 0.158 % | +0.242 % | 1 % |
| carried packet rate, /s | 7.03125 | 7.0456296296296275 +- 0.122 % | 7.0403240740740749 +- 0.115 % | -0.075 % | 1 % |
| mean number in system | 3.0047681450640189 | derived, no counterpart | 3.0341278110917069 +- 0.904 % | (+0.977 % vs the form) | 4 % |

No side is more than 0.81 % from the closed form on any of the six, and the two simulators are
within 0.52 % of each other. The full table - both statistical tests, the band arithmetic, the
two-sided shape check and what the case does and does not settle - is sim/docs/validation.md
section 18. The staging text, the capture scripts and the scenario generator are in
`~/netlab-oracles/opnet/ema/` (see `refroot/mm1-queue/README.md` there); only `opnet.ref` is in
this repository.

## The load and the run length, and how they were chosen

* **The load is 75 % of the server** (`rho` = 0.7504). It has to be high enough that the queue is
  the thing being measured - at `rho` = 0.25 the sojourn time is 97 % service time and the case
  would be a test of division - and low enough that a 1800 s window estimates it. The relaxation
  time of this queue is `1 / (mu (1 - sqrt(rho))^2)` = 5.9 s, so the 200 s warm-up is 34 relaxation
  times and the transient is not what limits the case.
* **The run is 2000 s with a 200 s warm-up**, so the window holds about 12 650 packets. MEASURED
  over the sixty seeds: the per-run mean sojourn time has sd 0.0281 s, 6.5 % of its mean. An iid
  sample of 12 650 exponential sojourn times would give 0.89 %, so the autocorrelation of the
  series inflates the variance of the estimator by a factor of 53. That factor is the reason this
  case needs sixty runs and a long window rather than either alone: halving the standard error by
  the window costs four times the run, and the reference side has to pay it too.
* **The bands come from the variance of the estimator, declared as a rule before the reference
  numbers existed.** The rule, fixed here while the capture was still running: a band is **four
  times the standard error of the difference of the two 60-run means**, rounded UP to the next whole
  per cent, and never loosened afterwards. Four standard errors, because the equivalence test
  (TOST, alpha 0.05) needs the band to exceed about 1.65 standard errors before it can conclude
  anything at all, and twice that leaves room for a real difference to be seen as one rather than
  swallowed. The standard error of each side is its own measured per-run sd over 60 runs divided by
  sqrt(60), and the two are added in quadrature; for the derived occupancy, which has no reference
  counterpart, it is our side's standard error alone. The arithmetic is in section 18 of
  sim/docs/validation.md. What this rule explicitly does NOT do is pick a band after looking at the
  difference, which is why it is written down here first.
* **The window is not placed off a write instant** (the rule of validation.md 8.4), because there
  are no write instants to avoid: the source is Poisson, so the probability that a sample lands on
  200 s or 2000 s is zero. A periodic source would need 200.005/2000.005.

## The seed list: declared here before it was measured

This section was committed **before** the first reference run of the capture, so that the order of
events is in the history and not in anybody's word. The rule is the one `rip-convergence`
established (validation.md 12.1): a case with a reference scenario may not use an arithmetic seed
list, because the reference's seeding is affine in the seed and a ladder of seeds is a rank-1
lattice of its first draw rather than a sample. Every compared number of this case is an average of
random interarrivals and random service times, so a lattice would reach all of them; the case
cannot fill in `seeds_arithmetic_ok` and must not try.

* **Candidate C1**, "nothing up my sleeve": the first sixty four-digit blocks of the decimal
  expansion of **e** after the point, **computed and not transcribed** (the `rip-convergence` list
  was transcribed by hand and four of its twenty blocks were wrong). `rip-convergence` already uses
  pi, so this case uses a different constant and the two seed lists cannot be confused.

      7182 8182 8459 452 3536 287 4713 5266 2497 7572 4709 3699 9595 7496 6967 6277 2407 6630
      3535 4759 4571 3821 7852 5166 4274 2746 6391 9320 305 9921 8174 1359 6629 435 7290 334
      2952 6059 5630 7381 3232 8627 9434 9076 3233 8298 8075 3195 2510 1901 1573 8341 8793 702
      1540 8914 9934 8841 6750 9244

  Sixty distinct values, no two successive differences equal anywhere in the list.
* **Candidates C2 and C3**, in this order if C1 fails: the first sixty primes; then the first sixty
  four-digit blocks of the decimal expansion of sqrt(2). The first list that passes the criterion
  below is the case's list, and every candidate measured is written up here with its numbers.
* **The only diagnostic the seed choice may look at is the reference's first random draw.** For
  this scenario that is the **size of the first packet**: the source's first act is
  `ss_packet_generate`, which draws the size before the interarrival. It is read as the first value
  of `Generator.Packet Size (bits)` out of a **3 s** run per seed - long enough to generate a
  packet, far too short to hold any compared statistic of the case (the measurement window starts
  at 200 s). No sojourn time, no throughput and no occupancy is looked at before the list is fixed.
  The draw is normalised to `u = 1 - exp(-(k)/1024)` where `k` is the integer size, i.e. its own
  geometric CDF, so `u` is uniform(0, 1) under the model.
* **The criterion**, applied to the sixty `u` values in seed-list order:
  * **L1, no lattice**: no run of five or more consecutive successive differences
    (`u[i+1] - u[i]` mod 1) that agree within 1e-3. The arithmetic list this rule exists for
    produced a run of eighteen at `rip-convergence`.
  * **L2, coverage**: every gap between adjacent order statistics of the sixty `u` values,
    counting the wrap-around gap, is at most **0.15** of the support. An iid sample of 60 passes
    this about 99.6 % of the time (`P(max gap > x) ~ n (1-x)^(n-1)` = 60 x 0.85^59 = 0.0044), so a
    failure means something. (`rip-convergence` used 0.30 at n = 20, which is the same strength.)
  * Nothing else. In particular the sample mean of the draws is *reported* but is not a criterion,
    because a criterion on the draws' mean is a criterion on a predictor of the compared numbers.
* If all three candidates fail, the list is **not** chosen by searching further: that outcome would
  be a result about the reference simulator's seeding and would be written up as one.

### The measurement: C1 passes, and is the list

Measured immediately after the commit above, sixty 3 s runs of the reference scenario, one series
export of `Generator.Packet Size (bits)` each (`nlmm1_capture.sh startdraw`, checked by
`nlmm1_startdraw_check.py` beside it). C2 and C3 were never run, because the declared rule says the
first list that passes is the list.

| check | threshold | measured |
|---|---|---|
| L1, longest run of equal successive differences | < 5 | **1** |
| L2, largest gap between adjacent order statistics, wrap included | <= 0.15 | **0.1158** |
| mean of `u` (reported, not a criterion) | 0.5 | 0.4674 |
| sd of `u` (reported, not a criterion) | 0.2887 | 0.2775 |

No two successive differences agree even once in the sixty, the worst coverage gap is 0.116 of the
support against the 0.45 that the arithmetic list of `rip-convergence` produced, and the sample
standard deviation is within 4 % of the value a uniform sample has. The first draw itself ranges
from 10 bits to 5260 bits with a median of 594 - a geometric sample of mean 1024, as it should be -
and every run's first draw is at t = 0, which also confirms that `Start Time` 0 reached the model.

The list itself was **re-verified by recomputation** after it was committed: e to 320 digits by
summing 1/k! in exact integer arithmetic, sliced into four-digit blocks, matches the sixty values
above exactly, and all sixty are distinct. That check is here because of the transcription slip
disclosed in validation.md 12.1 - four of the twenty seeds of the RIP case were written out by hand
and wrong. A list that a rule picks has to be reproducible by the rule, not by a copy of it.

One measured fact about the converter came out of the diagnostic and is worth keeping: the
`vector_header` format's **first-value column (`[`) reads `Undefined`** for a probe-collected
vector, while the last-value column is filled. So a first draw cannot be read from a summary export
at all; it has to come from the series, which is one conversion with one pattern - the same shape
the real capture uses.

That observation got its explanation on 2026-12-12 (`sim/docs/validation.md` section 22): the
first value of an object-attached statistic's vector reads `Undefined` because the vector's FIRST
ROW is the opening row every such statistic carries at `t = 0`, not because the converter cannot
read a first value. The three hundred mm1-queue vectors in the scan behind that section are all
attached and all open that way, and our own vectors now do too - one row at `t = 0` carrying no
value, below this case's 200 s warm-up and so outside every window it compares.

## The reference scenario, and how to rebuild it

The generator is `nlmm1.em.c`, outside this repository with the rest of the reference tooling
(`~/netlab-oracles/opnet/ema/src/`); its README there carries the call-level detail, because that
is the reference simulator's own API surface. In our own words, the recipe is:

1. **Copy the source into the simulator's model directory under this case's prefix** and compile
   it with the EMA compiler. Every file this case creates in the VM starts with `NLMM1`, because
   the model directory is the only directory the simulator searches and it is shared with other
   agents.

       op_mkema -m NLMM1mk          ->  NLMM1mk.dev32.i0.em.x
       NLMM1mk.dev32.i0.em.x NLMM1-queue 0.14222222222222222 1024 9600 0

   The arguments are the case's own parameters: the interarrival mean in seconds, the size mean in
   **bits**, the service rate in bit/s and the source's start time. The program refuses an offered
   load at or above the service rate instead of writing an unstable scenario.

2. **It writes four models**, in this order:
   * `NLMM1snk.pr.m` - the repaired copy of the installed sink process model (read the model, find
     the `DISCARD` state, destroy every transition that leaves it for somewhere else, write the
     result under a new base name).
   * `NLMM1nd.nd.m` - the node model: a processor running `simple_source`, a queue running
     `acb_fifo` with one unlimited subqueue, a processor running `NLMM1snk`, and two packet streams
     `gen[0] -> queue[0] -> sink[0]`.
   * `NLMM1-queue.nt.m` - the network: a global subnet `top`, a fixed subnet `mm1`, one fixed node
     `srv` of that node model. Nothing else: no link, no tap, no second node.
   * `NLMM1-queue.pb.m` - the probe list, under the **same base name** as the network so that
     `-probe NLMM1-queue` finds it. Nine node probes on `srv.gen` and `srv.sink`, every one with
     `capture mode "normal"` so that the export is the raw sample series and not a bucket grid.

3. **Three things this scenario had to learn**, each of which would otherwise have cost a run that
   completed and recorded the wrong thing:
   * **a module's own attributes are not known to EMA on a fresh node-domain module object.**
     Setting `Packet Interarrival Time` on a newly created processor reports that the attribute is
     unknown, even after its process model has been set. The attribute has to be *declared* on the
     object first with a properties record - units, default value, flags, data type - exactly like
     a promoted attribute on a network-domain node, and only then given a literal value with the
     promotion switched off. Every units string, default and type code in the generator was read
     out of EMA code the simulator generated from an installed node model that carries the same
     attributes, never guessed: a value whose declared type does not match the process model's own
     definition is discarded silently and the definition's default takes its place.
   * **`Start Time` is a double and `Packet Size` is a string.** The attribute list is passed as a
     varargs list, so writing a `char*` where the attribute is a double does not fail, it reads
     garbage. `Packet Interarrival Time`, `Packet Size` and `Packet Format` are strings (a
     distribution specification); `Start Time` and `Stop Time` are doubles with symbol maps. And
     `Packet Size` here is in **bits** (its declared units are "bits", its default
     `constant (1024)`), unlike the `Packet Size` of the bursty source the coax case uses, which is
     in bytes.
   * **a queue module's `subqueue` attribute is a compound value**, a count and a list of subqueue
     objects, not a subqueue object. Handing it the object reports "object type not permissible for
     this attribute" and the queue module is then left without a subqueue.

4. **Verify the scenario by regenerating it.** The generator program is the provenance of the
   scenario, and the check that it is is to read the written node model back as EMA code and look
   at the values: `exponential (0.14222222222222222)`, `exponential (1024)`, `Start Time` 0,
   `Stop Time` Infinity, `service_rate` 9600, and the three process models `simple_source`,
   `acb_fifo`, `NLMM1snk`. The write step prints a "missing model files" report naming the node
   model it has just written itself; that report is benign here for the same reason the switched-LAN
   case recorded it as benign - every value is in place when the model is read back, and the
   scenario loads and runs.

## Which statistic names the reference actually registers

The case brief said these names still needed confirming. They are now confirmed by export, not by
reading source: one 100 s run with the probe list, one `-vector_header` conversion, and the names
are in the first column. All nine probed statistics produce a row, and the composition is the
**five-part** one, with the module in the name:

    mm1.srv.gen.Generator.Packet Interarrival Time (secs)       annotation "gen of mm1.srv"
    mm1.srv.gen.Generator.Packet Size (bits)
    mm1.srv.gen.Generator.Traffic Sent (bits/sec)
    mm1.srv.gen.Generator.Traffic Sent (packets/sec)
    mm1.srv.sink.Traffic Sink.End-to-End Delay (seconds)        annotation "sink of mm1.srv"
    mm1.srv.sink.Traffic Sink.Traffic Received (bits/sec)
    mm1.srv.sink.Traffic Sink.Traffic Received (packets/sec)
    mm1.srv.sink.Traffic Sink.Traffic Received (bits)
    mm1.srv.sink.Traffic Sink.Traffic Received (packets)

That matters because the composition is a property of the *statistic*, not of the probe: the
ethernet MAC's local statistics carry their module and the TCP ones do not (validation.md 13), so
the only safe procedure is the one used here - export the summary of one run first and read the
names out of it before writing a single pattern. These five patterns are what the case compares:

    ...srv.gen.Generator.Packet Interarrival Time (secs)
    ...srv.gen.Generator.Packet Size (bits)
    ...srv.sink.Traffic Sink.End-to-End Delay (seconds)
    ...srv.sink.Traffic Sink.Traffic Received (bits/sec)
    ...srv.sink.Traffic Sink.Traffic Received (packets/sec)

The group and statistic strings themselves were already attested in the installed models
(`Traffic Sink.Traffic Received (bits)`, `(bits/sec)`, `(packets)`, `(packets/sec)`,
`Traffic Sink.End-to-End Delay (seconds)`, `Generator.Traffic Sent (bits/sec)`,
`(packets/sec)`, `Generator.Packet Size (bits)`, `Generator.Packet Interarrival Time (secs)`);
what the export settles is the hierarchical composition around them.
