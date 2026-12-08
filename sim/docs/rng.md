# rng module design note

Library `netlab_rng`, namespace `netlab::rng`. Headers: `generator.hpp`, `distributions.hpp`, `pdf_spec.hpp`.

## Generator
xoshiro256** (256-bit state, period 2^256-1, passes BigCrush), seeded with splitmix64.
Chosen over PCG64 because it needs only 64-bit integer ops (no 128-bit multiply) and has a
published jump function. All integer output is bit-exact on every platform.

`Rng(seed, stream_id, substream)` hashes the three coordinates through the splitmix64 finalizer
(distinct additive constants so coordinate permutations differ), then expands the 64-bit hash into
the 256-bit state with splitmix64. A stream depends only on its coordinates, never on creation order,
event interleaving or thread count: give every process/module its own `(seed, stream_id)`.
`jump()` (2^128 steps) is available for explicit partitioning.

`uniform01` uses 53 bits ([0,1)); `uniform_open` gives (0,1] for `log`. `below`/`uniform_int` use
Lemire's unbiased method with a portable 64x64->128 high-multiply.

## Distributions
Own implementations, no `std::*_distribution`: uniform, exponential (inversion), normal (Box-Muller,
stateless: 2 uniforms per sample, the sine branch is discarded so a sample never depends on
hidden state), lognormal, gamma (Marsaglia-Tsang, shape<1 boost), erlang, weibull, pareto,
triangular, poisson (Knuth <30, PTRS above), binomial (inversion when n*min(p,1-p)<30, BTRS above),
geometric, bernoulli, discrete/empirical (Vose alias table).

Portability caveat: real-valued samplers call libm (`log`, `exp`, `cos`, `pow`, `lgamma`), which may
differ in the last ulp across platforms. Generator output and integer-valued results are exact except for
vanishingly rare rejection-boundary cases; real-valued pinned tests use a 1e-12 tolerance. Same
binary + same platform is always bit-identical.

## PdfSpec / Distribution
`PdfSpec::parse("exponential(0.5)")` -> name + params. Parameter conventions: exponential(mean),
normal(mean,sd), lognormal(mu,sigma of ln X), gamma/weibull/erlang/pareto(shape-or-k, scale),
geometric(p) = failures before first success, discrete(w0,..) -> index, discrete(v:w,..) /
empirical(..) -> value. `Distribution::create` validates and exposes `sample`, analytic `mean()` and
`variance()`. Errors are `std::expected<_, Error>`; no exceptions.

## Tests
Pinned known-answer vectors (splitmix64 reference, xoshiro reference state, seeded/stream/jump
outputs), stream independence (distinct coordinates, correlation), KS tests (alpha=0.001) for
continuous distributions, chi-square (alpha=0.001, Wilson-Hilferty critical values) for discrete ones,
mean/variance checks, reproducibility. Seeds are fixed; a failure means a behaviour change.
