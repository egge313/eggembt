# eggembt: implementation plan for temporal logic in the ant colony

Audience: a coding assistant (DeepSeek) working on the eggembt C++17 code base.
Reference: the eggembt design report (kettunen2026), Sections 2.4, 2.5, 4.5, 4.9, 4.11, 4.12, 4.13, 6.1, 7.2, 7.3, 13.9.
Rule of the project: the code is the ground truth. Where the report and the code disagree, follow the code and tell the maintainer (Egge).

## Status (2 January 2027, v0.4.9)

All phases and lanes A–F are implemented and tested; task G (T34, journal.md
§84) completed the documentation, version and publication pass, and task H
(T35, journal.md §85) completed the final integration.  The shipped
implementation is the ground truth where a proposed name or detail below
differs; the implementation notes in each phase record the actual names and
limits.

| plan item | shipped as | task and record |
|-----------|------------|-----------------|
| stable residual contract | canonical `TemporalResidual`, `stableId()`, normalization, accepting/vacuity/antecedent helpers | T22, journal.md §76 |
| Phase 1, Phase 2 / item 2 | temporal residual monitor and ants as predictors (`--no-ant-monitor` opt-out; monitor on by default) | T19, journal.md §75 |
| Phase 3 / item 3 | `--property-coverage`, campaign aggregate, ant virtual visits and `(edge, residual)` novelty | T24/T26/T27, journal.md §§78–80 |
| Phase 4 / item 1 | property suffix `--suffix-kind property` | T23, journal.md §77 |
| Phase 5 / item 4 | `--suggest-property-goals` | T28, journal.md §81 |
| evaluation | first predictor experiment; deterministic 10,000-state comparison | T19 §75, T32 §82 |
| test matrix | T20 matrix across six test files | T33, journal.md §83 |
| documentation and release | docs, version, publication | T34, journal.md §84 |
| final integration | default-off comparison, full tests, publication check | T35, journal.md §85 |

## 1. Goal

At the start of the work temporal properties (Section 2.5: finite-trace LTL,
kinds `require`, `forbid`, `seek`) were evaluated only on real runs, over
belief sets. The ants did not see them. The goal was to let the ants:

1. carry property monitors along their virtual walks and predict violations and satisfactions before the SUT is touched;
2. use the monitor state as a compact, meaningful memory key (a "property suffix") next to the T-suffix and P-tail;
3. count coverage over (edge, monitor state) so that vacuous satisfaction is visible and avoidable;
4. optionally let the suggester treat accepting monitor states as goals.

All four are now implemented. The monitor is on by default when the model
declares properties (`--no-ant-monitor` turns it off); the other three
features are opt-in and off by default. With every opt-in flag off, output
is identical to the previous version for the same seed, apart from the
intentional version string.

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

Status: reconnaissance preceded T19 (journal.md §75); the default-off
regression checks are part of the T33 matrix (journal.md §83), including
console, JSON, run log, campaign log and pheromone dump.

## 4. Phase 1: a progression monitor (library only) (done in T19, journal.md §75; stable contract T22, journal.md §76)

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

Implemented: `TemporalResidual` (`src/model/Temporal.h/.cpp`) is the
canonical residual monitor with `observe()`, `atEnd()`, `key()` and
`stableId(net)`; `TemporalMonitor` drives the real-run evaluation.  The
shipped residual-tree cap is 512 nodes, raised to twice an initially larger
formula and hard-limited at 16384 nodes; over the cap the residual becomes
the conservative unknown and never produces a definite verdict.  The
separate 4096 cap is the per-property stable-residual set of
`--property-coverage` (`TemporalMonitor::kMaxCoverageResiduals`), and the
interning map is cleared at 65536 entries.  T22 (§76) added capped-aware
equality and keys, process-independent `stableId()`, constant and memoryless
predicates, tuple normalization, accepting-state predicates, vacuity
tracking, and response-antecedent extraction.

**Tests.**

- Unit tests per operator, including nested U and G/F combinations and `X` at the last position.
- A differential property test: random formulas times random traces on random small nets. The monitor's `closeAtEnd` must equal the existing evaluator's verdict when the belief set is a single marking. Any disagreement is a bug in one of them; report it, do not hide it.
- A check that a prefix verdict True or False is never later contradicted by a longer trace.

## 5. Phase 2: ants carry monitors and predict (done in T19, journal.md §75)

The flag proposed here as `--ant-properties predict` was not shipped under
that name: the predictor is the default-on temporal monitor of
`--no-ant-monitor` (the ants-without-monitor control).

1. **Start state.** When an ant starts from the belief markings, its monitor vector starts from the real run's current residuals, not from the initial ones. The ant then continues the real trace in imagination.
2. **Per step.** After each arrival, advance every monitor with `step`.
3. **Only definite prefix verdicts act.** An ant never uses `closeAtEnd`: its 40-step walk is not the end of the SUT's trace. Open means nothing happens.
4. **Mapping to existing mechanisms (do not invent a new policy):**
   - definite violation of a `require` or `forbid` is handled by the same code path as an error marking or error transition, so that whatever policy exists there (target until the coverage criteria are met, optional one-time, then avoidance by pheromone) applies uniformly;
   - definite satisfaction of a `seek` or `require` goes through the same path as a reached target.
   Read the arrival rules (i)-(v) in report 4.9 and reuse them, including the back-propagation depth and decay. Add only two amounts as parameters, `property_violation_amount` and `property_target_amount`, defaulting to the values the corresponding existing paths use.
5. **Counters.** Add `predicted_violations` and `predicted_satisfactions` per property to the campaign aggregate, clearly separate from the real `properties` entries.

Implemented: each ant starts from the initial residual of each declared
property (not from a live run's current residual) and observes the exact
marking of its start state and every arrival, including suppressed
prelude/interlude steps; the virtual walk is therefore its own trace.
Only definite prefix verdicts act, exactly as in the verdict table: a
satisfied `require`, `forbid`, or `seek` deposits the existing target amount
(2.0, scaled by the adaptive GACS omega where applicable) with the ordinary
back-propagation and continues; a violated `require` or `forbid` deposits
the existing catastrophe amount (3.0, similarly scaled) with
back-propagation, latches that property, scores the walk as a catastrophe,
and ends the ant.  The amounts reuse the existing target/catastrophe
parameters; no separate `property_violation_amount`/`property_target_amount`
flags or per-property predicted counters were added.  The campaign carries
the colony-wide counters `ant_temporal_violations`,
`ant_temporal_satisfactions`, and `ant_temporal_caps`, always separate from
the real run's `properties` entries.  The console guidance line, campaign
JSON and pheromone dump carry the switch and counters; see `userdoc.md`
§6.13 and the publication's "Ants as temporal predictors".

**Tests.** A model with one `forbid` that is reachable only after a specific prefix: with the flag on, the pheromone on the edges leading in must change after ants predict the violation; with it off, nothing changes. Golden runs unchanged with the flag off.

Covered by `tests/tst_ants.cpp`, `tests/tst_temporal.cpp`,
`tests/tst_comm10k.cpp` and `cli_test.sh`; the off control is
`--no-ant-monitor`, and T33 (§83) also checks that predictions never become
real verdicts.

## 6. Phase 3: coverage over (edge, monitor state) and a vacuity report (done in T24/T26/T27, journal.md §§78–80)

1. Record, per property, which residuals the campaign has reached (real runs, definite credit only, as the report already requires; ants count only as virtual visits).
2. Report per property: the number of distinct residuals reached, whether the property ever left its initial residual (`vacuous: true` if never), and, for `G(p -> F q)`-style properties, whether the antecedent was ever triggered.
3. Optional novelty: when the flag is on, the count-based novelty term of the choice rule (Section 4.5, 4.8) uses the count of the (edge, residual) pair instead of the edge alone, for properties that are not trivially constant. Keep the old term when the flag is off.
4. Add the figures to the console "Temporal properties" table and to `temporal_properties` in the JSON (additive fields only).

Implemented (`--property-coverage`, opt-in on `run`, `campaign`, and
`report`): real runs record, per property, the bounded set of stable
residual ids (initial residual plus every consumed trace position, refining
the latest position in place on a same-step settle), vacuity, and
antecedent applicability/triggered for response shapes `G (A -> B)` and
`G (NOT A OR B)` with propositional `A`.  The set is capped at
`TemporalMonitor::kMaxCoverageResiduals = 4096` distinct ids.  Facts are
additive per-run fields (`residuals_reached`, `distinct_residuals`,
`vacuous`, `antecedent_applicable`, `antecedent_triggered`) persisted
through run logs, campaign logs, restore and replay; the campaign aggregate
takes the sorted union of residuals, ANDs vacuity, and ORs the antecedent
flags.  Console columns `distinct`, `vacuous`, `antecedent` and the
additive JSON fields appear only when at least one recorded run carried
coverage; the historical seven-column/key output is unchanged otherwise.

The count-based novelty applies to Scratch and Persistent only (the rules
with count-based novelty): each colony keeps a real map and a per-iteration
virtual map keyed `(edge, normalized residual tuple)`, both capped at
`AntColony::kMaxPropertyCoveragePairs = 65536`.  The virtual map resets each
`iterate()` and is never merged into the real map; a non-empty arrival
tuple uses the pair counts, and an empty tuple falls back to the historical
edge counts.  `restore()` reconstructs the real map from recorded steps,
and `restorePheromones()` leaves the main map empty.

**Tests.** Covered by `tests/tst_temporal.cpp`, `tests/tst_runlogio.cpp`,
`tests/tst_ants.cpp`, `tests/tst_session.cpp`, and `cli_test.sh`; T33
(§83) covers stable ids across processes, vacuity/antecedent, additive
round-trips and default-off regression.

## 7. Phase 4: the property suffix (done in T23, journal.md §77)

1. In the pair layer of Section 4.11, allow the key to be (marking, tuple of stable residual identifiers) instead of (marking, hash of the last N transitions). Keep `--suffix-kind trace` as the default.
2. Stable identifiers: use the canonical string or a hash of it, never the interning index. A recorded run must replay and rebuild the pair store with the feature on, as the T-suffix already does.
3. Pruning: apply the existing pair-entry limits and evaporation. Residual tuples that collapse to constants are dropped from the key.
4. For memoryless properties such as `G NOT q`, the residual never changes, so the key reduces to the marking; check this and document it.

**Tests.** A fork model in which two routes reach the same marking with different obligations open (for example `F s1` and `G(p -> F q)`). The property suffix must separate them where the edge channel cannot. Verify replay reproduces the same store.

Implemented: `--suffix-kind trace|property` (default `trace`) is accepted by
`run`, `campaign` and `report`.  `property` selects
`SuffixKind::Property`, enables the pair layer on its own, and cannot be
combined with `--tsuffix` or `--ptail`; any other value is a usage error.
The key is `(marking, normalized tuple of {property_index, stableId})`.
Normalization drops invalid residuals, definite constants, and memoryless
safety invariants `G phi` with a propositional body; pending residuals,
ordinary unknown and capped unknown remain, with their declared slot index.
An empty tuple is valid, so `G NOT q` alone collapses the key to the
marking.  The separate `propertyPairs_` store shares the trace store's
limits: `tauMax` clamp, the same evaporation rates, the `1e-4` floor and
pruning, and the matured-target aging exception.  Live runs deposit
milestones, catastrophes and seeks through a residual context that observes
the initial marking and every credited target before suppression;
`rebuildPheromones()` replays the recorded marking and steps through the
same context.  `pairCount()` sums both stores; `pairEntries()` sorts state,
then kind (trace before property), then trace or residual tuple.  In the
pheromone dump a property row is `{"state": ..., "kind": "property",
"residuals": [{"property_index": ..., "id": ...}], "attract": ...,
"repel": ...}` with no trace fields.  Run/campaign JSON and the dump emit
`"suffix_kind":"property"` only for the non-default kind; `report
--suffix-kind property` rebuilds property pairs.  Trace-only methods are
inert in property mode; in property mode `eraseTransition()` erases only
the edge channels and leaves the property store alone.

## 8. Phase 5 (optional, last): the suggester (flag `--suggest-property-goals`) (done in T28, journal.md §81)

Extend the goal distance of Section 6.1 with a tier of accepting product states: a marking from which, with the current residual, a definite satisfaction of a `seek` is reachable in the explored graph. Compute lazily and boundedly (the number of product states per query is capped; fall back to marking-only distance when the cap is hit). Do not include predicted violations as goals in live suggestions unless the existing error-marking policy already does.

Implemented: `PropertyResidualContext` is available to the suggester, which searches the explored graph forward over `(marking, residual)` product states from the current belief, bounded at 4096 distinct product states per suggestion. Accepting products (Require/Seek true at end, Forbid false at end) form the optional `GoalTier::PropertyGoal` tier; if the cap is hit, the partial result is discarded and the ordinary marking-only distance is used. Default off, so output is unchanged when the flag is off.

Details: the current product state is checked first; if it already accepts,
no product goal pulls.  `F s1` accepts only after `s1` has been observed by
the residual.  `GoalTier` order is `Rare`, `PropertyGoal`, `Target`,
`NewTransition`, `Edge`, `Frontier`, `None`; `penaltyPropertyGoal`
defaults to 0.  Predicted violations are never turned into goals, and the
existing satisfied-target veto and error-marking policy still govern
forbidden marks and plans through them.  The opt-in guidance line is
`property goals: accepting temporal product states
(--suggest-property-goals)`; campaign/report JSON carries
`"suggest_property_goals":true` only when on.  Constraints and tests are in
`tests/tst_suggest.cpp`, `tests/tst_session.cpp`, and `cli_test.sh`; T33
(§83) covers the cap fallback.

## 9. Evaluation protocol (T19/T32 measurements, journal.md §§75, 82)

Models: (a) one with a `forbid` behind a specific prefix; (b) one with a response property `G(p -> F q)`; (c) one with a `seek F s`; (d) the existing benchmarks with no properties, as a null control.

Arms, on the same seeds, wall budget and run cap, at equal CPU:

| Arm | Flags |
|-----|-------|
| A | baseline / ants without temporal monitor (`--no-ant-monitor`) |
| B | temporal predictor: the default ants-with-monitor |
| C | B plus `--suffix-kind property` |
| D | C plus `--property-coverage` |

Metrics: runs until the first real violation; real runs lost to property failures; markings and edges per CPU-second and per run; distinct residuals reached; vacuity flags. On the null control, arms B-D must match A within noise, with CPU overhead reported.

One seed is a sample, not a ranking. Use several seeds and report the spread.

Recorded measurements so far:
- T19 (journal §75) ran the first predictor comparison on
  `contrib/temporal-predictor.json` (a `forbid` and a response property) for
  seeds 1–10: monitor off gave 110 runs, 93 property failures, mean first
  failure 1.7 and 0 ant violations; monitor on gave 100 runs, 1 property
  failure (seed 1, run 2, response property), 154 ant violations and 9
  seeds with no failure.
- T32 (journal §82) ran a deterministic fixed-seed comparison in
  `tests/tst_comm10k.cpp` (`testTemporalAntComparison`) on a
  10,000-state/64,000-edge copy of the communicating-machines model with
  two `seek`, one `require`, and one `forbid` property, `--property-coverage`
  on: the non-temporal arm (`--no-ant-monitor`) recorded 5 runs, 51 events,
  50 states, 51 edges, 8 satisfied / 5 violated / 7 unfinished verdicts, 20
  coverage-recorded results, 28 residual visits / 8 distinct residuals, 5
  `property_violated` outcomes and all-zero ant counters; the temporal arm
  recorded 5 runs, 53 events, 53 states, 53 edges, the same verdict and
  residual totals, 285 ant satisfactions, 53 ant violations and 0 caps, with
  fixed-seed replay parity.  Wall-clock times are printed without a timing
  ratio being asserted.  The original property-free run-length model is
  unchanged.
- The T20 test matrix (T33, journal §83) covers the contract across
  `tests/tst_temporal.cpp`, `tests/tst_ants.cpp`, `tests/tst_suggest.cpp`,
  `tests/tst_session.cpp`, `tests/tst_runlogio.cpp`, and `cli_test.sh`:
  capped equality, stable ids across processes (fork and independent CLI
  processes), fork obligations that separate pair keys, replay pair-store
  parity, vacuity/antecedent facts, property-goal cap fallback,
  predicted-vs-real separation (ant predictions never change a real run's
  exit code, faults or property verdicts), and default-off output regression.

The broader multi-model/multi-seed A/B/C/D matrix above has not been run
beyond these recorded measurements; the null-control comparison for
benchmarks with no properties is covered functionally by the T33
default-off checks.

## 10. Risks and open points

- Residual growth for nested formulas: bounded by the residual-tree cap; `ant_temporal_caps` reports cap hits, and the T32 comparison recorded 0 caps.
- The ants know the true marking while real runs know only belief sets. Ant predictions may therefore be sharper than any real verdict. This is acceptable for a prediction, but real-run deposits stay anchored at definitely credited steps, and predictions never change real verdicts.
- A violated `require` or `forbid` ends a real run and costs a restart, and may need a core dump. The point of the ant prediction is to learn about it virtually, but the existing error-marking policy decides whether the colony then seeks or avoids it. No second policy was added.
- The earlier report mentioned a "temporal-logic open item" in the engineering record. That item was Claude's reply in `docs/temporal-logic-and-aco.md`; all four of its suggestions are implemented and that document records the resolution. No conflicting requirement remained.
- The property suffix collapses to marking-only keys when every property is memoryless or constant (notably `G NOT q`), so it adds nothing there; T-suffix/P-tail remains the default. A model with no properties gains nothing from any temporal-ACO feature.

## 11. Documentation

After each phase, update the relevant report sections (2.5, 4.9, 4.11, 6.1, and the parameter appendix) in the same implementation-faithful style, marking anything not yet measured as "proposed".

Task G (T34, journal §84) completed the documentation pass for v0.4.8:
`userdoc.md` covers the residual contract, property suffix (§7.2.2),
coverage/vacuity/novelty, property goals, option tables, JSON/log/dump
fields and glossary terms; `publication/kettunen2026.tex` documents the
implemented predictor, property suffix, coverage/novelty and product-goal
tiers, updates the tuning levers and parameter appendix, and was rebuilt as
the checked-in PDF; `docs/temporal-logic-and-aco.md` preserves the original
question and reply and records the current state.
