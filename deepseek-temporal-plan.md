## Current state:
reconnaissance is done, no source changes yet, 1d8f4a1 is green. T20/T21 break into these areas, ordered by dependency.

## Blocking foundation
A. Stable residual contract — src/model/Temporal.{h,cpp}, tests in tst_temporal.cpp

Make equality/key include capped_; currently operator== ignores it and key() hashes only the root.
Add a stable residual identity: canonical text or a collision-free hash of it. Never the pool/intern index.
Add constant detection, residual-tuple normalization (drop constants, memoryless reduction), accepting-state predicate, vacuity/antecedent helpers.
This is the interface used by all three T20 items, so it should have one owner and land first. I should own this.
Why it is risky: compact, capped, and persisted residuals must mean the same thing across processes and after replay.

## Feature lanes
B. Item 1 — property suffix (--suffix-kind property)

AntColony.{h,cpp}, Session.cpp, Suggester.cpp, Commands.cpp, Report.cpp, RunLogIO.cpp, RunLog.cpp.
Generalize the pair store from array<uint32_t,8> tsuffix to stable residual-ID tuples without changing trace-mode deposits, lookup, age, erase, formatting, or P-tail semantics.
Thread the property residual context through ant walks, live run deposits, rebuildPheromones, Suggester pair lookup, and replay.
Hard part: many integration points and preserving byte-identical default behavior.
Good candidate for a second engineer only after A’s API is frozen; otherwise high merge-conflict risk with C.

## C. Item 3 — property coverage (--property-coverage)

Split into three manageable parts; C.a is the first and lands alone:

### C.a — real-run coverage core and additive per-run persistence (done in T24, journal.md §78)

TemporalMonitor, Temporal result types, Session.cpp, RunLogIO.cpp, CampaignLog.cpp, Report.cpp, Commands.cpp.
On real runs only (definite beliefs; ant visits are never real coverage), record per property the bounded set of reached stable residual ids (initial residual plus every consumed trace position, never pool/intern indices), vacuity (never left the initial residual), and for response shapes `G (A -> B)` / `G (NOT A OR B)` the antecedent applicability and definite-True triggered flag. Wire the opt-in `--property-coverage` through `run`, `campaign`, and `report`; default-off output stays byte-identical. Persist the facts additively per run in run logs, campaign logs, and report JSON with replay/adopt parity and no format break for older logs.

### C.b — campaign aggregate reporting (done in T26, journal.md §79)

Report.cpp, CoverageDb.{h,cpp} if needed.
Aggregate the persisted real-run facts per property across a campaign: union of distinct residuals reached, vacuity when no run left the initial residual, and whether a response antecedent was ever triggered. Add the figures to the console "Temporal properties" table and as additive fields to `temporal_properties` in the JSON, keeping replay/report parity and unchanged output when no coverage was recorded.

### C.c — ant virtual visits and (edge, residual) novelty (done in T27, journal.md §80)

AntColony.{h,cpp}, Session.cpp.
Track per-iteration ant visits as virtual only (never counted as real coverage) and count `(edge, normalized residual tuple)` pairs, bounded, for coverage visits. When `--property-coverage` is on, let the Scratch/Persistent count-based novelty term use the `(edge, residual)` count for non-trivially-constant properties; keep the historical edge term when off, and preserve replay parity and bounded memory.

Hard part: exact semantics for vacuity/antecedent and making coverage survive persist → load → replay. Implemented: credited real-run steps add to the bounded pair map, ant traversals add only to the per-iteration virtual pair map (reset each `iterate()`, never real), an empty normalized tuple falls back to the historical edge counts, `restore()` reconstructs the real pair map from the recorded steps, and both maps cap at 65,536 keys.

## D. Item 4 — product-goal suggester (--suggest-property-goals) (done in T28, journal.md §81)

Suggester.{h,cpp}, small wiring in Session.cpp / Commands.cpp.
Add accepting product states as a goal tier in backward Dijkstra, bounded per query, with marking-only fallback on cap.
Acceptance: Require/Seek when atEnd() is True, Forbid when False; F s1 accepts only after s1.
Most self-contained engine lane after A. Good for a helper who wants code rather than docs/tests.
Implemented: a lazy forward product graph from the live residual context over the explored graph, capped at 4096 distinct (marking, residual) states per suggestion; accepting products seed a property goal tier ahead of ordinary coverage/target ties, while a cap hit or already-accepting current product discards the product tier and leaves marking-only distance untouched. `--suggest-property-goals` is opt-in on `run` and `campaign`, with no default output change.

## Independent lanes available now
E. T21 — 10,000-state comparison (done in T32, journal.md §82)

Extend tests/tst_comm10k.cpp with suitable temporal properties and a deterministic fixed-seed comparison of non-temporal versus temporal ants.
tst_comm10k.cpp already models 10,000 states / 64,000 edges; it currently lacks temporal properties.
Open question: what should “compares seriously” assert? I’d assert deterministic state/edge/residual/verdict counts and correctness, and print wall-clock comparison without making a flaky timing ratio the only failure condition. This is a good handoff lane.
Implemented: `testTemporalAntComparison()` adds four properties to a copy of the 10,000-state/64,000-edge model (two `seek` goals, a `require` safety property, and a `forbid`) and runs fixed-seed `--no-ant-monitor` and temporal-monitor campaigns with `--property-coverage`. It pins the deterministic run, event, state, edge, residual, verdict and ant-prediction counts, checks verdict consistency and fixed-seed replay, and prints both wall times without asserting a timing ratio. The original run-length benchmark model is unchanged.

## Test matrix
F. T20 test matrix (done in T33, journal.md §83)

tst_temporal.cpp, tst_ants.cpp, tst_suggest.cpp, tst_session.cpp, tst_runlogio.cpp, cli_test.sh.
Covers: capped equality, stable IDs across processes, fork model where two paths reach the same marking with different obligations, replay pair-store parity, vacuity/antecedent, cap fallback, predicted-vs-real separation, and default-off regression.
Best started once A/B/C/D interfaces exist; parts can be written from the requirements earlier.
Implemented: the matrix is covered across the six test files. `tst_temporal` adds a fork-based fresh-process check of stable residual ids (including the exact canonical id and the distinct `capped:` identity), alongside capped equality and vacuity/antecedent tests; `tst_ants` and `tst_session` cover fork obligations, pair-key separation, replay restore parity, the capped pair/tuple boundary and the bounded ant counter caps; `tst_suggest` covers the property-goal cap fallback; `tst_runlogio` round-trips additive coverage facts; `tst_session` adds an explicit predicted-vs-real test where an ant predicts a violation but the real run completes cleanly and satisfies the property; and `cli_test.sh` adds cross-process residual-id equality (live, log and replay), a CLI prediction-separation check (exit code, fault count, verdict and properties stay clean), and a consolidated default-off guard over console, JSON, run log, campaign log and pheromone dump.

## Docs, version, and publication
G. Docs, version, and publication (done in T34, journal.md §84)

README.md, INSTALL.md, src/Version.h, userdoc.md, cli_test.sh version pins, docs/temporal-logic-and-aco.md, docs/eggembt_temporal_logic_plan.md, publication/kettunen2026.tex, journal §76.
Mostly mechanical and can run in parallel. Flag descriptions should be finalized after CLI wiring, but version bumps, journal text, and publication structure can start now. This is a strong handoff lane for someone who wants low-conflict work.
Implemented: `src/Version.h` is `v0.4.8`; `README.md`, `INSTALL.md` and `userdoc.md` describe the property suffix, property coverage and pair novelty, the product-goal suggester, the new JSON/dump fields and options, and the updated test counts; `userdoc.md` has §7.2.2 for the property suffix and updated §6.13, §10.2, §10.5, glossary, tuning levers and §13.9 daily results. `docs/temporal-logic-and-aco.md` and `docs/eggembt_temporal_logic_plan.md` record the shipped semantics, measurements and caveats; `docs/long-running-history.md` has L1 day 9 and L3 day 4. `publication/kettunen2026.tex` gained the residual contract, property-suffix, property-coverage and property-goal sections, updated algorithms, tuning levers and appendix symbols, and the PDF was rebuilt as `Version v0.4.8`, `Draft of 1 January 2027` (Egge's edits preserved). `cli_test.sh` version pins expect `v0.4.8`.

## Final integration
H. Final integration (done in T35, journal.md §85)

Byte-for-byte comparison against /tmp/opencode/t20-baseline/eggembt with new flags off, full CTest, standalone cli_test.sh, publication/build.sh, staging tracked files only, commit and push.
I should own this.
Proposed split
Cleanest division:

Me: A → B → C → F core tests → H.
Helper lane 1: E (T21), which is independent and useful immediately.
Helper lane 2: G (docs/publication/version/journal), also independent.
If someone wants a code lane instead: D (Suggester) after I land A’s header; I’ll send the exact residual API and keep Suggester.{h,cpp} exclusively theirs until integrated.
To avoid collisions, one owner per file; any parallel code lane should use a separate worktree/branch and I’ll integrate it.

Which lane do you want to take? If you take E + G, I’ll start A immediately; if you prefer engine work, I’ll freeze the A API first and hand you D.