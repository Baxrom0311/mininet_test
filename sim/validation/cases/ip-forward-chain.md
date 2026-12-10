# Case notes: `ip-forward-chain`

The case itself is **data in code** (`sim/modules/validate/src/case_ip_forward_chain.cpp`,
declared in `case_ip_forward_chain.hpp` and named in one line of `builtin_cases()`); this file is
the long form of its justification, plus the recipe for the reference side.

## What the case is

A chain of four point-to-point hops and three transit routers,

    h1 --- r1 --- r2 --- r3 --- h2

carrying ONE constant-bit-rate flow from h1 to h2 over static routes. It is the first case that
compares the IP forwarding path: the route lookup, the TTL decrement, the per-hop forwarding-CPU
service and the accumulation of per-hop delays into an end-to-end delay.

Our side builds it from the `ip` module's own process models (`ip_dispatch` + `ip_encap_v4`) with a
raw IP traffic generator above `ip_encap` - which is the shape the reference library offers traffic
to IP in without the application/profile framework. Runner: `ip-forward-chain` in
`src/case_ip_forward_chain.cpp` (the case function and its runner live in the same file so that
neither can move without the other).

Reference side: `nlipchain.em.c` under `~/netlab-oracles/opnet/ema/`, which writes
`NLIP-chain3.nt.m` and `NLIP-chain3.pb.m` straight into the simulator's model directory. Never the
GUI, and never inside this repository.

## What the first capture measured, and the two parameter mismatches it found

MEASURED 2026-12-10 on the reference scenario, 15 s exploratory run, seed 2, probe route,
`-vector_header` summary at 17 digits:

| statistic | reference |
|---|---|
| `chain.h2.traf_gen.IP Traffic Generator.Delay (secs)` | 0.020924 s (constant to every printed digit) |
| `chain.r2.ip.IP.Processing Delay (sec)` | 2.0e-5 s |
| `IP.Number of Hops` | 4 |
| `...Traffic Received (bits/sec)` | impulse pairs, max 4000 (the payload, header stripped) |
| `...Traffic Received (packets/sec)` | impulse pairs, max 1 |

The case's closed form at the time said 0.02067 s and 1.0e-5 s, so the delay disagreed by
**254 us (1.2 %)**. The difference decomposes **exactly**, to all 17 printed digits:

    0.020924 = 4 * (1 ms + (4160 + 56) bits / 1e6 bit/s) + 3 * 2.0e-5 s

which named two mismatches, both of them **parameters of the two scenarios** and not behaviour:

1. **56 bits of PPP framing per datagram per hop** (224 us over four hops). Their hosts and
   routers (`ppp_ip_station_adv`, `slip2_gtwy_adv`) put IP on PPP point-to-point interfaces, and
   their IP layer adds a 56-bit PPP header per datagram on such an interface. Our own `ip` module
   models exactly that (`ip::kPppHeaderBits` = 56, added on an interface whose `LowerLayer` is
   `Ppp` - `spec-ip-routing-core.md` 10.3, and independently confirmed by the `tcp-transfer` case's
   measurement of 7 bytes of framing on a PPP link), but this case's interfaces were left at
   `LowerLayer::Unspecified`, so our scenario's links were not the same kind of link as theirs.
   Fixed by declaring the interfaces PPP on our side, which is what the reference node models are.
2. **The forwarding CPU's service rate.** The case asserted that 100000 packets/s was the
   installed router's own default and therefore needed no attribute on the reference side. That is
   the **process** model's documented default; the **node** model overrides it. A router with the
   attribute left alone measured 2.0e-5 s per datagram, i.e. 50000 packets/s. Fixed by setting
   `IP Processing Information`.`Datagram Forwarding Rate` EXPLICITLY on every reference router, so
   neither side depends on a default that nobody read.

Both fixes were made in the two **scenarios**, never in a model, and the second one was verified
rather than assumed: a diagnostic run at an explicit 10000 packets/s reported a processing delay of
1.0e-4 s and an end-to-end delay of 0.021164 s, and one at 100000 reported 1.0e-5 s and
0.020894 s. That pair establishes three things at once - the attribute takes effect, the forwarding
CPU charges **one** service per forwarded datagram (not two), and the fixed part of the delay
(0.020864 s = 4 * (1 ms + 4216/1e6 s)) is independent of the forwarding rate.

(Work in progress: the ten-seed capture, the band argument and the verdict follow below as they are
measured.)
