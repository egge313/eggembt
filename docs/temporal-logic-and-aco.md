# Temporal logic and ACO: question, proposal, and implemented state

> **Status (2 January 2027, v0.4.9).** The question and Claude's reply
> below are preserved verbatim as the historical starting point from before
> the temporal-ACO features existed.  Statements there about what the colony
> "gets today", and the suggested first experiment, describe the earlier
> code.  All four proposals have since been implemented and tested; the
> "Current state" section at the end records what shipped, the measurements,
> and the remaining caveats.

## Egge makes a question:

My question is: Can I derive some benefit in ACO from the temporal logic definitions?

## Claude replies:

Egge, I'll check the newest version of the paper for where it defines temporal logic, then judge what the colony could gain from it.

Egge, yes, and the benefit is larger than the paper currently exploits. I read Section 2.5 and searched the whole document for every mention of properties. I have not read the engineering record the paper refers to as the "temporal-logic open item", so some of this may already be on your list. I also have not viewed the figure pages (31–33) of this version as images.

What the colony gets today. Properties are evaluated only on real runs. A satisfied require or seek deposits the target amount on every believed state. A violated require or forbid ends the run as an error. The ants' virtual walks never evaluate a formula, so the colony cannot see a violation coming. It also cannot back-propagate a property lesson to the edges that lead in, as it does for catastrophes (Section 4.9).

### Where the benefit is, strongest first:

1. Product states as the memory key. An LTL monitor's residual formula
(what is still owed after the trace so far) is the minimal history the
property cares about. Keying the pair channels on (marking, residual)
instead of (marking, hash of the last N steps) gives an exact, tiny
and semantically meaningful suffix, with no hash collisions. For G NOT
q the residual never changes, so you gain nothing there. For F s1, a U
b or G(p -> F q) it separates "reached s with the obligation open"
from "reached s with it discharged", which the plain edge channel
cannot. This is the same job as the T-suffix, but the property tells
you what to remember.

2. Ants as predictors. If each ant carries the residual along its
walk, a definite violation in the graph deposits repel with
back-propagation, and a satisfied seek deposits attract with
back-propagation. Violations are expensive because they force a crash
dump and a restart, so finding them virtually before the SUT hits them
is a real saving.

3. Anti-vacuity coverage. A run that never triggers the antecedent of
G(p -> F q) satisfies it trivially. Counting coverage over product
states, with the novelty term applied to them, steers ants toward
situations where the property is actually exercised. This is the
property analogue of your edge coverage.

4. Goals for the suggester. Add a tier for accepting product states in
the backward Dijkstra of Section 6.1, next to rare transitions and
targets. A seek F s1 then pulls the live suggestion toward
satisfaction, not only the ants.

### Cautions.

Ants walk 40 steps, and a finite-trace verdict can be unfinished at the end of that walk. Only definite verdicts should deposit anything, as your real-run rule already requires.

Real runs see only belief sets, so deposits from them must stay anchored at definitely credited steps. The ants see true markings, so they can be sharper than reality, which is acceptable for a prediction.
Nested formulas can make the residual space grow. Cap it or hash it, and prune product entries as you do pair entries.

A model without properties gains nothing, so this does not help the pure structural-coverage benchmarks (the pipeline). It would need a model with require/forbid properties of the G(p -> F q) kind to show a measurable effect.

Suggested first experiment. Implement item 2 with the residual carried but not yet used as a key, and compare ants-with-monitor against ants-without on a model with one forbid and one response property. Measure runs-to-first-violation and the number of real runs spent on property failures. If that works, add item 1 as a replacement for the T-suffix on the same model, since it answers the same fork problem with less machinery.

## Current state

All four proposals are implemented in the C++17 tool, with no new
dependencies, deterministic fixed-seed behaviour, and stable persisted
identifiers.  The engineering record is in `journal.md`: §75 (T19, item 2),
§76 (T22, the stable residual contract), §77 (T23, item 1), §§78–80
(T24/T26/T27, item 3 in three parts), §81 (T28, item 4), §82 (T32, the
10,000-state comparison), §83 (T33, the test matrix), §84 (T34, these docs
and the v0.4.8 release), and §85 (T35, final integration and the v0.4.9
release).  The implementation plan and its phase status
are in `docs/eggembt_temporal_logic_plan.md`; the user manual is §6.13 and
§7.2.2, and the publication is §2.5 (temporal properties), §4.13 (property
suffix), §4.15 (ants as temporal predictors), §4.16 (property coverage and
pair novelty), §6.4 (property goals), §7.3–§7.4 (pheromone and event
selection algorithms), and §12 (tuning levers).

### 1. Ants as predictors (item 2)

Each ant carries one canonical temporal residual per declared property along
its 40-step virtual walk over exact model markings.  A residual is a
canonical LTLf derivative, not a replay of the trace; a residual tree is
capped at 512 nodes, raised to twice an initially larger formula and hard
limited at 16384, and a residual over the cap becomes the conservative
unknown and never produces a verdict.

The ant monitor is **on by default** when the model declares properties;
`--no-ant-monitor` turns it off for the ants-without-monitor control.  The
ant observes the start marking and every arrival.  Only a definite verdict
acts: a satisfied `require`, `forbid`, or `seek` deposits the target amount
of attract pheromone with the ordinary back-propagation and the walk
continues; a violated `require` or `forbid` deposits the catastrophe amount
of repel pheromone with back-propagation, latches that property, scores the
walk as a catastrophe, and ends that ant.  A walk ending with unresolved
residuals deposits nothing: ants never call the end-of-trace check on a
truncated walk.  Predictions are counted separately
(`ant_temporal_violations`, `ant_temporal_satisfactions`,
`ant_temporal_caps`) and never change a real run's verdict, exit code, fault
count, or `properties` entries.

The measured first experiment is in `contrib/temporal-predictor.json` (one
`forbid` and one response property, ten seeds): ants without the monitor
spent 110 real runs and lost 93 to property failures (mean first failure
1.7); ants with the monitor spent 100 runs and lost 1 (seed 1, run 2, to
the response property before that branch was learned), with 154 ant
violations predicted as repellent lessons.

### 2. Product states as the memory key (item 1)

`--suffix-kind trace|property` (default `trace`) chooses the pair-store key.
`--suffix-kind property` keys a separate pair store on
`(marking, normalized tuple of (property_index, stable residual id))`:
stable ids are canonical, process-independent serializations that never use
an interning index; the tuple drops invalid residuals, definite constants,
and memoryless safety residuals (`G phi` with a propositional body), while
pending residuals and both ordinary and capped unknowns remain.  An empty
tuple is valid, so a model whose only property is `G NOT q` collapses the
key to the marking alone and gains nothing from this layer.  `property`
cannot be combined with `--tsuffix` or `--ptail` and enables the pair layer
on its own.  It shares the pair channel cap, evaporation, pruning floor,
and matured-target aging exception, is deposited on real milestone,
catastrophe, and sought-crash attract arrivals, advances through suppressed
prelude and interlude steps, steers ants and the suggester, and is rebuilt
from recorded steps by `report --suffix-kind property`.  The pheromone dump marks property
rows with `"kind":"property"` and a `residuals` array; deterministic
ordering and replay keep the store identical across processes.

### 3. Anti-vacuity coverage and pair novelty (item 3)

`--property-coverage` is opt-in on `run`, `campaign`, and `report`.  On
real runs only, each property records the bounded set of stable residual ids
reached from the initial residual through every consumed trace position
(capped at 4096 ids), whether the run was vacuous (never left the initial
residual), and, for the response shapes `G (A -> B)` and `G (NOT A OR B)`
with propositional `A`, whether the antecedent applied and was definitely
true somewhere.  The facts are additive per-run fields
`residuals_reached`, `distinct_residuals`, `vacuous`, `antecedent_applicable`,
and `antecedent_triggered`, persisted through replay and restore.  A
campaign aggregates the union of residuals, ANDs vacuity, and ORs the
antecedent flags; the console table gains `distinct`, `vacuous`, and
`antecedent` columns and `temporal_properties` gains the matching fields
only when coverage was recorded.  With the switch off, no coverage field or
column appears.

Coverage also counts bounded `(edge, normalized residual tuple)` pairs: a
real map filled at credited real-run steps and a per-iteration virtual map
filled by ant input traversals (reset every iteration, never merged into the
real map), each capped at 65,536 distinct keys.  Under `Scratch` and
`Persistent`, a non-empty arrival tuple replaces the historical edge counts
in the count-based novelty with the pair counts; an empty tuple falls back
to the edge counts.  The other trail rules keep their historical novelty.

### 4. Goals for the suggester (item 4)

`--suggest-property-goals` (opt-in on `run` and `campaign`) lets the
suggester treat accepting temporal product states as goals.  It searches the
explored graph lazily forward from the current belief and aligned residual
context over `(marking, residual)` product states, at most 4096 distinct
states per suggestion; over the cap, all product goals for that query are
discarded and the ordinary marking-only distance is used.  Acceptance is
`Require`/`Seek` true at the end of the trace and `Forbid` false; `F s1`
accepts only after `s1` has been observed.  An already-accepting current
product adds no pull, and predicted violations are never turned into goals.
The accepting products form `GoalTier::PropertyGoal`, ranked after rare
transitions and ahead of the ordinary target and coverage tiers; the
existing error-marking and satisfied-target policies still apply.  The
console guidance line and JSON `"suggest_property_goals":true` appear only
when the switch is on.

### Measurements and tests

Besides the first experiment above, `tests/tst_comm10k.cpp` (`T32`, journal
§82) compares fixed-seed non-temporal (`--no-ant-monitor`) and temporal ants
with `--property-coverage` on a 10,000-state/64,000-edge model.  Both arms
fit the same verdicts (8 satisfied, 5 violated, 7 unfinished; 5
`property_violated` outcomes) and residual coverage (28 residual visits, 8
distinct); the temporal arm recorded 285 ant satisfactions and 53 ant
violations with 0 residual caps, against all-zero ant counters in the
control.  Wall-clock times are printed but no timing ratio is asserted.  The
T20 matrix (`T33`, journal §83) covers capped equality and stable ids across
processes, fork obligations that separate pair keys, replay pair-store
parity, vacuity and antecedent facts, product-goal cap fallback,
prediction-versus-real separation, and default-off output regression.

### Caveats

- A model without temporal properties gains nothing from any of these
  features; the pure structural-coverage benchmarks are unaffected.  The
  ant monitor is the only feature on by default, with `--no-ant-monitor` as
  its control; the property suffix, coverage, and product-goal suggester are
  opt-in and leave default output byte-identical.
- Ants see exact graph markings, so their predictions can be sharper than a
  real run's belief-based verdicts.  Predictions never become real verdicts;
  real deposits remain anchored at definitely credited steps.
- Residuals grow with nested formulas; the residual tree cap, the 4096-id
  per-property coverage set, the 65,536-key coverage pair maps, and the 4096
  product-state search cap bound time and memory.  Capped residuals never
  invent a definite verdict.
- On a property whose residual never changes (for example `G NOT q`), the
  property suffix collapses to the marking alone, as Claude's reply warned.
  The T-suffix/P-tail remains the default pair layer.
