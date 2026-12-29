# tl_monitor: integration brief (for a token-limited assistant)

You are given a finished, tested library. Do **not** rewrite or extend it.
Files: `tl_monitor.hpp` (header-only, C++17, no dependencies), `tl_monitor_test.cpp`.
Check it builds in the project first: `g++ -std=c++17 -O2 -Wall -Wextra tl_monitor_test.cpp && ./a.out` (about 12 s, must print `0 failed`).

## What it is

One `tl::Monitor` per temporal property. The monitor's state `tl::State` is 7 bits. You feed it one trace position at a time and ask for a verdict.

```cpp
using namespace eggembt::tl;
Monitor m(responds(Prop::atom(0), Prop::atom(1)));   // G(p -> F s)
State st = m.initial();
m.step(st, [&](int atomId){ return atomHolds(atomId); }); // once per position
Verdict v = m.verdict(st);          // Open | True | False   (definite only)
bool warn = m.pendingViolation(st); // doomed window, but only checked if R comes
bool debt = m.openObligation(st);   // currently failing, can still be repaired
uint32_t key = st.keyCode();        // 5 bits: use as memory key / pair-store key part
uint32_t full = st.fullCode();      // 7 bits: adds the two sticky vacuity bits
```

Atoms are integers you define: marking predicates (`place p >= n`) and, if needed, "transition t just fired". `step` is called with the callable that answers for the position just arrived at.

## Supported properties (anything else: unsupported, ants ignore it)

Global (level A): `always(p)` = G p, `eventually(p)` = F p, `never(p)` = G !p, `responds(p,s)` = G(p -> F s), `precedes(s,p)` = !p W s.
Scoped (level B): `spec(Pattern, Scope, P, S, Q, R)` with Pattern in {Absence, Existence, Universality, Precedence, Response} and Scope in {Global, Before R, After Q, Between Q R, AfterUntil Q R}. `p, s, q, r` are propositional formulas built with `Prop::atom/negate/conj/disj/implies`.

The exact meaning (windows, no nesting, S at the same position counts, an empty window fails Existence, unclosed Before/Between windows are vacuous) is in the header comment. If a model property does not mean exactly that, treat it as unsupported rather than approximating.

## Rules the ants must follow

1. Use only **definite** verdicts (`True`/`False`). Never use `closeAtEnd` on an ant: a 40-step walk is not the end of the SUT's trace.
2. `pendingViolation` and `openObligation` are hints only. They never deposit and never change a verdict.
3. Ant predictions are **not** real verdicts: separate counters, no effect on exit code, fault counts or the real-run `properties` entries.
4. Monitors on real runs are advanced only on steps the tracker credits definitely (same rule as the existing evaluator).

## Tasks (one session each; stop when the test of that task passes)

**Task 1. Build.** Add the header and the test to the build. Test target must pass. No other change.

**Task 2. Recogniser.** Write `std::optional<tl::Spec> toSpec(const <ExistingFormula>&, AtomTable&)`. It recognises only the shapes above; everything else returns `std::nullopt`. `AtomTable` maps each distinct atomic predicate of the model to a small int. Test: a table of (formula text -> expected Spec pattern/scope or nullopt).

**Task 3. Ants carry monitors (flag `--ant-properties predict`, default off).** Add `std::vector<tl::State>` to the ant state, one per supported property. At ant start copy the real run's current monitor states. After each arrival, call `step` with an atom callable that evaluates the atoms on the arrived marking (and arriving edge). No deposits yet. Test: with the flag off, output is byte-identical to before; with it on, a unit test checks the monitor states along a hand-made walk.

**Task 4. Deposits.** When an ant's verdict for a property turns definite: a violated `require`/`forbid` goes through the **existing error-marking/error-transition path**; a satisfied `seek`/`require` goes through the **existing reached-target path**, including back-propagation. Do not invent a new policy. Add counters `predicted_violations`, `predicted_satisfactions` per property in the campaign summary (additive JSON fields only). Test: a small model where a `forbid` is reachable only after a given prefix; with the flag on the pheromone on the edges leading in changes, with it off nothing changes.

**Task 5 (later, optional). Property suffix.** Use `keyCode()` of the monitors as an extra component of the pair-store key (`--suffix-kind property`). Persist `keyCode()`, never an index.

## Out of scope

Nested temporal operators, `U` under `G`, past-time operators, metric operators. If asked for those, stop and report.
