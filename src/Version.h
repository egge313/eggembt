// The product version, in one place.
//
// DeepSeek V4.1 Flash: the rename batch left a hard-coded "1.0.0" in the CMake
// project, which was premature -- what exists is the tree on the git branch
// `v0.0.1`. Egge: "Retract the version to the current git branch". The number
// now lives here, follows the branch, and is no longer a CMake definition:
// `eggembt version` and the usage header print it as it stands (doku §20).
//
// v0.0.2 (19 November 2026): PNML export, the testing-strategy options (goal
// and error priorities, a wall-clock campaign budget), pheromone evaporation
// between runs, and the T-list -> T-suffix rename (doku §27).
//
// v0.0.3 (19 November 2026): the optional satisfied-target phase policy
// (--satisfied-target-policy, doku §28).
//
// v0.0.4 (19 November 2026): rare transitions and the hunt (the "rare" model
// key, --hunt-rare, dwells and attempt budgets, doku §30), plus the measured
// evaporation plateau (doku §31).
//
// v0.0.5 (22 November 2026): merge-time evaporation of restored pheromone,
// sparing matured targets and errors (journal §34). The rule for this file:
// the version is the git branch name, and `main` is the exception because its
// name is not a version.
//
// v0.0.6 (23 November 2026): the plug-in guide's missing/extra-message rules,
// the exploration introduction in the user manual, and the temporal-logic
// open item (journal §35).
//
// v0.0.7 (24 November 2026): publication renamed to kettunen2026.tex, with
// abstract algorithms for graph generation, ant movement, pheromone setting
// and event selection (journal §38).
//
// v0.0.8 (25 November 2026): the publication gains an application chapter
// built from the journal's campaigns, the Petri and Valmari citations, and a
// keyword list (journal §40). The journal also records the machine's view of
// extensions and pitfalls (journal §39).
//
// v0.0.9 (28 November 2026): specification and SUT versions, the
// management-facing campaign log, specification comparison and pheromone
// reuse across versions, one-channel merges, and the prelude/interlude marker
// (journal §§42--46). The publication gains the test-strategy chapter, and
// the user manual gains the practical record and evolution sections.
//
// v0.1.0 (30 November 2026): the "fixed" transition claim and its disproval
// by a spontaneous crash, the crash/fixed swap that refuses a pheromone
// merge, the four-process POTS specification, and the contributed
// file-server lock model in the standard test suite (journal §48).
//
// v0.1.1 (1 December 2026): the "added"/"modified" change declarations and
// their diff report, incomplete markings ("ignore the other places"), the
// Petri-net graph view with coverage (--net-dot), the repaired and exercised
// contributed long-running pipeline, and a real TeX Live build of the
// publication (journal §49).
//
// v0.1.2 (2 December 2026): millisecond timing with no "0.0 s", the gdb
// debugger agent (breakpoints as observations and real crash post-mortems of
// optimised, uninstrumented programs), MariaDB run-log storage beside the file
// backend, the Oxford comma in the living documents, and a precise Markov
// statement for the colony's randomness (journal §50).
//
// v0.1.3 (3 December 2026): database log maintenance (`logs`), several
// breakpoint locations per label, and repeatable gdb command sequences whose
// console output is recorded with the observed event (journal §51).
//
// v0.1.4 (4 December 2026): `run` is one run and `campaign` repeats, the
// debugger agent names signals and crash kinds, per-transition visit and
// firing-interval statistics in the run log and MariaDB, the publication's
// testing-strategy and testing-semantics chapters, the run-time outcome
// renamed from deadlock to quiescence, and help output capped at 79 columns
// (journal §52).
//
// v0.1.5 (4 December 2026): transition statistics for file logs
// (`report --transitions`), the firing interval split into input-to-output
// and end-to-end parts, structured crash categories in the protocol and the
// run log, the long-running campaign analysis, and a 79-column regression
// test (journal §54).
//
// v0.1.6 (5 December 2026): the scaled long-running campaign (four times the
// budget and run limit), the seed-variance analysis and the throughput
// experiment, and the publication cleaned of internal file references
// (journal §55).
//
// v0.1.7 (6 December 2026): the campaign-log reader (`campaign-log`), the
// runnable T-suffix fork benchmark in contrib, the README reduced to an
// introduction and a file map, the manual's consolidated log section, the
// publication's GitHub citation and "vanilla" configuration name, and the
// tests and examples that demonstrate the T-suffix benefit (journal §56).
//
// v0.1.8 (7 December 2026): run-log attempts (`session` records, an attempt
// on every run and in the MariaDB schema, `report --attempt`), campaign ids
// in the campaign log (`campaign-log --campaign` and `--last`), the
// campaign-log writer's truncated-append repair, the relation between the
// contrib and publication fork benchmarks with their 10-seed result, and
// the tests that cover all of it (journal §57).
//
// v0.1.9 (7 December 2026): the publication's chapter on the AI agent as an
// assistant test engineer, written first from the test manager's point of
// view and then from the assistant's, with the scaled long-running campaign
// as the worked example (journal §58).
//
// v0.2.0 (7 December 2026): the MariaDB schema version marker and the
// refusal of a newer layout, the quiescence timer recorded per attempt and
// the report's calibration warning when a measured interval exceeds it, and
// the `logs --delete --dry-run` preview (journal §59).
//
// v0.2.2 (7 December 2026): the crash kinds grouped in the campaign report,
// the cumulative equal-run coverage curve, and `compare`'s side-by-side
// timing split with the agent's command line; the MariaDB password is
// redacted from every recorded command line (journal §60).
//
// v0.2.3 (8 December 2026): the machine-readable reuse counts in the campaign
// JSON, the `--poll` throughput trade-off in help and the manual, the
// unchanged-version warning in the CLI tests, `--unexplored-attraction` for
// the unresolved coverage frontier, and the experiments behind the
// publication's 400-event contrast, deep-corridor and long-run evaporation
// answers (journal §61).
//
// v0.2.4 (8 December 2026): the evaporation rates exposed as
// `--evaporation-attract` and `--evaporation-repel` in the console and JSON,
// `diff --require-identical` for a CI gate, the prelude/interlude measurement
// on the fork benchmark, shortest round-trip JSON numbers, and the new
// "Tweaking the parameters" chapter in both documents (journal §62).
//
// v0.2.5 (9 December 2026): the per-transition local quiescence wait
// (`quiescence_ms`, `--transition-quiescence`), the post-fix pheromone
// erasure (`--erase-pheromone`), the model's `strategy.frontier_deposit` as
// the default frontier deposit, nearest-rank p50/p90/p99 transition timings,
// and the semantic-review caution in `diff` (journal §63).
//
// v0.2.6 (10 December 2026): the `--poll` wording corrected to an idle-wait
// cap, the per-run trace reset that makes the prelude marker compatible with
// the T-suffix, the readers-writers contribution, `--log-note` in the campaign
// JSON, event notes in `report --trace`, and `--since`/`--until` windowed
// transition statistics (journal §64).
//
// v0.2.7 (11 December 2026): the campaign-log view in `report`
// (`--campaign-log`, alone or beside the replay), the 64 KiB stored-note
// limit with an explicit truncation marker and a queryable
// `note_truncated` column, and the explicit MariaDB schema migration ladder
// with database schema version 2 (journal §65).
//
// v0.2.8 (11 December 2026): the usage-cap termination class, shown as
// `stopped` with the cap as its explanation and carried as
// `termination: usage-cap` through the report, the run log and the campaign
// log; structured `from_*`/`to_*` fields in the diff JSON; the
// `--net-coverage` JSON behind the coloured net drawing; and the non-exact
// match mode in `check` and `explore` (journal §66).
//
// v0.2.9 (13 December 2026): continuation after an error with the first-error
// site carried through the run log, the JSON reports and the
// `--trace-to-error` view; the reachability graph's completeness and open
// states in the coverage report; the "Specification findings" view of static
// deadlocks and certain terminal cycles with their SUT hits; the publication's
// definitions of the phase policy, the phase veto and the hard veto; and
// three suggestions: arc change declarations with diff validation, plus a
// reproducible publication build and version check (journal §67).
//
// v0.3.8 (22 December 2026): the temporal residual monitor in the ant colony
// (T19): each ant carries the property residuals along its virtual walk and
// deposits definite predictions before real runs meet them, with
// --no-ant-monitor as the ants-without-monitor control (journal T19).
//
// v0.4.3 (30 December 2026): task C.b (T26): campaign aggregate residual
// coverage in the console temporal table and temporal_properties JSON
// (journal §79).
//
// v0.4.4 (30 December 2026): task C.c (T27): bounded (edge, residual) pair
// coverage counts, virtual-only ant pair visits, and the property-coverage
// pair count in Scratch/Persistent novelty with replay parity (journal §80).
//
// v0.4.5 (31 December 2026): task D (T28): the opt-in product-goal suggester
// (--suggest-property-goals), with a bounded per-query product search and
// marking-only fallback when the cap is hit (journal §81).
//
// v0.4.6 (31 December 2026): task E (T32): deterministic fixed-seed temporal
// comparison of non-temporal and temporal ants on the 10,000-state
// communicating-machines model (journal §82).
//
// v0.4.7 (31 December 2026): task F (T33): the T20 temporal test matrix,
// covering capped residual equality, stable residual ids across processes,
// fork obligations, replay pair-store parity, vacuity/antecedent, cap
// fallback, predicted-vs-real separation, and default-off output
// (journal §83).
//
// v0.4.8 (1 January 2027): task G (T34): documentation, version and
// publication pass for the completed temporal-ACO features (journal §84).
//
// v0.4.9 (2 January 2027): task H (T35): final integration of the
// temporal-ACO work: default-off comparison, full test suite and publication
// check (journal §85).
#pragma once

#define EGGEMBT_VERSION "v0.4.9"
