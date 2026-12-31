# eggembt: implementation plan for temporal logic in the ant colony

Audience: a coding assistant (DeepSeek) working on the eggembt C++17 code base.
Reference: the eggembt design report (kettunen2026), Sections 2.4, 2.5, 4.5, 4.9, 4.11, 4.12, 4.13, 6.1, 7.2, 7.3, 13.9.
Rule of the project: the code is the ground truth. Where the report and the code disagree, follow the code and tell the maintainer (Egge).

## 1. Goal

Today, temporal properties (Section 2.5: finite-trace LTL, kinds `require`, `forbid`, `seek`) are evaluated only on real runs, over belief sets. The ants never see them. The goal is to let the ants:

1. carry property monitors along their virtual walks and predict violations and satisfactions before the SUT is touched;
2. use the monitor state as a compact, meaningful memory key (a "property suffix") next to the T-suffix and P-tail;
3. count coverage over (edge, monitor state) so that vacuous satisfaction is visible and avoidable;
4. optionally let the suggester treat accepting monitor states as goals.

Everything is opt-in and off by default. With every new flag off, output must be identical to the current version for the same seed.

## 2. Ground rules

- Standard C++17, CLI only, no Qt, no new third-party dependencies.
- Deterministic under a fixed seed.
- A prediction made by an ant is not a verdict. Predicted violations must never change the exit code, the fault count, or the `properties` entries of a real run. They go into separate counters.
- Persisted data (run log, campaign log, pair store) must use stable identifiers. Never persist a process-local interning index. Schema changes are additive and version-stamped (report Section 13.9); a database written by a newer tool is refused.
- Do not tune parameters on the evaluation seeds.
- Work in phases. One commit per phase. After each phase, report what changed, which tests were added, and the measured numbers.

## 3. Phase 0: reconnaissance and golden runs (no behaviour change)

1. Locate and summarise, in a short note: the property parser and canonical-form writer, the three-valued evaluator over belief sets, the end-of-trace (closure) semantics, where a run's verdicts are stored, the ant walk (report 7.2), the deposit and back-propagation code (4.9, 7.3), the pair store (4.11, 4.12), the suggester goal distance (6.1), and the coverage database.
2. Record golden runs (fixed seeds, existing benchmark models, ants on, T-suffix off and on) and store their outputs. Every later phase must reproduce them byte for byte with the new flags off.
3. Write down any place where this plan's assumptions do not match the code.

## 4. Phase 1: a progression monitor (library only)

Add a self-contained module, no colony changes yet.

**State.** A monitor state is a canonical residual formula, hash-consed into an id inside one process, and also expressible as a canonical string (this string, or a hash of it, is the stable identifier for persistence).

**Interface.**

```
MonitorId  initial(propertyIndex)
MonitorId  step(MonitorId, const Marking&)       // progression by one trace position
Verdict    verdict(MonitorId)                    // True | False | Open (prefix verdict)
Verdict    closeAtEnd(MonitorId)                 // end-of-trace semantics; must equal the existing evaluator
std::string canonical(MonitorId)
```

**Progression rules** (on a concrete marking, so atoms are true or false, never unknown):

```
prog(p)        = value of atom p (p, or p >= n) on the marking
prog(NOT a)    = NOT prog(a)           // and likewise for AND, OR, IMPLIES
prog(X a)      = a
prog(G a)      = prog(a) AND G a
prog(F a)      = prog(a) OR  F a
prog(a U b)    = prog(b) OR (prog(a) AND (a U b))
```

Simplify after each step: constant folding, absorption, idempotence, sorted operands for AND and OR. `verdict` is True or False only when the residual simplifies to a constant. Memoise `step` on (MonitorId, signature of the atoms the formula mentions evaluated on the marking). Put a cap on interned residuals per property (default 4096). On overflow, return a reserved "overflow" id whose verdict is always Open and which never deposits or keys anything.

**Tests.**

- Unit tests per operator, including nested U and G/F combinations and `X` at the last position.
- A differential property test: random formulas times random traces on random small nets. The monitor's `closeAtEnd` must equal the existing evaluator's verdict when the belief set is a single marking. Any disagreement is a bug in one of them; report it, do not hide it.
- A check that a prefix verdict True or False is never later contradicted by a longer trace.

## 5. Phase 2: ants carry monitors and predict (flag `--ant-properties predict`)

1. **Start state.** When an ant starts from the belief markings, its monitor vector starts from the real run's current residuals, not from the initial ones. The ant then continues the real trace in imagination.
2. **Per step.** After each arrival, advance every monitor with `step`.
3. **Only definite prefix verdicts act.** An ant never uses `closeAtEnd`: its 40-step walk is not the end of the SUT's trace. Open means nothing happens.
4. **Mapping to existing mechanisms (do not invent a new policy):**
   - definite violation of a `require` or `forbid` is handled by the same code path as an error marking or error transition, so that whatever policy exists there (target until the coverage criteria are met, optional one-time, then avoidance by pheromone) applies uniformly;
   - definite satisfaction of a `seek` or `require` goes through the same path as a reached target.
   Read the arrival rules (i)-(v) in report 4.9 and reuse them, including the back-propagation depth and decay. Add only two amounts as parameters, `property_violation_amount` and `property_target_amount`, defaulting to the values the corresponding existing paths use.
5. **Counters.** Add `predicted_violations` and `predicted_satisfactions` per property to the campaign aggregate, clearly separate from the real `properties` entries.

**Tests.** A model with one `forbid` that is reachable only after a specific prefix: with the flag on, the pheromone on the edges leading in must change after ants predict the violation; with it off, nothing changes. Golden runs unchanged with the flag off.

## 6. Phase 3: coverage over (edge, monitor state) and a vacuity report (flag `--property-coverage`)

1. Record, per property, which residuals the campaign has reached (real runs, definite credit only, as the report already requires; ants count only as virtual visits).
2. Report per property: the number of distinct residuals reached, whether the property ever left its initial residual (`vacuous: true` if never), and, for `G(p -> F q)`-style properties, whether the antecedent was ever triggered.
3. Optional novelty: when the flag is on, the count-based novelty term of the choice rule (Section 4.5, 4.8) uses the count of the (edge, residual) pair instead of the edge alone, for properties that are not trivially constant. Keep the old term when the flag is off.
4. Add the figures to the console "Temporal properties" table and to `temporal_properties` in the JSON (additive fields only).

## 7. Phase 4: the property suffix (flag `--suffix-kind property`)

1. In the pair layer of Section 4.11, allow the key to be (marking, tuple of stable residual identifiers) instead of (marking, hash of the last N transitions). Keep `--suffix-kind trace` as the default.
2. Stable identifiers: use the canonical string or a hash of it, never the interning index. A recorded run must replay and rebuild the pair store with the feature on, as the T-suffix already does.
3. Pruning: apply the existing pair-entry limits and evaporation. Residual tuples that collapse to constants are dropped from the key.
4. For memoryless properties such as `G NOT q`, the residual never changes, so the key reduces to the marking; check this and document it.

**Tests.** A fork model in which two routes reach the same marking with different obligations open (for example `F s1` and `G(p -> F q)`). The property suffix must separate them where the edge channel cannot. Verify replay reproduces the same store.

## 8. Phase 5 (optional, last): the suggester (flag `--suggest-property-goals`) (done in T28, journal.md §81)

Extend the goal distance of Section 6.1 with a tier of accepting product states: a marking from which, with the current residual, a definite satisfaction of a `seek` is reachable in the explored graph. Compute lazily and boundedly (the number of product states per query is capped; fall back to marking-only distance when the cap is hit). Do not include predicted violations as goals in live suggestions unless the existing error-marking policy already does.

Implemented: `PropertyResidualContext` is available to the suggester, which searches the explored graph forward over `(marking, residual)` product states from the current belief, bounded at 4096 distinct product states per suggestion. Accepting products (Require/Seek true at end, Forbid false at end) form the optional `GoalTier::PropertyGoal` tier; if the cap is hit, the partial result is discarded and the ordinary marking-only distance is used. Default off, so output is unchanged when the flag is off.

## 9. Evaluation protocol (run only after Phases 1-4 pass their tests)

Models: (a) one with a `forbid` behind a specific prefix; (b) one with a response property `G(p -> F q)`; (c) one with a `seek F s`; (d) the existing benchmarks with no properties, as a null control.

Arms, on the same seeds, wall budget and run cap, at equal CPU:

| Arm | Flags |
|-----|-------|
| A | baseline (classic) |
| B | `--ant-properties predict` |
| C | B plus `--suffix-kind property` |
| D | C plus `--property-coverage` |

Metrics: runs until the first real violation; real runs lost to property failures; markings and edges per CPU-second and per run; distinct residuals reached; vacuity flags. On the null control, arms B-D must match A within noise, with CPU overhead reported.

One seed is a sample, not a ranking. Use several seeds and report the spread.

The deterministic 10,000-state/64,000-edge comparison is in `tests/tst_comm10k.cpp` (`testTemporalAntComparison`, T32, journal §82): it adds two `seek`, one `require`, and one `forbid` property to a copy of the communicating-machines model, runs fixed-seed non-temporal (`--no-ant-monitor`) and temporal ants with `--property-coverage`, asserts the deterministic state, edge, residual and verdict counts plus replay, and prints the wall-clock times without making their ratio a failure condition.

The T20 test matrix is covered by T33 (journal §83) across `tests/tst_temporal.cpp`, `tests/tst_ants.cpp`, `tests/tst_suggest.cpp`, `tests/tst_session.cpp`, `tests/tst_runlogio.cpp`, and `cli_test.sh`: capped equality, stable ids across processes (including a fork-based check and independent CLI processes), fork obligations that separate pair keys, replay pair-store parity, vacuity/antecedent facts, property-goal cap fallback, predicted-vs-real separation (ant predictions never change a real run's exit code, faults or property verdicts), and default-off output regression.

## 10. Risks and open points

- Residual growth for nested formulas: bounded by the cap; report how often the cap is hit.
- The ants know the true marking while real runs know only belief sets. Ant predictions may therefore be sharper than any real verdict. This is acceptable for a prediction, but real-run deposits stay anchored at definitely credited steps.
- A violated `require` or `forbid` ends a real run and costs a restart, and may need a core dump. The point of the ant prediction is to learn about it virtually, but the existing error-marking policy decides whether the colony then seeks or avoids it. Do not add a second policy.
- The report mentions a "temporal-logic open item" in the engineering record. Read it in Phase 0 and fold it in if it conflicts with this plan.

## 11. Documentation

After each phase, update the relevant report sections (2.5, 4.9, 4.11, 6.1, and the parameter appendix) in the same implementation-faithful style, marking anything not yet measured as "proposed".
