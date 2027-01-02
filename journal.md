# Petri-net model-based testing tool: design and status

Status as of 7 November 2026. All Qt-free code is implemented and tested (126 tests in nine programs, clean under AddressSanitizer, UBSan and, for the threaded ones, ThreadSanitizer). The Qt-dependent parts (JSON model loader, run-log file I/O, socket transport and their tests) are written but have not been compiled yet.

## 1. What the tool does

The specification of a system is a Petri net. The tool generates its reachability graph (RG) lazily and uses it as an oracle while a live system under test (SUT) runs. A plug-in next to the SUT reports what happens as events; the tool follows the SUT through the RG, flags deviations from the specification, deadlocks and livelocks, records which parts of the specification were covered (merged over any number of runs), and suggests the next input so that testing is steered towards uncovered parts.

```
model (JSON) -> loader -> Net -> lazy reachability graph
                                   |
SUT <-> plug-in/agent --events--> queue -> belief tracker -> coverage + run log
            ^                                   |
            +------ suggested input <- suggester <- ant colony, targets
```

## 2. The model

The model is a JSON document (a Petri-net standard such as PNML is not implemented yet).

- **Places** with an optional `bound` (maximum tokens).
- **Transitions**, each with a `kind`:
  - `controllable`: an input the tester sends; needs a `label`.
  - `observable`: an output of the SUT; needs a `label`.
  - `internal`: a step inside the SUT. With a `label` it is *traced* (the plug-in reports it); without one it is *silent* and never reported.
- **Arcs**: normal arcs (place to transition consumes tokens, transition to place produces them) and **inhibitor arcs** (place to transition, enabled only while the place holds fewer tokens than the weight; they consume nothing). Weights default to 1.
- **Markings**, as sparse maps of place to tokens:
  - `initial`: at least one, each with a name.
  - `target`: legitimate end states.
  - `error`: states that are targets of testing. Each can match `exact` (default) or `covers` (at least these tokens), and carries `policy` (`until_covered`, `once`, `avoid`), `target_hits`, `crash_dump` (`none`, `snapshot`, `crash`) and `max_dumps`.

Example fragment:

```json
"markings": {
  "initial": [{"name": "start", "tokens": {"closed": 1}}],
  "target":   [{"name": "idle_closed", "tokens": {"closed": 1}}],
  "error":   [{"name": "jammed", "match": "covers", "tokens": {"fault": 1},
               "policy": "until_covered", "target_hits": 3, "crash_dump": "snapshot"}]
}
```

The loader never stops at the first problem. It reports every error and warning with a path such as `$.arcs[3].to`, and produces a net only if there are no errors. Ids must be unique across places and transitions; inhibitor arcs must run from a place to a transition; an initial marking above a place bound is an error, a target or error marking above it only a warning. Warnings cover unknown keys (typos), transitions without arcs, and a model without target markings.

## 3. Semantics and the reachability graph

- **Enabling and firing.** A transition is enabled if every normal input place holds at least the arc weight and every inhibitor place holds fewer tokens than its weight. Firing consumes first, then produces.
- **Bounds.** A firing that would exceed a place bound (or overflow 32 bits) is not turned into an edge; it is recorded as a bound violation.
- **Lazy graph.** States are interned markings with dense ids; a state is expanded (its successors computed) only when asked. A state limit (default one million) stops the creation of new states; dropped edges mark the source state incomplete and the graph truncated, so a cut-off frontier is never mistaken for a deadlock. Edges have stable global ids.
- **Deadlock.** A state that was expanded, has nothing enabled, and is neither target nor an error marking.
- **Error versus target.** If a marking matches both, error wins.

### Livelocks: two kinds

1. **Static, in the specification's RG.** A *terminal cycle* is a strongly connected component that contains a cycle, cannot be left by any edge, and contains no target marking. The analysis works on whatever has been explored: edges into unexpanded states count as exits, and a finding is only *certain* if no state of the component is incomplete and none had a firing dropped for a bound. Optionally, an *internal cycle* (a cycle of internal transitions only) is reported as divergence; it is off by default because legitimate environment-like behaviour (an obstruction that appears and clears) forms such cycles.
2. **Run-time, with a settable timeout.** With `livelockTimeoutMs` greater than zero, the tracker declares a livelock when at least `livelockMinEvents` (default 3) observed events in a row bring no progress and the time since the last progress reaches the timeout. Progress is: a stimulus was sent, the belief contains a state not seen earlier in the run, the belief may be in a target marking, or the SUT fell quiet. This is a heuristic: choose the timeout longer than any legitimate autonomous activity of the SUT. Time comes from event timestamps, so replays are deterministic.

Note that a cyclic model without any target marking is, by this definition, one big terminal cycle. The session warns about this and tells you to declare the idle state as a target.

## 4. Following a live SUT

Not everything the SUT does is visible, so the tracker keeps a **belief set**: all RG states the SUT may be in, closed under silent internal steps.

| Event | Effect |
| --- | --- |
| Observed(label) | Keep the successors, via observable or traced internal transitions with that label. Nothing possible anywhere: **Deviation**. |
| Stimulated(label) | Same with controllable transitions. Not enabled in any possible state: **Preempted** (a silent step got there first; the model says nothing about the reaction; the belief is unchanged and the run goes on). |
| Quiescent | The SUT was silent for the quiescence timeout. Allowed in states with no enabled output or internal step; the belief narrows to those. None: Deviation (missing output). If all remaining states are non-target, non-error dead ends: **Deadlock**. |

The plug-in decides when silence has lasted long enough and sends the Quiescent event, because the tracker has no clock. A deviation names the labels that would have been allowed and says if the explored model may be incomplete there.

### Coverage under ambiguity

The tracker keeps the layers of belief sets. When the belief collapses to one state, and at the end of a run, it builds the graph of all paths consistent with the observations and computes dominators:

- elements on **every** consistent path are credited as definite visits;
- elements on **some** but not all are credited as ambiguous;
- elements on no complete consistent path (ruled out by later events) are not credited.

Definiteness is monotone, so crediting at a collapse point is definitive. A transition that certainly fired, but from an ambiguous source, is still credited at transition level. Backtraces skip ambiguous stretches; such a trace step has no edge although its depth is greater than one.

## 5. Coverage and run logs

The coverage database lives beside the graph and merges any number of runs. It keeps, per state and edge, definite and ambiguous counts and the first and last visit (run plus trace-tree node); per transition and place, hit counts; per error marking, hits and dumps taken; and a saturation threshold. All runs share one prefix tree of paths, so a backtrace costs one node per distinct prefix.

Runs are persisted as JSON lines by transition id (path runs) or as the live events with capture timestamps (event runs), never by internal state or edge ids, because those depend on expansion order. The log header holds a fingerprint of the graph (independent of declaration order, labels, kinds and target/error markings). Replaying a log into a fresh session rebuilds coverage, backtraces, target phases and dump budgets, and rejects, without recording anything, a run that no longer fits the model.

## 6. Guidance

### Targets and their phases

Error markings, deadlocks and terminal cycles are things to reach a few times and then avoid, because dealing with them is expensive (dumps, restarts). Each target is **Seeking** until it has been reached its required number of times (definite visits), then **Satisfied**: its states are forbidden. Error markings follow their policy from the model; deadlocks and livelocks follow session settings, `once` by default.

### Suggester

It ranks every input that is enabled in at least one possible state. The score is the number of steps to the nearest goal, plus penalties.

- **Goals**, nearest first: a target still being sought, a transition never covered, an edge not yet covered, an unexpanded state. Tier penalties default to 0, 0, 2 and 4 steps. Distances come from one backward Dijkstra over the explored graph; the suggester first expands up to 500 states ahead.
- **Robustness** is the fraction of possible states that enable the input, times how often the SUT's own moves leave it enabled (a silent step that takes the token or switches on an inhibitor lowers it).
- **Hazard** is the fraction of enabling states where the input leads straight into a forbidden state. If every state does, the input is vetoed. Plans never pass through forbidden states.
- **Answers:** Suggest, Wait (only the SUT can move on), Done (no goal left), Stuck (goals remain but none is reachable).

### Ant colony

Ants walk the model and leave two kinds of pheromone on edges: attractive, and repellent (which evaporates more slowly). An ant that reaches a forbidden state dies and marks the way in as repellent; one that reaches a target still being sought, or unexplored territory, marks the way in as attractive. Saturated edges lose their attraction. Deposits are back-propagated through the reverse edges of the graph to at least five previous nodes (enforced minimum), fading by a factor per step, so predecessors the ant never visited learn too. In a cycle the signal also reaches edges that lead back to the event, more weakly. Ants choose between the SUT's own moves and the tester's inputs in two steps; runs are deterministic for a given seed. The suggester uses the pheromone as a further ranking input. Pheromone is not persisted between sessions.

## 7. Running tests

A **Session** owns the graph, coverage, tracker, suggester, ants and event queue, and drives a plug-in through runs on one thread:

1. start the SUT in an initial marking;
2. wait briefly for events and feed all queued events to the tracker;
3. a deviation, deadlock or run-time livelock ends the run (optionally with a post-mortem); entering an error marking takes a post-mortem if its settings ask for one and its budget allows;
4. if something changed, let the ants walk, ask the suggester and send the input; while an input is in flight, no second one is sent;
5. end on Done or Stuck once the SUT has settled, on the run-length limit, or on a misbehaving SUT or plug-in (Aborted).

Done and Stuck end a run only if the model expects no further output. If outputs are still possible the session keeps listening, because the SUT may be busy: that is how a livelock, or a SUT that fell silent when it owed an output, gets noticed.

**Asynchronous events.** The plug-in never waits for the tracker. It pushes events, stamped at capture, into a bounded queue; the queue's sequence number defines the one order the tracker works with. A race between a suggested input and a fast SUT is therefore preserved and shows up as a Preempted stimulus, not as a false deviation. The queue never drops an event silently: when it is full it refuses, and the run is aborted.

**Post-mortems.** A *snapshot* dumps the SUT without stopping it; a *crash* ends it in a controlled way for a genuine crash dump and the next run restarts it. The number of dumps is limited per error marking over all runs (`max_dumps`); if the plug-in cannot do what was asked it falls back to a snapshot, or reports that no dump was taken. A crash-capable agent must run in the SUT's process or next to it, never inside the tracker.

**Run outcomes:** Completed, ErrorReached, Deviation, Deadlock, Livelock, SutCrashed, Aborted. Defaults: poll 20 ms, idle timeout 10 s, acknowledgement timeout 5 s, 100 runs, 10,000 events per run, three consecutive aborts stop the campaign.

## 8. The plug-in protocol

The plug-in interface is abstract (start a run, stimulate, post-mortem, stop, fault polling). For agents in another process or language there is a line protocol: one JSON object per line over any byte transport. Agent to tracker: `hello`, `run_started`, `event`, `post_mortem_result`, `fault`. Tracker to agent: `start_run`, `stimulate`, `post_mortem`, `stop_run`, `shutdown`. Events carry a kind (observed, stimulated, quiescent), a label, a capture timestamp and the run number, so late events of an earlier run are dropped. Unknown fields are ignored. The full specification, with an example run and a checklist for agent authors, is in `docs/PLUGIN_PROTOCOL.md`.

## 9. Code layout and build

- `src/model`: `Net`, `NetBuilder`, graph fingerprint.
- `src/engine` (plain C++17, no Qt): semantics, reachability graph, reverse index, trace tree, coverage database, belief tracker, livelock analysis, targets, suggester, ant colony, event queue, session, JSON codec, protocol, remote plug-in, run-log replay.
- `src/io` (Qt): JSON model loader, run-log reader and writer, line transport over any `QIODevice`.
- `tests`, `examples/elevator-door.json`, `docs`.

CMake builds a static engine library and a Qt library, and registers all test programs. About 7,300 lines of source and 5,800 lines of tests.

## 10. Verification

- Nine Qt-free test programs, 126 tests: engine and graph, coverage and replay, belief tracking, livelocks, suggestions and targets, ants, asynchronous queue, end-to-end sessions against a simulated SUT, and the JSON codec, protocol and remote plug-in over a loopback agent.
- All built with warnings enabled and run under AddressSanitizer and UBSan; the threaded ones also under ThreadSanitizer, and the session tests repeated and run under CPU load.
- Mutation checks: key behaviours were deliberately broken (dominator crediting, veto, back-propagation depth, in-flight blocking, overflow detection, dump budget and others) to confirm the tests notice. Where a mutation survived, the tests were strengthened.
- Real defects found this way include a queue-lifetime race in the remote plug-in, an off-by-one in the JSON nesting limit, and wrong test expectations about cyclic pheromone spill.
- **Not yet verified:** everything that needs Qt (no Qt in the build environment). Please run `ctest` first.

## 11. Assumptions worth revisiting

- A livelock is a terminal cycle without a target marking; a cyclic protocol must declare its idle state as a target.
- The run-time progress heuristic (section 3) and its default of three events.
- The SUT's own moves are weighted equally in the ants and in the robustness estimate.
- Hits on a livelock target count definite visits to its states, so an initial marking inside a terminal cycle satisfies it immediately.
- Error markings are sought until satisfied and then avoided; deadlocks and livelocks default to `once`.
- Ambiguous hits (error markings whose belief spans several states) are credited when the run ends.

## 12. Open items

1. Compile and run the Qt parts.
2. A command-line runner (model, run log, agent address) and a GUI for coverage and backtraces.
3. Record how often each SUT move is offered versus taken, and feed it to the ants and the robustness estimate.
4. Persist pheromone, or rebuild it from the run log.
5. Optionally, states from which no target marking is reachable as a further repellent region.
6. PNML import.
7. A reference agent shim for C++ SUTs.

---

## 13. Update: 14 November 2026 (GLM-5.3-Flash)

Everything above is the original document of 7 November 2026, left unchanged. This section records what has happened since; all changes are marked `GLM-5.3-Flash` in the source.

### Corrections to the status above

- There are no Qt-dependent parts in this tree. The "written but not compiled" Qt loader, run-log I/O and line transport of §9 do not exist here: the project is Qt-free end to end. `src/io` holds the plain C++17 JSON model loader (`JsonNetLoader`), the run-log reader and writer (`RunLogIO`) and the transports (`StreamTransport`, `FdTransport`, `ProcessTransport`, `TcpListener` / `tcpConnect`).
- The command-line runner (first half of open item 2) is implemented and tested: `eggembt run`, `check`, `explore`, `report` and `agent-sim`, with `--json` reports, run-log continuation and agents over standard streams, child processes or TCP.
- Everything compiles and passes: 12 unit test suites plus `cli_test.sh` (22 scenarios) — 13 CTest entries, all green, now built with `-Wall -Wextra` as §10 promises. §10's "not yet verified" no longer applies.

### Changes made this session

- **Stdio exit deadlock fixed.** `StreamTransport`'s reader blocks in `std::getline` over `std::cin`, holding stdin's C stdio lock; `exit()` then waits for that lock forever while flushing the streams, so `eggembt run --stdio` and `eggembt agent-sim` hung instead of exiting. On POSIX both now use the poll-based, stoppable `FdTransport(0, 1, false)`; `StreamTransport` remains for non-POSIX builds (two sites in `src/cli/Commands.cpp`, marked).
- **`--no-ants`.** The ant colony can be switched off (`SessionConfig::useAnts`, surfaced as `Session::antsEnabled()`). The report says which guidance ran: a `Guidance` block on the console and `ants` / `ant_iterations` / `ant_walks` in the `--json` output, always emitted so the schema does not depend on the switch. Tested in `tests/tst_session.cpp` (`theAntColonyCanBeSwitchedOff`) and `cli_test.sh` (`no-ants`).
- **The remaining guidance switches are surfaced in the report.** `--deadlock-policy`, `--livelock-policy`, `--dump-on-deviation`, `--dump-on-deadlock`, `--dump-on-livelock` and `--threshold` were accepted but invisible afterwards. The `--json` report now always carries `deadlock_policy`, `livelock_policy`, `dump_on_deviation`, `dump_on_deadlock`, `dump_on_livelock` and `coverage_threshold`; the console `Guidance` block lists the same values (`targets: deadlock …, livelock …; coverage threshold N`, `post-mortems: on deviation …, on deadlock …, on livelock …`); `Session::config()` exposes the effective configuration; `toString(TargetPolicy)` in `src/model/Net.h` fixes the one spelling (`until_covered` / `once` / `avoid`). Tested in `cli_test.sh` (`guidance-in-report`).
- **`docs/PLUGIN_PROTOCOL.md` written.** The dangling reference in §8 (and in `src/engine/Protocol.h` / `AgentServer.h`) now resolves: the full wire specification with field tables, an example run, the checklist for agent authors, and a map of the code that implements it.
- **`--seed N`: reproducible campaigns with steered tie-breaks.** Until now the input choice was fully deterministic — among equally scored inputs the more robust one won, then the lower transition index — so every campaign over the same model and settings picked exactly the same inputs; the only seeds were the ant colony (`--ant-seed`) and the simulated SUT (`--sim-seed`). A non-zero `--seed` now randomises the *last resort only*: when several inputs are exactly tied (same effective score and same robustness), the pick is drawn from a seeded `std::mt19937_64` stream (`SessionConfig::selectionSeed` → `SuggesterConfig::tieBreakSeed`; seed 0 keeps the old behaviour byte for byte). One campaign stays reproducible from its seed, different seeds steer different campaigns, and the quality ranking is untouched. The `--json` report names both seeds (`seed`, `ant_seed`) so a campaign can be reproduced from the report alone. The SUT's own indeterminacy is unaffected — a real SUT may still answer differently, which is fine and interesting. Tested in `tests/tst_suggest.cpp` (`seededTieBreaksVaryAndReproduce`), `tests/tst_session.cpp` (`theSeedSteersAndReproducesCampaigns`) and `cli_test.sh` (`seed`, byte-compare on the deterministic counter model).
- **Testing time as a second criterion next to coverage.** Coverage alone does not say what a campaign cost. Every run now measures its wall-clock duration (`RunReport::durationMs`), the campaign its total (`CampaignReport::wallMs`); the `--json` report gains per-run `duration_ms` and a `time` section (`wall_ms`, `mean_run_ms`, `events_per_s` — how many SUT events a second of testing bought), and the console output a `Time` block. This is the number that tells seeds and configurations apart when their coverage is equal: the same coverage in half the time is the better campaign. Wall-clock numbers are, by nature, not reproducible — the `seed` scenario's byte-compare strips the time fields before comparing, because the reproducibility claim is about the *selection*, not about timing. Tested in `tests/tst_session.cpp` (`theCampaignMeasuresItsTime`) and `cli_test.sh` (`time-and-overlap`).
- **Coverage overlap: how much do two test runs have in common?** New `src/engine/OverlapAnalysis.{h,cpp}`: the Jaccard index |A∩B|/|A∪B| of the covered element sets, computed per run, per campaign and pairwise, separately for transitions, states and edges. For exact per-run attribution `CoverageDb` now records, alongside `steps` and `events`, every state a run definitely visited (including those credited without a known edge in ambiguous stretches) and every transition that certainly fired (including the ambiguous-layer credits); a replayed run reconstructs the same sets, so campaigns can be compared after the fact from their run logs. The campaign `--json` report gained an `overlap` section (full pairwise matrices and `mean_pairwise` means; low means mean the steering spread the testing out, 100% would mean every run repeated the same coverage), the console a one-line `Overlap` summary. New command **`eggembt compare MODEL LOG_A LOG_B [--csv FILE] [--json FILE]`**: replays both run logs and reports the campaigns' mutual overlap, the diversity within each campaign, and the run-against-run matrix (printed as a percent grid while it fits the terminal; `--csv` writes every pair as `group,i,j,transitions,states,edges` rows for plots). Tested in `tests/tst_overlap.cpp` (new suite: set attribution, the index, matrix symmetry, empty runs count as identical) and `cli_test.sh` (`compare`: a log against itself is 100%, CSV/JSON output).
- **The `"traced"` key for internal transitions.** Internal steps were tagged only implicitly: an internal transition *with* a label was reported like an output ("traced"), one *without* was silent. That had a footgun — adding a label purely for display or the run log silently flipped the step from silent to reported. The loader now accepts an explicit `"traced": true|false` on internal transitions (default unchanged: labeled ⇒ traced, unlabeled ⇒ silent). It is an error elsewhere: `traced: true` without a label has nothing to report, and on controllable/observable transitions the visibility is part of the testing protocol, not a per-model choice. Engine-wide the decision now lives in `Transition::traced` (derived in `NetBuilder::build()`, settable via `NetBuilder::traced()` for hand-built models), used by the belief tracker (label maps, `expectedLabels`, the silent-step crediting), the simulated SUT and the `check` kind counts — so a *named but silent* internal step works everywhere. Tested in `tests/tst_jsonnetloader.cpp` (`tracedKeyDefaultsAndOverrides`, `tracedKeyIsRejectedWhereItDoesNotApply`), `tests/tst_session.cpp` (`aNamedInternalStepIsReportedOnlyWhenTraced`) and `cli_test.sh` (`check-reports-every-model-error`).
- **Truncated reachability graphs tested (state limit).** The question "how does the tester react when `--max-states` cuts the graph off, and does it expand unresolved nodes?" is now pinned by tests (`tests/tst_session.cpp`, marked): the graph is lazy and the limit stops the *creation* of states, not their expansion — during runs the tracker and the suggester expand every state they stand on (plus up to `expansionBudget`, 500, states ahead), so the graph grows on demand until the cap; at the cap, edges into new markings are dropped and the source is marked incomplete. A cut-off frontier is never mistaken for a deadlock or a livelock (deadlock is judged on the marking, not on edges; the static analysis only reports *certain* findings when no involved state is incomplete), the session warns "the model was not explored completely", and when the SUT walks past the region the graph can represent, the run ends in a deviation whose message says "[the explored model may be incomplete here]". Tests: `aStateLimitTruncatesTheGraphWithoutFalseFindings`, `theGraphGrowsLazilyDuringTheCampaign`, `anSutBeyondTheTruncatedModelIsFlaggedAsPossiblyIncomplete`; end to end, `cli_test.sh` scenario `state-limit` (`eggembt explore --max-states` and `eggembt run --max-states` over a counting model).
- **Missing pieces reconstructed** during assembly: `tests/ElevatorModel.h` (the shared elevator model), `README.md`, `.gitignore`, and the Qt-free `CMakeLists.txt` (`mbt_engine`, `mbt_core`, `mbt_agent`, the `eggembt` application, the tests and the `cli_test.sh` wiring).
- **The case for having ants, pinned by tests.** When the SUT crashes, finding the root cause takes wall-clock time; the campaign should spend that time testing somewhere else instead of re-finding the crash — and the same holds for a deadlock. The Session already tells the colony at the end of a run that really suffered a catastrophe (a crash post-mortem taken or attempted, or a run stranded in a deadlock), via `AntColony::depositRepel`, the back-propagating hook for "callers with their own knowledge". Two scenario campaigns in `tests/tst_session.cpp` now pin what that buys (`afterACrashTheAntsKeepTheCampaignProductive`, `afterADeadlockCrashTheAntsDoTheSame`), on a region model: a one-input way into a `boom` error marking that demands two visits and may crash the SUT for a post-mortem each time (`targetHits = 2, crashDump = Crash, maxDumps = 2`), next to two safe two-input corridors; the deadlock twin uses a true sink deadlock. With the colony, run 1 finds the catastrophe — one input, the way in is marked repellent — and run 2, the research window while dump #1 is being analysed, covers the six corridor edges and only then delivers the second, policy-mandated hit. Without the colony, run 2 walks straight back in (the tie between the covered, still-sought catastrophe path and the fresh corridor edges falls to the lower transition index): no new coverage, and dump #2 — or a second hang — of the same fault before anything else was tested. A true sink deadlock never produces the run-time Deadlock outcome (the suggester runs out of work while the SUT hangs, so the run ends *stranded*, `rep.stuck`, before any quiescence report could name a deadlock; no post-mortem is taken and the visit itself credits the deadlock target) — which is exactly why the stuck-in-deadlock deposit exists. The scenario is tuned so the catastrophe sits exactly one input deep: covered-and-still-sought it ties with the fresh corridor edges, and only the pheromone decides — `pheromoneRepelWeight = 12` sits in the window where fresh corridors beat the marked way in, yet the catastrophe wins again as soon as the corridors are covered (its best falls back to `1 + cost = 1` while a re-walked corridor costs `1 + 3` through covered edges). The colony's deadlock campaign finishes in 2 runs, the colony-less one in 3.
- **Bad pheromones priced by the way in.** An error state — deadlock, livelock, SUT crash — deserves worse pheromones the more time it takes to reach it: a repeat visit pays the way in again, and for a given SUT the wall-clock time of that way grows with the number of inputs on it, the quantity a run can measure reproducibly (the run's own wall-clock duration is not reproducible, so it must not steer). The Session's real-run catastrophe deposits (a crashed SUT, or a run stranded in a deadlock) are now priced by `AntConfig::catastropheDeposit(stimuli)`:

      depositCatastrophe * (1 + catastropheTimeWeight * min(stimuli, catastropheTimeCap))

  with `catastropheTimeWeight = 0.25` (a quarter of the base deposit per input the run spent getting there: a crash one input in deposits 3.75, four inputs in 6.0, from eight inputs on 9.0) and `catastropheTimeCap = 8` (inputs counted at most — however long the run was, one catastrophe cannot out-shout everything else; `tauMax` remains the absolute ceiling). `catastropheTimeWeight = 0` restores the old flat deposit. The colony's own deposits — ants that die in a Forbidden state — stay flat: an ant's walk through the model costs the campaign nothing. Tested in `tests/tst_ants.cpp` (`catastropheDepositGrowsWithTheWayIn`) and `tests/tst_session.cpp` (`theLongerTheWayInTheWorseTheCatastrophePheromone`: one crashing run each on chains of 1, 4, 10 and 12 inputs — the strongest repel left behind grows 3.75 → 6.0 → 9.0 and then stays).
- **Good target states: `"intentional": true` on a target marking.** Target markings existed from the start (§2) but were only idle states for the livelock analysis — reaching one never ended a run. A target marking can now be tagged `"intentional"` (`NamedMarking::intentional`, `NetBuilder::targetMarking(..., bool intentional)`; the loader warns when the key appears on initial or error markings, where it means nothing). Such markings are the campaign's normal targets: the target board steers into them like into any other sought goal, and the moment the belief tracker knows the SUT is certainly in one (`BeliefTracker::definiteTargetMarking()`, the mirror of `definiteErrorMarking()`) the run ends `Completed` with detail "good target marking 'X': the campaign ends here" and the campaign stops with stop reason "the good target marking 'X' was reached". The per-run report names it (`RunReport::goodTarget`, JSON `good_target`, always emitted so the schema does not depend on the model); no new run outcome was needed. Non-intentional target markings behave exactly as before. Tested in `tests/tst_session.cpp` (`aGoodTargetMarkingEndsTheCampaign`: the intentional twin ends the campaign after the single stimulus that reaches the marking, the plain twin tests on and finishes by coverage) and `cli_test.sh` (`good-target`).
- **Error transitions.** Places could be tagged as errors from the start (§2); transitions could not. A transition can now carry `"error": true` plus its own post-mortem settings `"crash_dump"` / `"max_dumps"` (`Transition::error/crashDump/maxDumps`, `NetBuilder::error()`), and the session reacts like it does for an error marking — but only when the step is *certain*: every possible belief state must have advanced by the very same transition, with nothing lost to the exploration limits (`BeliefTracker::certainStep_`, set per label event and reset by quiescence/`beginRun`; `definiteErrorTransition()`). Ambiguous steps stay ordinary coverage. The certain step is recorded in `errors_reached` (its label, or its id when unlabeled), the post-mortem is taken when the transition's own budget allows (`CoverageDb::errorTransitionDumpAllowed`, dumps counted per transition in `errorTransDumps_`, attached to the run's `DumpRecord::transition`), a Crash ends the run `SutCrashed` with "error transition 'X': the SUT was crashed for a post-mortem" and marks the crash site for the ants as before, and a `none` request lets the run continue past it. A certain error *marking* wins when both would fire on the same step. Steering stays ordinary transition coverage for now: the loader warns that `"policy"`/`"target_hits"` have no effect on transitions yet, and it *rejects* an error tag on an untraced internal transition, whose steps the tester can never see. Tested in `tests/tst_jsonnetloader.cpp` (`transitionTagsAreParsed`, `ineffectiveTransitionSettingsWarn`, `errorTransitionMustBeVisible`) and `tests/tst_session.cpp` (`anErrorTransitionIsCaughtLikeAnErrorMarking` with crash + budget-exhausted second run, `anErrorTransitionWithoutADumpLetsTheRunContinue`).
- **`--flat-catastrophe`: the wall-clock pricing can be switched off.** The time-priced catastrophe pheromones above reason about the wall clock; when that reasoning does not apply to a SUT, the feature can be turned off as a whole: `--flat-catastrophe` sets `SessionConfig::catastropheTimePricing = false` and every real-run deposit is then the plain base level (`catastropheDeposit(0)` = `depositCatastrophe`), however deep the crash was. The report names the switch in the `--json` file (`catastrophe_time_pricing`) and on the console (`catastrophes: priced by the way in | flat (--flat-catastrophe)`). Tested in `tests/tst_session.cpp` (`theCatastrophePricingCanBeSwitchedOff`) and `cli_test.sh` (`guidance-in-report`).
- **`"unpredictable": true` on a transition: a human operator drives it.** The wall clock of a run that steps such a transition measured a human's reaction time, not the model's depth, so it must not price the catastrophe pheromones: a run whose way in (`RunRecord::transitions`) crossed an unpredictable transition deposits flat even with the pricing feature on. Nothing else changes — the step is still coverage, the transition can still be an error, the tag is allowed on any kind of transition. The console Guidance line counts them ("unpredictable transitions N"). Tested in `tests/tst_jsonnetloader.cpp` (`transitionTagsAreParsed`) and `tests/tst_session.cpp` (`anUnpredictableStepKeepsTheDepositFlat`, on the way-in chains of `theLongerTheWayInTheWorseTheCatastrophePheromone` — first step, last step, and the untagged control).
- **Internal transitions without a counterpart in the SUT, pinned end to end.** This aspect was designed in from the start but had no dedicated session-level test. An *unlabeled* internal transition is exactly the "no counterpart" case: it can never be stimulated (only controllable transitions can) and is never reported (only observable and traced-internal steps are), so the tester neither sends nor waits for it — the simulated SUT simply takes such moves by itself between external ones, without an event. What the belief tracker does with it was already pinned at unit level in `tests/tst_belief.cpp` (silent closure, ambiguous silent stretches, ruled-out silent paths not credited). New in `tests/tst_session.cpp`, the end-to-end pin for the bridge case — an internal step as the *only* connection between an input and the output that follows it (`makeInternalBridgeNet`: `s0 -a-> s1 -advance-> s2 -oa-> s0`): the run records exactly two events (`Stimulated a`, `Observed oa`) and never a third one for the internal step, the SUT was never asked for it (`stimuliReceived()`), and yet the silent edge is credited *definitely* (`transitionHits == 1`), because the output can only come from the state the internal step leads to — every consistent path crosses it (`anInternalStepWithoutACounterpartIsFollowedAndCovered`; the definite silent edge is credited with its transition by `creditSegment`'s dominator walk). The flip side is pinned too: while such a step is enabled the model says autonomous progress is due, so a SUT that never takes it and goes silent is a *missing output* — the run ends `Deviation` ("no output arrived … (expected: oa)"), and the silent stretch stays ambiguous and uncredited, because the tester could not know whether it fired (`anInternalOnlyStallIsAMissingOutput`). This complements `aNamedInternalStepIsReportedOnlyWhenTraced`, which covers the other internal case: a *named* internal step whose visibility the model chooses with `"traced"`.

The suite stands at 14 CTest entries — 13 unit suites plus `cli_test.sh` (26 scenarios) — all green.

### The ATM example: one model that exercises the whole toolbox

`examples/atm.json` is a worked example of the classic ATM case, built to show every recent feature on one coherent model: *a person operates the ATM, inserts a card, enters a PIN — three invalid PINs and the machine swallows the card; a card reported stolen is confiscated; with card and PIN accepted the person may withdraw cash, subject to a funds/credit check; there are several ATMs; every ATM visit opens a session in the bank computer, every session connects to the database; every operation is acknowledged; and each of the three components — ATM, session, database — can fail.*

**The model** (22 places, 22 transitions, 39 RG states): `card.insert` opens the serialized bank chain `open_session → connect_db` (silent internals: the per-visit bank session and its database connection), then a three-way silent fan-out at `db_up` — `reader_check` / `pad_check` (both silent, into `reading`) or `stolen_flag` (a *traced* internal, `bank.stolen_report`, into `confiscating`). The traced announcement is what makes the stolen branch testable: after `bank.stolen_report` the belief narrows to `{confiscating}`, so the observable error transition `confiscate` (`card.confiscated`, crash dump) is caught *certainly* and crashes the SUT for a post-mortem. The fork softens the branch to one visit in three — the price is that the two silent routes into `reading` are indistinguishable from outside, so `reader_check` and `pad_check` are the only two transitions a campaign can never cover *definitely* (the ambiguous silent stretch is credited only when every consistent path crosses it).

The PIN phase is a direct stimulus→answer window: `pin.enter` (`await_pin → pin_answering`, tagged `"unpredictable": true` — a human types it, so a run's way through it must keep the catastrophe deposit flat) with only visible continuations: `pin_ok`, `reject_more` (consumes one of the two `tries` tokens) and `reject_last` (the same label, enabled only while an inhibitor arc holds `tries` empty). The third invalid PIN therefore takes `reject_last → swallow_card` (`card.kept`), and `swallowed` is the model's error **marking** target `card-swallowed` (`match: covers`, `until_covered`, one hit, one crash dump): the campaign hunts it, dumps it, and moves on. There are no silent steps anywhere in the windows where the tester can act — that is what keeps `certainStep_` meaningful (an error transition is only detectable when the belief is a single state at event time, so every failure transition must compete only with *visible* continuations reached directly from a stimulus or an ack).

The three failure transitions sit where their belief is single and the competitors visible: `session_fail` (`session.down`) and `db_fail` (`db.down`) compete with `cash_out` / `funds_reject` at `funds_answering` (4-way), `atm_fail` (`atm.down`) competes with `eject_after_cash` at `dispensed`. Each is deterministic-only enabled (a failure with no visible competitor fires every visit — this simulation cannot "sometimes not fail"). Broken states (`session_broken`, `db_broken`, `atm_broken`, `confiscated`) are plain dead-ends: once a transition's dump budget is spent, later runs through it end Completed/"stuck" and the ant colony keeps the campaign away from them.

**Several ATMs, visibly.** The reachability graph interns identical markings, so three initial markings with the same tokens would rotate the runs (round-robin over the three ATMs) *invisibly* — every run would log `atm-lobby`. The ATMs therefore differ in their cash cassette: `atm-lobby` (2), `atm-drivein` (1), `atm-branch` (0 — out of cash, its withdrawal window is 3-way and can never complete the good target). `cash_out` takes a `cassette` token, so cassette levels propagate into the story and the rotation is observable in the run log.

**The good target requires a real withdrawal.** `visit-done` (`match: covers`) needs `visit_done ≥ 1` *and* `cash_taken ≥ 1` (`cash_out` also produces `cash_taken`); the plain card-return exit reaches `visit-aborted` (`visit_done ≥ 1`, not intentional), which the target board ignores — so the campaign keeps working until an actual withdrawal happened, then stops with "the good target marking 'visit-done' was reached". The `covers` match (instead of `exact`) is necessary because leftover `tries` tokens persist at `visit_done`; draining them silently would pollute the belief at `dispensed` and break the `atm_fail` window.

**The deterministic story.** Campaigns are deterministic per `--sim-seed` (the suggester's `--seed` only steers tie-breaks). With `--sim-seed 5 --max-runs 45`: 37 runs, 5 crash post-mortems (`confiscate`, `session_fail`, `db_fail`, `atm_fail` — each dumped exactly once), the `card-swallowed` marking hit twice and satisfied, the good target at run 37, and the initial markings rotate 13/12/12 across the three ATMs. Other sim-seeds tell the same story in 37–58 runs.

**A characteristic of the simulated SUT worth knowing.** `SimulatedSut::startRun` reseeds its RNG per run (`opt_.seed + generation_`), so a campaign's runs draw from *consecutive* seeds. Probes against the engine library showed the pick itself is fair (a plain 4-way state over 400 spread-seed trials: 90/99/101/110), but consecutive small seeds measurably skew the early picks of a run (funds-window answers over 300 consecutive-seed trials: down 61%, cash 19%; over spread seeds: down 51%, cash 21%) — an early-output seeding artifact of MT19937-64, most visible in the first handful of draws. Nothing breaks: every element is still found (all four error transitions, the swallowed card, the good target), it only takes the ~37–58 runs. Documented rather than fixed this batch — changing the seeding would change every existing deterministic story; scenarios pin a sim-seed.

Tested in `cli_test.sh` (`atm-visit`: clean `check`, the run with `--sim-seed 5` stopping at the good target with all four error transitions dumped, the satisfied `card-swallowed` marking, catastrophe pricing reported, the rotation visible in the run log, and `Post-mortems`/`unpredictable transitions 1` on the console). The suite stands at 14 CTest entries — 13 unit suites plus `cli_test.sh` (27 scenarios) — all green.

### Still open

Items 3–7 of §12 stand; item 2 remains open in its GUI half, item 1 is void as described above. Build and check with:

    cmake -S . -B build -G Ninja && cmake --build build && ctest --test-dir build

The 20 `files*.zip` archives that held the original material this tree was assembled from have been moved out of the project root to `../originals/` (a sibling of this directory), so the tree now contains only the assembled project.

---

## 14. Update: 16 November 2026 (GLM-5.3-Flash)

Everything above stays untouched. This batch adds the **milestone label** to the Petri net and implements §12 items **3, 4, 6 and 7**, quoted verbatim from §12:

> 3. Record how often each SUT move is offered versus taken, and feed it to the ants and the robustness estimate.
> 4. Persist pheromone, or rebuild it from the run log.
> 6. PNML import.
> 7. A reference agent shim for C++ SUTs.

After this batch, of §12 only item 5 (states from which no target marking is reachable as a repellent region) and the GUI half of item 2 stand. All changes are marked `GLM-5.3-Flash` in the source; the help text and runtime output stay signature-free.

### The milestone label (Egge's assignment)

A transition can now be tagged as a **milestone** — a point on the way whose certain reach is a success worth advertising to the colony, "almost as much as a target marking gets":

    {"id":"serve","kind":"observable","label":"drink.served","milestone":true}   // rank 1
    {"id":"serve","kind":"observable","label":"drink.served","milestone":2}      // rank 2

`Transition::milestone` plus `milestoneRank` (≥ 1, default 1), `NetBuilder::milestone(t, rank = 1)`. The same visibility rule as `"error"` applies and the loader rejects the tag on an untraced internal transition, whose steps the tester can never see.

**The reaction.** The session reacts only to a *certain* step — every possible state of the belief advanced by the very same transition, nothing lost to the exploration limits (`BeliefTracker::definiteMilestoneTransition()`, the mirror of `definiteErrorTransition()`). On one, it deposits positive pheromones at **every state the belief spans** (`AntConfig::depositMilestone = 1.5` times the rank, so a rank-1 milestone sits just under the colony's own target deposit `depositTarget = 2.0`: reaching a milestone is nearly as good as the target marking, but the target marking is still what the campaign came for). The deposit fires once per step (guarded by the tracker's event count, so a loop through the milestone deposits again), *before* the good-target check, and is skipped when the same event certainly stepped an error transition — that step is a failure, not a success. The way in is deliberately **not** priced (unlike catastrophes): a success is a success however deep it lay, and pricing it would make deep milestones paradoxically more attractive than shallow ones of the same rank. `tauMax` remains the ceiling. Campaigns with the ants switched off skip the deposit.

A certain milestone step does **not** end the run — that is the whole point; the run goes on, the record notes it (`RunReport::milestonesReached`, JSON `milestones_reached`, the label or the id), the coverage section lists every milestone (`milestones` with `id`, `label`, `rank`, `hits`), and the console Guidance names the deposit ("milestones: deposit 1.5 per rank; milestone transitions N"). One interaction to know: the colony wipes attract pheromone from saturated edges, so once the way to a milestone is covered to the threshold, its live deposit is wiped again — the durable teaching lives in the rebuild (item 4 below) and in the exact-amount tests.

The rank multiplies, it does not add: a rank-3 milestone counts three times as much as a rank-1 one.

Tested in `tests/tst_session.cpp` (`aMilestoneStepIsRewarded`: the milestone is certainly stepped and reported, the run demonstrably continues past it — the next input is sent afterwards — and the edge into the milestone's target carries attract pheromone).

### Item 3: offered versus taken

> 3. Record how often each SUT move is offered versus taken, and feed it to the ants and the robustness estimate.

Per SUT-move **label** (not per transition: a label may map to several transitions), `CoverageDb` now counts how often the move was **offered** to the SUT and how often the SUT actually **took** it (`recordOffered` / `recordTaken` / `takeRate`; the rate is `taken/offered` clamped to 1.0, and a move that was never offered rates 1.0 — no evidence either way, which in particular keeps silent internal steps, never offered because never visible, neutral).

- **Offers**: whenever the session deliberately waits for the SUT (`SuggestionStatus::Wait`), it offers every move the model expects now — once per wait episode (the guard resets on the next processed event), because the labels were named to the SUT, in effect, by waiting for them.
- **Takes**: every model-known observed step (`EventKind::Observed` with `StepStatus::Ok`). A deviation is not a take. Events are now pumped one at a time so every event can be credited (`PumpResult::lastKind` / `lastLabel`; the aggregate is what a single `pumpEvents` call returned before).
- **Feed 1, the ants**: the colony's environment moves are no longer weighted uniformly — `SessionConfig` wires `AntConfig::environmentWeight` to the take rate of the move's label (set up in the `Session` constructor, over the *label* of each edge's transition).
- **Feed 2, the suggester**: the robustness estimate's environment survival (`envTotal`/`envKeep`) now weights each environment move by its take rate, so moves the SUT keeps refusing stop dominating the survival figure of the inputs around them. Never-offered moves weigh as before.

Tested in `tests/tst_session.cpp` (`theEnvironmentFeedCountsOffersAndTakes`: the rate arithmetic on a bare `CoverageDb`, a co-operative campaign in which every answer was offered and taken, the wiring assertion via the new read-only `AntColony::config()`, and a SUT that refuses a move — offered, never taken, rate 0. The session scenarios run a one-corridor model with one-sided timing, ~150 ms between the SUT's own move and the session's ~2 ms suggestion cycle, so the wait episodes are deterministic rather than dependent on thread scheduling), and in `tests/tst_suggest.cpp` (`robustnessWeightsTheEnvironmentByTakeRate`: in a corridor whose SUT moves are `keep` — the input stays enabled — and `kill` — it is disabled — the robustness of the input is 0.5 with no statistics and when both moves were taken, 1.0 when only `keep` is taken or both are refused (nothing between the input and its goal), and 0.0 when only `kill` is taken).

### Item 4: rebuild the pheromones from the run log

> 4. Persist pheromone, or rebuild it from the run log.

Decided for **rebuild**, not raw persistence: a run log already travels with a campaign (`--log`), it is human-inspectable, and the pheromones are derivable from what was recorded — persisting a parallel binary state would freeze the deposit formulae into old files. `Session::restore` now calls `rebuildPheromones(run, rec)` after a successful replay.

- **Milestones**: every definitely recorded step of a milestone transition lays `milestoneDeposit(rank)` on its recorded target state — with no evaporation, so a restored campaign resumes with the full teaching (a rank-2 milestone rebuilds at exactly 3.0). Certain-but-ambiguous milestone steps have no definite edge in the recording and are not rebuilt.
- **Catastrophes**: a run that ended `SutCrashed`, or a run stranded in a deadlock (`Completed` with a detail starting `stuck:` whose last recorded state is a deadlock — expanded first, the graph is lazy), marks the way into its last recorded state repellent, priced by the way in exactly like the live deposits: `catastropheDeposit(way)` with `way` = the acknowledged stimuli of an event run / the controllable transitions of a path run, flat when `--flat-catastrophe` is on or the recorded way crossed an `"unpredictable"` transition.
- **Not rebuilt**: the colony's own walk deposits (unexplored territory, sought targets) — they are transient state of a walk, not knowledge about the SUT.

This is a documented **approximation** of the live deposits: live, the session deposits at every state the belief spanned and prices by the inputs it actually sent; a recording carries the definite steps and the acknowledged events, so the rebuild places the milestone attract at the recorded targets and prices catastrophes by the recorded way in.

Tested in `tests/tst_session.cpp` (`theRebuildReplaysWhatTheRunTaught`: the rank-2 milestone rebuilds at exactly 3.0 with nothing marked repellent; a recorded one-input crash at 3.75, flat at 3.0 under `--flat-catastrophe` and for an unpredictable way in; a run stranded in a recorded deadlock at 3.75; a *completed* run through the same deadlock teaches nothing; an event-run crash priced by its acknowledged stimulus).

### Item 6: PNML import

> 6. PNML import.

`src/io/PnmlLoader.{h,cpp}` reuses the JSON loader's `LoadResult`/`LoadIssue` reporting and brings a minimal, dependency-free XML reader (namespace prefixes stripped, the five predefined entities plus numeric character references, CDATA, comments, processing instructions, a DOCTYPE with internal subset; malformed XML becomes errors). Like the JSON loader it collects every problem in one pass and produces a net only when there are no errors.

**The eggembt conventions.** A transition's `<toolspecific tool="eggembt" kind="controllable|observable|internal" label="...">` sets kind and SUT label (other tools' toolspecifics are ignored silently). A milestone is tagged as a *second* toolspecific so it composes with the kind in any order: `<toolspecific tool="eggembt" kind="milestone" rank="2"/>` (rank ≥ 1, default 1). Without any toolspecific, the transition id's first byte decides as a fallback: `?` → controllable, `!` → observable, anything else → internal **silent** (the id is never used as a label by accident). A controllable or observable transition without a label falls back to its id, stripped of a prefix. Per-place `<initialMarking>`s are **unioned into one initial marking** named after the net; `<capacity>` and place toolspecifics draw warnings, because PNML here yields **no bounds and no target or error markings** — declare those in the JSON form if needed.

The CLI recognises the format by the first non-space byte of the file (`<` means XML, i.e. PNML; anything else goes to the JSON loader as before), `eggembt check --help` says so, and a pre-existing duplicated `--strict` help line was removed while touching that text. `examples/coffee-pnml.pnml` is the shipped example: five transitions with the conventions above, a rank-2 milestone, an inhibitor arc, the `?`-prefix fallback — and a `switch_off` transition that consumes the brewing state and the lamp token, because with no target markings to declare, a net that is one big cycle would have every move vetoed as a livelock of the specification.

Tested in `tests/tst_pnml.cpp` (new suite, 21 tests: XML noise, conventions, fallbacks, inhibitor arcs and weights, the marking union, every reported problem, the shipped example, and a session campaign driven by an imported model) and `cli_test.sh` (`pnml-model`: `check` names the model and its 5 transitions, `--strict` passes, `run --simulate` reaches `coverage complete` with `transitions 5 of 5` and `milestone transitions 1`).

### Item 7: the reference agent shim

> 7. A reference agent shim for C++ SUTs.

`examples/agents/ref_agent.cpp` shows the whole path for a hand-written C++ SUT: a plain `CoffeeMachine` state machine (it knows nothing about Petri nets or the protocol), an `ISutPlugin` wrapper that drives it (`RefSutPlugin`), and `AgentServer` over `FdTransport`/stdio as the agent `eggembt-ref-agent`. Its header comment doubles as the checklist for wrapper authors: map each named initial marking of the model to a real SUT state (`startRun`), acknowledge exactly the inputs handed over (`stimulate` → `Stimulated`), report every model-relevant SUT move in capture order with millisecond timestamps (`Observed`), push **one** `Quiescent` per quiet stretch from a clock-bearing thread, be honest in `capabilities()` about what `postMortem` can do, and stop pushing events after `stopRun`. The model it serves is `examples/agents/coffee.json`; CMake builds it as the `ref-agent` target and hands it to `cli_test.sh` as `REF_AGENT`, whose `reference-agent` scenario runs `eggembt run examples/agents/coffee.json --agent "$REF_AGENT" --quiescence 40` to coverage complete (skipped when the variable is unset, for manual runs).

The scenario caught a real wrapper bug during development: the machine stayed in its brewing state after serving while the model says the serve returns to the idle place — tracker and machine diverged, and later inputs were ignored (a `no output arrived` deviation). The lesson is now part of the example's documentation: a wrapper's SUT state must land exactly where the model says the reported step leaves it.

### Suite status

The suite stands at **15 CTest entries** — 14 unit suites (new: `tst_pnml`) plus `cli_test.sh` (29 scenarios) — all green. Build and check with:

    cmake -S . -B build -G Ninja && cmake --build build && ctest --test-dir build

---

## 15. Update: 16 November 2026 (GLM-5.3-Flash)

Everything above stays untouched. This batch closes §12 items **2 and 5**, quoted verbatim from §12:

> 2. A command-line runner (model, run log, agent address) and a GUI for coverage and backtraces.
> 5. Optionally, states from which no target marking is reachable as a further repellent region.

With this batch, **§12 is closed**: item 1 was void (§13, no Qt parts in this tree), the command-line half of item 2 was delivered in §13, items 3, 4, 6 and 7 in §14, and the rest of this section is items 2 and 5. All changes are marked `GLM-5.3-Flash` in the source; help text and runtime output stay signature-free.

### Item 2: coverage and backtraces, as a textual report

The GUI half of item 2 was this batch's open question — a GUI in a Qt-free, zero-dependency tree — and the decision was Egge's: *"Scratch the idea of a GUI. A textual report is fine."* So the view the item asks for — coverage **and backtraces** — ships as text: `eggembt report` keeps its coverage sections and gains a **Backtraces** section.

For every definitely covered transition, it prints the chain of moves that led into the **first definite visit** of the transition's earliest covered edge, oldest first — the way the campaign first got there. The chain starts at the named initial marking the run began from (`start > coin.insert > button.coffee > coffee.served`); a step whose exact edge is not certain — an ambiguous stretch the run certainly took, but whose edge the observations cannot pin down — renders as `...`, with a legend line when one occurs; a transition whose visits are all transition-level (observed certainly, but never on one certain edge) says so instead of guessing a chain. Silent internal steps appear under their id, since they have no label. Per-state and per-edge traces (first and last visit, arbitrary depth caps) remain available through the existing API (`CoverageDb::stateBacktrace` / `edgeBacktrace`); the report picks the first visit of each transition because "how did the test first get here" is the question a report answers. Tested in `cli_test.sh` (`run-log-continues-and-reports` now checks the section and a chain).

### Item 5: the nontarget region

A state from which **no target marking is reachable** is a place a run can enter but never legitimately leave — whatever wanders in, the run must be restarted from. Such states now form a further repellent region in the ant colony, alongside the catastrophes:

- **Computation.** The colony recomputes the region whenever the graph grows (`refreshNontargetRegionIfGrown`, called from `iterate()` before anything walks or chooses). Seeds are the states behind which a legitimate end is known to exist or the future is unknown: states of kind `Target`, states the target board is still **Seeking**, and expanded states that can still step into unknown territory (an edge into an unexpanded state, or an incomplete expansion cut off by the limits). Everything expanded that reaches none of the seeds — one reverse walk over `ReverseIndex` — is the region; every edge into it is **set** to `AntConfig::nontargetRepel` (1.0, `0` switches it off).
- **Set, not learned.** Unlike the catastrophe repel, the region never accumulates and never evaporates: it is static knowledge about the explored model, overwritten at each recomputation. It is deliberately modest (half a milestone deposit), so uncovered behaviour inside the region can still win when the campaign needs it. An ant that walks in is not killed — it may still cover what lies there; the region only makes the way in unattractive.
- **Two excuses matter** (and one was caught by the existing session tests): the first version repelled the way into a *sought* error marking — the crash-region campaign went nowhere, because the campaign goes to its targets on purpose. Now states the board is still seeking (error markings, deadlocks, livelocks) are seeds like target markings; and unknown territory is presumed innocent, since a target marking might lie beyond the frontier. Satisfied (forbidden) targets are not excused: they are already avoided, and marking them lost is consistent.
- **Consumers.** The colony's input weight multiplies by `exp(-lambda * (repel + region))`, and the suggester folds the region into its repellent-pheromone term (`pheromoneRepelWeight`), so both the ants' walks and the suggestions avoid the way in. Like every pheromone mechanism, the region is ants-only: with the colony switched off it does nothing.

Tested in `tests/tst_ants.cpp` (`statesWithoutATargetMarkingRepel`: exact region values, the spin edge deeper into the region, the input weight `0.1 * exp(-1)`, and the switch; `theRegionSparesUnknownTerritory`: the certainly-lost branch is marked, the branch into unknown territory is not; `theRegionSteersTheSuggester`: the region breaks a two-branch tie towards the healthy branch, and the switch restores the plain tie-break).

### Suite status

The suite stands at **15 CTest entries** — 14 unit suites (`tst_ants` now 16 tests) plus `cli_test.sh` (29 scenarios) — all green. Build and check with:

    cmake -S . -B build -G Ninja && cmake --build build && ctest --test-dir build

---

## 16. Update: 17 November 2026 (GLM-5.3-Flash)

This batch is three things: a global rename, a new pheromone basis (the T-list), and a carry-over factor for the pheromone teaching of earlier rounds. All changes are marked `GLM-5.3-Flash` in the source; help text and runtime output stay signature-free.

### The rename: `final`/`nofinal` → `target`/`nontarget`

The terms were misleading. A *final marking* reads like net-theory's "final state" — a legitimacy property of a state — but the concept here is the tester's **target**: a marking the campaign seeks, steers into, and (when it is intentional) ends at. The batch renames the concept everywhere, in place:

- Identifiers: `finalMarkings`→`targetMarkings`, `StateKind::Final`→`StateKind::Target`, `definiteFinalMarking`→`definiteTargetMarking`, `possiblyFinal`→`possiblyTarget`, `settle(bool final)`→`settle(bool inTarget)`, `goodFinal`/`good_final`→`goodTarget`/`good_target`, `finalMarkingHits`/`finalHits_`→`targetMarkingHits`/`targetHits_`, `noFinalRepel`→`nontargetRepel`, `refreshNoFinalRegionIfGrown`→`refreshNontargetRegionIfGrown`, `Role::Final`→`Role::Target`, test names in sync.
- The model-JSON key `"final"`→`"target"` (`$.markings.target`); `examples/*.json` and the PNML example's comment renamed in sync.
- Output: the stop reason "the good target marking 'X' was reached", the check line "N target," (realigned to two spaces), test scenario names (`good-target`), and `doku.md`/`README.md` prose throughout — §12 item 5 and its §15 quote renamed **in sync** (they remain byte-identical to each other), although every other earlier section stays append-only. Item 5 said, originally:

> 5. Optionally, states from which no final marking is reachable as a further repellent region.

Four things were deliberately **kept**: the help line "only the final report" (`Commands.cpp`, ordinary English about the report, not the concept), the two C++ `final` class specifiers in `tests/tst_session.cpp` (`RunawaySut`, `ReportingSut` — a language keyword), and the foreign PNML fixture `kind="final"` in `tests/tst_pnml.cpp` (it tests that the loader *ignores* unknown toolspecific data, so it must stay foreign). A BeliefTracker comment that read "crediting at a collapse point is final" became "…is definitive" — same reason as the rename.

One compatibility note: model files that use the old `"final"` key no longer have their markings loaded — the loader reads `"target"`, so such a file loads with a warning for the unknown `$.markings.final` key and (having no target markings) the warning that every deadlock will be reported as an error.

### The T-list: (marking, T-list) pairs as a pheromone basis

New guidance from Egge, quoted verbatim:

> Yet another feature, which can be optionally on or off: To each marking, add a list of truncated traces, each of which is called a T-list, from which we arrived to the marking. The length of the list is N. By default, N is 4. The Nth element of the T-list is a mini-hash created from the current trace. The (marking, T-list) pairs are now the basis for pheromone generation instead of mere markings.

**The element of the list is the suffix cascade.** A run's trace is its sequence of steps s_1, …, s_m, each hashed by `stepHashOf()` of the transition that fired — the transition's label if it has one, else `"I:"` + transition id for a silent internal step, hashed by FNV-1a (`stepHash`). With `kTraceSeed` (0x5EED5EED) as the hash of an empty suffix, element k after m steps is

    H_k(m) = mix(H_{k-1}(m-1), s_m)     for k = 1..N,     H_k(0) = kTraceSeed

where `mix` folds one step into a 32-bit carry: xor with the step, multiply with 0x9E3779B9, xor-shift 15, multiply with 0x85EBCA6B, xor-shift 13, multiply with 0xC2B2AE35, xor-shift 16 — a Murmur-style final avalanche, written out so every platform and replay produces the same values. So H_1(m) = mix(kTraceSeed, s_m) depends only on the last step, H_2(m) on the last two, …, and H_N(m) is the mini-hash created from the current trace, truncated to its last N steps — the Nth element of the T-list. Two arrivals at a marking share the first j elements of their T-lists exactly when their traces' last j steps agree. The recurrence lets one rolling pass per arriving step maintain the whole list (`h_[i]` holds element i+1):

    carry = kTraceSeed
    for i in 0..len-1:
        older = h_[i]               // h_[i] held H_{i+1}(m-1)
        h_[i] = mix(carry, s_m)     // becomes H_{i+1}(m)
        carry = older               // H_{i+1}(m-1) is H_i(m-1) for the next i

One arriving step updates all N elements in O(N); pricing a candidate edge extends the list by the edge's step — the same pass on a copy, O(N) per candidate. At reset (a run's begin) all N elements are kTraceSeed, and a trace shorter than an element's length hashes deterministically: with m steps taken, element i+1 has been updated min(i+1, m) times and holds the hash of the whole trace so far — the missing deeper history contributes kTraceSeed, the hash of nothing. Entries at or beyond the configured length stay kTraceSeed, so a pair key is determined by the length alone. This paragraph is the contract; `tests/tst_ants.cpp` (`traceCascadeFollowsTheRecurrence`) checks it against a reference fold, including the short-trace rule, reset, cap, `extended()`, order sensitivity and the shared-suffix property.

**The pairs are a fine layer beside the edges, not a replacement.** The edge channels (attract, repel, nontarget region) and their back-propagation stay exactly as they were; `arrive()` is untouched; the ants' environment moves are untouched (the SUT's own moves have no arrival context an input trace could describe). What is added:

- **A per-pair store** in `AntColony` (`pairs_`, keyed by `(StateId, std::array<uint32_t, 8>)`), with `depositPairAttract`/`depositPairRepel`/`pairAttract`/`pairRepel`/`pairCount`. Deposits land flat at the arrival pair — no back-propagation, the edge channels still do the propagating, the pairs only refine what they already say — capped at `tauMax` like every deposit, evaporating with the same per-iteration rates as the edge channels, entries below 1e-4 on both channels pruned. With the layer off (`tlistLength == 0`) every pair operation is a no-op and the store stays empty.
- **The ants weigh an edge under the pair its target would create**: `inputWeight(e, trace)` = `weight(e, pairAttract(target, trace.extended(step)), pairRepel(target, trace.extended(step)))` — the pair attraction joins the base of the power, the pair repulsion joins the exponent of the decay, exactly where the edge channels sit. The ant carries its own cascade from its start (all kTraceSeed), one step pushed per edge it walks.
- **The suggester consults the same context** per candidate edge: the pair pheromone of `(ed.target, run cascade extended by the edge's step)`, summed over the candidate's edges and folded into the existing pheromone block (attract lowers, repel raises, through `pheromoneAttractWeight` = 1.0 and `pheromoneRepelWeight` = 3.0 as before). Guarded by the run cascade being attached *and* the colony having the layer on.
- **The session deposits the same amounts it already deposits**, into the pair store under the arrival pair. **The advance rule:** the run cascade advances per newly credited **definite step** — one `push` per entry the run record gains (`CoverageDb::creditDefinite` appends a `RunStep` only when the step went over an edge, so `rec.steps` never has edge-less steps), quiescence included only when it credits steps. Reason: `RunRecord.steps` is the shared material of live runs and rebuilds, so advancing on it gives exact replay alignment. A credited **milestone** step deposits `milestoneDeposit(rank)` at `(step.target, cascade-including-that-step)` right in the advance loop; the milestone *reaction site* keeps its belief-spanning edge-channel deposit and its report bookkeeping, so a milestone step that also ends the run as an error keeps its pair deposit (the rebuild applies the same rule) while the report still does not name it — the run failed there, not succeeded. The **catastrophe** deposit lands after `tracker_.endRun` — the run's final settle may still credit the last segment's definite steps — at `(last credited arrival, full cascade)`, or `(initial state, all-seed cascade)` when nothing was credited, with `catastropheDeposit(way)` as before.
- **The rebuild walks its own local `TraceCascade` over `rec.steps`** — the same sequence live credited, so the same pair keys — depositing a pair for every recorded milestone step and one for the run's end, same amounts as the edge deposits.
- **Switches.** `AntConfig::tlistLength`, default 0 (off — the pinned pheromone-amount tests keep their exact values), capped at `kMaxTList` = 8; `--tlist N` (0..8, a required value, absent = off); the campaign `--json` always reports `"tlist"`.

Tested in `tests/tst_ants.cpp` (`traceCascadeFollowsTheRecurrence`, `pairsSeparateRoutesAndAreCapped`: two routes to one arrival state deposit independently and are tauMax-capped, off = no-op; `pairsEvaporateAndArePruned`: the pair store evaporates 0.90/0.98 per iteration and is pruned below 1e-4; `pairWeightRidesOnTheEdgeWeight`: `inputWeight(e, trace)` = plain weight × exp(−pair repel), the edge channels untouched; `pairLayerSteersTheSuggester`: a pair catastrophe repels only its route, a pair milestone attracts only its route, no cascade or layer off = plain tie-break) and `tests/tst_session.cpp` (`thePairLayerFollowsTheRunAndTheRestore`: one run whose first step is a milestone that is also an error transition with a crash post-mortem — the credited step deposits the pair attract 3.0, the crash deposits the pair repel 3.75 under the *same* key, the restore rebuilds both at the carry-over factor, off = `pairCount()` 0) and `cli_test.sh` (`tlist-and-carryover`: `"tlist":4` and `"tlist":0` in the campaign json, plus the usage errors).

### Pheromone carry-over: several rounds are saved, merged, and toned down

New guidance from Egge: pheromones from several rounds are saved and merged, and toned down in the next one. What already existed: the run log (`--log`) saves every round's runs as recordings, and a continued campaign replays them and rebuilds their pheromone teaching (§13, item 4) — the merge is that accumulation, unchanged. What the rebuild lacked was the tone-down: it laid every deposit at the full strength the live run used ("a restored campaign resumes with the full teaching").

Now every deposit the rebuild lays — milestone and catastrophe, edge channels and (marking, T-list) pairs alike — is scaled by `SessionConfig::restoredPheromonePercent`, default **50**: inherited knowledge is second-hand and possibly stale, so a fresh round should weigh what it learns itself higher and keep exploring. The scaling is applied **per deposit, before `tauMax` caps** — a much-marked edge still ends capped at the same ceiling while the single-visit marks around it fade. `100` keeps the old full strength byte for byte, `0` ignores the inherited teaching entirely. The CLI switch is `--restored-pheromones N` (0..100), and the campaign `--json` always reports `"restored_pheromones"`. The factor does **not** compound across rounds: the log stores recordings, not pheromone state, so every continuation re-derives the knowledge at log strength times this factor — exactly the property that keeps the rebuild derivable instead of frozen (the §13 decision stands; §4's "pheromone is not persisted between sessions" remains true: no raw pheromone state is ever stored).

This supersedes the full-strength wording of §13's item 4 and its test amounts: `theRebuildReplaysWhatTheRunTaught` now pins the halved default (the rank-2 milestone at 1.5, the one-input crash at 1.875, flat cases at 1.5), the 100-percent amounts (3.0/3.75, the old exact values), the 0-percent empty store, and the two-run merge (1.5 + 1.5 = 3.0 — several rounds merge as before, each toned down). The pair layer inherits the same rule (see the T-list test above: the restored pair amounts are half the live ones under identical keys).

### Suite status

The suite stands at **15 CTest entries** — 14 unit suites (`tst_ants` now 21 tests, `tst_session` 35) plus `cli_test.sh` (30 scenarios) — all green. Build and check with:

    cmake -S . -B build -G Ninja && cmake --build build && ctest --test-dir build

---

## 17. Update: 17 November 2026 (GLM-5.3-Flash)

This batch is Egge's **crash predictions**: an SUT crash is no longer only a catastrophe to avoid — a *nondeterministic* crash is a bug, so the campaign treats it as a **target** and tries to reproduce it until the experiment is certain the crash is deterministic. Beside it, one small command: `--credits`. All changes are marked `GLM-5.3-Flash` in the source; help text and runtime output stay signature-free.

### Egge's assignment, verbatim

Egge read `userdoc.md` and wrote (byte-exact):

> Reading the user documentation. I'm happy! Detected something interesting: "### 6.7 SUT crashes — `sut_crashed`
>
> The SUT dies, or the connection to it breaks. The run ends as `sut_crashed`.
> The same outcome occurs *on purpose* when a post-mortem policy says `crash`
> (§6.2): the tester crashes the SUT at the error to collect its state. Either
> way the way in is treated as a catastrophe (below)." -- This elicits an interesting special case: Sometimes an SUT crash is nondeterministic. It can be random, rare, sometimes, or often (but not always). Any of these indicate a bug. Therefore an SUT crash should be treated as a target until we are certain that it is deterministic. The user should be able to explicitly predict an SUT crash in the specification, and its probable class.

Four design questions were put to Egge, four answers came back (byte-exact):

| the question | Egge's answer |
|--------------|---------------|
| Where in the model file is a crash prediction declared? | **Both** — on a transition and on a marking |
| What should the specification offer as a probable class? | **Word plus optional number** — a class word as the default calibration, with an optional explicit probability overriding it |
| Should the seek-until-certain rule apply to every crash, or only to predicted ones? | **All crashes** — every crash is sought first under a global default calibration; predictions only refine place and calibration |
| When is a crash "certain to be deterministic"? | **"Credibility level on a binomial distribution."** |

The last answer is Egge's own wording, typed as a free answer. It decided the mathematics: every visit of the predicted place is a Bernoulli trial (crash or no crash), the observed crashes in the attempts give the crash probability a binomial posterior, and "certain" is a *credibility* statement about the future, not an observed rate.

### The specification syntax

A prediction sits on a transition (a crash while handling that stimulus) or on a named target/error marking (a crash while the SUT is certainly in that situation). The value takes three forms:

    "crash": "sometimes"     a class word: random, rare, sometimes, often, always
    "crash": 0.7             shorthand for {"p": 0.7}: the neutral class with an explicit mean
    "crash": {"class": "rare", "p": 0.3, "attempts": 7, "crash_dump": "snapshot", "max_dumps": 2}

`p` must lie strictly inside (0, 1) — a crash that never or always happens is not a prediction, and the Beta prior behind the experiment cannot express either. `attempts` overrides the class's give-up budget; the loader rejects `0` (a budget of zero means nothing), while a *builder* passing `attempts = 0` means "no explicit budget" and falls back to the class. The usual visibility rule applies: the step must be visible to the tester, so an untraced internal transition cannot carry a prediction (its crash could never be attributed), nor can an error transition (a certain reaction, not a probable crash), an initial marking (nothing is observed before the campaign starts the SUT there), or a marking with policy `avoid` (what the tester avoids is never sought).

### The experiment (engine/CrashCredibility.h)

Every **visit** of the predicted place while the prediction is unresolved is one **attempt**; every attributed crash is one **crash**. With k crashes in n attempts the crash probability has the posterior

    Beta(a0 + k, b0 + n - k),     prior Beta(a0, b0) = Beta(k0*p0, k0*(1-p0))

with k0 = 2 pseudo-observations and p0 the prior mean of the class word (or the explicit `p`). The three states a prediction can reach:

- **Certain deterministic.** k = n is the logic of it (a deterministic crash has no misses); the credibility level turns it into a statement about the future: with credibility γ (the `--crash-level` option, default 0.95) the crash probability is at least θ = 0.90 iff

      k = n   and   I_θ(a0 + n, b0) ≤ 1 − γ,

  where I_x(a, b) is the regularized incomplete beta function (the Beta CDF, computed by Lentz's continued fraction). Then the crash is as good as deterministic and the way in is treated like any other crash: a catastrophe. The CLI allows γ in 0.5..1.0; **γ = 1.0 means never certain** (1 − γ = 0 can never be met by a positive CDF), so the experiment always ends at the budget instead. Measured against the closed form, an explicit p = 0.9 (a0 = 1.8, b0 = 0.2) becomes certain at the ninth hit: I_0.9(10.8, 0.2) = 0.0453 ≤ 0.05, while the eighth still seeks (0.0531).
- **Exhausted.** n reaches the give-up budget without certainty. With k ≥ 1 the bug is real: treat the way in like any other crash. With k = 0 the crash never showed up: stop seeking, teach nothing (**Unobserved**).
- **Seeking.** Anything else, including n = 0: the crash is still a target — the board keeps it sought, and the colony's deposits mark the way in **attractive** ("the ant colony marked the way into the crash site as attractive: the crash is still being sought (<key>)"), the inverse of the catastrophe teaching.

The class table (a stronger claim needs fewer reproductions):

| class | p0 | give-up budget |
|-------|-----|----------------|
| always | 0.98 | 2 |
| often | 0.80 | 4 |
| sometimes | 0.50 | 8 |
| rare | 0.10 | 20 |
| random | 0.50 | 20 |

A crash nobody predicted (**implicit**) starts from the neutral prior p0 = 0.5 and the `--crash-attempts` budget (default 6). Explicit `attempts`/`p` in the prediction override the class row; statuses only ever advance, and attempts stop being counted once a prediction is resolved.

### How a run is accounted

- **Attempts.** Every *definite* visit of the predicted place counts — the T-list cascade counts a visit per credited definite step of the predicted transition, unconditionally, and a marking prediction counts when the tracker is certainly in the marking (at the death or when the certain reach is reported). **The death step itself is counted exactly once**: when the in-flight step settles at the event itself (the belief was a single state), the cascade already counted it; when the belief was ambiguous, the settle only comes with the run's final settle — after the crash cursor froze — and the death branch counts it instead. An implicit entry *born at the death* also missed the cascade's call (the db drops attempts on keys without an entry), so it counts its opening visit here. The live check is `deathStepCounted`: the step is credited only when it is not already in the run record's credited transitions.
- **Exhaustion can land mid-run.** The status is re-evaluated after every count, so a campaign with the implicit budget 6 that dies on every run reads "6 attempt(s), 5 crash(es)" on the sixth run: the entry resolved (attempts = 6) before that run's death could be counted, so the sixth crash goes unrecorded and the run ends `Completed`/"coverage complete".
- **The trail.** Every attempt the db accepted is appended to the run's experiment trail (`crash_attempts` in the run record and the run log) — *only the keys the db accepted*: no entry, or an entry no longer seeking, records nothing. Together with the run's `crash_attribution` this is what a restore replays: attribution first (which creates an implicit `t:`-entry when the log names one nobody predicted), then the trail in counting order, then the crash — over the restored runs in order, the statuses evolve exactly as they did live. Verified byte-for-byte in `theCrashExperimentRebuildsExactly`.
- **A known gap.** The dumps a predicted entry took (`crash_dump`/`max_dumps` of the prediction) are *not* re-derived on restore: `DumpRecord` persists `step`, `marking`, `mode`, `files` and `stack` but not which crash entry a dump belonged to, and the replay re-counts only the error-marking budgets. A restored session under-counts a prediction's dump budget (the recorded files and stacks still round-trip); fixing it needs the entry key in the persisted dump record — deliberately left as is, existing behavior, noted here.

### Where the pieces sit

- **`EventKind::Died`** (engine/Events.h): the plug-in observed the SUT die spontaneously — one event, pushed like any other, round-tripping through the run log. The tracker treats it as "no step to reason about, the run is over" (no progress noted); the session ends the run `SutCrashed`. `SutPlugin.h` stays without a Died mention: the duty is documented in Events.h and the reference agent's checklist.
- **Attribution order at the death**: the last credited step's transition (its prediction, if any) → a predicted marking the SUT was certainly in → the implicit entry on the last credited step's transition → nothing ("the SUT died without a credited step: the crash cannot be attributed", the old catastrophe behavior).
- **The target board** folds the entries in: while an entry seeks, its place is a goal like any sought target (a predicted marking keeps its place a goal even when the marking itself is satisfied); deterministic and exhausted entries leave the board — their catastrophe repel takes over; unobserved entries teach nothing.
- **The simulated SUT** gains the two knobs the tests needed: `--sim-crash-after N` dies after N events wherever it is (the seed of an implicit entry), and predicted crashes on *controllable* transitions are seeded automatically — the simulator looks up every labeled controllable transition with a prediction and dies handling that stimulus with the prediction's prior mean, reproducibly under `--sim-seed` (its dice are `rng_() >> 11 / 2^53 < p`, per run reseeded `opt_.seed + generation_`; p = 1.0 always dies). Marking predictions cannot be seeded this way: the simulator only dies at a stimulus it handles.
- **The report.** After the run lines, a `Crash predictions` block names the credibility level and the implicit budget and lists every entry (site, prediction word — with `p=`/`attempts=` when explicit —, status, attempts, crashes, dumps). The campaign `--json` always carries `crash_level`, `crash_attempts` and `crash_predictions` (key, prediction, status, attempts, crashes, dumps) so the schema does not depend on the model. `eggembt report` prints the same block from a run log.
- **The CLI**: `--crash-level L` (0.5..1.0, default 0.95) and `--crash-attempts N` (1..1000000, default 6) — the two knobs of the experiment; `--sim-crash-after N` (0 = never) on the simulator.

### `--credits`

Between the crash design and the hooks, Egge asked for a credits command:

> Feature: Add a new command line parameter --credits. It should tell the following: "Egge Model Based Tester\n Designer: Esa Kettunen\n Copyright (c) Esa Kettunen 2026\n Software written by artificial intelligence: Claude Sonnet 5.5 Medium and GLM-5.3-Flash\n"

followed by:

> Indent the --credit lines with 4 spaces instead of one. Show GLM credits on it own line, starting with "    Software written by artificial intelligence:"

`eggembt credits` and `eggembt --credits` both print, byte for byte:

    Egge Model Based Tester
        Designer: Esa Kettunen
        Copyright (c) Esa Kettunen 2026
        Software written by artificial intelligence: Claude Sonnet 5.5 Medium
        Software written by artificial intelligence: GLM-5.3-Flash

This is the one output in the tool that carries the signature, by Egge's explicit request; the `--credits` scenario in `cli_test.sh` pins it with `cat -A` (the `cat`-style line ends verified). Everything else stays signature-free.

### The tests

- `tests/tst_crash.cpp` (new suite, 5 tests): `closedForms` (I_x against direct Beta-CDF values), `classTable` (every class row), `pinnedStatuses` (the table's statuses at their budgets), `aMissFalsifiesDeterminism` (one miss falsifies determinism for good — k = n is the logic of it; an explicit p = 0.9 is certain at the ninth hit, pinned to the measured I values), `moreHitsAreMoreCertain` (a stronger prior needs fewer hits).
- `tests/tst_session.cpp` (+6 scenarios, now 41): `aPredictedCrashIsCertainAtFirstHit` (class always, first hit: deterministic 1/1, the seek-turned-repel notes, run 2 completes), `anImplicitCrashEntryGrowsToItsBudget` (budget 6: five seeking runs marked attractive, the sixth exhausted and repellent, "6 attempt(s), 5 crash(es)"), `anExhaustedPredictionCatastrophesThenReleases` (rare, budget 4: three seeking runs, the fourth "exhausted: 4 attempt(s), 3 crash(es)", the fifth completes), `aNeverFiringPredictionResolvesUnobserved` (definite visits alone count; no death, no notes, nothing taught), `aPredictedMarkingCrashIsAttributedToTheMarking` (the death while certainly in the marking is attributed `m:boom` over two crash runs; without a death the visits count and the budget resolves unobserved), `theCrashExperimentRebuildsExactly` (the trail + attribution restore to identical entries).
- `tests/tst_jsonnetloader.cpp` (+3 tests, now 35): `crashKeyFormsAreParsed` (word, number shorthand, full object, marking form), `crashKeyIsRejectedWhereItDoesNotApply` (untraced internal, error transition, initial marking, policy avoid), `crashPredictionValuesAreValidated` (0/1/1.5/−0.2, an unknown word, attempts 0, `p` out of range, a boolean value).
- `cli_test.sh` (`crash-predictions`): the predicted crash `t:strike` (class always, snapshot dump) is deterministic at the first hit under `--seed 7 --sim-seed 3`, the table row `t:strike    always      deterministic  1         1        0 / 1`, the json fields; and the implicit block (`--sim-crash-after 2`): `t:back      implicit    exhausted  6         5        -`.

The suite stands at **16 CTest entries** — 15 unit suites (new: `tst_crash`; `tst_session` 41 tests, `tst_jsonnetloader` 35) plus `cli_test.sh` (32 scenarios) — all green. Build and check with:

    cmake -S . -B build -G Ninja && cmake --build build && ctest --test-dir build

## 18. Update: 17 November 2026 (GLM-5.3-Flash)

This batch is Egge's **command hooks**: a shell command attached to a transition, run when that transition's step is certainly fired — synchronously (the run loop waits for it) or asynchronously (fire-and-forget), once or always, optionally guarded by a place. A Petri net model only covers the concurrent/distributed aspect of computing; hooks open the campaign to the rest — e.g. data-oriented testing while the run is going. All changes are marked `GLM-5.3-Flash` in the source; help text and runtime output stay signature-free (the one exception remains `--credits`).

### Egge's assignment, verbatim

Egge wrote (byte-exact):

> Feature: Run a shell command synchronously or asynchronously when a transition fires. Once or always. (Okay it can be controlled by a certain place.) After all, a Petri net model only covers the concurrent/distributed aspect of computing. We may want invoke e.g. data oriented testing, during a run, too.

The fixed design went out together with five questions; five answers came back (byte-exact as stored):

| the question | Egge's answer |
|--------------|---------------|
| When does the command run — on every firing, or only certain steps? | **"You make a valid point. Certain steps only but suspect steps which do not execute need to be reported.,"** (the trailing comma is Egge's own text) |
| Once or always? | **"Always; times limits (Recommended)"** |
| What does the guard place mean? | **"Certainly marked after (Recommended)"** |
| What if the command fails? | **"Note only, run continues"** |
| Hooks or the crash batch first? | **"Finish crash batch first (Recommended)"** |

The answers in the tool's terms:

1. **Certain steps only — and suspect steps which do not execute need to be reported.** A command fires from the *credited* stream, one execution per certainly fired step of its transition; an ambiguous stretch is a "maybe" and fires nothing. But a ruled-out suspicion is a finding: when a resolved stretch may have been a hooked transition's step and was ruled out, the run notes that the command did not run.
2. **Always, with `times` as the bound.** The default runs the command on every qualifying step; `"times": N` caps the executions over the whole campaign (per transition, across runs); `"once"` is spelled `"times": 1`.
3. **Certainly marked after.** The guard place must hold a token in *every* state the tester believes possible **after** the certain step; the guard is read-only.
4. **Note only, run continues.** A failing, timed-out or unlaunchable command is a note in the run record and the report; outcome, run and campaign are untouched.
5. **The crash batch first.** §17 above was finished before hooks; this section is that batch.

### The `command` key

A command sits on a transition, in two spellings:

    "command": "collect.sh"        the string shorthand: synchronous, always, unguarded
    "command": {"run": "verify.sh", "mode": "async", "times": 5, "when": "ready"}
                                   the full object; every key optional except "run"

`mode` is `"sync"` (default) or `"async"`; `times` is the hook's budget over the whole campaign (at least 1; `1` is "once"); `when` names a place of the net (the guard below). The loader rejects an empty command line (in both spellings — the object form's error names `run`), an unknown `mode` word, `times` below 1 and a `when` that names no place; unknown keys inside the object are warnings, and `"command"` itself is now a known transition key. The usual visibility rule applies: the step must be *visible* to the tester, so an untraced internal transition cannot carry a command — "a command needs a visible step: give the transition a label and "traced": true (or make it controllable/observable)". A traced internal transition may (its audit steps are seen), as may controllable and observable transitions.

### When the command runs

The hooks follow the **credited stream**: the run record's `transitions` — every certainly fired step's transition, in counting order, repetitions included (the same stream the crash attempts count, §17). One stream entry, one execution: a hook on a transition credited twice in a run runs twice. A certain step that fans out over several states credits each possible transition exactly once, so a hook runs once per credited transition, never once per edge occurrence.

Three cursors share the per-event cascade (`Session.cpp` `advanceCascade`), each with its own position over the record:

- the **T-list cascade** (§16) pushes every newly credited step into the run's suffix cascade — the pair deposits ride on it;
- the **crash attempts** (§17) count per credited transition and **freeze at the SUT's death**: the experiment of a dead run is closed, and the credits the final settle adds afterwards belong to no attempt;
- the **command hooks** (this section) fire per credited transition and are **never frozen**: a step the SUT certainly took is a step, whatever happened to the SUT afterwards — its command still runs.

Since the first cursor is the suffix cascade of §16, its contract, verbatim (the same paragraph as there):

> **The element of the list is the suffix cascade.** A run's trace is its sequence of steps s_1, …, s_m, each hashed by `stepHashOf()` of the transition that fired — the transition's label if it has one, else `"I:"` + transition id for a silent internal step, hashed by FNV-1a (`stepHash`). With `kTraceSeed` (0x5EED5EED) as the hash of an empty suffix, element k after m steps is
>
>     H_k(m) = mix(H_{k-1}(m-1), s_m)     for k = 1..N,     H_k(0) = kTraceSeed
>
> where `mix` folds one step into a 32-bit carry: xor with the step, multiply with 0x9E3779B9, xor-shift 15, multiply with 0x85EBCA6B, xor-shift 13, multiply with 0xC2B2AE35, xor-shift 16 — a Murmur-style final avalanche, written out so every platform and replay produces the same values. So H_1(m) = mix(kTraceSeed, s_m) depends only on the last step, H_2(m) on the last two, …, and H_N(m) is the mini-hash created from the current trace, truncated to its last N steps — the Nth element of the T-list. Two arrivals at a marking share the first j elements of their T-lists exactly when their traces' last j steps agree. The recurrence lets one rolling pass per arriving step maintain the whole list (`h_[i]` holds element i+1):
>
>     carry = kTraceSeed
>     for i in 0..len-1:
>         older = h_[i]               // h_[i] held H_{i+1}(m-1)
>         h_[i] = mix(carry, s_m)     // becomes H_{i+1}(m)
>         carry = older               // H_{i+1}(m-1) is H_i(m-1) for the next i
>
> One arriving step updates all N elements in O(N); pricing a candidate edge extends the list by the edge's step — the same pass on a copy, O(N) per candidate. At reset (a run's begin) all N elements are kTraceSeed, and a trace shorter than an element's length hashes deterministically: with m steps taken, element i+1 has been updated min(i+1, m) times and holds the hash of the whole trace so far — the missing deeper history contributes kTraceSeed, the hash of nothing. Entries at or beyond the configured length stay kTraceSeed, so a pair key is determined by the length alone. This paragraph is the contract; `tests/tst_ants.cpp` (`traceCascadeFollowsTheRecurrence`) checks it against a reference fold, including the short-trace rule, reset, cap, `extended()`, order sensitivity and the shared-suffix property.

The cascade is brought up to date **per event** (after each pumped event, before the run ends) and once more after the run's final settle — the settle may still credit the last segment's steps, and those credits fire their hooks too. The settle's hooks read the belief captured before `tracker_.endRun` (the tracker clears its belief there; a credit is a fact about the run, not about the cleared tracker).

### Suspect steps which do not execute are reported

An ambiguous stretch fires nothing while it is ambiguous. But a hooked transition **ruled out** of a resolved stretch is a finding: the tracker collects the command-carrying transitions a stretch ruled out, and after the run's final settle every one of them that did *not* certainly fire elsewhere in the run gets its note (byte-exact):

    the command of '<id>' did not run: its suspect step was ruled out

### Sync, async, and the bound

A **synchronous** command blocks the run loop while it runs; the SUT's own events queue up meanwhile and are processed when the command is done — nothing is lost. Its stdout+stderr is captured through a pipe into the record, cut at 4096 bytes (a spent capture budget appends one line `[output truncated]`). The bound is `--hook-timeout S` (1..3600, default 60): a command still running at its deadline is killed (`SIGKILL`), its record says `timeout`, and the run notes it.

An **asynchronous** command is fire-and-forget: eggembt does not wait for it and never kills it; its output goes to /dev/null and its record says `launched` with no exit. At session destruction the children that already ended are reaped (no zombie lingers in the process table); the ones still running are orphaned to init, which reaps them.

The record's status words: `ok` (exit 0), `failed` (a non-zero exit; or killed by a signal of its own; or the fork/pipe failed before any child existed), `timeout` (killed at the bound), `launched` (async, no exit known — the record's exit holds −1, `kHookNoExit`). Every failure is a note and nothing else — Egge's "Note only, run continues" (the notes appear under the run line in the console; the hook records themselves survive a restore, the notes of a live run do not round-trip):

    the command of '<id>' failed (exit N): the run continues
    the command of '<id>' failed: the run continues
    the command of '<id>' timed out after N s: the run continues
    the command of '<id>' could not be launched: <strerror>

### The environment of a command

The command line runs through `sh -c` in eggembt's working directory, with the inherited environment plus four variables — the model's data is never interpolated into the command line itself:

| variable | value |
|----------|-------|
| `EGGEMBT_TRANSITION` | the transition's id |
| `EGGEMBT_TRANSITION_LABEL` | its label (may be empty) |
| `EGGEMBT_RUN` | the run's id within the campaign (0 for the first run) |
| `EGGEMBT_LOG` | the open run log's path (`--log`); absent when there is none |

### The guard: `when`

Egge's "Certainly marked after": the guard names a place, and the command runs only when that place holds a token in **every** state the tester believes possible **after** the certain step. The guard is read-only — a condition on the believed marking, never a way for the command to steer (it cannot deposit tokens). Per event the guard reads the live belief; for the credits the final settle adds, the belief captured before `endRun`. A failed guard runs nothing and is not a failure — no record, no note, no budget spent; a spent budget is equally silent.

### What the run records

Every execution is one **hook record** in the run record — transition id, label, sync or async, the status word, the exit (−1 when unknown) and the captured output. The records round-trip through the run log and are **adopted on restore; the commands are not re-executed** (`CoverageDb::adoptHookRuns`). A restored session shows the same `Command hooks` table as the live one; what it cannot show is the live run's notes (`PersistedRun` has no notes field — the records are what survives).

Three views on one feature:

- the console prints a `Command hooks` table after the run lines (run, mode, status, transition — its label when it has one, exit, first line of the output) whenever any run executed a hook;
- the campaign `--json` always carries `hook_timeout` and `hook_runs` (per run with executions: transition, label, async, status, exit, output), so the schema does not depend on the model;
- the Guidance block names the feature next to the other switches: `commands: N transition(s), timeout S s` — nothing when the model declares no hooks.

### The tests

- `tests/tst_jsonnetloader.cpp` (+3, now 38): `commandKeyFormsAreParsed` (the shorthand, the full object, `"times": 1` as "once"), `commandValuesAreValidated` (an unknown mode word, `times` 0, an unknown guard place, an empty command line in both spellings — the object form's error names `run` —, a missing `run`, a non-string value, unknown keys inside the object warned), `commandNeedsVisibleStep` (the untraced internal rejected, a traced internal accepted).
- `tests/tst_session.cpp` (+8, now 49): `commandHooksRunSyncAndReportFailures` (stdout and stderr captured, exit 3 is a `failed` record plus the byte-exact note, the run completes), `commandHookBudgetLimitsExecutions` (a self-loop under a 12-event cap: exactly two executions in run 1, none in run 2 — the budget is the campaign's), `commandHookGuardReadsTheBeliefAfterTheStep` (two guarded hooks share one command that appends its own transition id; only the hook whose guard holds after its step ran), `anAsyncCommandHookIsLaunchedNotWaited` (`launched`, no exit, the child still writes its marker after the campaign returned), `aTimedOutSyncHookIsKilledAndNoted` (`--hook-timeout 1` against `sleep 30`: `timeout`, the note, the run completes), `aRuledOutSuspectCommandIsReported` (an ambiguous stretch resolved against the hooked transition: no execution, the ruled-out note), `restoredRunsAdoptHookRecordsWithoutReexecuting` (the marker file gains exactly one line live; the restore re-adopts the record without a second line), `commandHooksReceiveTheirContext` (the four environment variables, `EGGEMBT_LOG` only when a log is open).
- `tests/tst_runlogio.cpp` (+1, now 8): `hookRunsRoundTrip` (three records — `ok` with captured output, `timeout` at exit −1, `launched` async — round-trip through the log unchanged).
- `cli_test.sh` (+1 scenario, now 33): `command-hooks` (a sync `printf` hook's output in the table, an async `true` hook as `launched`, the Guidance line `commands: 2 transition(s), timeout 60 s`, the json keys, `--hook-timeout 0` rejected with the bounds in the message, `--hook-timeout 2` reflected in the Guidance line, and `eggembt report` over the log showing the same table).

The suite stands at **16 CTest entries** — 15 unit suites (`tst_session` 49 tests, `tst_jsonnetloader` 38, `tst_runlogio` 8 with the hook-records round-trip) plus `cli_test.sh` (33 scenarios) — all green. Build and check with:

    cmake -S . -B build -G Ninja && cmake --build build && ctest --test-dir build

## 19. Update: 18 November 2026 (DeepSeek V4.1 Flash)

This batch is two things: the project has a new name, and the SUT can now be
**held at an event until the tracker has acknowledged it**. The second is
Egge's *synchronized events*: a fast SUT may run so far ahead that a snapshot
taken for an error transition no longer shows the stack the event left behind;
synchronizing the two sides trades speed for control. All changes are marked
`DeepSeek V4.1 Flash` in the source; help text and runtime output stay signature-free
(the one exception remains `--credits`).

### Egge's assignment, verbatim

Egge wrote (byte-exact):

> I added the project to git and github. After each session, do "git add" for every updated file. I'll be doing the git commits and pushes myself. I changed the name of the project to "Egge's Model-Based Tester", abbreviated "eggembt". Yet another feature: We need an option to synchronize the communication between the SUT and the tracker such that having sent the transition information to the tracker the SUT can only continue after having received an ACK from the tracker. This will slow down the SUT but there will also be more control e.g. in the case of error transitions where you need to be able to make a copy of the stack (which would be inaccurate/misleading if the program is running wild). Another feature: Make the synchronized event an option for named transitions.

Five questions went out with the fixed design; five answers came back
(byte-exact as stored):

| the question | Egge's answer |
|--------------|---------------|
| How far does the rename reach? | **"Docs and titles (Recommended), CMake project name (Recommended), Credits first line (Recommended), The mbt command itself, MBT_* prefix"** |
| Which transitions may be synchronized? | **"Only the SUT's own moves"** |
| How is it spelled in the model? | **""sync": true (Recommended)"** |
| Per transition only, or a campaign switch too? | **"Per-transition and also master switch, default off"** |
| What if the plug-in cannot acknowledge? | **"Please explain why it could not? Okay, note and continue."** |

The answers in the tool's terms:

1. **The rename reaches the docs, the titles, the CMake project, the credits'
   first line, the command and the `MBT_*` prefix** — nothing else; the
   library targets and one macro keep their old names (below).
2. **Only the SUT's own moves.** A synchronized event is an observable step or
   a traced internal one. A controllable transition is rejected: its stimulus
   is acknowledged as a `stimulated` event already, so there is nothing left to
   hold. An invisible internal step is rejected too: the tester never sees it.
3. **`"sync": true`**, per transition, default false.
4. **Both.** The model opts in per transition and the campaign opts in as a
   whole with `--sync-events` (default off); synchronization happens only when
   both agree.
5. **Explain and continue.** A plug-in that cannot acknowledge does not stop
   the campaign; the run is simply unsynchronized, and a note says exactly why
   (once per campaign).

### The rename

The product is **Egge's Model-Based Tester**, abbreviated **`eggembt`** — also
the binary, the command in every example, and the CMake project name. What
changed:

- `project(eggembt)`, target `eggembt`, `EGGEMBT_VERSION`;
- every `eggembt` invocation in the docs, examples and `cli_test.sh` (`EGGEMBT=`);
- the env prefix `MBT_*` → `EGGEMBT_*`: `EGGEMBT_VERSION`, and the hooks'
  `EGGEMBT_TRANSITION`, `EGGEMBT_TRANSITION_LABEL`, `EGGEMBT_RUN`,
  `EGGEMBT_LOG`;
- the agent names (`eggembt-agent`, `eggembt-agent-sim`, `eggembt-ref-agent`)
  and the tests' temp-directory prefix;
- the credits' **first line**, now `Egge's Model-Based Tester` in
  `src/main.cpp`, `README.md` and the `cli_test.sh` pin. That line supersedes
  the §17 render above; §17's quoted texts are Egge's own and stay byte-exact,
  as does the indented render there (history, not documentation of the current
  output).

What did **not** change, deliberately: the library targets `mbt_engine`,
`mbt_core`, `mbt_agent` and the macro `MBT_POSIX_IO`. They are internal names;
renaming them would churn every build file for no reader's benefit.

Two **format tags** changed with backward compatibility, so old files keep
loading:

| format | new tag | still accepted |
|--------|---------|----------------|
| PNML toolspecific | `tool="eggembt"` | `tool="mbt"` |
| run log header | `"format":"eggembt-runlog"` | `"format":"mbt-runlog"` |

The run-log reader now says "not an eggembt run log" when neither matches.

### The `sync` key

    "sync": true        hold the SUT at this transition's event until the tracker acks it

The loader's rules follow Egge's "Only the SUT's own moves": a controllable
transition is an error ("a synchronized event must be the SUT's own move: a
controllable transition is acknowledged as a stimulus already"), and so is an
invisible internal step ("a synchronized event must be visible to the tester:
give it a label and \"traced\": true (or make it observable)"). The value must
be a boolean. `NetBuilder::sync(t)` is the programmatic spelling.

The campaign switch is **`--sync-events`** (default off). With it off the key
is inert — the model may carry it, the run does not hold. The Guidance block
names the state whenever the model marks any:

    sync: 2 transition(s), held until acknowledged (--sync-events)
    sync: 2 transition(s), not held (no --sync-events)

and the campaign `--json` always carries `sync_events` (the switch) and
`sync_transitions` (how many the model marks).

### Holding, and what the ack waits for

The event travels with the ack requirement: `EventQueue::push(..., needsAck)`
sets `SequencedEvent::needsAck`, and a pump step reports
`PumpResult::lastNeedsAck` / `lastAckSeq`. The Session then

1. stops pumping at the held event (nothing after it can be captured yet),
2. handles every consequence of that event — including a post-mortem, which
   must see the stack frozen; that is the whole point of the feature,
3. acknowledges **after** those reactions and **before** the
   `maxEventsPerRun` check, so an error transition's dump happens first and the
   SUT only then moves on.

A run that ends while the SUT is held does not ack: `stop_run`, `shutdown` or
the closing connection releases the SUT instead, so it can always be stopped
or restarted. A synthetic burst (`burstAtStart`) is never held — nothing could
ack it before the run has begun.

The plug-in side is `ISutPlugin::acknowledgeEvent(queueSeq)`, a no-op by
default; the capability is `PluginCapabilities::eventAcks`, the labels travel
as `PluginRunOptions::syncLabels`. The simulated SUT holds its worker thread on
a condition variable while it waits, releases the mutex meanwhile, lets `halt()`
wake it, and counts what happened (`acknowledgements()`, `holding()`,
`dumpSawHeldEvent()` — the last says a post-mortem really saw the held stack).

### The wire protocol

Protocol version stays **1**: every addition is capability-gated and unknown
fields are ignored, so an old agent and an old tracker still talk.

| direction | message | addition |
|-----------|---------|----------|
| agent → tracker | `hello` | `"sync": true` — the agent can hold the SUT at an event |
| tracker → agent | `start_run` | `"sync_labels": [...]` — the run's synchronized labels |
| agent → tracker | `event` | `"seq": N` (per-run number), `"sync": true` (the SUT is held) |
| tracker → agent | `ack` | `{"type":"ack","run":N,"seq":M}` — handled, go on |

`AgentServer` numbers every event of a run and maps the wire sequence back to
the plug-in's queue sequence for `acknowledgeEvent()`; `RemotePlugin` maps the
queue sequence forward to the wire sequence before sending the ack, and drops
the map when the run ends. `docs/PLUGIN_PROTOCOL.md` has the line-by-line
example.

### A plug-in that cannot acknowledge

Capability-gated, and honest about it: the note is

    the plug-in cannot acknowledge events (its capabilities do not offer "sync"):
    the synchronized events are not held, the run is not synchronized

written once per campaign (`syncNoteGiven_`), not once per run. The campaign
goes on unsynchronized; the switch and the key stay as they are, so nothing in
the model or the report pretends otherwise.

### The tests

- `tests/tst_jsonnetloader.cpp` (+2, now 40): `syncKeyIsParsed` (observable,
  traced internal and plain transitions side by side), `syncKeyIsRejectedWhereItDoesNotApply`
  (controllable, invisible internal, non-boolean value).
- `tests/tst_session.cpp` (+4, now 53): `aSynchronizedEventHoldsTheSutUntilTheAck`
  (one held output, one acknowledgement, nothing left holding),
  `withoutTheSwitchNothingIsHeld` (same model, switch off), `thePostMortemSeesTheHeldStack`
  (a snapshot dump on a synchronized error transition: the dump ran while the
  SUT stood still, the ack came after), `aPluginThatCannotAckIsNoted` (the note,
  its once-per-campaign behaviour, nothing held).
- `tests/tst_remote.cpp` (+2, now 19): `synchronizedEventsTravelOverTheProtocol`
  (hello capability, wire seq, ack back to the SUT), `anAgentWithoutTheAckCapabilityIsNoted`,
  plus codec round-trips for the four additions above.
- `cli_test.sh` (+1 scenario, now 34): `sync-events` (the held and unheld
  Guidance lines, the simulated SUT and the agent-sim path, the two `--json`
  keys).

The suite stands at **16 CTest entries** — 15 unit suites (`tst_session` 53
tests, `tst_jsonnetloader` 40, `tst_remote` 19) plus `cli_test.sh` (34
scenarios) — all green. Build and check with:

    cmake -S . -B build -G Ninja && cmake --build build && ctest --test-dir build

## 20. Update: 18 November 2026 (DeepSeek V4.1 Flash)

Two small corrections to §19, both from Egge: the version was premature, and
the AI credits gained a line.

### Egge's assignment, verbatim

> Retract the version to the current git branch, given by e.g. git status. No, create a new header file and update it there. Add DeepSekk V4.1 Flash as an AI credit under --credits-

### The version follows the branch

§19 had left `set(EGGEMBT_VERSION "1.0.0")` in the CMake project. The tree is
on the git branch `v0.0.1` (as `git status` says), so `1.0.0` claimed more than
exists. The number now lives in **`src/Version.h`** and nowhere else:

    #define EGGEMBT_VERSION "v0.0.1"

`src/main.cpp` and `src/cli/Commands.cpp` include that header; CMake no longer
sets the macro (`target_compile_definitions` is gone, and the header is listed
in the `eggembt` sources so it shows up in IDEs). `eggembt version` prints
`eggembt v0.0.1`, and the usage header starts the same way. Bumping the version
means editing one line when the branch moves — and the `version` scenario in
`cli_test.sh` pins it (`^eggembt v0[.]0[.]1$`), so a forgetful bump fails
loudly instead of drifting.

### The new credit line

The credits gain a sixth line, after DeepSeek V4.1 Flash:

    Egge's Model-Based Tester
        Designer: Esa Kettunen
        Copyright (c) Esa Kettunen 2026
        Software written by artificial intelligence: Claude Sonnet 5.5 Medium
        Software written by artificial intelligence: DeepSeek V4.1 Flash
        Software written by artificial intelligence: DeepSeek V4.1 Flash

Egge's message spells the name "DeepSekk"; the credit uses the model's own
spelling, **DeepSeek V4.1 Flash**, like the other AI lines — a name, not prose.
The `credits` scenario pins the line (and the others) byte for byte, and the
`README.md` render now matches. This supersedes the credit renders in §17 and
§19; their quoted texts stay byte-exact history.

### The tests

No new test files, no new scenarios: the `version` pin and the `credits` line
were updated in place in `cli_test.sh`. The suite remains **16 CTest entries**
(`tst_session` 53, `tst_jsonnetloader` 40, `tst_remote` 19) plus `cli_test.sh`
(34 scenarios) — all green:

    cmake -S . -B build -G Ninja && cmake --build build && ctest --test-dir build

## 21. Update: 18 November 2026 (DeepSeek V4.1 Flash)

The campaign is no longer a black box once it ends. Three inspection views
read what the recording holds — the traces a run walked, the coverage per
state and edge, and the pheromone that steered the ants — and a fourth
paints the graph with that coverage. None of them changes the recording: the
traces come from the log's own steps, and the pheromone is rebuilt from them.

### The traces of a campaign

`report --runs` prints every run's recorded steps, oldest first:

    Traces  (the recorded steps of every run, oldest first)
      run 1   sut_crashed   atm-lobby > card.insert > card.read > pin.enter > pin.accepted > withdraw.request > db.down
      run 2   sut_crashed   atm-drivein > card.insert > bank.stolen_report > card.confiscated
      run 3   completed     atm-branch > card.insert > card.read > pin.enter > pin.rejected > ...

A long run keeps its **last 20 steps** behind a `>`-chain that starts with
`...` and ends with `[N steps]`; a step prints its label, or its id when it
has none. `report --trace N` prints one run in full, with the run's detail
(the error or crash note) in parentheses:

    Traces  (run 2, oldest first)
      run 2   sut_crashed   atm-drivein > card.insert > bank.stolen_report > card.confiscated  (error transition 'confiscate': the SUT was crashed for a po...)

The source is `PersistedRun::transitions` — the transition ids the log
recorded — and for an event run, which records no path, its `events` (each
event's label, or `[kind]`). Nothing is re-simulated: a trace shows what was
recorded, which is exactly what an after-the-fact inspection wants. An
out-of-range request is not an error: `--trace 99` on a four-run log prints
`the log has 4 run(s), no run 99` and exits 0. `--trace 0` is a usage error
(the range is 1..1000000), because 0 would silently mean something other than
"no such run".

### Coverage per element

`--coverage-elements` on `run` or `report` adds two arrays to the `--json`
report, under `coverage`:

- `coverage.states[]` — per known marking: `marking`, `definite`,
  `ambiguous`, `covered`, and (when reached) `first_run`/`last_run`;
- `coverage.edges[]` — per known edge: `from`, `transition`, `label` (when
  the transition has one), `to`, and the same four counters.

`covered` is the campaign's own rule — `definite >= --threshold` — and the
run numbers are 1-based, so they index the same runs `--runs` lists. `definite`
counts the visits that lie on the one known path; `ambiguous` keeps what only
possibly happened during an ambiguous stretch (§4), so a reader can tell
"visited" from "may have visited" without guessing. The default report stays
compact: a large graph turns this into a big file, and most readers only want
the summary. The arrays are sorted by graph order, which is deterministic for
a given model.

### The graph, coloured by coverage

`report --dot FILE` now writes the same Graphviz drawing `explore --dot` does,
but coloured by what the campaign reached:

| colour | pen width | meaning |
|--------|-----------|---------|
| `#2e7d32` green | 3 | `definite >= threshold` — covered |
| `#66bb6a` light green | 1 | visited, below the threshold |
| `#f0a000` orange | 1 | `ambiguous > 0` only — possibly visited |
| `#9e9e9e` grey | 1 | known, never visited |

The drawing carries a legend line, so a graph that travels without this text
still explains itself. `explore --dot` keeps its plain drawing: it runs before
any campaign, so it has no coverage to show (it passes no database rather than
an empty one). The 5000-state cap and its error message are unchanged.

### The pheromone dump

`--dump-pheromone FILE` on `run` writes the colony's pheromone after the
campaign, and on `report` after the rebuild:

    {
      "model": "atm", "tlist": 4, "tau_max": 10, "iterations": 37, "ant_walks": 740,
      "edges": [
        {"from": "idle:1, cassette:2, tries:2", "transition": "insert_card",
         "label": "card.insert", "to": "inserting:1, cassette:2, tries:2",
         "attract": 0, "repel": 0.5007, "region": 0}
      ],
      "pairs": [
        {"state": "confiscated:1, cassette:1, tries:2", "tlist": [2597307718, 78764499, ...],
         "attract": 0, "repel": 2.6599}
      ]
    }

The two channels are the ones of §7: `edges[]` is the per-edge layer with the
static `region` (§12, item 5), `pairs[]` the (marking, T-list) store (§16),
where `tlist` is the key in full. Everything is keyed by readable names —
markings, transition ids, T-list elements — because **edge ids are
session-local** and would point at nothing after a restart. `pairs[]` is empty
with the layer off (`--tlist 0`, the default) and holds only entries whose
evaporation has not yet fallen below the floor.

The `AntColony::pairEntries()` view behind the dump is sorted by (state,
list): the store is a hash map, whose order is not a contract, so sorting is
what makes two dumps of the same state byte-identical.

### Rebuilding the pair store

The log records the campaign's steps, not its colony settings. A rebuilt
session therefore starts with `--tlist 0`, and a `report --dump-pheromone`
would show an empty pair store even when the campaign had one. `report` takes
`--tlist N` for exactly this: give it the campaign's value and the rebuild
fills the same pairs. On the smoke campaign below (`examples/atm.json`,
4 runs, `--tlist 4`) the live dump and `report --tlist 4 --dump-pheromone`
both hold the same three pair rows.

A rebuild is an approximation, as §16 and `Session::rebuildPheromones` say: the
recording carries the definite steps and the acknowledged events, so the
rebuilt deposits are the milestone steps' and the catastrophe ends' at the
campaign's `--restored-pheromones` percentage (default 50). That is visible in
the dump: `iterations` and `ant_walks` are 0 on `report`, because the log does
not record how many rounds the campaign ran — the edges and pairs are what the
campaign taught, not a claim about its length.

### Smoke test

    eggembt run examples/atm.json --simulate --max-runs 6 \
        --json run.json --coverage-elements --dump-pheromone ph.json
    eggembt report examples/atm.json --log campaign.log --runs

`run.json` then carries 117 `coverage.states[]` and 126 `coverage.edges[]`
entries, and `ph.json` the same 126 edges with their channels (`pairs` empty at
`--tlist 0`). With `--tlist 4` and four runs the dump holds three pair rows,
which `report --tlist 4 --dump-pheromone` reproduces.

### The tests

- `tests/tst_ants.cpp` (+1 test, now 22):
  `pairEntriesAreReadableAndSorted` — an empty store first, then two deposits,
  the exact channels and lists, and the sort order. The two routes of that
  model may converge on one marking, so a row is identified by its T-list;
- `cli_test.sh` (+1 scenario, now 35): `inspection` — the run's `--json`
  elements and the dump with its pairs and T-list, `--runs`, `--trace 1`,
  `--trace 99`, the two usage errors, then `report --dot --coverage-elements
  --tlist 4 --dump-pheromone`, checking the drawing's colours and legend and
  that the rebuilt pair store is not empty. It also asserts that the dump
  leaks no signature.

The suite stands at **16 CTest entries** — 15 unit suites (`tst_session` 53
tests, `tst_jsonnetloader` 40, `tst_remote` 19) plus `cli_test.sh` (35
scenarios) — all green:

    cmake -S . -B build -G Ninja && cmake --build build && ctest --test-dir build

## 22. Update: 18 November 2026 (DeepSeek V4.1 Flash)

Three follow-ups to §21: a cosmetic fix in the backtrace table, an audit of
the pheromone and ant-colony documentation against the code, and the Jaccard
index written out — the last one at Egge's request ("add some verbatim
explanation on Jaccard").

### The backtrace column

The backtrace table padded every transition name to a fixed 16 characters.
`bank.stolen_report` (18) overran it, so the ATM report read
`bank.stolen_reportatm-drivein > card.insert ...` — a name glued to its
chain. The column now follows the longest name printed (16 minimum) and gets
one separator space on top, because `padRight` leaves a name that fills the
column untouched:

    Backtraces  (the way into the first definite visit of each covered transition, oldest first)
      card.insert        atm-lobby > card.insert
      bank.stolen_report atm-drivein > card.insert > open_session > connect_db > bank.stolen_report
      card.read          atm-lobby > card.insert > open_session > connect_db > ... > card.read

The `inspection` scenario in `cli_test.sh` pins the space
(`bank.stolen_report atm-drivein > card.insert`), so a regression to the
fixed width fails the suite. Nothing else about the table changed — the
anchor rule, the `...` legend and the transition-level-only fallback stay as
§18 described them.

### The pheromone and colony documentation, checked against the code

The colony's numbers were audited against `AntConfig` and
`AntColony::weight()`: 20 ants per iteration, 40 steps per ant, a
back-propagation depth of 5 (an enforced minimum) decaying by 0.7 per step,
evaporation of 10 % (attract) and 2 % (repel), a ceiling of `tauMax` 10, a
target deposit of 2.0, a milestone deposit of 1.5 × rank, a catastrophe
deposit of 3.0 × (1 + 0.25 · min(stimuli, 8)), a static nontarget repel of
1.0, `pEnvironment` 0.5 and an expansion budget of 200 states per round. All
of these match what §16–§18 and the user manual claimed; two statements did
not, and the user manual now states them exactly:

- **The choice rule is written out.** §7.1 spoke of the attract channel
  "lowering the weight's cost" and the repel channel "raising it", which reads
  backwards unless one knows that the weight is a probability. The manual now
  gives the formula the code uses,

      weight(edge) = (attract + 0.1)^alpha · novelty^beta · exp(-lambda · (repel + region))
      novelty      = 1 / (1 + hits)      (0.01 when the edge is saturated)
      alpha = beta = lambda = 1          (the defaults)

  and the two-step draw (between the SUT's own moves and the tester's inputs
  at 0.5 each, then by weight inside the chosen pool).

- **The novelty deposit sits at a state, not on an edge.** §7.1 said "edges
  into states nothing has visited yet get a deposit of 1.0". What
  `AntColony::arrive()` does: an ant standing where an uncovered edge leaves —
  or on a state it cannot expand within the round's budget — deposits 1.0 at
  *that state* and its walk ends; the deposit then back-propagates along the
  way in. The per-edge `1/(1 + hits)` factor in the weight is a second,
  separate thing. Both are now said separately.

Two smaller corrections in the same pass: the manual's command list gained
`credits` (the help text has carried it since the rename, §19), and its
workflow step now points at the Jaccard section below. The early design
overview's looser sentence — "one that reaches a target still being sought,
or unexplored territory, marks the way in as attractive" — stays as history;
it is true of where the deposit lands after back-propagation, but §7.1 is now
the exact statement.

### Jaccard's index, verbatim

For two sets A and B of covered elements, the Jaccard index is

    J(A, B) = |A ∩ B| / |A ∪ B| = |A ∩ B| / (|A| + |B| − |A ∩ B|)

with `|X|` the number of elements in X. It is the fraction of the elements
either side covered that both covered: 1 = the same set, 0 = nothing in
common. Three sets are compared separately, never merged — transitions,
states, edges — because a campaign can cover few transitions over a wide
state space, or the other way round.

What is in a run's sets (`OverlapAnalysis`, fed by `CoverageDb`):

- **states** — every state the run definitely visited, the initial state
  included;
- **transitions** — every transition that certainly fired, including the
  ambiguous stretches' credits (a transition certainly seen to fire, even
  where the exact edge is not certain);
- **edges** — every edge the run definitely traversed.

Presence only: a state visited once and a state visited ten times are one
element each, so the index does not drift with run length or visit counts. A
run that covered nothing has an empty set. The conventions are pinned in
`tests/tst_overlap.cpp`:

    J(A, A) = 1                    every element is in both
    J(∅, ∅) = 1                    0/0 is not computable; nothing = nothing
    J(∅, B) = 0                    for a non-empty B
    campaign sets = the union over its runs; the campaign index is J of those unions
    mean_pairwise = mean over the n(n−1)/2 unordered pairs; 0 for fewer than two runs

A worked example, transitions: A = `{insert_card, open_session, connect_db,
reader_check}`, B = `{insert_card, open_session, connect_db, atm_fail}`;
`|A ∩ B| = 3`, `|A ∪ B| = 5`, `J = 3/5 = 0.60`. And a real one, the ATM demo
of §21 (a four-run log against a six-run log): campaigns 93 % / 80 % / 80 %,
within the four-run log 49 / 8 / 6, within the six-run log 49 / 7 / 6, cross
means 58 / 23 / 22 — per transitions, states, edges.

What it is not: not a coverage measure (the `Coverage` block is), not the
overlap coefficient `|A ∩ B| / min(|A|, |B|)` (which would call a small set
inside a big one 100 %), and not frequency- or order-aware. The console
rounds to whole percent; `--csv` and `--json` carry the exact values, and
both are computed from the run logs, so a replay reproduces the live numbers
exactly.

### The tests

No new suite entries: the backtrace assertion rides inside the `inspection`
scenario. `tst_ants` stays at 22 tests, `cli_test.sh` at 35 scenarios, and
the suite at **16 CTest entries** — all green:

    cmake -S . -B build -G Ninja && cmake --build build && ctest --test-dir build

## 23. Update: 18 November 2026 (DeepSeek V4.1 Flash)

### The gap

There was no installation documentation. `README.md` had a three-line "Build
and test" block; §9 described the original code layout; nothing said what a
user needs beforehand, how to check a build before trusting it, or where a
finished build goes. Worse, the CMake project had no `install()` rules at
all, so "install" had no defined meaning: copying `build/eggembt` by hand was
the only route, and nothing said so.

### The install rules

`CMakeLists.txt` now includes `GNUInstallDirs` and installs the two programs
into `${CMAKE_INSTALL_BINDIR}`:

    install(TARGETS eggembt ref-agent RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

The product is the one command-line program; `ref-agent` travels with it
because it is the quickest way to check a fresh install against a SUT without
writing a wrapper. The internal static libraries (`mbt_engine`, `mbt_core`,
`mbt_agent`) are deliberately not installed — nothing outside links against
them — and there is no man page, shell completion or data payload to install:
the examples stay in the source tree, and the binary never looks for files
beside itself. So:

    cmake --install build --prefix "$HOME/.local"
    # -> $HOME/.local/bin/eggembt, $HOME/.local/bin/ref-agent

with `/usr/local` as the default prefix. Verified by installing into a scratch
prefix and running the installed binaries: `eggembt version` prints
`eggembt v0.0.1`, a simulated campaign ends `coverage complete`, and
`--agent ref-agent` (the installed shim, on `PATH`) passes the process
boundary too.

### `INSTALL.md`

A new top-level guide, the one the question asked for. It covers:

- **what you need** — CMake ≥ 3.16, a C++17 compiler, a thread library
  (`find_package(Threads)`), Ninja optionally, a POSIX shell for `cli_test.sh`
  only; and the platform split: on POSIX (`__unix__`/`__APPLE__`,
  `MBT_POSIX_IO`) the process and socket transports exist, elsewhere only the
  stream transport does, so `--simulate` and `--stdio` work and
  `--agent`/`--connect`/`--listen` are refused with a message that says why;
- **build** — the two-step configure/build with `-DCMAKE_BUILD_TYPE=Release`
  recommended (a campaign is CPU-bound), and what lands in `build/`;
- **test before installing** — `ctest --test-dir build` (16 entries) and the
  standalone `cli_test.sh` invocation with `EGGEMBT`, `EXAMPLES` and
  `REF_AGENT`, from the source tree, ending `35 tests, 0 failure(s)`;
- **use from the build tree** — installation is optional, since the binary has
  no data files to find;
- **install** — `cmake --install build --prefix …`, the two files, `PATH`, and
  the version (`src/Version.h`, following the branch);
- **verify the install** — `version`, `check`, a simulated campaign, and the
  reference-agent coffee campaign;
- **where files are written** — the run log (with its own format version, so
  an incompatible one is refused rather than misread), the `--json`/`--dot`/
  `--dump-pheromone`/`--csv` outputs, and the post-mortem names: the tester
  never writes a dump, the plug-in reports the names it produced, and the
  built-in simulator only reports `dump-N.core`/`dump-N.snapshot` without
  creating them. Nothing goes to `$HOME`; the `EGGEMBT_*` hook variables are
  *set* for a command, never read from the environment;
- **upgrading and removing** — rebuild and reinstall; delete two files to
  remove;
- **troubleshooting** — missing CMake/Ninja, `ctest` finding no tests, a
  `cli_test.sh` run from the wrong directory, refused agent options on
  non-POSIX builds, and an unoptimized default build type.

`README.md`'s build section and its layout block now point at it, and the user
manual's chapter 8 opens by saying it assumes `eggembt` is on `PATH` and
defers the installation itself to `INSTALL.md`.

### The tests

No new test entries: the install path was verified by hand into a scratch
prefix, and the suite is unchanged — **16 CTest entries** (`tst_ants` 22,
`tst_session` 53, `tst_jsonnetloader` 40, `tst_remote` 19) plus
`cli_test.sh` (35 scenarios), all green:

    cmake -S . -B build -G Ninja && cmake --build build && ctest --test-dir build

## 24. Update: 18 November 2026 (DeepSeek V4.1 Flash)

### The lost ack: a Release-only flake

`tst_remote`'s `synchronizedEventsTravelOverTheProtocol` failed 3–5 times in
60 runs of a Release build and never in the unoptimized tree. The failure was
always the same: `acknowledgements() == 1` saw `0`, `holding()` was already
false, and the run itself ended normally (`coverage complete`). Adding a
one-second wait in the test changed nothing, which ruled out "the ack is just
late" and pointed at "the ack was never sent". Instrumenting both ends
confirmed it: the tracker never produced an `ack` message at all, while the
agent's run number, capabilities (`sync`) and the run's notes were all
consistent — so the event was never *held* from the tracker's point of view,
even though the SUT had pushed it as a synchronized one.

The cause is an ordering gap on the tracker side of the wire. The agent's
forwarder numbers a held event and registers which queue sequence its ack must
wake *before* it sends, so that side is ordered:

    // AgentServer::forward
    m.seq = nextEventSeq_++;
    m.syncEvent = e.needsAck;
    if (e.needsAck)
        ackSeqs_[m.seq] = e.seq;
    send(m);

The plug-in receiving it did the opposite:

    // RemotePlugin::onLine -- before the fix
    const bool pushed = queue->push(SutEvent{...}, &qseq, m.syncEvent) == ...;
    std::lock_guard<std::mutex> lock(shared->mutex);
    if (pushed && m.syncEvent && shared->events == queue)
        shared->pendingAcks[qseq] = {m.run, m.seq};

`queue->push()` is what wakes the Session thread, and the Session may pump the
event, reach its ack block (`Session.cpp`, "let it go on") and call
`acknowledgeEvent()` before the pushing thread has written `pendingAcks`. The
lookup then found nothing, the function returned silently, and no ack ever
went on the wire. The SUT stayed held; the run finished through the normal
"coverage complete" suggestion, `stopRun()` released the SUT, and the test
saw a completed run with no ack. A heuristic `sleep` in the test would only
have widened the window, not closed it.

### The fix

`acknowledgeEvent()` now waits on the shared condition variable for the
mapping that is provably coming, and treats the end of the run as the other
way out:

    shared_->changed.wait(lock, [&] {
        return shared_->pendingAcks.count(queueSeq) > 0 || shared_->events == nullptr
               || shared_->shuttingDown || !shared_->fault.empty();
    });

`onLine()` already notifies `changed` right after registering the mapping, so
the ack is sent as soon as the mapping exists; `detachEvents()` now notifies
as well (it used to clear `events` and wait for in-flight pushes without a
wake-up, which would have left the new wait asleep until the process ended),
so a run that ends first still releases the SUT through `stop_run` — the
documented behaviour of a run that ends at a held event (§19), not a special
case. Nothing is timed: the ack is either sent because its event was pushed
and still belongs to a live run, or dropped because the run is over.

The test is back to the direct assertion — the ack must be on the wire when
`runOnce()` returns — so the window is pinned rather than papered over. The
rig delivers lines synchronously, so this is deterministic once the ordering
is right. Verified: **100/100** isolated Release runs of `tst_remote` and
**40/40** in the development tree, then the full suites.

### Warning cleanup

A fresh Release build of the whole tree reported five warnings; all are gone
without changing behaviour:

- `src/io/PnmlLoader.cpp` — the helper `mbtSpecific()` had no callers (every
  reader loops over `el.children` itself and accepts both the `eggembt` and
  legacy `mbt` tool attribute), so it is removed; the compatibility note stays
  where the parsing happens.
- `tests/tst_ants.cpp` — the two step hashes were computed into `hx`/`hy` and
  then recomputed for the cascade; the cascade now pushes the values it has.
- `tests/tst_session.cpp` — `CrashPrediction{CrashClass::Always}` triggered
  `-Wmissing-field-initializers`; the one field is now named.

Both trees build warning-free with `-Wall -Wextra`.

## 25. Update: 18 November 2026 (DeepSeek V4.1 Flash)

### The question

The ant colony and the pheromones have unit tests for their machinery
(deposits, evaporation, back-propagation, determinism, the pair store), but no
test showed that the guidance *buys* anything: nothing measured a campaign
with the colony against the same campaign without it. Egge asked for that
benchmark. This section describes the model, reports the measured numbers and
explains the one finding that decides them: the edge channel alone changes
nothing here, and the `(marking, T-list)` pair layer is what makes the
difference.

### The scenario

A five-step corridor leads to a fork `F`; behind the fork lies the region the
campaign has to cover, a ring of 1000 states with a skip edge (1008 states,
2010 edges in all). The fork has two ways in:

    F --mine-->  B             one step, and the SUT dies handling it
    F --safe1->  C --safe2-> B two steps, safe

Every run starts in the corridor, so every run faces the same fork with the
same pheromone memory. That is the point of the shape: the crash entry leaves
the target board when it is resolved, so only the pheromones can carry the
lesson from one run to the next, and the fork is met afresh by every run, so
the effect is structural rather than a lucky sample. `crashAttempts` is 2 (a
crash entry is exhausted after two attempts, after which a crash is a
catastrophe like any other), the campaign budget is 6 runs of 200 events, and
the two target markings are non-intentional (`idle` in the corridor,
`region-idle` in the region), which keeps the livelock and nontarget-region
analyses from vetoing the moves under test.

The SUT is a synchronous plug-in: `stimulate()` applies the input in the
caller's thread and pushes `Stimulated` (then `Died` for `mine`) at once, with
no own moves and no quiescence report. So the benchmark measures the engine's
own guidance work, not scheduling.

### The numbers

Region 1000, graph seed 7 (the skip edge jumps 9), 6 runs of 200 events, three
campaign seeds (the seeded tie-breaks), wall clock on the development
machine:

     seed 1 no ants          crashes 5 long 1 covered 201 stimuli 230 (453 ms)
     seed 1 ants, no T-list  crashes 5 long 1 covered 201 stimuli 230 (488 ms)
     seed 1 ants, T-list 4   crashes 3 long 3 covered 586 stimuli 618 (1195 ms)
     seed 2 no ants          crashes 5 long 1 covered 201 stimuli 230 (434 ms)
     seed 2 ants, no T-list  crashes 5 long 1 covered 201 stimuli 230 (471 ms)
     seed 2 ants, T-list 4   crashes 3 long 3 covered 585 stimuli 618 (1180 ms)
     seed 3 no ants          crashes 5 long 1 covered 201 stimuli 230 (448 ms)
     seed 3 ants, no T-list  crashes 5 long 1 covered 201 stimuli 230 (480 ms)
     seed 3 ants, T-list 4   crashes 3 long 3 covered 586 stimuli 618 (1203 ms)

("long" counts runs that reached at least half the event budget.) Without the
colony the campaign explores the region once — the first run — and walks into
the crashing shortcut at the start of each of the five following runs: one
long run, five crashes, 201 edges (the region's first-run share plus the
corridor and the fork). With the colony's edge pheromone alone the outcome is
identical on every seed. With both layers the campaign alternates a safe run
and a crash: three long runs, three crashes, 586 edges — about 2.9× the
coverage for the same run budget, at about 2.6× the time per campaign.

### Why the edge channel alone changes nothing

The edge channel saturates. A still-sought crash is *attractive* on purpose
(§16: the campaign must come back and reproduce the crash), and the ants'
target walks keep passing through the region's entry state `B` on their safe
way to the target, so the shared, per-state edge values around the fork sit at
`tauMax = 10` on both sides of the choice. The later catastrophe repel
(`3.0 · (1 + 0.25 · min(stimuli, 8))`, deposited when a crash is no longer
sought) lands on the same saturated values and cannot make the shortcut look
worse than its neighbours; measured: edge-only ants reproduce the no-ant
numbers to the event.

The pair layer carries no ant deposits at all — `depositPairAttract` and
`depositPairRepel` are called only from `Session.cpp`, flat at the run
record's arrival pair, with no back-propagation and no participation by the
walks. The crash's pair is `(B, T-list ending in mine)`: a walk that reaches
`B` safely arrives through `safe1, safe2` and lands on a different pair. So
the pair that names *this way into B* keeps its catastrophe repel while the
walks flood the neighbourhood, and the suggester's pair term steers the next
run onto the safe way. This is the decisive finding: it is not that "ants
help", it is that one shared value per state cannot carry "this way in is
fatal" while the target walks keep saying "this state is on the way"; the
second memory, keyed by how the state was reached, can.

### The test

`tests/tst_pheromone.cpp`, one test (`thePheromonesKeepTheCampaignOffACrashingShortcut`),
runs the three configurations on seeds 1–3, prints the table above (with
times), and asserts per seed rather than on an average:

    plain: longRuns == 1, crashes == 5
    edge:  covered <= plain, crashes >= plain
    pair:  longRuns >= plain + 2, crashes <= plain - 2,
           covered >= 2 * plain, covered > 2 * edge, stimuli >= 2 * plain

The model is deterministic (the seeds vary only seeded tie-breaks and the
region's skip edge), so the assertions are exact, and the graph seed 8 was
checked by hand during development: same shape, 201 / 201 / 586 edges.

Cost: about 6.5 s, the slowest unit suite (the guided campaigns are ~1.2 s
each). That is the price of 1000 states; the threshold is the point, not the
size — a bigger graph measures the same thing for minutes and weakens it,
because the repel evaporates at 2 % per suggestion (a memory of roughly 200
suggestions). A side experiment, not part of the suite: region 10000, 4 runs
of 1000 events — no ants 1001 edges / 3 crashes, edge-only identical, pair
1994 edges / 2 crashes, the guided campaign ~48 s. The 1000-state, 200-event
shape keeps the fork's lesson inside the memory's reach and the suite fast.

`tst_pheromone` is CTest entry 17 (it links only `mbt_engine`; the synchronous
SUT is local to the test). `README.md`'s suite summary and `INSTALL.md`'s test
count now say 17 entries / 16 unit suites, and `INSTALL.md` warns that this is
the suite's slow one. Verified:

    ctest --test-dir build        # 17/17, ~48 s
    sh cli_test.sh                # 35 tests, 0 failure(s)

## 26. Update: 18 November 2026 (DeepSeek V4.1 Flash)

### The requirement

Egge asked for reserved lifecycle transition labels — `start`, `restart`,
`stop`, `pause` — for SUTs that cannot be restarted from the command line. The
case is an SUT whose process or application is brought up by hand or by its own
controls, so the plug-in's `start_run` can attach but cannot start or restart
it: the model itself has to press the SUT's start/restart/stop/pause control.
The design question was what the engine does with such a transition; Egge chose
the recommended option, "plus a new label called `resume` (to be used after
`pause`)". This section is that design.

### The words

The reserved set is `start`, `restart`, `stop`, `pause`, `resume` — exactly,
case-sensitively, and only on a *controllable* transition. The JSON loader
recognizes the label (`Transition::lifecycle`) and warns when it sees one,
because the word now carries engine meaning; on an observable or internal
transition the same word stays an ordinary label (a SUT may legitimately report
"start"), and a warning says so. Marking names are untouched: the examples
already have an initial marking named `start` (`drink-machine`, `elevator-door`,
`heartbeat-livelock`) and it stays a name. `NetBuilder` derives the action from
the label for hand-built models, like the loader does.

The tester still *sends* the label as a stimulus: the SUT's own control is what
restarts it, which is the whole point. Everything below is the engine's
addition; the wire protocol is unchanged (`docs/PLUGIN_PROTOCOL.md` says what a
plug-in should do with the labels, and that a plug-in that cannot operate the
control reports a fault like for any other input).

### The gate

The engine keeps one piece of state beside the belief: the lifecycle gate.

| gate | offered | silence |
|------|---------|---------|
| **Running** | ordinary inputs; lifecycle transitions that have post arcs (ordinary model steps) | a fault after `--idle-timeout`, as before |
| **Paused** | `resume`, `stop`, `restart` only | expected: no narrowing, no deadlock verdict, no idle abort |
| **Down** | `start`, `restart` only | expected, same |

The gate is not a coverage state and does not enter the goal search: while it
is not Running the suggester returns the way back directly (`resume` before
`stop`/`restart`, `start` before `restart`), and with none in the model the run
is `stuck:` and says why. `stop` and `pause` set `Down`/`Paused`; `start`,
`restart` and `resume` set `Running`; a `Quiescent` event while not Running is
accepted quietly (`BeliefTracker::onEvent`) instead of being narrowed into the
belief or read as a deadlock, and the Session's idle timeout is disabled (it is
"no event although one was expected" only while the SUT runs).

### The landing

Whether the model's marking moves is decided by the transition's post arcs:

- **with post arcs** — it is an ordinary model step. Pause can go
  `running -> paused`, stop `running -> down`, resume `paused -> running`, and
  the suggester can route a goal through them. The gate applies on top.
- **without post arcs** — it is *engine-landed*. The token game does not fire
  it: `ReachabilityGraph::expand` counts it as enabled (a state whose only way
  on is a restart is not a dead end) but creates no edge, so it adds no
  phantom self-loop at every state and no coverage goal. The engine supplies
  the position:
  - `start`, `restart` — the run's initial marking (the SUT is back at its
    beginning). With a pre-arc but no post arc the pre-arc is a pure guard.
  - `resume` — the belief the `pause` suspended. Only a definite pre-pause
    belief is restored; otherwise the gate simply reopens.
  - `stop`, `pause` — no landing; the gate is the whole effect. (An arc-less
    `stop`/`pause` is therefore never offered while Running: with no arcs there
    is no way to say *when*; give it post arcs to make it a model step.)

A model that has an arc-less `start` or `restart` begins **every run with the
gate Down**: the campaign presses the SUT's own control before it tests
anything. That is the "cannot be restarted from the command line" contract —
the engine cannot restart such a SUT itself, so the model's restart does it,
and then the run continues from the initial marking with the coverage, the
pheromones and the run record intact.

The landing is a gap in the path (no RG edge leads to it). `landAt()` credits
the path so far, credits the lifecycle transition on its own
(`CoverageDb::creditTransition`: a hit, a `transitions` entry, no edge, no
backtrace), and continues the same run from the landing with
`creditDefinite(state, kNoEdge)` — the db's documented "definitely visited,
previous definite state is not the predecessor". The lifecycle transition is
therefore covered, but it has no backtrace line. `SimulatedSut` mirrors the
landing: on an engine-landed start/restart it resets its own marking to the
run's initial one, so the simulation cannot drift away from the model.

### The tests

`tests/tst_lifecycle.cpp`, six tests, all fast:

- the exact words are recognized (and `Start`/`started` are not);
- an arc-less start begins Down, is the only candidate, lands at the initial
  marking, is credited once, and afterwards `start` is no longer offered while
  `go` is;
- pause through an ordinary edge moves the model to `paused`, offers only
  `resume`, tolerates a `Quiescent` without narrowing, and an arc-less resume
  lands back at the pre-pause marking;
- stop (arc-less) closes the gate to `start` only, quiescence is quiet, and
  start reopens it and lands at the initial marking;
- a pause/resume/go run is persisted and replayed into a fresh graph and a
  fresh db: the replay succeeds and reproduces the coverage exactly, the
  engine-landed `resume`'s credit included; the same run as a *path* record
  (transition ids, no events) is refused, because an engine-landed step has no
  RG edge to replay;
- a whole campaign against `SimulatedSut`: the first stimulus is the model's
  `start`, then `go`, the run completes at the intentional target, the report
  notes the start, and both transitions are covered.

`tst_jsonnetloader` gained `reservedLifecycleLabelsAreParsed`: the controllable
`restart` becomes a lifecycle input (and is not warned about being arc-less),
the observable `start` stays ordinary and is warned about the reserved word.
No `cli_test.sh` scenario was added: the CLI path is the same loader plus
Session, and the campaign-level test drives the same `SimulatedSut` the CLI
does.

The suite is now **18 CTest entries** — 17 unit suites (`tst_lifecycle` is new;
`tst_ants` 22, `tst_session` 53, `tst_jsonnetloader` 41, `tst_remote` 19) plus
`cli_test.sh` (35 scenarios) — all green:

    ctest --test-dir build        # 18/18, ~38 s
    sh cli_test.sh                # 35 tests, 0 failure(s)

`README.md` and `INSTALL.md` say 18 entries / 17 unit suites; the user manual
has the new annotation in §2.3 and two glossary entries, and
`docs/PLUGIN_PROTOCOL.md` tells a plug-in what the five labels mean on the
wire.

### Known limits

- A run that ends immediately after a landing has no recorded step for it, so
  the catastrophe pair (§16) lands at the last *recorded* arrival — the
  documented single-state approximation; the live deposit and the restore's
  rebuild read the same record, so they still agree.
- The gate is engine state, not a recorded field: the run log stores the
  run's events and the JSON report has the notes, so neither *names* the gate.
  The events are enough to derive it, though, and that is exactly what a
  replay does: `replay()` feeds them through a fresh tracker to rebuild the
  coverage, so the same replay re-derives every gate change and every landing
  (the parity test above pins the coverage side of this). What does not
  survive is the *path* form of a record (transition ids, no events): an
  engine-landed step has no RG edge, so `replay()` refuses such a run with
  "not enabled here" instead of inventing a position. Live runs always record
  events (`toPersisted` prefers them), so this only affects hand-written or
  path-only logs.

## 27. Update: 19 November 2026 (DeepSeek V4.1 Flash)

### The requirements

This is the v0.0.2 batch. Egge asked for five things, verbatim:

> Also write a converted JSON specification into standard Petri net format. Can our extra information be included, too? Even as comments?

> Testing strategy as command line options, and possibly parts of the JSON. declare the budget available in wall-clock time. Declare preferred goals, such as "targets and milestones matter more than coverage" or "coverage is as important as targets", and the same about errors.

> Prepare a test to check if evaporation may ruin progress. At what stage does this happen? Would it only make sense to have some evaporation only between runs?

> We need to explore further the limits of our approach, e.g. in which cases pheromones won't work (and document it).

> Don't you think T-list is a bad name? Would T-suffix be better? Change it everywhere.

The benchmark size was settled earlier: "1000 states is okay. Too long tests are not that informative." Everything below is marked `DeepSeek V4.1 Flash` in the source; `src/Version.h` is now `v0.0.2`.

### PNML export

`src/io/PnmlWriter.{h,cpp}` is the counterpiece of `PnmlLoader`. `eggembt
export MODEL [--output FILE] [--strict]` loads the model through the same
validating path as every other command and writes a standard PNML document
(ISO/IEC 15909-2). Without `--output` the document is the only thing on
standard output, so it can be redirected; loader warnings stay on standard
error. With `--output`, a one-line summary names the file and its place and
transition counts.

**What standard PNML carries.** Places and transitions with their names,
normal arcs, inhibitor arcs (`<type value="inhibitor"/>`), their weights
(`<inscription>`), and **one** initial marking. PNML has no notion of "one of
several initial markings", so the model's *first* initial marking is the
standard one; the file's header comment says so explicitly.

**What eggembt adds in the loader's own dialect.** `PnmlLoader` reads a
transition's kind, label and milestone from `<toolspecific tool="eggembt"
kind="..." label="..." rank="..."/>`; the writer emits exactly that, so those
three survive an export/import round trip (kind, wire label, milestone rank;
`traced` is emitted too and read back). An unsafe XML id (a place called `1
bad place`) is replaced by `pN`/`tN`; the original stays in `<name>` and in
the annotations, but the imported net necessarily uses the generated id.

**Everything PNML cannot carry** — the other initial markings, target and
error markings with their match mode, policies, hit budgets and crash
settings, place bounds, transition tags (error, unpredictable, sync) and
the testing strategy — is
written twice:

- as XML comments beside the elements, for a human reading the file:
  `<!-- transition "press_coffee": controllable, label "button.coffee",
  traced -->`, `<!-- place "busy": bound 3 -->`, `<!-- target "idle"
  (exact): idle=1 -->`;
- as one machine-readable block at the end of the page:
  `<toolspecific tool="eggembt" version="v0.0.2"><text>{...}</text></toolspecific>`,
  whose JSON holds the same information in a structured form.

The block is deliberately a *tool-specific extension*: `PnmlLoader` ignores
it, and a PNML import therefore loses every annotation. The JSON model stays
the complete specification; the export's header comment states the contract.
The round-trip test proves both halves: the standard net re-imports with the
same places, transitions, weights, inhibitor arcs and kinds, and the
annotation block parses as the JSON that names the strategy, all initial,
target and error markings, the bounds and the transition tags.

One bug found while wiring it: the arc lambda indexed the place table with a
transition index (and vice versa), so every arc after the first was wrong.
The fixed writer takes the arc's place and transition separately and only
uses `intoPlace` to choose the attribute direction; the export test now
pins `source="idle" target="insert_coin"` for the drink machine.

### The testing strategy

The model can declare its preference at the root, beside `"places"`:

```json
"strategy": {"goals": "targets", "errors": "seek"}
```

Both keys are optional; missing means `balanced`. `JsonNetLoader` validates
the words and reports unknown keys as warnings, like elsewhere. The
`Session` resolves the effective strategy in this order: the command line
(`--goal-priority`, `--error-priority`), then the model, then Balanced. The
resolved values stay in `SessionConfig::goalPriority`/`errorPriority` (as
optionals with a value), so the reports can name them.

The profiles are expressed in the suggester's own currency (steps; lower
wins) and in the ants' deposits:

| profile | what it changes |
|---------|-----------------|
| goals `balanced` | the historical weights: target 0, new transition 0, edge 2, frontier 4 extra steps |
| goals `targets` | new transition 2, edge 4, frontier 8; `depositTarget` ×1.5, `depositMilestone` ×1.5 |
| goals `coverage` | target 4, edge 0, frontier 1 |
| errors `balanced` | `riskWeight` 2, `hazardWeight` 20 |
| errors `seek` | `riskWeight` 1, `hazardWeight` 10 |
| errors `avoid` | `riskWeight` 5, `hazardWeight` 40 |

The two halves are independent, and the command line overrides one at a
time. `check` prints the model's values, the campaign's `Guidance` block
prints the effective ones, and `--json` carries `"strategy": {"goals": ...,
"errors": ...}`. A test in `tst_suggest` proves the choice really flips: a
still-sought error two steps away wins under `targets` and loses under
`balanced` and `coverage`; `tst_session` pins every weight of every profile
and the override order.

### The wall-clock budget

`SessionConfig::timeBudget` is a `std::chrono::milliseconds`, default 0 (no
limit). `--budget DURATION` accepts a bare number (seconds), or `ms`, `s`,
`m`, `h`; the value must be positive and at most 30 days. The deadline spans
the **whole campaign**: `runCampaign` sets it once, checks it before every
run, and `runOnce` checks it at every turn of its loop. A run that meets the
deadline ends as `Completed` with the detail `campaign time budget reached`
and `budgetReached = true`; the campaign's `stopReason` is `time budget
reached` and the loop stops. Exit codes are untouched — a budget is
planning, not a fault — and `require-complete` still decides between 0 and 4.
A direct `runOnce` with a budget and no campaign gets its own deadline, and
clears it on return; `runCampaign` clears the campaign's deadline when it
returns, so a later campaign on the same session is unbudgeted again. The
campaign JSON carries `time_budget_ms` and per-run `"budget_reached"`.

The unit test runs a campaign with 1 ms and 100 runs: it stops with `time
budget reached`, at most one run exists, that run is `Completed` and
`budgetReached`, the wall time stays under 5 s, and a second campaign on a
fresh session without a budget does not inherit the deadline. The CLI test
uses 1 ms for the stop and 5 s for the "changes nothing" case, and rejects
`0`, `banana` and `2d`.

### Evaporation: the measurement and the boundary

Egge's question was where evaporation ruins progress, and whether it should
happen only between runs. The answer is in the measurement.

`AntColony::iterate(starts, evaporate = true)` now walks the ants and then
calls the new `AntColony::age()` unless the caller asked it not to.
`age()` is the old evaporation block, unchanged: attract loses 10 %, repel
2 %, saturated edges lose their attract, and the (marking, T-suffix) pair
store ages at the same rates and is pruned below 1e-4. `--evaporate-between-runs`
sets `SessionConfig::evaporateBetweenRuns`; the session then passes
`evaporate=false` at every suggestion and calls `ants_.age()` once after the
run — after the final settle, so every deposit of the run has landed.

**At what stage does it hurt?** Inside a *long run*. The repel half-life is
`ln(0.5)/ln(0.98) ≈ 34` suggestions; a run of 200 suggestions keeps
`0.98^200 ≈ 1.8 %` of the lesson its beginning laid. Between short runs it
does not hurt: the lesson is only a few suggestions old when the next run
starts. Boundary aging removes the intra-run loss but has its own cost: a
very long run ages nothing until it ends, so a wrong lesson can steer the
whole run, and a lesson from the previous run survives at 98 % even if the
SUT changed. There is no adaptive rate; this is why the default stays the
historical per-suggestion aging.

The benchmark uses the existing 1000-state diamond (1008 states, 2010
edges; graph seed 7), six runs of 200 events, the pair layer at length 4:

    per-suggestion   crashes 3  long runs 3  covered 586  stimuli 618
    between runs     crashes 2  long runs 4  covered 777  stimuli 812

The same contrast holds for seeds 1–3 at 200 events (585–586 vs 777 covered)
and at 400 events (1185 vs 1568). `tst_pheromone`'s new
`evaporationBetweenRunsKeepsProgress` asserts the structural relations at
200 events for seeds 1 and 2: same number of runs, fewer crashes, more long
runs, at least 100 more covered edges, and more stimuli — the campaign
spends its inputs testing instead of crashing. `tst_ants`'s
`agingCanWaitForTheRunBoundary` pins the mechanics: 200 walking iterations
with `evaporate=false` leave the edge and pair deposits exactly unchanged,
one `age()` leaves 98 %, and 200 per-suggestion iterations leave 1.8 %.

### The limits of the approach

The user manual's new chapter 12 collects what was measured or reasoned
through; the doku summary:

- **Saturation and the sought target.** `tauMax` is 10; a catastrophe
  deposits 3.0 growing to 9.0 with the way in, a target 2.0 per ant visit.
  A still-sought crash is kept attractive by TargetBoard while it is being
  reproduced, on the same edges as the catastrophe's repel. On the
  benchmark, the ants with the edge channel alone are *exactly* as good as
  no ants (`crashes 5, long 1, covered 201`, all three seeds); only the
  pair layer, which distinguishes the way in, improves it. Pheromones
  guided by markings alone do not work when the safe and the bad route
  share their recent history.
- **Exact-match sparsity.** The pair key is the marking plus the complete
  suffix list; there is no similarity or generalisation. Short lists merge
  routes and spill a crash lesson onto safe ones, long lists fragment the
  arrivals and never meet the same route twice; the store can grow with
  the distinct (marking, suffix) combinations until pruning. A mistake
  never repeated on the same recent history teaches nothing.
- **Evaporation versus long runs** (above), including the inverse risk of
  boundary aging.
- **Indistinguishable target and catastrophe.** If the crash and the safe
  continuation share their recent history, no suffix separates them; with
  no prefix at all there is no pair. Model design (an earlier observable,
  a milestone, a sync event) is the answer, not more pheromone.
- **Truncated graphs.** `--max-states`, the suggester's 500-state and the
  ants' 200-state expansion budgets bound the known graph. Pheromone,
  distances and targets live inside it; goals beyond the truncation are
  invisible and the suggester may report `Stuck`. The frontier deposit
  (1.0, ending the ant's walk) is the only signal toward the unknown.
- **Human and timing unpredictability.** `"unpredictable": true` keeps
  catastrophe deposits flat (the measured wall time was a human's), and a
  human action not pinned by an observable can invalidate the suffix the
  pair layer predicted. Run-time livelock and idle timeouts are wall-clock
  judgements and can condemn a slow but honest SUT.
- **The model must be right, and strategy is a trade.** A wrong model is
  learned confidently; `targets` can starve fresh coverage, `coverage` can
  postpone a sought error, `seek` accepts crashes and dumps, `avoid` can
  keep the campaign from the error it was asked to reproduce, and a budget
  can truncate just before the target.

### The T-suffix rename

Egge: "Don't you think T-list is a bad name? Would T-suffix be better?
Change it everywhere." Done in every live place: `src/engine/TSuffix.h`
(renamed from `TList.h`), `TraceCascade`'s constants and accessors
(`kMaxTSuffix`, `tsuffixLength()`, `tsuffix()`), the `"tsuffix"` JSON key,
the `--tsuffix` switch, the pheromone dump, `report --tsuffix`, the tests,
the user manual and `docs/`. The two persistence touchpoints stay
compatible: run logs carry the cascade elements, not the old key name, and
an old dump is read by element, not by field name; `--tlist` is gone (the
tool has never promised old spellings).

Historical sections keep the word where it was written: `doku.md` §§16,
21 and 25 quote Egge's original text and the decisions of their time, and
`README.md`'s earlier entries do the same. The user manual's §7.2 also
keeps Egge's quote verbatim, with a note that the live name is T-suffix.
This section is the record of the rename; no behaviour changed.

### The tests

The suite is now **18 CTest entries — 17 unit suites, 288 unit tests —
plus `cli_test.sh` (39 scenarios)**, all green:

    cmake --build build
    ctest --test-dir build          # 18/18, ~52 s
    sh cli_test.sh                  # 39 tests, 0 failure(s)

New and changed unit tests: `tst_pnml` 24 (export round trip, unsafe ids,
shipped-example round trip; it was 21), `tst_jsonnetloader` 43 (strategy
parsed and validated), `tst_session` 55 (strategy profiles and overrides,
the wall-clock budget), `tst_ants` 23 (boundary aging), `tst_pheromone` 2
(the evaporation contrast), `tst_suggest` 18 (the goal-priority choice
flip). The CLI grew four scenarios — `export`, `strategy`, `budget`,
`evaporation-between-runs` — and moved `version` to v0.0.2. There is still
no new CTest entry: the export and the strategy/budget are tested inside
the suites that own their layers, and `cli_test.sh` covers the command
surface.

The interpretation of the evaporation and limits results is in the user
manual (§7.4, §8.5, §8.6, §12); this section records how they were
produced and what was pinned.

## 28. Update: 19 November 2026 (DeepSeek V4.1 Flash)

### The question, and what was already there

Egge asked whether a marking should carry two kinds of pheromone, good and
bad, with good overriding bad until something avoidable happens, and whether
pheromones attach to markings or to the arcs between them. The answer in the
design discussion was that learned pheromone attaches to arcs — the edge
channels, back-propagated — and that the marking-aware store is the
`(marking, T-suffix)` pair, not a bare marking. The one place where "good
overrides bad until something avoidable happens" is the right rule is the
target phase: a target is a goal while it is `Seeking`, and its states become
`Forbidden` once it is `Satisfied`. That phase logic already existed in
`TargetBoard`, and the suggester already vetoed moves into `Forbidden`
states. Egge chose to make that veto optional rather than add marking-level
pheromone channels.

### The option

`--satisfied-target-policy P` (config:
`SuggesterConfig::satisfiedTargets`, type `SatisfiedTargetPolicy` in
`engine/Suggester.h`) has three values:

| value | goal seeding and plans | hazard |
|-------|------------------------|--------|
| `veto` (default) | satisfied targets are skipped; plans never pass through them; a candidate whose every effect enters one is vetoed | counted |
| `penalise` | satisfied targets are ordinary waypoints; a plan may enter and pass through them | counted |
| `ignore` | as `penalise` | not counted |

The phase transition itself, `TargetBoard::refresh()`, is untouched: the
states are still `Seeking` or `Forbidden`, the board still recomputes them
from the coverage database, and the ant colony still treats a `Forbidden`
arrival as a catastrophe. Only the suggester's reaction changes. The switch
is a campaign option, not a model property, and it is not exported to PNML.

`penalise` keeps the existing hazard term: `forbiddenTargets / edges` times
`hazardWeight` (20 at `balanced`, 10 at `seek`, 40 at `avoid`). That is
finite by design — a goal close enough behind a satisfied target can still
win — and is what separates it from `ignore`. The default in the config, the
help text and every report is `veto`, so a campaign that does not pass the
option behaves exactly as before.

The implementation points are small and local to `Suggester::suggest()`:
the goal-seeding loop no longer skips a `Forbidden` state's own frontier and
uncovered outgoing edges when the veto is off; the backward Dijkstra may
relax a `Forbidden` predecessor; the candidate evaluation counts the hazard
unless the policy is `ignore`; and only `veto` pushes a label into
`Suggestion::vetoed` and refuses the all-forbidden candidate. The console
`Guidance` block prints `satisfied targets: <policy>` beside the target
policies, and `--json` always carries `"satisfied_target_policy"`.

### What does not change

The price of entering a satisfied target is still paid in whole runs. A run
that is certainly in a satisfied error marking ends as `error_reached`; a
deadlock or livelock ends with its own outcome; an intentional target marking
still ends the campaign successfully. The option says whether the suggester
may choose the move, not what the engine does after it. This is the reason
the default stays `veto`: on a model where the satisfied target is a
shortcut rather than the only corridor, `penalise` and `ignore` lose runs.

### The tests

`tests/tst_suggest.cpp` gained two tests:

- `satisfiedTargetPolicyPlansThroughTheTarget` reuses the
  `plansNeverPassThroughForbiddenStates` model (the only uncovered edge lies
  behind an avoided error) and checks that `Penalise` and `Ignore` both
  suggest the input that starts the way through, with an empty `vetoed`
  list. The default still reports `Stuck`.
- `satisfiedTargetPolicyHazard` enters the satisfied target directly:
  `Veto` refuses the only candidate (`vetoed == {"direct"}`), `Penalise`
  suggests it with `hazard == 1.0`, and `Ignore` suggests it with
  `hazard == 0.0`.

`cli_test.sh` gained the `satisfied-target-policy` scenario: the default
console line, the `penalise` line, the `ignore` value in the JSON, and the
usage error for an unknown word. The suite is now **18 CTest entries — 17
unit suites, 290 unit tests — plus `cli_test.sh` (40 scenarios)**, all green:

    cmake --build build
    ctest --test-dir build          # 18/18, ~52 s
    sh cli_test.sh                  # 40 tests, 0 failure(s)

`tst_suggest` is 20 tests; the other suite counts are unchanged. The user
manual documents the option in §6.2, §8.3, §8.5, §10.1, §10.2, §11 and
§12.8; `README.md` and `INSTALL.md` carry the updated counts and the new
scenario.

## 29. Update: 19 November 2026 (DeepSeek V4.1 Flash)

### The version

Egge committed the batch as `c1e389c` on branch `v0.0.3` and named the new
version v0.0.3. The satisfied-target phase policy of §28 is that version.
`src/Version.h` (and therefore `eggembt version` and the usage header), the
`version` scenario in `cli_test.sh`, the `INSTALL.md` sample and the
`README.md` changelog now say v0.0.3; the v0.0.2 changelog entry keeps its own
feature list and its historical test counts. No behaviour changed.

## 30. Update: 19 November 2026 (DeepSeek V4.1 Flash)

### The request

Egge: "It is possible that there are transitions, which fire with a very low
probability. It should be possible to mark them as such, and it would be a
good idea to have an option to hunt them down even if this meant that the
rest of the RG exceeds permissible coverage."

Two things are asked for, and they are separate on purpose. Marking is a
property of the model: this move is rare. Hunting is a decision about one
campaign: spend it on that move. A model may carry the markers and a campaign
may ignore them; adding a marker then changes no behaviour at all.

### The model key

A transition carries `"rare"` in one of three forms:

```json
{"id": "glitch", "kind": "observable", "label": "glitch", "rare": true}
{"id": "coin", "kind": "controllable", "label": "coin",
 "rare": {"p": 0.001, "attempts": 100, "wait-for": 60000}}
{"id": "noise", "kind": "observable", "label": "noise", "rare": false}
```

- `true` takes the documented defaults: `p` 0.001, `attempts` 100,
  `wait-for` 0 (no dwell).
- An object may set any subset of `p`, `attempts` and `wait-for`; the rest
  keep the defaults. `"rare": false` is the same as leaving the key out.
- `p` must lie strictly between 0 and 1, `attempts` must be an integer of at
  least 1, `wait-for` an integer of at least 0 milliseconds. Unknown keys
  inside the object are warned about like every other object in the loader.
- The transition must be **visible** to the tester: an observable, or a
  traced internal transition with a label. An untraced internal step is
  rejected at load time (`$.transitions[i].rare`), for the same reason the
  error and milestone tags are: the tester would never see the step, so it
  could never tell whether the hunt succeeded. A controllable transition is
  visible by definition.
- `p` is **descriptive only**. The engine cannot verify the SUT's real odds,
  so it is reported in `check`, in the console and in the JSON but never
  used for scheduling. The hunt is driven by the attempt budget, not by a
  probability calculation.

`Net::Transition` carries an `std::optional<RareSpec>`; `NetBuilder::rare()`
sets it for the tests and the simulator. The PNML export writes the contract
into the transition comment (`rare p ..., attempts ..., wait-for ... ms`)
and into the annotation block (`"rare": {"p", "attempts", "wait-for"}`), so
an exported model keeps it for a reader even though a PNML import does not.

### The hunt: `--hunt-rare`

The campaign switch is off by default. With it on, every unseen rare
transition whose attempt budget is not spent is a goal of the new, highest
`GoalTier::Rare`:

- A rare goal outranks targets, fresh transitions, fresh edges and the
  frontier. In the backward Dijkstra and in the candidate evaluation a rare
  goal also wins an **equal-cost tie** against every other tier; without
  that tie-break a fresh uncovered edge on the last step would keep its own
  tier and the hunt would lose the choice it was supposed to make. The
  historical tiers keep their mutual order.
- The **enabling state** is the goal, not the edge. For a move of the SUT
  the tester cannot take the edge; being in the state where the move is
  enabled is what gives it a chance. For a controllable rare transition the
  ordinary candidate path applies — the input is chosen and sent — but only
  after the dwell described below.
- "Seen" means definite transition coverage (`transitionHits > 0`), the same
  rule the rest of the tool uses. An ambiguous "may have happened" does not
  end the hunt.

### The dwell, and the attempt budget

`wait-for` is a **dwell at the enabling state**, not a fixed delay before
some later input. When the suggester says `Dwell` (a rare move of the SUT is
enabled in the belief) or when it chooses a controllable rare input with a
non-zero `wait-for`, the session:

1. notes one rare attempt in `CoverageDb`, even if the same run has already
   dwelt on the same transition;
2. suspends the idle timeout for the duration and tells the belief tracker
   that silence is expected, so the SUT's `Quiescent` report is not treated
   as progress and the deliberate pause is not treated as a hung SUT;
3. waits until the deadline; any real event — `Observed` or `Died` — ends the
   dwell early because the state moved on, and the script is re-planned. A
   withheld controllable input is dropped in that case: it no longer belongs
   to the state it was planned for;
4. at the deadline, sends the withheld controllable input if there is one,
   or simply asks for the next suggestion.

A `Quiescent` report is not an event and is ignored by the dwell logic.
Stopping the campaign and the wall-clock budget are still checked at every
loop turn, so they cut a dwell short like any other wait.

Every dwell is one attempt, even several dwells inside one run. A
controllable rare input sent **without** a dwell (`wait-for` 0) counts its
attempt when it is sent. The attempt counts are campaign-scoped state in
`CoverageDb`; they are not written to the run log, so a campaign continued
from a log starts its attempt budget fresh while `transitionHits` is rebuilt
from the recorded runs. A transition already seen there is therefore not a
goal again.

With `wait-for: 0` a rare move of the SUT produces `Wait`, not `Dwell`: the
campaign still stays put and listens instead of moving away, but there is no
timed silence to suspend the idle timeout for and no dwell to charge an
attempt. That form is bounded by the idle timeout and the run limits, not by
the attempt budget.

### Completeness and the hard limits

Rare transitions outrank coverage, so an otherwise complete campaign does
not declare itself complete while `rareHuntPending()` is true — a rare
transition is still unseen and still has attempts left. `--max-runs`,
`--max-events`, `--max-states` and `--budget` remain hard limits; a campaign
cut short by one of them says so:

    run limit reached; rare transitions still unseen
    time budget reached; rare transitions still unseen

Once the attempt budget is spent and the transition is still unseen, it is
no longer pending: the hunt has given up as the model allowed, and the
campaign can end normally with `coverage complete`. `--require-complete`
judges the campaign as incomplete while a rare transition is still pending,
which is the intended reading of the switch.

### Reporting

`check` names the markers and their contracts:

    rare transitions: 1 (rare_go: p 0.001, 2 attempts, wait 30 ms)

The console `Guidance` block adds one line when the model declares any:

    rare: 1 transition(s), 1 seen, 1 attempt(s) used; hunting (--hunt-rare)
    rare: 1 transition(s), 1 seen, 0 attempt(s) used; not hunted (add --hunt-rare)

The campaign JSON always carries both keys, whether or not the model declares
a rare transition and whether or not the hunt is on: `hunt_rare` (boolean)
and `rare_transitions` (array, possibly empty), each entry
`{transition, label?, p, attempts, wait_for_ms, seen, attempts_used}`.

### The tests

New and changed tests for this batch:

- `tst_jsonnetloader` (45, +2): `rareKeyFormsAreParsed` pins `true`, an
  object, `false` and the defaults; `rareKeyIsValidatedAndNeedsVisibility`
  pins the visibility rule and every range error.
- `tst_suggest` (21, +1): `rareHuntGoalsAndBudgets` pins the priority flip
  against a nearer fresh edge, the `Dwell` and `Wait` forms, the attempt
  budget ending the hunt, and the controllable input's `dwell` delay.
- `tst_session` (58, +3): `aRareDwellSuspendsTheIdleTimeout` (three 120 ms
  dwells under a 50 ms idle timeout, then the ordinary aborted run),
  `aControllableRareInputIsSentAfterItsDwell` (the send is delayed, the
  attempt is counted, the marker is inert without the switch, and
  `wait-for` 0 still counts one attempt), and
  `aRareHuntKeepsTheCampaignAlivePastCoverage` (the unseen rare transition
  defers completeness and the run limit is the hard stop).
- `tst_pnml` (24): the export test now also checks the rare comment and
  annotation.
- `cli_test.sh` (41): the `rare` scenario runs a marker end to end with and
  without `--hunt-rare`, checking the console lines, `hunt_rare`,
  `rare_transitions`, `seen` and `attempts_used`.

The suite stands at 18 CTest entries, 297 unit tests and 41 CLI scenarios.

### The limits of the hunt

- **The markers are a promise, not a measurement.** `p` does not steer
  anything; a model that marks a common move as rare spends attempts on it
  at the cost of coverage. Mark only what is worth that price.
- **An attempt is a dwell, not a trigger.** The budget bounds how often the
  campaign waits, not how often the SUT fires. A hundred dwells of 60 s are
  a hundred minutes of deliberate silence, and every one of them is a
  suggestion not spent on fresh coverage.
- **An unreachable rare transition keeps the campaign alive.** If its
  enabling place never holds a token in the explored graph, no dwell is
  possible and no attempt can be spent, but it stays pending — the campaign
  runs to a hard limit. The stop reason names the rare hunt, so the cause is
  visible rather than silent.
- **The idle timeout cannot watch during a dwell.** A SUT that hangs inside
  a dwell is noticed only when the dwell ends; the budget and a stop request
  still apply. This is the price of asking the SUT to be left alone.
- **Attempt budgets do not survive a log.** A continued campaign starts the
  budget fresh (the hits do survive), so a rare transition can be hunted
  again after every restart of the tool.
- **The hunt is not a probability oracle.** A rare move that the SUT makes
  only under conditions the model does not describe cannot be hunted by
  waiting at a state the model believes in; that remains a modelling
  problem, exactly like the indistinguishable-target limit of §27.

## 31. Update: 19 November 2026 (DeepSeek V4.1 Flash)

### The question

§27 measured the two endpoints — 2 % per suggestion versus 2 % at the run
boundary — and found a real difference. It did not answer whether the
default sits on a plateau or near a cliff, nor whether the outcome follows
the nominal retention `(1 - r)^n`. Egge asked for the sweep, and the answer
turned out to be a plateau wide enough to pin.

### The measurement

The benchmark is the existing 1000-region-state diamond of §27: 1008 states,
2010 edges, graph seed 7, six runs of 200 events, the (marking, T-suffix)
pair layer at length 4. The swept parameter is the per-suggestion repel
evaporation (the attract stays at 10 % unless stated); seeds 1 and 2 are
both measured. The decision variable is the one that matters: how many of
the six runs crash on the shortcut, how many stay productive, and how many
edges the campaign covered.

    per suggestion      crashes  long runs  covered (seed 1 / seed 2)
      rate 0.005          3         3        586 / 586
      rate 0.010          3         3        586 / 586
      rate 0.020          3         3        586 / 585
      rate 0.050          3         3        586 / 586
      rate 0.100          3         3        586 / 586
    between runs
      rate 0.020          2         4        777 / 777
      rate 0.100          2         4        777 / 777
    same loss per run
      (0.04, 100 events)  3         3        286 / 286
      (0.02, 200 events)  3         3        586 / 585
    attract side
      attract 0.50        3         3        586 / 586

The nominal retention over a 200-event run falls from 37 % at 0.005 to
0.02^200 ≈ 0 at 0.10 — the parameter does change the arithmetic — and yet
the outcome does not move. The between-runs option remains visibly better
(2 crashes, 4 productive runs, 777 edges), and the same rate × run length
gives the same guidance profile: halving the run and doubling the rate
changes only how much coverage a shorter run can buy (286 versus 586).

### Why the plateau is flat

The fork is reached about **five suggestions after a run starts**, and the
catastrophe lesson is deposited at the end of the previous run. So only
that short interval has to be survived, not the whole 200-suggestion run:
`0.98^5 ≈ 90 %` of the lesson is still there at the decision, and even
`0.90^5 ≈ 59 %` at the top of the sweep is enough. Two independent
protections carry the rest:

- the (marking, T-suffix) **pair repel** keeps the lesson on the exact route
  that crashed, and it ages no faster than the edge channel; and
- the **safe route around the crash** keeps its attract, so even a weakened
  repel does not make the shortcut attractive by default.

The plateau is therefore a property of the benchmark's timing, not a claim
that evaporation never matters. A cliff would need a much longer interval
between the deposit and the fork — a deeper entry into the region — or a
much weaker deposit; manufacturing one would say more about the test than
about the tool. The test asserts what was measured.

### The test

`tst_pheromone`'s third test was renamed from the planned cliff hunt to
`evaporationParametersSitOnAPlateau`. It prints the whole table and asserts:

- every per-suggestion rate from 0.005 to 0.10 lands on the same crash and
  long-run counts as the 0.005 endpoint, with coverage within the one-edge
  tie-break wobble; the endpoint itself is 3 crashes and 3 productive runs;
- the longest per-suggestion run really used at least 100 suggestions, so
  the flat result is not an artefact of short runs;
- between-runs aging at 0.02 and 0.10 gives 2 crashes, 4 productive runs and
  at least 700 covered edges, and is better than per-suggestion aging on all
  three counts;
- the scaling pair (0.04, 100 events) and (0.02, 200 events) has the same
  crash and long-run counts, with the longer run covering more than 1.5 ×
  the shorter; and
- the attract side at 50 % per suggestion does not collapse: still 3
  crashes, 3 productive runs and at least 585 edges.

The interpretation for a user is in the user manual (§7.4 and §12.3): the
default is safe on this shape, the run boundary is the stronger lever, and
the parameter should be moved only for a model whose fork is much deeper
into the run than this benchmark's.

## 32. Update: 20 November 2026 (DeepSeek V4.1 Flash)

### The question

§27 added the wall-clock budget, but a budget does not say how to spend it:
one campaign can make many short runs or a few long ones, and `--max-events`
is the knob. Egge asked for a state space of about 10,000, made of 3-5
communicating state machines, with few error states and one or two targets
per process, and for a ten-minute comparison with growing run lengths. This
section builds that model and measures which end of the range wins.

### The model

Four machines share a ring of four one-place channels. Machine i runs

    p0 --step--> p1 --step--> p2 --pass--> p0
                     \--send--> p2, and a token into channel i if it is empty
    p2 --recv--> p0 (takes the token from channel i-1)
    p1 --finish--> goal --again--> p0
    p0 --fault--> error --recover--> p0

Every transition is controllable and has a distinct label. The benchmark's
SUT is a synchronous deterministic replica of the controllable part, so the
measurement is the engine's guidance and the run boundary, not the SUT's
speed. Each machine has five places and the four channels are binary. The
reachable state space is exactly 5^4 * 2^4 = 10,000 states over 24 places
and 36 transitions, with 64,000 edges. Each machine has one goal and one
error marking (four of each, matched with `Covers`); the four targets are
ordinary goals, not intentional campaign enders.

The free step p1 -> p2 is deliberate. Without it a full channel also blocks
its machine from moving on, some combinations of machine places and channel
occupancy are unreachable, and the model misses the requested 10,000 (the
first draft had 9,073 states). With it the state space is the product of the
five machine places and the binary channels, and every error marking is
reached in every campaign.

### The measurement

Ten-minute wall-clock budget per campaign; the static analysis runs before
the deadline starts. Ants on, T-suffix 4, `satisfiedTargets = Ignore` (so a
satisfied goal does not reshape the graph under the different run sizes),
`maxRuns` effectively unbounded, `--max-events` 50, 200, 800 and 3200. Three
seeds. The four campaigns of one seed ran in parallel, one per core; the
seeds rotated the core assignment (50/200/800/3200 on cores 0/1/2/3, then
3/2/1/0, then 1/0/3/2), so each run size used each core once and the means
do not inherit a fast core.

    events/run   runs    events    states    edges    edges/event
       50         266    13,283     4,897    12,198      0.918
      200          66    13,043     5,049    12,527      0.960
      800          18    13,726     5,251    13,254      0.966
     3200           4    12,134     4,877    11,798      0.972

    per-seed edges (seed 1 / 2 / 3)
       50: 10,847 / 12,380 / 13,368
      200:  9,851 / 13,774 / 13,955
      800: 12,168 / 12,371 / 15,222
     3200: 11,735 / 11,513 / 12,145

Every campaign stopped on `time budget reached` after 600.1-600.2 s, and all
four error markings were found in every campaign. The run sizes describe the
intended shapes: a mean of 266 runs of 50 events up to 4 runs of 3200.

### What it says

- **Many short runs are not better.** The 50-event configuration made about
  266 runs, four to sixty-six times as many as the others, and covered
  12,198 edges on average — below the 200- and 800-event means, and never
  first in a seed. The extra run boundaries do not buy coverage on this
  model.
- **Very few long runs are not better either.** 3200 events per run made
  four runs per campaign and had the lowest mean, 11,798. It was last on two
  seeds and second on the other. Four runs are too few to let the campaign
  cover much ground, even though each run is long.
- **The middle was best on average, but the spread is small.** 800 events
  per run had the best mean (13,254), winning seeds 1 and 3; 200 won seed 2.
  The best-to-worst mean difference is 12 %, and the seed-to-seed spread
  within one size reaches 41 % (200: 9,851 to 13,955), so the ordering is a
  tendency, not a law.
- **The reliable part is the per-event rate.** Edges per event rose with the
  run length: 0.918 at 50, 0.960 at 200, 0.966 at 800, 0.972 at 3200. A
  short run re-tests the initial region on every restart, so a slightly
  larger share of its events lands on already-covered edges. The campaign
  processes roughly the same number of events in ten minutes at every size
  (12.1k-13.7k on average), so the totals stay within a few percent of each
  other.

The practical answer for this shape: run size is a weak coverage lever. The
tool's 10,000-event default is a safety cap, not a coverage target. Choose
`--max-events` for what a run boundary really controls: how much of a bad
run has to be repeated, how often the SUT setup is paid, and how much of the
model one run can reach before restarting. If coverage is the only goal, a
middle range of a few hundred to a few thousand events per run is a
reasonable place to start; neither extreme is measurably better.

### The test

`tests/tst_comm10k.cpp` builds the model and the synchronous SUT. Its CTest
form is a quick structural check, deliberately without a wall clock: it pins
the 10,000 states and 64,000 edges, then runs three 10-event runs and one
30-event run and checks the run-limit semantics (3 runs versus 1, the
per-run cap, and that the exits are normal). The long form is opt-in:

    ./build/tst_comm10k --long
    ./build/tst_comm10k --run-events 800 --budget 600 --seed 1

`--long` runs the four campaigns one after another with a 600-second budget
each; `--run-events` runs a single configuration, which is how the three
seeds above were measured (one process per core). `--no-ants` and
`--tsuffix` are there for a control run. The benchmark is a new CTest entry;
the suite now stands at 19 CTest entries, 18 unit suites (298 unit tests)
and 41 CLI scenarios.

## 33. Update: 21 November 2026 (DeepSeek V4.1 Flash)

### The question

`deadlock` and `livelock` each denoted a static graph property and a run
outcome without the manual separating them. Egge asked for a thorough
explanation of specification deadlock, SUT deadlock, specification livelock
and SUT livelock, and of the consequences of strongly connected components
with or without milestones and targets. No engine code changed;
`userdoc.md` §6.12 is the explanation, and this section records the
semantics it relies on.

### Model finding vs run outcome

- **Specification deadlock**: an expanded reachability-graph state with no
  enabled transition and kind `Normal` (`ReachabilityGraph::isDeadlock`).
  Target and error states are excluded; if a marking matches both, error
  wins (`Semantics.cpp`). A state cut off by the state limit is not expanded,
  so it is never a deadlock.
- **The `deadlock` outcome**: `BeliefTracker::handleQuiescence` first
  narrows the belief to states with no enabled output or internal
  transition. It reports `StepStatus::Deadlock` only if every remaining
  state is `Normal` and has no enabled transition at all. If every possible
  state owes output or an internal step, the same silence is a `deviation`;
  with no quiescence report the session aborts on `--idle-timeout`. A SUT
  that hangs elsewhere therefore usually appears as `deviation` or
  `aborted`, not as `deadlock`.
- **Specification livelock**: `analyzeLivelocks` reports a strongly
  connected component that contains a cycle, has no outgoing edge, and has
  no `StateKind::Target` member. It is a property of the explored graph
  only; a component is certain when no member is incomplete and no firing
  was dropped by a place bound. Edges into unexpanded states count as
  exits. `TargetBoard` keeps only certain terminal findings as livelock
  targets.
- **SUT livelock**: the `BeliefTracker` watch, enabled by
  `livelockTimeoutMs > 0`. At least `livelockMinEvents` observed events
  without progress and the timeout since the last progress produce
  `StepStatus::Livelock`. Progress is a sent stimulus, a state not seen
  earlier in the run, `possiblyTarget()`, or quiescence. The watch has no
  milestone category and does not require a terminal cycle in the model.

### SCCs, targets, milestones

- A cyclic SCC with an exit is not terminal and produces no livelock
  finding, even if the SUT spins in it. The run-time watch can still flag
  that refusal to leave when it is enabled.
- A terminal cyclic SCC without a target marking is a specification
  livelock. By default the campaign seeks each certain one once
  (`--livelock-policy once`) and then forbids its states.
- A target marking in the terminal SCC legitimizes the whole component,
  plain or intentional. The static test asks only for `StateKind::Target`;
  the intentional flag affects the run (campaign end), not the livelock
  finding. Target states are never deadlocks, and the run-time watch counts
  a target only when it is in the current belief, not merely somewhere in
  the SCC.
- A milestone is a transition annotation (`Transition::milestone`), not a
  marking, so `LivelockAnalysis` cannot see it. A targetless terminal cycle
  with a milestone is still a specification livelock; the milestone's
  1.5 × rank attract deposit does not override the livelock target's
  forbidden state class. In a non-terminal cycle the milestone is an
  ordinary reward on the way.
- Error states are not targets for this test; a terminal cycle that
  contains one can still be a targetless terminal cycle, while the error
  state keeps its own error class on the target board.

The new user-manual table, the target/milestone consequences and the
report-reading checklist are §6.12. Existing §3.2, §5, §6.5, §6.6 and
§12.6 now point to it. While writing it, the `--max-events` description was
corrected in the manual: reaching the per-run limit ends the run normally
(`Completed`, "run length limit", §12.10), it is not an event-queue overflow
abort.

## 34. Update: 22 November 2026 (DeepSeek V4.1 Flash)

### The question

The carry-over (§16) merges the pheromone teaching of every restored run and
tones each deposit down by `--restored-pheromones`, but it never ages the
merge: a three-round-old lesson enters exactly as strong as a one-round-old
one. Egge asked for the missing alternative:

> When merging several runs, there shall be an option to allow for
> evaporation except for "matured" targets, errors, and such, which have
> reached their "visited N times" criterion.

The switch is opt-in. Without it the historical merge is byte for byte what
it was.

### What "matured" means

The code already has the phase. `TargetBoard` assigns `TargetPhase::Satisfied`
when a target's hits reach its policy count, and `StateClass::Forbidden` to
its states. That is the "visited N times" criterion:

- an error marking: `errorTarget(i)`, from `once` (1), `avoid` (0), or
  `until_covered`/`target_hits` (the explicit count or the coverage
  threshold);
- the single deadlock target: `TargetPolicies::deadlock`, `deadlockHits`;
- each certain terminal livelock: `TargetPolicies::livelock`,
  `livelockHits`;
- an intentional target marking: first certain visit.

A milestone is a transition reward, not a marking with a visit count, so it
does not mature. Its attract ages normally -- unless the milestone's
destination state is itself matured, in which case the destination rule
spares the edge: the exception is keyed on the edge's target, not on where
the deposit came from. A crash experiment still `seeking` is not `satisfied`
either; its site keeps the `Seeking` class through the board's last override
and ages until the experiment resolves. A plain, non-intentional target
marking is an idle state for the livelock analysis, not a campaign target,
so it is not spared.

### The merge boundary

`Session::restore` ages **before** replaying the next recording, not after:

    restore run 1: replay, rebuild
    restore run 2: age the rebuilt teaching, replay, rebuild
    restore run 3: age the rebuilt teaching, replay, rebuild
    ...

So run *i*'s deposits fade by one step for every later restored run, and the
newest restored run enters at full rebuilt strength — the merge is
chronological. The step is the ordinary `AntColony::age()` step: attract
loses `evaporationAttract` (10 %), repel `evaporationRepel` (2 %), a
saturated edge loses its attract, and the pair store ages at the same rates
and is pruned below 1e-4. `--restored-pheromones` still scales every rebuilt
deposit first; the merge aging is on top.

The exception is implemented where the channels live. `AntColony::age(bool
spareMatureTargets = false)` refreshes its `TargetBoard`; when the flag is
set, every `Forbidden` state is spared:

- an edge whose **target** is spared keeps both channels (only the
  saturation rule still wipes a saturated attract);
- a `(marking, T-suffix)` pair whose **state** is spared is not aged or
  pruned.

The back-propagated traces *behind* the direct way in are not spared: the
rebuild has no provenance that would attribute them to the matured finding,
and freezing whole predecessor cones would also freeze unrelated knowledge.
The direct edge into the target carries the full deposit; the decayed
predecessors age as usual. This is the documented approximation, in the same
spirit as the rebuild's belief-span approximation (§16).

### Wiring

- `SessionConfig::evaporateRestoredPheromones` (default `false`).
- `Session::restore`: when the switch is on and the campaign's static
  analysis is enabled, `analyzeModel()` runs before the first restored run,
  so terminal livelocks already have target findings. It then calls
  `ants_.age(true)` before every replay once a run exists; otherwise nothing
  changes.
- CLI `--evaporate-restored-pheromones` (a flag), console Guidance
  `restored pheromones: N%; merge evaporation: off | between restored runs,
  matured targets spared`, campaign JSON `evaporate_restored_pheromones`.
- `--evaporate-between-runs` remains the live campaign's aging boundary and
  is independent. `report` keeps replaying and rebuilding without the merge
  switch; its `--dump-pheromone` still shows the un-aged carry-over.

### Tests

- `tests/tst_ants.cpp` (`maturedTargetsAreSparedByMergeEvaporation`): a chain
  ends in an error marking with `targetHits` 2, two paths mature it, and
  `age(true)` leaves the matured way in and its pair at 9.0 while an ordinary
  state's edge falls to 6.3 × 0.98 and its pair to 9.0 × 0.98; `age(false)`
  then ages the matured way in too. `tst_ants` is now 24 tests.
- `tests/tst_session.cpp` (`restoredPheromonesAgeBetweenRuns`): restoring a
  crash first matures a `once` error; two later milestone runs age the rank-2
  milestone attract (3.0, then 3.0 × 0.90 + 3.0) and its pair while the
  error's 3.75 repel and pair survive; the switch off gives 3.0 + 3.0 = 6.0.
  `tst_session` is now 59 tests.
- `cli_test.sh` (`evaporate-restored-pheromones`): the console line and the
  JSON key, plus the default `false` in the existing campaign report. The CLI
  suite is now 42 scenarios.

The full suite is still **19 CTest entries**, 18 unit suites (300 tests) and
42 CLI scenarios, all green. `eggembt version` is `v0.0.5`, matching the git
branch of the same name (`main` is the one exception: its name is not a
version). The design record itself was renamed `doku.md` → `journal.md` in
this batch.

## 35. Open item: temporal logic over places (23 November 2026, DeepSeek V4.1 Flash)

Not implemented. Recorded as the next open item, at Egge's suggestion:

> How about adding temporal logic to the specification, where the places act as predicates? E.g. You could express things like p1 IMPLIES EVENTUALLY p2 AND ALWAYS p3.

### Why it fits

A marking is already a valuation of every place: a place is either marked
(one or more tokens) or not. The reachability graph is therefore a Kripke
structure whose states are markings and whose edges are transition firings,
and the existing target board already reads state predicates (`StateKind`,
error markings, target markings, deadlocks, terminal cycles). What is missing
is a way to say how those predicates relate **over time**: an ordering, a
response obligation, an invariant, a recurrence.

The places-as-predicates reading gives a small, natural language:

- `p` — place `p` holds at least one token in the current marking;
- `p >= n` — later, if token counts are wanted;
- `AND`, `OR`, `NOT`, `IMPLIES` — the usual Boolean connectives;
- `ALWAYS φ` (`G φ`), `EVENTUALLY φ` (`F φ`), `NEXT φ` (`X φ`),
  `φ UNTIL ψ` (`φ U ψ`).

Egge's formula should be written with parentheses, because its two readings
differ: `p1 -> (F p2 AND G p3)` says "whenever `p1` holds, `p2` must come
later and `p3` must hold forever", while `(p1 -> F p2) AND G p3` makes
`ALWAYS p3` unconditional. A model format should accept both spellings
(`IMPLIES`/`->`, `EVENTUALLY`/`F`, `ALWAYS`/`G`) and print the parsed form
back, as the rest of the loader does.

The patterns users actually ask for map onto this directly:

| pattern | formula | meaning |
| ------- | ------- | ------- |
| invariant | `G NOT bad` | `bad` is never marked |
| reachability | `F done` | some run reaches `done` |
| response | `G (request IMPLIES F grant)` | every request is eventually granted |
| recurrence | `G (F tick)` | `tick` happens again and again |
| until | `pending U done` | `pending` holds until `done` |

### Semantics that must be fixed before code

1. **Universal or existential?** A requirement ("every run must grant every
   request") is universal; a test goal ("find a run that reaches `done`") is
   existential. The same syntax should not silently mean both. A `kind` field
   (`require`, `forbid`, `seek`) can choose the reading.
2. **Finite runs.** LTL is usually defined over infinite paths. A test run
   ends, so the choice is finite-trace LTL (`LTLf`) or infinite LTL with the
   final state stuttered forever. The difference matters for `F` and `G` at
   the end of a run and must be documented once, not per property.
3. **Per run or per campaign?** "Eventually" across a campaign that restarts
   the SUT is a different claim from "eventually within one run". The default
   should be per run; a campaign-scoped variant can be added deliberately.
4. **Ambiguous belief.** The tracker often has several possible markings.
   Evaluation should be three-valued: true if true in every possible state,
   false if false in every one, unknown otherwise. Only a definite false
   should fail a `require`/`forbid` property; `unknown` is reported, not
   invented into a bug.
5. **Fairness.** `G (F tick)` over an infinite model path needs a fairness
   assumption (which transitions may be ignored forever). Without it the
   checker reports schedules no real tester would choose. Finite-run
   monitoring avoids the question but cannot prove the property.
6. **Relationship to today's targets.** An intentional target marking is
   roughly `F target`; an invariant is roughly an error marking with zero
   permitted hits. Temporal properties should complement the existing
   target/error/milestone machinery, not silently replace its policies. A
   formula can become a goal (`seek`), a veto (`forbid`), or a pure report.

### Two implementation levels

**Runtime monitor (the small first step).** Evaluate the formula on the
observed events and the belief after every step. A definite violation ends
the run with a new outcome (`property_violated`, distinct from `deviation`),
names the property and the trace prefix, and appears in the console, the run
log and JSON. This needs no product automaton and fits the existing
BeliefTracker; it catches safety violations and missed responses on the
executed path, but it cannot prove that an unexecuted path would violate.

**Static model checking (the expensive step).** Build the product of the
reachability graph with a Büchi automaton for the negated formula (or use CTL
fixed points for the universal/existential fragment), search for a violating
path or a witness, and report the counterexample as markings and transitions.
The graph is lazy and can be cut by `--max-states`, so the result must say
"no violation found within the explored graph", not "proved". Liveness adds
the fairness assumptions above.

**Guidance (the payoff).** Once a property is a goal, the suggester can steer
toward its obligations: `F p` becomes a target, `G NOT p` becomes a
forbidden state, and `request IMPLIES F grant` becomes a response obligation
(do not keep a grant owed forever). This reuses the target board, the
pheromone deposits and the milestone reward rather than inventing a second
guidance system.

### A possible first increment

- Places only, with `p` meaning "marked"; token-count atoms later.
- `G`, `F`, `X`, `U`, `AND`, `OR`, `NOT`, `IMPLIES`, with parentheses.
- `kind: require | forbid | seek`; per-run semantics; three-valued
  evaluation over the belief.
- Runtime monitor first, with counterexample prefix and a new outcome; a
  static search for `require`/`forbid` only when the formula is a safety
  property (no `F` under `G`), so no fairness question arises.
- A model key such as:

```json
{"properties": [
  {"name": "grant", "kind": "require", "formula": "G (request IMPLIES F grant)"},
  {"name": "no-overflow", "kind": "forbid", "formula": "G NOT overflow"},
  {"name": "served-once", "kind": "seek", "formula": "F served"}
]}
```

Open questions for the next design pass: operator precedence and printing,
whether formulas may mention transitions as well as places, bounded versions
(`F<=N p`) for test campaigns, whether a violated `require` exits 1 like a
deviation or gets its own exit code, and how a temporal goal interacts with
a still-sought error when both call for the same next input.

The point of the item is not to replace the model: it is to let the model say
*when* a place fact matters, so a specification can express a protocol
obligation directly instead of encoding it as a hand-built target marking.

## 36. Rename: `nontarget` → `off-target` (23 November 2026, DeepSeek V4.1 Flash)

Egge asked for the term to be replaced everywhere:

> Replace nontarget by off-target everywhere in code and documentation. What we mean is off-target and off-target region.

### What changed

The concept, its computation and every number are unchanged; only the name moved. In code:

- `AntConfig::nontargetRepel` → `AntConfig::offTargetRepel` (still 1.0, `0` = off);
- `AntColony::refreshNontargetRegionIfGrown` → `AntColony::refreshOffTargetRegionIfGrown`
  (called from `iterate()` exactly as before);
- comments, doc comments and the two test comments in `tests/tst_ants.cpp` and
  `tests/tst_pheromone.cpp` now say **off-target region**;
- the query API `AntColony::region(EdgeId)`, the `region_` array, the CLI, the
  model format and every output string keep their names and text — the field
  was never exposed as a model key or a command-line switch.

In the living documentation, `userdoc.md` §5 (the target complement), §7.1
(the weight formula) and the glossary now say **off-target region**, and
`README.md`'s region section names `offTargetRepel` and the **off-target
region**. Egge's original wording in the quoted §12 item — *"states from which
no final marking is reachable as a further repellent region"* — is a quotation
and stays verbatim; the sentence introducing it now says the concept is spelled
"off-target".

Historical journal sections keep the old spelling by the append-only rule.
The identifier chain is now:

    noFinalRepel → nontargetRepel → offTargetRepel
    refreshNoFinalRegionIfGrown → refreshNontargetRegionIfGrown → refreshOffTargetRegionIfGrown

so §16 remains readable as the record of the first rename without pretending
it used today's word.

### Verification

The full suite is unchanged: **19 CTest entries**, 18 unit suites (300 tests)
and 42 CLI scenarios, all green. Nothing in the wire protocol, the run log or
the campaign JSON changed, so `v0.0.6` stays the product version.

## 37. Publication: a formal account of the nets and the colony (23 November 2026, DeepSeek V4.1 Flash)

Egge asked for a publication, preferably in LaTeX, with mathematical
definitions of the project's Petri nets and ant-colony approach:

> Create a new directory and file for a publication, preferably written in LaTeX. Can you obtain a mathematical definition of our kind of Petri nets and our ACO approach?

### What was added

A new tracked directory `publication/`:

- `main.tex` — a self-contained article, *A Formal Account of Petri-Net
  Model-Based Testing with an Off-Target-Aware Ant Colony*.  It defines the
  net `N = (P, T, F, I, w, β, ℓ, κ)` with weighted ordinary and inhibitor
  arcs, place bounds, typed and labelled transitions, several named initial
  markings, target and error markings, milestones, rare transitions and crash
  predictions; the firing relation with bound violations excluded from the
  graph; the full and lazily explored reachability graph; coverage,
  saturation and novelty; target phases and board classes; the off-target
  region as the complement of the backward-reachable set of its seeds, with a
  proof that it is reward-inaccessible and closed under successors; the three
  edge channels and the choice weight
  `(a + a⁺ + 0.1)^α · ν^β · exp(−λ(r + g + r⁺))`; deposits,
  back-propagation, evaporation and the matured-target exception; the
  T-suffix recurrence `H_k(m) = mix(H_{k−1}(m−1), s_m)`; the suggester's
  effective score; a table of defaults and a symbol-to-code table.
- `references.bib` — Dijkstra (1959), Dorigo–Maniezzo–Colorni (1996),
  Dorigo–Stützle (2004), Murata (1989), Utting–Legeard (2007) and
  Utting–Pretschner–Legeard (2012).
- `README.md` — the build command and a short table of contents.
- `.gitignore` — the generated auxiliaries and `main.pdf`.

The article is a definition-and-correspondence paper, not an empirical
evaluation.  Section 6 says explicitly that the code is the ground truth if a
definition ever drifts from it.

### Build

Verified with TeX Live 2025: `pdflatex main.tex`, `bibtex main`, then
`pdflatex main.tex` twice.  The result is 16 pages, all citations and
cross-references resolve, and the only remaining box warnings are underfull
table cells.  The generated PDF is ignored; the sources are the deliverable.
No C++ code changed in this step, so the suite and the version are untouched
(`v0.0.6`).

## 38. The paper renamed, with abstract algorithms (24 November 2026, DeepSeek V4.1 Flash)

Egge asked for the rename and for the algorithms:

> Rename the publication to kettunen2026.tex. Would it make sense writing the abstracted algorithms for RG generation, ant movement and pheromone setting, and event selection in the tracker (with the differences in the presence of pheromones or not)?

### Rename and version

The source moved with `git mv publication/main.tex
publication/kettunen2026.tex`, and the build product is now
`publication/kettunen2026.pdf`. The old generated `publication/main.*`
artifacts were removed. `publication/.gitignore` ignores the new auxiliaries
and PDF; `publication/README.md` carries the new `pdflatex`/`bibtex` commands,
the new output name and the extended coverage list.

The article's date line and its final correspondence section now name product
version `v0.0.7`, the branch. `src/Version.h` defines `v0.0.7` with a new
version-history comment; `cli_test.sh` expects `eggembt v0.0.7`; `INSTALL.md`
shows the same. Section 37 above still says `main.tex` and `v0.0.6`; by the
append-only rule those are historical, and this section is the record of the
rename.

### Abstract algorithms

A new Section 6, "Abstract algorithms", turns the declarative definitions into
the procedures a reader needs in order to reproduce a campaign. Algorithm 1
remains the outer colony iteration; the new material is Algorithms 2--6:

- **Algorithm 2, lazy graph generation.** Initial markings are inserted
  unconditionally, even beyond the state cap; the cap governs only nodes
  created by firing. Expansion walks the unexpanded nodes in identifier order,
  which is breadth first because identifiers follow discovery order. A
  firing that exceeds a place bound or overflows an unbounded place is
  recorded as a bound violation and produces no edge. An engine-landed
  lifecycle input with no output arcs increments the enabled count --- the
  marking is not a dead end --- but creates no token-game edge. When the cap
  prevents a successor, the source is flagged incomplete and the graph is
  marked truncated.
- **Algorithm 3, one ant's walk and choice.** The ant expands unexpanded
  markings while the iteration's shared expansion budget lasts, then draws
  between the controllable and environment pools with `p_env`, and within the
  chosen pool with the edge weight. Input edges use
  `(a + a⁺ + 0.1)^α ν^β exp(−λ(r + g + r⁺))`; environment edges use `ω`.
  The walk stops after 40 steps, at a dead end, or when the arrival rule ends
  it.
- **Algorithm 4, the arrival rule.** A forbidden arrival deposits the
  catastrophe amount into the repel channel and ends the ant; a seeking target
  deposits the target amount into the attract channel and ends it. An
  unexpanded marking is expanded while budget remains, otherwise deposited as
  unexplored and ends the ant. A marking with an uncovered outgoing edge is
  also a reason to stop. The static off-target region does not kill the ant.
- **Algorithm 5, pheromone setting.** `Deposit` walks the predecessor index
  backwards for `D = 5` levels and adds `A γ^d` at depth `d = 0..D−1`, capped
  at `τ_max`. `PairDeposit` writes one `(marking, T-suffix)` pair flat.
  `Evaporate` applies the attract and repel rates, wipes the attraction of
  saturated edges even when the way in is spared, and spares the incoming
  edges and pairs of a matured target. `RefreshRegion` resets the static
  off-target channel after the graph grows.
- **Algorithm 6, event selection.** The tracker supplies the belief, the
  controllable candidates and the policy; the suggester selects. The
  lifecycle gate is checked first; the optional rare hunt can return a dwell
  or a wait for an unseen non-controllable rare transition with attempts
  left. The algorithm then expands, refreshes the board and predecessor
  index, seeds the backward goal costs and tiers, evaluates robustness and
  hazard, applies the veto policy, adds the colony terms, restricts the pool
  to rare goals when any is reachable, and breaks ties by robustness, goal
  tier and transition order. A chosen controllable rare input with a positive
  wait-for becomes a dwell.

The "with and without pheromones" paragraph makes the switch explicit. With
the colony (the default), one iteration runs on the current belief before
selection and the colony contributes `A(t), R(t), G(t)` and, with the T-suffix
layer on, `A⁺(t), R⁺(t)`. With `--no-ants`, no colony is attached and the
conditional term in Algorithm 6 is omitted, leaving
`eff_base(t) = best(t) + ρ_risk(1 − rob(t)) + h_haz · haz(t)`. Everything else
--- belief, candidates, goal distance, robustness, hazard and the tie-break
--- is identical.

The algorithms are set with the `float` package's `[H]` placement and in
`\footnotesize`, so each stays beside the section that introduces it rather
than drifting to a later page.

### Verification

`pdflatex kettunen2026.tex`, `bibtex kettunen2026`, then `pdflatex` twice
(TeX Live 2025) produces a 20-page PDF. All citations and cross-references
resolve and there are no overfull boxes; the two remaining underfull-hbox
warnings are the symbol-table cells that were already there.

`cmake --build build -j2` succeeds. `ctest --test-dir build
--output-on-failure -j2` passes 19/19 entries: 18 unit suites (300 tests) and
`cli_test.sh`. A direct run of `cli_test.sh` reports 42 tests and 0 failures,
and `build/eggembt version` prints `eggembt v0.0.7`. The changes are staged
for Egge to commit and push.

## 39. Extensions and pitfalls: a machine's view (25 November 2026, DeepSeek V4.1 Flash)

Egge's TODO item 4 asks the artificial intelligence to ponder possible
extensions and pitfalls and to store the result in the journal. This section
is deliberately speculative. It is not a commitment, it does not describe
implemented behaviour, and it should be read beside the limits already
recorded in `userdoc.md` §12 and journal §35.

### What the current design gets right

The separation of concerns is the strongest part. The ants walk only the
model, never the SUT; the belief tracker is the only component that has to
reason about what the SUT might have done; the suggester spends the colony's
knowledge on one input at a time; and the run log keeps the evidence. The
lazy reachability graph, the explicit `incomplete`/`truncated` flags and the
"certain findings only" rule for livelocks are the right response to state
explosion: the tool admits what it has not seen instead of inventing a
deadlock at the frontier. The two pheromone channels with different
evaporation rates, the static off-target channel and the optional T-suffix
store give the search several time scales without turning the model into a
program.

The journal already contains the empirical lessons: the crash research
window (§19), the ATM model that exercises several initial markings and crash
predictions (§21), the edge-channel saturation and pair-layer findings
(§31--§32), the merge-time evaporation rule (§34), and the cost of the rare
hunt (§33). Those are the places to start an application chapter, not a new
toy model.

### Extensions worth considering

1. **A real import path, not only a reader.** `PnmlLoader` reads PNML into
   `pn::Net`, and `check`/`run` accept it directly, but there is no
   `import` command that writes an eggembt JSON model for later annotation.
   A useful import would preserve place and transition ids, emit the first
   initial marking as the standard one, and put the rest in an explicit
   sidecar or in the JSON form. The hard part is honesty: PNML cannot carry
   bounds, target/error markings, milestones, rare transitions, crash
   predictions or the eggembt label conventions, so an import must say what
   it lost rather than pretend a round-trip is an identity. This is TODO
   item 2, and it is a better first extension than another heuristic.

2. **Initial-marking capability negotiation.** The wire protocol already
   sends `initial` in `start_run`, and `SimulatedSut` maps the name to the
   named marking. A real wrapper must do the same mapping; some SUTs cannot
   be put into every model initial state. The honest extension is a
   capability in `hello` (for example the list of initial names the wrapper
   can realise), so the session can skip unsupported markings or fail with a
   precise message instead of aborting mid-campaign. The reference agent
   deliberately supports only `start`; that is a good example of a wrapper
   saying what it can do. This is TODO item 1.

3. **State-space reduction with a coverage semantics.** Stubborn sets and
   partial-order reduction (the Valmari line of work) can shrink the graph
   dramatically, but the current goals are edges, transitions and markings,
   and the ants deposit on RG edges. A quotient graph would have to define
   what an edge visit means, which deposits survive the quotient, and
   whether a covered quotient edge implies the original edges are covered.
   Doing this badly would make coverage look better than it is. The same
   warning applies to symmetry reduction and to merging markings that differ
   only in parts of the state no target can observe.

4. **Temporal properties over places.** Journal §35 records the open design:
   `G`, `F`, `X`, `U`, `AND`, `OR`, `NOT`, `IMPLIES`, with `require`,
   `forbid` and `seek` semantics. The runtime monitor is the tractable first
   step; a static search is only honest for safety properties without
   fairness questions. The open questions there (universal vs existential
   over the belief, finite runs, fairness, interaction with a sought error)
   are real and should not be papered over by a parser.

5. **Data-oriented tests through the command hooks.** The tool deliberately
   has no data variables. `userdoc.md` §9 shows how command hooks can invoke
   data-oriented tests, and that is the right boundary: keep the net
   finite-state and let an external harness own the data. A typed parameter
   layer, boundary-value generation or symbolic guards would turn the model
   into a program and undermine the reachability analysis. If data is added,
   it should be as an explicit interface with its own oracle, not as hidden
   state in the net.

6. **Automatic tuning, with a reproducibility contract.** Evaporation rates,
   back-propagation depth, the T-suffix length and the suggester weights are
   currently defaults plus command-line options. A bandit or Bayesian
   optimiser could tune them per model, but every campaign must remain
   reproducible from its seed and every reported number must say which
   parameters produced it. Tuning on the same campaign that is used to claim
   an improvement is overfitting, especially on the small models in
   `examples/`.

7. **Parallel and distributed campaigns.** Several initial markings, several
   ATMs or several machines invite parallel runs. The hard parts are not the
   threads: they are merging pheromone without erasing a rare catastrophe,
   keeping the run log deterministic enough to replay, and deciding whether a
   target hit in one shard should veto a path in another. A conservative
   first step is to shard by initial marking and merge only at run
   boundaries, as the restored-pheromone path already does.

8. **Better explanations, not only better scores.** The suggester can say
   which input it chose and why, but a user often needs to know why a target
   is unreachable, why an edge is never covered, or why a run was vetoed.
   Counterexample traces, coverage holes with shortest witnesses, and a
   "what would have to change" report would be more valuable than a slightly
   better heuristic. The existing backtraces and overlap index are the
   foundation.

9. **Statistical stopping rules.** "Coverage complete" is a structural
   statement, not a statement about the SUT's remaining fault probability.
   Confidence intervals per transition, a stopping rule based on the
   observed failure rate, and a distinction between "not covered" and
   "covered only in one context" would make campaigns easier to defend. This
   is especially relevant when the model is large and the budget is finite.

10. **A safer plug-in boundary.** The agent protocol is line-oriented JSON
    with timeouts and capability negotiation, which is a good start. A
    production wrapper still needs limits on message size, a clear policy for
    malformed or duplicate events, authentication for TCP, and a way to
    report "I cannot reset this SUT" without hanging the campaign. The
    missing/extra-message table in `docs/PLUGIN_PROTOCOL.md` is the right
    place to keep those rules explicit.

### Pitfalls

- **State explosion is not solved by a lazy graph.** Laziness postpones the
  explosion; it does not remove it. The state limit, the truncation flags and
  the "certain findings only" rule are essential, but a campaign that hits
  the cap is testing a subset of the model and must say so.
- **Coverage is not correctness.** A covered edge means the model allowed
  the step, not that the SUT behaved correctly in every data or timing
  context. The oracle is only as good as the model, and the model is only as
  good as its author.
- **The model and the SUT can drift.** Pheromone, run logs and coverage are
  tied to a model version. Reusing a log after editing places, transitions or
  targets can credit the wrong edge. The model fingerprint helps, but the
  campaign report should make the version explicit.
- **Initial markings are not interchangeable.** The ATM example (§21) makes
  this concrete: three initial markings with identical tokens would rotate
  invisibly, so the model gives them different cassette levels. A wrapper
  that ignores the `initial` name can start the SUT in the wrong state while
  the tracker believes the model's marking. That is a silent oracle error,
  not a cosmetic one.
- **PNML round-trips lose the testing annotations.** PNML has one initial
  marking and no targets, errors, milestones, rare transitions, crash
  predictions or bounds. An import that silently drops them produces a model
  that looks complete and tests less. Warnings are necessary but not
  sufficient; the imported JSON should carry an explicit "needs annotation"
  marker.
- **Pheromone can lock in a bad lesson.** Attraction saturates, a sought
  target can outshout a fresh edge, and the pair layer only helps when the
  same route repeats. The evaporation and saturation rules mitigate this,
  but a long run can still carry a stale lesson to its end. The journal's
  benchmark results are a warning against tuning on one shape.
- **Timing assumptions are part of the oracle.** Quiescence, idle timeouts,
  the rare dwell and synchronized events all assume something about the
  SUT's silence. A slow but correct SUT can look stuck; a fast but
  nondeterministic one can look deviant. The options make the assumptions
  explicit, but they do not make them true.
- **Reproducibility is fragile.** A campaign depends on the simulator seed,
  the suggester seed, the order of files, the platform's timing and the
  order of events from the SUT. "Deterministic per seed" is a claim about the
  tool's own choices, not about a distributed SUT. Reports should separate
  the two.
- **The heuristic is not a proof.** The ants explore; they do not establish
  reachability, liveness or fairness. A target that the ants never reach may
  still be reachable, and a path they prefer may be the wrong one. The static
  analyses and the belief tracker are the correctness-facing parts; the
  colony is a search strategy.
- **Benchmarks can become the specification.** The 1000-state diamond, the
  corridor models and the ATM are useful because they isolate one effect at
  a time. They are not a representative sample of industrial models. A
  publication that reports only these numbers should say so.
- **AI-generated artefacts need the same suspicion as human ones.** The
  code, the documentation and this journal were written with AI assistance.
  The code is the ground truth, the tests are the evidence, and a plausible
  sentence in a paper is not evidence. The version pin in the publication is
  there for a reason.
- **Security and side effects are outside the model.** A command hook or a
  plug-in can delete a database, open a network connection or leave a device
  in a bad state. The model can describe the intended effect, not the
  permission to cause it. Campaigns on real systems need sandboxing,
  authorisation and a reset story.
- **The publication can outrun the implementation.** A definition that is
  clearer than the code is useful only if the difference is recorded. The
  final correspondence section and the "code is the ground truth" sentence
  are not decoration; they are the contract that keeps the paper honest.

### A short agenda

If the project continues, the order that gives the most value per unit of
risk is probably: (i) an honest PNML-to-JSON import with an explicit loss
report; (ii) capability negotiation for initial markings; (iii) an
application chapter built from the ATM, elevator and benchmark records
already in this journal; (iv) temporal properties as a runtime monitor; and
(v) only then a state-space reduction, because it changes what coverage
means. The first two are engineering with a clear test; the third is
documentation of what already happened; the fourth is a design problem; the
fifth is a research problem.

None of this is a promise. It is a list to argue with, which is what a TODO
list is for.

## 40. Update: 26 November 2026 (DeepSeek V4.1 Flash)

### The request

Egge's TODO list carries three publication items beside the application
chapter. Verbatim:

> 3. A new chapter in the publication: Application [of the
> tool}. Redocument our explorations and findings (based on what is
> already there in journal.md). Are there any issues that haven't been covered yet?

> 5. C.A.Petri should be always cited in a Petri net paper.

> 6. We need a keyword list in the publication.

> 7. An applicable paper by Antti Valmari should be cited, too.

The work was done on the branch `v0.0.8`, whose version the publication now
names.

### The application chapter

`publication/kettunen2026.tex` has a new section, *Application: what the
campaigns found*, between the abstract algorithms and the
implementation-correspondence section. The roadmap in the introduction names
it, so a reader meets it before the symbol table.

The chapter is built from this journal, not from new experiments. It has six
parts:

- **A ladder of models.** The drink machine, the elevator door, the ATM and
  the four-machine 10,000-state ring, each pinned to the claim it exercises.
- **The ATM campaign.** The 22-place worked example of §13: three initial
  markings distinguished by cassette levels, the `covers` target that needs a
  real withdrawal, the swallowed-card error marking with
  `until_covered` and one crash dump, four certain error transitions, and the
  `unpredictable` PIN input. The quoted campaign is the seed-5 record from
  §13, including the 37-run completion and the 13/12/12 rotation over the
  three markings. The chapter also explains why the two silent routes into
  `reading` cannot be covered *definitely*: the belief tracker credits only
  what every consistent path crosses.
- **The fork benchmark.** §25's negative result: the edge channel alone
  reproduces the no-ants outcome exactly, because the target walks saturate
  the shared values around the fork; the pair layer keeps the crash lesson on
  the route that earned it and reaches about 2.9 times the coverage for the
  same run budget, at about 2.6 times the wall clock.
- **Run length and evaporation.** §27's boundary experiment (777 edges
  instead of 586 when aging moves to the run boundary, with two crashes
  instead of three and four long runs instead of three) and §32's
  10,000-state run-length experiment (12,198 / 12,527 / 13,254 / 11,798 edges
  for `--max-events` 50 / 200 / 800 / 3200, with a 41% seed-to-seed spread
  inside one size). The chapter draws the honest conclusion: run length is a
  weak coverage lever, not a tuning constant.
- **Rare transitions and the hunt.** §30's declared probability, attempt
  budget, dwell and goal order, including the limits: an unreachable rare
  transition keeps the campaign alive, attempt budgets do not survive a run
  log, and the hunt is not a probability oracle.
- **What the applications do not show.** No data variables, real-time
  constraints, distributed clock or network partition; no representative
  industrial sample; and the two engineering gaps that the campaigns exposed
  but could not solve in the model: a wrapper can ignore the initial
  marking's name, and PNML cannot carry the testing annotations. Both point
  to the work in §41.

The chapter is deliberately an application chapter, not a controlled
evaluation. It says so in its first paragraph: the models isolate one
mechanism at a time, the campaigns are deterministic only for a given seed,
and the wall-clock numbers belong to the development machine.

### Citations and keywords

`publication/references.bib` gained two entries:

- `petri1962kommunikation`, Petri's 1962 dissertation *Kommunikation mit
  Automaten* (Rheinische Friedrich-Wilhelms-Universität Bonn).
- `valmari1998state`, Valmari's *The State Explosion Problem* in *Lectures on
  Petri Nets I* (LNCS 1491, pp. 429–528, DOI
  `10.1007/3-540-65306-6_21`).

The introduction now says that Petri introduced the nets and cites the
thesis; the nets section cites it beside Murata; the paragraph that admits
the graph can be infinite cites Valmari for the state explosion problem. The
keyword list follows the abstract: Petri nets; model-based testing;
reachability graph; state space; coverage; ant colony optimization; test
generation.

The draft line and the two version references now say 25 November 2026 and
`v0.0.8`; `publication/README.md` says the same.

### The build

TeX Live is not installed in this environment. `pdflatex`, `bibtex`,
`lualatex`, `xelatex`, `latexmk` and `tectonic` are all absent, and `sudo`
requires a password. The PDF was therefore **not** rebuilt and no successful
compile is claimed. The source was reviewed by hand and with `grep` for the
version strings; the next step is Egge's TeX build, which should be run before
the paper is quoted as compiled.

## 41. Update: 26 November 2026 (DeepSeek V4.1 Flash)

### The request

Two items from Egge's TODO list, verbatim:

> 1. Addition to the plug-in: based on having several initial markings,
> if one of them is chosen, initialise the SUT accordingly. This is not
> possible for all SUTs.

> 2. Check that on PNML import, the model is first converted to eggembt
> JSON format, to be augmented with eggembt labels, etc., for subsequent
> testing.

They are separate on purpose. The first is about what a plug-in can promise
at run time; the second is about what a file format can carry before the
first run.

### `eggembt import`

`src/io/JsonNetWriter.{h,cpp}` is the counterpiece of `JsonNetLoader`: it
turns a `pn::Net` into a complete, pretty-printed eggembt JSON document. The
new command is

`eggembt import MODEL [--output FILE] [--strict]`.

`MODEL` goes through the same `loadModel` path as `check` and `run`, so PNML
is recognised by content sniffing and the loader's warnings behave the same.
Without `--output` the JSON document is the only thing on standard output;
with it, a one-line summary names the file and the place and transition
counts.

What the writer preserves is every meaningful annotation the loader
understands: places and their bounds; transitions with kind, label, tracing
override, `unpredictable`, `error`, `crash_dump`, `max_dumps`, milestone
rank, `sync`, crash prediction, command hook and rare specification; normal
and inhibitor arcs with weights; all initial, target and error markings with
match mode, policy, target hits, crash settings and intentional flag; and the
testing strategy. Default-valued keys are omitted, so the text is not a
byte-for-byte copy of the input, but a reload produces the same net.

What PNML cannot carry is absent by construction: target and error markings,
place bounds, crash predictions and the strategy. The command does not invent
them and does not pretend a PNML round-trip is an identity. The JSON model is
the editable specification; the PNML file remains the standard-format view of
its net. This is the "first converted, then augmented" path item 2 asked for.

The round trip is pinned by tests:

- `tst_jsonnetloader` writes and reloads the three shipped JSON models and a
  synthetic model that uses every annotation key, comparing every field.
- `tst_pnml` imports the shipped `coffee-pnml.pnml`, reloads the result
  through `JsonNetLoader`, and checks that the net survives while target and
  error markings stay empty.
- `cli_test.sh` imports the PNML example, runs `check` on the result, checks
  that an eggembt JSON model can be imported too, and exercises the usage
  errors (`--output` without a value, a missing file, no model argument).

The `atm.json` round trip is semantically equal; the only textual differences
are defaults the loader had made explicit (`cassette: 0` disappears because a
sparse marking has no zero entries, and the default policy and dump count are
omitted).

### The initial-marking capability

`PluginCapabilities` has a new field, `initialMarkings`. It travels in the
hello as an optional array:

```json
{"type":"hello","protocol":1,"name":"atm-agent","initials":["atm-lobby","atm-drivein"]}
```

`Protocol.cpp` encodes it only when non-empty and decodes it defensively;
`AgentServer` copies it from the plug-in's capabilities, and `RemotePlugin`
copies it into the tracker's view. The protocol version stays 1: the field is
optional and unknown fields are ignored.

`Session::pickInitialMarking` now takes the capabilities and an error string.
Its rule is simple:

- an empty `initials` list means "no restriction", so every initial marking is
  a candidate, exactly as before;
- otherwise only the markings whose names the plug-in listed are candidates,
  and `runCounter_ % candidates.size()` rotates over them;
- an explicit `--initial` is a promise: if the plug-in cannot realise one of
  the requested markings, the run is aborted before `startRun`, with the
  requested name and the names the plug-in does offer in the detail; it is
  never silently replaced by another marking.

The simulated SUT advertises every initial marking of its model, so
`--simulate` and `eggembt agent-sim` keep the full rotation. The reference
agent `examples/agents/ref_agent.cpp` advertises `{"start"}`, which is the one
state its hand-written coffee machine can actually enter. A plug-in that does
not advertise anything is trusted as before; the capability is a promise, not
a proof, and a wrapper that ignores the name can still start the wrong state.

The tests cover the protocol round trip and the advertised list
(`tst_remote`), and four Session cases (`tst_session`): one advertised
marking is used on every run; no advertisement keeps the historical
round-robin over all markings; an explicit `--initial` outside the list aborts
with the offered names; and an empty intersection aborts before the SUT is
touched.

### Suite status

The build is clean with `-Wall -Wextra`. The suite is 19 CTest entries, 18
unit suites with 304 tests, and 43 CLI scenarios, all green. The new tests are
marked `DeepSeek V4.1 Flash`, as are the code and documentation changes. The
work is staged; commit and push remain Egge's.

### What remains open

The capability does not make a wrapper honest, and the import does not make
PNML expressive. Both limits are now stated in the user manual and in the
publication's application chapter. The temporal-logic item of §35 and the
state-space reduction sketched in §39 remain open.

## 42. Update: 28 November 2026 (DeepSeek V4.1 Flash)

### The request

Two items from Egge's TODO list, verbatim:

> 1. Expand the JSON file to have fields for the specification name and
> version. A field for the SUT version, too. This information should
> show on the reports.

> 2. Establish a new file, such as "eggembt-log.json", where each run
> and each campaign store a log entry, which includes the command line
> and a verdict for the run. Add a command line option to add a text in
> the log, such as "Test Manager: Phase 7 complete. New version of the
> SUT. Reusing 20% of the pheromones." The location of the log file
> shall be settable in the JSON specification.

They are one story: a result must be tied to the specification and the
product revision that produced it, and the management record must be
readable without replaying the engine's step log.

### The metadata

`Net` gained three strings: `specVersion`, `sutVersion` and `logFile`. The
JSON loader accepts the root-level keys `spec_version`, `sut_version` and
`log_file`; all three are optional, and an empty value is an error, because an
empty declaration looks present but says nothing. The values are free-form
(`"1.4"`, `"2026-11-28"`, `"build-4711"`); the tool does not parse them. The
writer preserves them, so `import` and the round-trip tests keep the record.

The reports carry them:

- `check` prints `Model  atm (specification 1.4, SUT build-4711)` and, when
  the model declares one, `campaign log: campaign.jsonl`;
- the campaign's `Testing` line repeats the suffix;
- the JSON report always emits `spec_name`, `spec_version` and `sut_version`,
  empty when undeclared, so the schema does not depend on the model;
- the campaign log repeats them in every entry, not only in the header, so a
  line stays meaningful when the file spans revisions.

`spec_name` is the model's `name`; it is emitted beside `model` so a reader
that starts from the JSON does not need a second lookup.

### The campaign log

The run log is the engine's replayable record: initial marking, every step,
outcome, dumps. The campaign log is a separate, management-facing diary in
`src/io/CampaignLog.{h,cpp}`. It is JSON Lines:

- a header with `type: "header"`, `format: "eggembt-log"`, version 1, the tool
  version, the UTC time, the specification name and versions, the command
  line and the notes;
- one `type: "run"` entry per finished run with the run number, outcome,
  management verdict, detail, event and input counts, dumps, new states and
  edges, duration, budget flag, coverage flag, stuck flag, reached errors and
  milestones, the good target and the notes;
- one `type: "campaign"` entry with the completeness, verdict, stop reason,
  run/fault/crash counts, wall time, coverage summary, warnings, notes and
  command line.

The run verdict is `pass` for completed, `finding` for an error reached,
`crash` for a SUT crash, `fail` for deviation, deadlock or livelock, and
`aborted` for infrastructure. The campaign verdict is `complete` or
`incomplete`. The header is written only when the file is empty; appending
checks the first line and refuses a file whose `format` is not
`eggembt-log` or whose version is not 1. The file is opened after the SUT is
ready, so a failed connection leaves no empty campaign behind, and the
progress callback appends each run as it finishes. The campaign entry is
appended before the console report.

The path comes from `--log-file FILE`, which overrides the model's
`log_file`; a relative model path is resolved against the model file's
directory. `--log-note TEXT` is repeatable and lands in the header and the
campaign entry. The command line is quoted with POSIX shell rules, so it can
be copied back into a terminal; the log is for humans and the record, not for
re-parsing.

### Tests

`tests/tst_runlogio.cpp` gained the campaign-log cases: a fresh header, one
run entry with the verdict, one campaign entry with the coverage, appending
without a second header, and refusal of a foreign first line.
`tests/tst_jsonnetloader.cpp` pins the three metadata keys and the empty-value
error. `cli_test.sh` has a `campaign-log` scenario: `--log-file`, `--log-note`,
the model's `log_file` (relative to the model), one header on append, and the
foreign-file refusal.

## 43. Update: 28 November 2026 (DeepSeek V4.1 Flash)

### The request

TODO item 3, verbatim:

> 3. Feature: Make it possible for eggembt to accept a new, modified
> version of the specification, to be identified with a different 
> version identification. A comparison with a previous version is to be done, whereupon
> the detected changes are to be reported. If the differences are small
> enough, enable the use of pheromones from an earlier version. (Motive:
> It may be useful to employ previous pheromones to avoid crashes or
> even detect that no such crash exists any longer.)

The item asks for three things: accept a version, compare it with the
previous one, and reuse the old pheromone when the difference is small
enough.

### The comparison

`src/model/NetDiff.{h,cpp}` walks the two nets by identifier, so declaration
order is irrelevant, and reports every place, transition, arc, marking,
strategy and metadata difference. A transition difference names the field
(kind, label, tracing, milestone, rare, crash, command, sync, error,
unpredictable, prelude/interlude, arcs). Marking differences name the
marking and the changed tokens, match mode, policy, hits, dump settings or
intentional flag. Metadata differences include the specification and SUT
versions and the campaign-log path.

The graph fingerprint is the existing `graphFingerprint`:
a 64-bit FNV-1a hash over the sorted lines for places (id and bound),
transitions (id and weighted normal and inhibitor arcs), and initial
markings (name and tokens). It deliberately ignores labels, kinds, target and
error annotations, the strategy, the metadata and the pheromone roles. Equal
fingerprints mean that every old edge and initial marking still exists; they
do **not** mean that the labels mean the same thing.

`eggembt diff OLD NEW [--json FILE] [--strict] [--no-color]` prints the two
sides, the fingerprint verdict and the change list. Differences are a result,
not a failure: the exit code is 0. The JSON form has `old`, `new` (name,
versions, fingerprint), `graph_compatible`, `identical`, `changes[]` and
`counts` per kind.

### Reusing the pheromone

`run NEW --previous OLD` loads OLD, prints the same comparison and warns when
the specification version did not change (both sides non-empty and equal).
`--reuse-log FILE` then reads the old run log and calls
`Session::restorePheromones` for each run. That method replays the run into a
**scratch** `CoverageDb`, so no state, edge, target phase or crash experiment
of the old campaign leaks into the new one. If the replay fits, the scratch
run is handed to `rebuildPheromones`; the deposits are scaled by
`--restored-pheromones` exactly as in a normal continuation. If the replay
diverges, the run is skipped and the console says which event no longer fits.
The summary is `Reusing pheromones from FILE: N of M run(s) replayed`, with
`K skipped` when some did not fit. The note is added to the campaign log.

The first reused run is the baseline for `--evaporate-restored-pheromones`;
later ones age the rebuilt teaching between runs. The scratch coverage means
no old target is known as matured, so no old target is spared by the merge
aging. The run log's header fingerprint is compared with OLD; a mismatch
warns that the file was not recorded against OLD and that only fitting runs
are reused. With `--no-ants`, the runs are still checked but no pheromone is
rebuilt, and the tool says so.

The fingerprint verdict in the console was originally worded "earlier
pheromone remains valid". The erroneous-edit experiment of §46 showed that
this is too strong: the graph can be structurally identical while a label
swap makes old runs diverge or, worse, leaves them replaying under the wrong
meaning. The wording is now "old pheromone is structurally compatible,
subject to replay", and the `NetDiff` comment says the same.

### Tests

`tests/tst_netdiff.cpp` covers identical nets, a label-only change that keeps
the graph compatible, metadata changes, structural changes and marking
changes. `tests/tst_session.cpp` covers the scratch replay: a fitting run
contributes pheromone but no coverage, a diverging run teaches nothing, and
the merge flags apply to `restorePheromones` as they do to `restore`.
`cli_test.sh` has `diff-and-reuse`: a label-only change is compatible and
reuses, a structural change is reported as changed, and `--reuse-log` without
`--previous` is a usage error.

## 44. Update: 28 November 2026 (DeepSeek V4.1 Flash)

### The request

TODO item 6, verbatim:

> 6. Command line options for merging the "bad" or "good" channel only.

### The channels

The rebuilt teaching has two independent channels. The good channel is
attract: milestone deposits, sought-target deposits and the attract laid on
the way back to a crash that is still `seeking`. The bad channel is repel:
the catastrophe lesson and its back-propagation. The off-target region is
derived from the graph, not from the log, so no merge flag changes it.

`SessionConfig` gained `restoreAttract` and `restoreRepel`, both true by
default. The CLI flags are `--merge-good-only` (repel off) and
`--merge-bad-only` (attract off). They are mutually exclusive; giving both is
a usage error. They apply to both a continued `--log` (`restore`) and a
`--reuse-log` from an older specification (`restorePheromones`). The console
`Guidance` block ends the restored-pheromone line with
`channels: good and bad`, `good only (--merge-good-only)` or
`bad only (--merge-bad-only)`, and the JSON report always emits
`merge_channels` with `good-and-bad`, `good-only` or `bad-only`.

The crash nuance is deliberate. A crash that is still `seeking` normally
deposits attract on the way back to its site; with `--merge-bad-only` that
attract is left out, so the same run falls through to the catastrophe repel
and the bad channel still learns to avoid the site. With `--merge-good-only`
the catastrophe repel is left out and the old goals remain. The flags choose
what is remembered, not what is true.

### Tests

`tests/tst_session.cpp` (`testAMergeCanRebuildOneChannel`) pins four cases:
good-only keeps a milestone's attract, bad-only drops it; good-only drops a
catastrophe's repel, bad-only keeps it; the same for a seeking crash's attract
and its fall-through to the catastrophe; and `restorePheromones` inherits the
flags. `cli_test.sh` has `merge-channels`: the help text, the mutual
exclusion, the console line, the JSON key and the reuse path.

## 45. Update: 28 November 2026 (DeepSeek V4.1 Flash)

### The request

TODO item 7, verbatim:

> 7. Feature: Sometimes there will be a sequence of events leading to
> the actual working of the system. The transitions can be labelled as
> "prelude", and are to have no effect on the pheromones. (This may have
> a brearing on the corridor in the fork benchmark.) A similar
> phenomenon inside the system can have an "interlude" label with the
> same effect.

### The marker

`Transition` gained `pheromoneRole`, one of `Normal`, `Prelude` or
`Interlude`; `suppressesPheromone` is true for the last two. The JSON keys
are `"prelude": true` and `"interlude": true`. Both must be booleans, and
carrying both is a modelling error. The writer preserves the role, and
`NetDiff` reports a role change.

The effect is on teaching, not on exploration:

- the step still fires, still counts as coverage and still reports a
  milestone;
- `AntColony::pheromoneEdge` is false for the edge, so `deposit` skips it as a
  deposit site (the backward walk continues through it, so a lesson behind a
  prelude corridor still reaches the meaningful edges);
- the edge does not extend the (marking, T-suffix) cascade, so the pair it
  would arrive under is the current one;
- the live run does not push the step into the trace and does not lay the
  milestone pair deposit;
- the rebuilt run (`rebuildPheromones`) skips the step in the same way;
- the catastrophe way-in price counts only ordinary controllable steps, and
  an unpredictable prelude/interlude step cannot flatten the price;
- a withheld rare input remembers its transition, so a prelude/interlude rare
  input is excluded from the way-in count when it is finally sent.

The step is still part of the graph and the oracle; the marker only says
"do not learn this piece of boilerplate".

### Tests

`tests/tst_session.cpp` (`testPreludeAndInterludeStayOutOfThePheromone`) pins
both roles: the step is covered but no edge or pair pheromone is laid; a live
campaign still reports the milestone; a prelude catastrophe is flat 3.0; an
interlude keeps the ordinary way-in price on the preceding step and leaves
the interlude edge at zero. `cli_test.sh` has `prelude-and-interlude`: a
prelude milestone is reported, an interlude passes `check`, the two keys are
mutually exclusive, and `diff` reports the role.

## 46. Update: 28 November 2026 (DeepSeek V4.1 Flash)

### The request

TODO item 8, verbatim:

> 8. Regarding the feature described in item 3: Create a test, where an
> erroneous edit has been done to, say, the ATM example. (E.g. The order
> of password and card-in has been swapped. Preferably something less
> critical.) Even if the SUT accepted the change, examine what happens
> regarding the pheromone usage. Note that it is the responsibility of
> the specification writer and programmer to ensure that regardless of
> the order of events occurring, there is always some sort of
> semantics. Our tool can only do what it is designed to do. (I.e.
> technically there is no problem about any order of {
> card-in, password }, but the semantical level is above it.)

### The experiment

The test is the `erroneous-edit` CLI scenario. It copies `examples/atm.json`,
makes two erroneous label swaps, records a four-run log against the original
at `--sim-seed 5`, and reuses that log against each edited model with
`--previous` and `--reuse-log`.

The first swap is sequential: `card.read` (on `card_read`) and `pin.accepted`
(on `pin_ok`). The graph fingerprint is unchanged and `diff` reports two
transition changes. The old runs that observed `card.read` at the reading
marking no longer fit, because the new specification has `pin.accepted` there.
The result is:

```
Reusing pheromones from atm-old.jsonl: 2 of 4 run(s) replayed, 2 skipped
```

The event replay caught the part of the semantic error that the old runs
actually exercised. This was not the original expectation of the test plan:
the plan assumed that a label-only change would replay wholesale because the
graph fingerprint ignores labels. The replay checks observations, not only
the graph, so it is stronger than the fingerprint. The journal records the
correction.

The second swap is concurrent: `withdraw.request` (on `request_withdrawal`)
and `card.return` (on `return_card`). Both transitions are enabled in the
marking `authed`, so both labels remain possible there. The graph is
unchanged and every old run fits:

```
Reusing pheromones from atm-old.jsonl: 4 of 4 run(s) replayed
```

The second edit is semantically wrong: the withdrawal input now returns the
card and the return input requests a withdrawal. The tool cannot see it,
because the state has both labels and the replay only checks possibility, not
which transition should carry which label. This is the caveat item 8 asks
for: structural compatibility is not semantic compatibility, and the
specification writer and programmer remain responsible for the meaning and
the order of the labels. The SUT "accepted" the change in the sense that the
simulator follows the model; the point is not that the SUT rejected it.

### What the test pins

`cli_test.sh` asserts the comparison (`reachability graph: unchanged`, both
transition changes), the recorded log, the `2 of 4` result with the
`no longer fits` warning, the `4 of 4` result for the concurrent swap, and
the absence of a skip warning there. The test is deterministic at seed 5 and
four runs; the exact counts were checked three times.

The console wording was adjusted after this experiment: "earlier pheromone
remains valid" became "old pheromone is structurally compatible, subject to
replay", and the `diff` help says that `run` still checks each old run event
by event. The `NetDiff` comment now states the limit explicitly.

## 47. Update: 28 November 2026 (DeepSeek V4.1 Flash)

### The publication

`publication/kettunen2026.tex` gains Section 8, *Test strategy
considerations*, between the application chapter and the parameter tables.
It is deliberately about the boundary of the tool:

- the specification is the oracle and its author owns the semantics;
- coverage is a property of the reachability graph, not a proof about the
  SUT;
- targets, errors and the off-target region are modelling decisions;
- structural compatibility and semantic compatibility are different
  questions; the ATM label-swap experiment shows both sides;
- one-channel merges are a strategy decision, not a correctness switch;
- prelude and interlude are claims about what is boilerplate;
- the campaign record ties a verdict to a specification and a SUT;
- budgets, seeds and run shape are part of the strategy;
- a short checklist closes the chapter.

The introduction's roadmap names the new section. The draft date is
28 November 2026 and the product version is `v0.0.9`; the abstract,
application chapter and implementation section were updated. The publication
README says `v0.0.9`. TeX Live is still unavailable, so the PDF was not
rebuilt and no successful compile is claimed.

### The user manual

`userdoc.md` gained the practical side:

- §2.3 documents `spec_version`, `sut_version`, `log_file`, `prelude` and
  `interlude`;
- §7.3 documents the merge channels and the seeking-crash nuance;
- §8.1 lists `diff`;
- §8.3 lists `--previous`, `--reuse-log`, `--log-file`, `--log-note`,
  `--merge-good-only` and `--merge-bad-only`;
- §8.8 documents the campaign log and the metadata, with a real capture;
- §8.9 documents `diff`, `--previous`, `--reuse-log` and the ATM experiment;
- §8.4's workflow and §10.1/§10.2/§10.5 mention the metadata, the campaign
  log, the channels and the new JSON keys;
- the glossary gained campaign log, specification/SUT version, structural
  compatibility, merge channels and prelude/interlude;
- Chapter 13, *Test strategy considerations*, collects the decisions and the
  checklist in the manual's voice.

### Version and suite

`src/Version.h` is `v0.0.9`, `cli_test.sh` expects it, and `INSTALL.md`,
`publication/kettunen2026.tex` and `publication/README.md` agree. The suite
is 20 CTest entries: 19 unit suites with 320 tests and 49 CLI scenarios, all
green. The new unit suite is `tst_netdiff`; the new CLI scenarios are
`campaign-log`, `diff-and-reuse`, `merge-channels`, `prelude-and-interlude`
and `erroneous-edit`.

### What remains open

All eight items of the current `TODO.md` are implemented and documented.
The remaining work is Egge's: build the publication with TeX Live, review the
new chapter, commit and push. `TODO-suggestions-by-AI.md` records the
machine's suggestions and the caveats that did not become code. `TODO.md~`
was not touched.

## 48. Update: 30 November 2026 (DeepSeek V4.1 Flash)

### The rewritten TODO and the version

Egge rewrote `TODO.md` on 29 November with three items: the `"fixed"`
transition annotation, the Plain Old Telephone System as the big
specification test, and the contributed file-server lock model in the
standard tests. The branch is `v0.1.0`; `src/Version.h` follows it, and
`cli_test.sh`, `INSTALL.md`, `publication/kettunen2026.tex` and
`publication/README.md` agree.

### Fixed claims

`Transition` now carries `std::optional<FixedClaim>`, where a claim is
either plain (`true`) or a list of references. The loader accepts `true`,
one string, an array of strings, or several `"fixed"` keys on the same
transition; it rejects an empty reference and refuses `"fixed"` together
with `"crash"`, since one says the bug is gone and the other predicts it is
still there. The writer emits `"fixed": true` for a plain claim and one
`"fixed": "<ref>"` key per reference.

The repeated-key form needed a JSON change. `JsonValue` now keeps duplicate
object members: the parser appends with `add()`, `find()` returns the last
match, and `set()` collapses duplicates. This is a small, local exception to
the map-like reading of objects, made because the specification format itself
uses repetition.

A spontaneous death is attributed to `"t:<transition id>"`; if that
transition has a fixed claim, the run records a `FixedDisproof`. The console
prints `fixed disproved` under the run and a **Fixed claims disproved** table
after the coverage; the run JSON always carries `fixed_disproved`, empty when
nothing was refuted. A predicted crash or an error marking is that
prediction's evidence, not a refutation of a fixed claim, so only the
spontaneous attribution counts. A clean run never proves the repair.

The first attempt at the restored report exposed a gap: the crash
attribution was in the run log and was used to rebuild the crash experiment,
but it was not adopted into the restored `RunRecord`, so `report` could not
re-derive the disproof. `CoverageDb::adoptCrashAttribution` now copies it
during replay, and `tst_session` checks the restored record as well as the
live one.

### The crash/fixed swap

`NetDiff` gained the change kind `CrashFixedSwap`. It fires only when BOTH
annotations change and each side names one of the two: a crash prediction
removed without a fixed claim (or the reverse) remains an ordinary edit. The
graph fingerprint ignores both annotations, so the fingerprint cannot see the
swap; the comparison needs the previous specification to know what the
transition used to predict. The console prints a prominent warning before
the change list, the JSON carries `"crash_fixed_swap": true`, and
`run NEW --previous OLD --reuse-log LOG` refuses with exit code 2. Merging
would put the colony on both sides of the same statement: the old pheromone
teaches a catastrophe, the new claim says it is gone.

### The POTS specification

`examples/pots.json` models the Plain Old Telephone Service as four
asynchronous process groups: SSI (subscriber signalling, incoming), CCI
(call control, incoming), SSO and CCO for the outgoing side. Local states
are places; the messages between the processes (`msg_setup`, `msg_iam`,
`msg_release`, ...) are places of their own, so the handshakes are
asynchronous. The subscriber side is driven by `pots.off_hook`,
`pots.digit`, `pots.answer` and `pots.busy`; `pots.on_hook`,
`pots.timeout_setup` and `pots.timeout_answer` release or time it out. The
target markings are `talking` and `busy`; the timeout segments feed two
error markings, `pots_error` and `pots_no_answer`. The transition
`cci_release_ack` carries `"fixed": "#pots-42"` as a worked example of the
new annotation.

The model has 34 places and 22 transitions. `check` explores 35 states and
43 edges with no deadlocks and no terminal livelocks. The first version fed
both timeout paths into one error place, and the campaign could not justify
both timeout transitions separately; splitting the answer timeout into its
own place and error marking fixed that, and the simulated campaign then
covered 22/22 transitions in three runs, reaching `pots_error` in the first
and `pots_no_answer` in the third. The campaign is in `cli_test.sh` with
`--sim-seed 5`, together with a JSON check that a clean run reports an empty
`fixed_disproved`.

### The contributed file-server test

`contrib/file-server-locks.json` is a lock-contention model: two clients,
two file locks, an intentional `fs-hung` deadlock and the good target
`all-done`. `examples/agents/file-server-agent.cpp` is its SUT agent. CMake
now builds `file-server-agent` and passes its path to the CLI test as
`FILE_SERVER_AGENT`; the `file-server-locks` scenario checks the model
(13 places, 12 transitions, one deadlock) and runs the agent until the good
target is reached (two runs in the recorded cases, 7 of 12 transitions and
both intentions). The agent's `PluginCapabilities{false, false, 10}` produces
a harmless `-Wmissing-field-initializers` warning; the code is the
contribution's and was not rewritten.

### Publication and manual

The publication is dated 30 November 2026 and names `v0.1.0`. The
annotation table gains `fixed(t)`, the abstract mentions fixed claims, the
application ladder lists the POTS (34 places, 22 transitions, the two
outcomes and the two timeout errors) and the contributed lock model, and the
strategy chapter gains *Crash, fixed, and the direction of a merge*. That
subsection states the one-sided disproof, why the fingerprint cannot see the
swap, and why the merge is refused. The checklist gains the comparison and
the refusal rule.

`userdoc.md` documents the key in §2.3, the POTS in §2.4, the disproof in
§6.7, the swap and the refusal in §8.9, the new console table and JSON keys
in §10.1 and §10.2, the merge rule in §13.6, and three glossary entries. The
existing user-written acknowledgement of Gemini, Kimi and Copilot is
preserved. The manual's historical campaign-log capture still says
`v0.0.9`; it is real output from that version and was not rewritten.

### The suite

The suite is 20 CTest entries: 19 unit suites with 327 tests and 53 CLI
scenarios, all green. The new CLI scenarios are `pots`,
`file-server-locks`, `fixed-claim-disproof` and `crash-fixed-swap`. The unit
tests cover duplicate JSON members, all fixed forms and their validation, the
crash/fixed diff kinds and flags, the disproval and its restored record, and
the writer round-trip of `pots.json`.

### What remains

The work of the rewritten `TODO.md` is implemented and documented. The
remaining work is Egge's: review the POTS model and the contributed code,
build the publication with TeX Live, and commit and push. `TODO.md~` and the
deleted 600 dpi figures were not touched.

## 49. Update: 1 December 2026 (DeepSeek V4.1 Flash)

Egge rewrote `TODO.md` after the `v0.1.0` push and added two items while the
first four were being implemented. The branch is `v0.1.1`; the six items are
implemented, tested, documented and published below.

### Change declarations

`Place`, `Transition` and `NamedMarking` now carry a `ChangeMark`
(`None`, `Added`, `Modified`). The JSON loader accepts `"added": true` and
`"modified": true`, rejects both on one element with a `mutually exclusive`
error at the key's JSON path, and warns about unknown keys as before. The
writer emits the key only when the mark is set, on initial markings as well,
so a write/reload round-trip keeps the declaration.

The declarations are metadata. They are not in the graph fingerprint and
change no token game, coverage or pheromone. `NetDiff` reports them as
ordinary element details: a changed declaration is
`annotation none -> modified` on the element's `~` line, and a declaration on
a newly added element is appended to its `+` line as `declared added`.
`toString(ChangeMark)` gives the stable words `none`, `added` and `modified`
for both the console and the JSON. The PNML writer keeps the declarations in
its place/transition comments and in the toolspecific block, like the other
eggembt-only annotations.

### Incomplete markings

`MatchMode` gained `Incomplete`, accepted as `"match": "incomplete"`. The
listed places must hold exactly the given counts and every unlisted place is
ignored. `Semantics::matches` implements it as an equality on the listed
places; the ordinary exact and covers rules are unchanged. Initial markings
remain complete and their `match` is still ignored with a warning. The loader
now warns about any non-exact marking without tokens (`covers` or
`incomplete`), because both would match every marking.

The distinction matters: `incomplete` is stricter than `covers` on the listed
places (counts are exact, not lower bounds) and freer than `exact` elsewhere.
The CLI scenario `change-annotations` proves both sides on a small net whose
target names one place while a spare place still holds a token; adding a
second token to the named place stops the match.

### The Petri net view

`explore MODEL --net-dot FILE` writes the specification as Graphviz: places
are circles (with a declared bound), transitions are boxes (dashed for
observable, dotted for internal), arcs carry their weight, and inhibitor arcs
are dashed with the circle arrowhead. `report MODEL --log FILE --net-dot
FILE` writes the same net with the campaign's coverage database: a place is
dark green when at least one visited marking held a token, a transition is
dark green when its definite hit count is positive, arcs follow their
transition, and never-visited elements are grey. `explore` leaves the net
white. The existing `--dot` remains the reachability-graph view.

`writeNetDot` builds one attribute list per arc; the first draft emitted
`color` twice and contained a `seekp(-1)` no-op, both removed before the
build. The CLI tests check the element counts on the long-running net
(137 circles, 138 boxes) and the green/grey colouring on the ATM campaign.

### The long-running contribution

`contrib/long-running.json` did not load. Three place ids occurred twice
(`st_ingest`, `st_scan1`, `st_recon1`) and 30 `ack_*` places that the arcs
already named were missing. The repair renames the second copy of each
duplicate to the first acknowledgement place of its chain
(`ack_ingest`, `ack_scan1`, `ack_recon1`) and appends the 30 missing places.
The file now has 137 places, 138 transitions and 408 arcs; `check` explores
32,252 states and 43,002 edges with no deadlock and no terminal livelock.

`examples/agents/long-running-agent.cpp` is built as `long-running-agent`
and its path reaches the CLI test as `LONG_RUNNING_AGENT`. The agent needed
two mechanical updates for the current API: `PostMortem::stack` became
`stackText`, and `runNumber_ = ++runNumber_` became `++runNumber_`. Its
`PluginCapabilities` aggregate became explicit field assignments, removing
the missing-initializer warning. The three modes behave as the model's two
crash gates say: `both-fixed` completes, `both-crashes` dies at
`t:enter_v2`, and `v1-fixed` completes because only the second gate still
crashes.

The standard scenario checks the static graph, the net drawing, and one run
per mode. A 20-run `both-fixed` campaign was also run by hand: it covered
138/138 transitions and 137/137 places but only 2 % of the 32,252 states in
20 runs, in about 50 seconds. That result is recorded here, not asserted in
CTest; the static graph and the one-run modes are the regression guard.

### Publication

TeX Live is installed at
`/usr/local/texlive/2025/bin/x86_64-linux/pdflatex`. The earlier rounds were
wrong to say it was absent on this machine; it was simply not on `PATH` and
was not searched for. The publication was rebuilt with that binary (pdflatex,
bibtex, pdflatex twice) and the PDF is a real compile: 33 pages, dated
1 December 2026, product version `v0.1.1`.

The source now defines the incomplete match relation
$M\models_{\mathsf{incomplete}}A \iff \forall p\in\operatorname{dom}(A):
M(p)=A(p)$, adds `added`/`modified` to the annotation discussion, states the
colouring rule of both Graphviz views, and lists the long-running model in
the application ladder (137 places, 138 transitions, 32,252 states, 43,002
edges). The symbol table maps the new declarations and drawings to their
source. Two overfull boxes from the long file paths were removed with the
`url` package and `\emergencystretch=1em`; the final log has no overfull box.

### Tests and documentation

The suite is 20 CTest entries: 19 unit suites with 331 tests and 55 CLI
scenarios, all green. The new CLI scenarios are `change-annotations` and
`long-running-contribution`; `explore` and `inspection` gained `--net-dot`
checks. The unit tests cover the change marks in the loader, writer, diff and
PNML paths, and the incomplete match relation in the engine.

`userdoc.md` documents `incomplete` and the declarations in §2.3, the diff
details in §8.9, the two drawings in §3.2 and §10.5, the `--net-dot` option
in §8.3 and the long-running net in the exploration note. `README.md` has
the v0.1.1 section; `TODO-suggestions-by-AI.md` has the appended round with
the important advice marked. The product version is `v0.1.1` in
`src/Version.h`, `cli_test.sh`, `INSTALL.md`, `publication/kettunen2026.tex`
and `publication/README.md`.

### What remains

Egge's review, commit and push. The untracked `publication/svg-inkscape/`,
`TODO.md~`, the deleted 600 dpi figures and the user's modified `TODO.md`
were not touched. The duplicate `sdf` file was not touched either.

## 50. Update: 2 December 2026 (DeepSeek V4.1 Flash)

The branch is `v0.1.2`; Egge's five items are implemented, tested,
documented, and published below. The previous release was `935aaaf`
("Incomplete markings and zero-entry support.").

### Millisecond timing

`RunReport::durationMs` and `CampaignReport::wallMs` are now fractional
milliseconds measured from `std::chrono::steady_clock`, not tenths of a
second. The console passes every duration through `formatMillis`: three
decimals below 1 ms, two below 10 ms, one below 1000 ms, and whole
milliseconds above that. The `Time` block, the per-run lines, and the test
expectations use the same helper, so a fast run reads `0.421 ms` or `25.4 ms`
and never `0.0 s`. The JSON report and the campaign log keep the fractional
`duration_ms` and `wall_ms`; the change is in precision, not in the clock's
meaning, and the event-rate figure is derived from the same measurements.

### The debugger agent

`examples/agents/gdb_agent.cpp` is a working agent that runs an unmodified,
possibly optimised SUT under gdb. It speaks the ordinary plug-in protocol on
stdin/stdout, so `eggembt run --agent "gdb-agent ..."` needs no new transport.
The model's labels map to breakpoints (`--observe coffee.served=brew_coffee`)
and to terminal input lines (`--input coin=coin`); each breakpoint stop is an
`Observed` event, and gdb's signal stop is a `Died` event.

Three details were necessary, and each is recorded in a comment:

- `-gdb-set mi-async on` is mandatory. Without it, gdb stops reading its
  machine interface while the inferior runs, and `-exec-interrupt` is never
  processed.
- A breakpoint does not `continue` inside gdb's breakpoint commands: that
  blocks the MI loop. The stop is pushed as an event, and a dedicated driver
  thread issues the resume.
- The SUT's stdin is a pty, because a debugged program that waits for input
  must see a terminal, not a closed pipe. Inputs are written when the
  tracker's `stimulate` arrives.

A crash post-mortem uses `-stack-list-frames` for the textual stack and
`gcore` for a real core file. The core is a genuine file that gdb can reopen;
it is not a snapshot pretending to be one. The demo in `examples/gdb` is
built with `-O2 -g` on purpose: the breakpoints, not source annotations,
produce the events. The limits are stated with the agent: function-entry
breakpoints survive optimisation best, a fully inlined function may have no
breakpoint location, gdb must be installed and allowed to trace its own
child, and a debugger-driven run is slower than instrumentation. The
`debugger-agent` CLI scenario covers the events, a SIGSEGV, crash
attribution, the stack text, and a core that gdb reopens; it is skipped with
a message when gdb is absent.

### MariaDB run logs

The run log is no longer necessarily a file. `--log`, `report --log`,
`compare`, and `--reuse-log` accept

    mariadb://[user[:password]@]host[:port]/database[/log][?socket=PATH]

The database is required and the log name defaults to `default`; `?socket=`
selects a Unix socket. `src/io/RunLogUrl.{h,cpp}` parses the grammar
(percent-decoding, IPv6 hosts, a strict port range, an unknown-parameter
error) and builds a display name with the password removed.
`src/io/MariaDb.{h,cpp}` is a small client around libmariadb, compiled to a
stub when the library is absent; files then work exactly as before.

`RunLogIO` dispatches on the scheme, so one reader and one writer serve both
backends. The writer creates two tables on first use: `eggembt_logs` (name,
format, format version, graph fingerprint, creation time) and
`eggembt_runs` (log name, sequence, initial marking, outcome, detail, note,
crash attribution, the full `run_json`, and a timestamp). The queryable
columns answer the real-world questions in SQL, while the reader still
replays exactly the JSON the file backend stores; the two backends cannot
drift. A different model fingerprint is refused, as with a file. A log that
does not exist yet is distinguished from a read error by
`RunLogReadResult::missing`, so `run --log` creates a fresh database log while
`report` says clearly that the named log does not exist. Passwords are
redacted from every message, including the `EGGEMBT_LOG` a command hook sees.

`tests/mariadb_test.sh` starts a private `mariadbd` in a temporary directory,
so it needs no system database and leaves nothing behind. It runs only when
CMake found libmariadb and the server tools. Its ten checks cover the schema
and queryable rows, valid stored JSON, continuation, `report`, `compare`,
`--reuse-log`, password redaction, a fresh log, a wrong model, and the error
paths. The unit suite gained `mariaDbUrlParsing` for the pure parser and the
redaction.

### The Oxford comma

The living documents now use the Oxford comma: `README.md`, `userdoc.md`,
`INSTALL.md`, `docs/PLUGIN_PROTOCOL.md`, `publication/README.md`, and
`publication/kettunen2026.tex`. Lists of three or more items take the comma
before the coordinating conjunction; pairs do not. Egge's blockquotes are
untouched, because they are his text verbatim. The new writing in this
journal and in `TODO-suggestions-by-AI.md` follows the same rule.

### The publication's stochastic claim

The old sentence presented the heuristic as a stochastic process "on the
graph" without saying what was random. The introduction now says plainly
that the heuristic is a randomised search over walks, and a new paragraph
after the choice rule defines the objects: a walk `X_0,...,X_L` with a start
distribution and a transition kernel `Pr(.|s)` modulated by the pheromone
field, and the field process `F_n` updated by arrival, deposits, and
evaporation. The joint process `(F_n,X_0,...,X_L)` is the Markov chain; the
field alone is Markov; the visited markings alone are generally not, because
the accumulated field modulates them. That is the precise sense in which the
heuristic is stochastic. The PDF was rebuilt with TeX Live 2025 (pdflatex,
bibtex, pdflatex twice) and is now 34 pages.

### Tests and documentation

The suite is 21 CTest entries when the MariaDB tools are present: 19 unit
suites with 332 tests, `cli_test.sh` with 56 scenarios, and the MariaDB
backend test with 10 checks. All 21 entries passed; the full run took 93.7
seconds on this machine, with the pheromone benchmark at 42.7 seconds and the
CLI suite at 38.7. `cmake --install` now installs `gdb-agent` on POSIX beside
`eggembt` and `ref-agent`.

`README.md` has the v0.1.2 section. `userdoc.md` documents the millisecond
format, the debugger agent in §6.7 and §8.2, the MariaDB URL in §4, §8.3,
§10.5, and the glossary, and its §10.1 output block is a fresh real run.
`INSTALL.md` names the optional libmariadb and gdb, the three installed
programs on POSIX, the 21 test entries, and the MariaDB troubleshooting.
`docs/PLUGIN_PROTOCOL.md` points agent authors to the debugger agent. The
product version is `v0.1.2` in `src/Version.h`, `cli_test.sh`, `INSTALL.md`,
`publication/kettunen2026.tex`, and `publication/README.md`.

### What remains

Egge's review, commit, and push. `TODO.md~`, `SIGNATURE-AND-TIMESTAMP.md~`,
the deleted 600 dpi figures, the untracked `publication/svg-inkscape/`, and
the duplicate `sdf` were not touched.

## 51. Update: 3 December 2026 (DeepSeek V4.1 Flash)

Egge answered the four open questions in `TODO.md` and added a fifth item:
`gdb-agent` stays installed by default, the database backend gets a
maintenance command, one label may have several breakpoint locations, gdb
commands may inspect or modify the SUT, and the 56-scenario CLI suite is
fine as long as it stays under ten minutes. Item 2 asks for a gdb command
sequence at a breakpoint, with its stdout and stderr in the run log. The
branch is `v0.1.3`, the parent commit is `fc8b747` ("GDB support in agents.
MariaDB backend."), and the product version is now `v0.1.3`.

### Several breakpoints for one label

`gdb-agent` used to keep `std::map<label, location>`. The options now hold a
vector of pairs, so repeated `--observe LABEL=LOCATION` are all kept. Startup
inserts every candidate and counts the successes per label. A candidate that
gdb cannot resolve is a warning when another candidate for the same label
resolved; it is fatal only when none did. This is the optimiser case Egge
named: a function and a source line may not share a breakpoint. A warning
still names the label, the location, and gdb's answer, which closes the old
suggestion about unresolvable breakpoints. A `--command` whose label has no
`--observe` is rejected while parsing the command line, before gdb starts.

### Commands at a stop, and the event note

`--command LABEL=GDB-COMMAND` is repeatable and appends to a per-label
sequence. The parsing splits at the first `=`, so the command text itself may
contain `=` and spaces. At a breakpoint the reader thread no longer pushes the
`Observed` event immediately: it records the label and wakes the driver
thread, which already owns every `-exec-continue`. The driver takes the
post-mortem mutex, runs the label's commands in order, and captures gdb's
`~` (console) and `&` (log) streams as the command's stdout and stderr. The
`@` stream remains the inferior's terminal output. The event is pushed only
after the sequence, with the captured text as its `note`; then the driver
resumes the inferior. Commands may therefore inspect and modify the stopped
program (`print credit`, `set var credit=42`), and they cannot race a
post-mortem. Quiescence is suppressed while the stop is being handled, so a
slow `bt` or `gcore` cannot turn a breakpoint into a false "SUT went silent".

The note is a new optional field on `SutEvent`. It travels in the event
message of the plug-in protocol (`"note"`), through `AgentServer` and
`RemotePlugin`, into `CoverageDb`, and out through both run-log backends: the
file writer puts it in the event object, and the database writer keeps it in
the full `run_json` row. The tracker never reads it for coverage, belief, or
a verdict, so replay stays exactly as deterministic as before. A unit test
round-trips the protocol field and the JSON-lines event; the new
`debugger-agent-commands` CLI scenario drives the coffee machine with one
bogus and one real location for the same label, then runs `print credit`,
`set var credit=42`, and `print credit` at the real breakpoint and checks
`$1 = 1` and `$2 = 42` in the event note.

### The `logs` maintenance command

`eggembt logs URL [--delete] [--json FILE]` is the database maintenance
surface Egge asked for. `RunLogIO` gained `listRunLogs()` and
`deleteRunLog()`; both reuse the existing URL parser and client. The listing
joins `eggembt_logs` to `eggembt_runs` to show each name's run count beside
its creation time and graph fingerprint, and a database whose schema was
never created is an empty list rather than an error. A log named in the URL
narrows the listing. `--delete` requires that explicit name: `RunLogUrl` now
records `explicitLog`, so a URL that omits the log (and therefore means
`default`) cannot delete anything. Deletion removes the log row and lets
`ON DELETE CASCADE` remove its runs; a missing log exits 2, a connection or
schema failure exits 3. `--json FILE` writes the listing, or the deleted name
and run count, for scripts. `tests/mariadb_test.sh` gained two checks: one
lists the logs and filters by name, and one deletes a populated log, verifies
that the cascade removed its runs, and refuses both the implicit default and
a missing name.

### Tests and documentation

The suite is 21 CTest entries: 19 unit suites with 332 tests, `cli_test.sh`
with 57 scenarios, and `mariadb_test.sh` with 12 checks. All 21 entries
passed in 67.2 seconds on this machine; the CLI suite took 27.6 seconds and
the database test 2.6. The new unit assertions are in `tst_remote` (protocol
note) and `tst_runlogio` (event note and `explicitLog`); they do not add a
test executable, so the unit count stays 332.

`README.md` has the v0.1.3 section and the `logs` line in its synopsis.
`userdoc.md` documents repeated `--observe`, `--command`, the event note, and
the maintenance command in §8.2, §8.3, and §10.5. `INSTALL.md` names the new
options, the `logs` command, and the 57-scenario suite.
`docs/PLUGIN_PROTOCOL.md` documents the optional `note` field and states that
it is evidence, not semantics.

### The publication

Egge updated `publication/kettunen2026.tex` and its PDF before this round: a
new section heading for the ant example, two paragraphs on rare transitions
as a temporary process move, and Appendix I with the timestamp and signature
record. Those changes were kept. The version and date references now say
`v0.1.3` and 3 December 2026, and a new subsection in the implementation
chapter places the debugger agent, the per-event note, the MariaDB backend,
and the `logs` command with respect to the formal model. The PDF was rebuilt
with TeX Live 2025 (pdflatex, bibtex, pdflatex twice) and is now 35 pages.
The build succeeds; the only overfull boxes are a few lines inside Egge's
verbatim Appendix I, which were left untouched.

### What remains

Egge's review, commit, and push. `TODO.md~`, `SIGNATURE-AND-TIMESTAMP.md~`,
the lock file, the duplicate file-server source, and the untracked
`publication/svg-inkscape/` were not touched.

## 52. Update: 4 December 2026 (DeepSeek V4.1 Flash)

Egge's comment asks whether yesterday's items 1--2 were covered. They were:
the spontaneous-crash attribution and the fixed-claim refutation were
implemented, tested, documented, and committed in `v0.1.3` as `b2a51fb`
("List MariaDB logs. Give gdb a command."). This round implements the new
`TODO.md` items 3--9.

### One run or a campaign

`eggembt run` now performs exactly one run, and `eggembt campaign` performs
the repeated search. Both commands share `runCommand`; `cmdRun` sets
`maxRuns = 1`, and a different `--max-runs` is a usage error that says
`eggembt run is a single run; use eggembt campaign for a campaign`.
`cmdCampaign` keeps the old default of 20 runs and the old campaign report.
The two command help texts differ only where the run limit differs. Every
multi-run invocation in `cli_test.sh` and `tests/mariadb_test.sh` was moved to
`campaign`; `run` remains for single encounters and for the argument-validation
cases. The dispatcher, the usage synopsis, the README, `INSTALL.md`,
`userdoc.md`, and the publication's workflow all name the split.

### Quiescence instead of SUT deadlock

The run-time outcome formerly called `deadlock` is now `quiescence`
(`RunOutcome::Quiescence`). The change is deliberately narrow: the model's
own deadlocks, `--deadlock-policy`, the `deadlocks:` line of `check`, the
`explore` analyses, and the graph terminology keep the word, because there it
is a property of the specification. Old run logs that say `"deadlock"` parse
as the new outcome, so replaying a v0.1.3 log still works. `--dump-on-deadlock`
is accepted as an alias for `--dump-on-quiescence`; the help names it as an
alias rather than as a second option. The loader's no-target warning now says
that every specification deadlock will end a run as quiescence. The report,
campaign log, JSON, console, exit-code text, glossary, and tests follow the new
word. The reason is Egge's: the tool observes silence, not a proven deadlock,
and the model's agreement narrows the belief but does not prove the cause.

### Transition visits and firing intervals

Every certainly credited transition visit now travels with an event interval.
The tracker records the time from the event that last moved the SUT to the
event that identified the step, and `TransitionTiming` carries the transition,
the milliseconds, and a `measured` flag. The flag is false when the visit was
credited without an event clock: a silent step resolved only by a settle, a
replay, or the first event of a run. The interval includes transport,
scheduling, and the timer grain, so it is an upper bound on firing time, not a
profiler sample; the documentation says so in those words. Timeline identity
layers (quiescence) leave the interval unmeasured.

`RunLog` stores the list as `timings`; `RunLogIO` writes and reads it in the
JSON-lines format, and a log without the key is still valid. The MariaDB
schema gains `eggembt_transitions`, one row per run and transition with
`visits`, `measured`, `total_ms`, `min_ms`, and `max_ms`, keyed by
`(log_name, seq, transition_id)` and cascading with the run. `logs URL
--transitions` prints the sums; a log named in the URL limits the query, and a
URL without a log sums every log in the database. `--json FILE` writes the
same numbers for scripts. The weekly-report use case is a `GROUP BY` over the
table, and the command exists so that it does not require an SQL client.

### The debugger's deaths

`gdb-agent` now labels a death by kind. A signal stop becomes a `Died` event
with a label such as `SIGSEGV (Segmentation fault)`; a normal exit says
`process exited with code N`, an exit by signal says `process exited on
SIG...`, and an unrecognised stop reason still becomes `Died` with the reason
instead of leaving the session waiting. The event's note keeps gdb's full
stop record: reason, signal, meaning, core field, exit code, and breakpoint
number. The session already put the death label into the outcome detail, so
the console report, the JSON report, and the run log now all carry the kind of
crash. `cli_test.sh` checks the label prefix and the signal meaning.

### Help at 79 columns

`eggembt help` and `eggembt help COMMAND` are capped at 79 columns. A
`TerminalWrapBuffer` buffers the whole help text, merges hard-wrapped
continuation lines, reflows prose and option descriptions, and preserves the
option-column hanging indents. The wrapper is only used for help, so ordinary
reports and logs are not reflowed. Every command's help was checked with
`awk 'length($0)>79'`; the check is clean. The source text can stay readable
without counting columns by hand.

### The publication

The testing-strategy chapter was rewritten as a chain of decisions: the test
question, the specification and label contract, coverage criteria and test
purposes, ambiguity and certainty, run and seed selection, stopping rules,
evolution and reuse, the evidence trail, a worked strategy table,
anti-patterns, and a checklist. It keeps the ATM structural-versus-semantic
example, the one-sided fixed claim, and the crash/fixed merge refusal, but
places them in the larger argument.

A new chapter defines input-output transition systems, quiescence, suspension
traces, and Tretmans's ioco relation; reads the net as an IOTS; and proves the
one-sided result that a deviation is a witness of non-conformance under the
tool's observation assumptions. It then separates the tool's test purposes
from ioco verdicts: a quiescence outcome at a model dead end is ioco-allowed
but a failed test purpose, an error marking is a declared hazard rather than
an ioco violation, and a completed run is a sample, not a pass certificate.
The chapter lists what the code does not implement: a conformance relation and
verdict, suspension-trace exploration, test cases and test-purpose automata,
input-enabledness and refusal handling, timed quiescence, divergence and
fairness, data and real-time actions, a test hypothesis and fault model,
output values, guaranteed coverage, and implementation learning. It closes
with what a conformance mode would require and why the campaign remains the
right default for a coverage-guided fault hunt.

`references.bib` gains Tretmans's 1996 test-generation paper and his 2008
model-based-testing chapter. The version and date references now say `v0.1.4`
and 4 December 2026. The PDF was rebuilt with TeX Live 2025 (pdflatex,
bibtex, two more pdflatex passes) and is 45 pages; the only underfull boxes are
in the new tables, and there are no overfull boxes. Egge's Appendix I change
to `lstlisting` with `breaklines` was kept.

### Documentation

`userdoc.md` gains the run/campaign split, the quiescence outcome and its
alias, the transition-statistics paragraph and `logs --transitions`, the
richer gdb death labels, the updated help transcript, outcome tables, and
glossary entries. `README.md` gains the v0.1.4 section, the new synopsis lines,
and the one-run/campaign distinction. `INSTALL.md` uses `campaign` for the
campaign checks, prints `v0.1.4`, and documents `--transitions`. `docs/
PLUGIN_PROTOCOL.md` adds the `died` event kind, the death-label and note
conventions, the quiescence rows, and a checklist item for reporting a death.

### Tests

The full suite is still 21 CTest entries. The 19 unit suites still contain 332
tests; the renames and the new timing plumbing did not add a test executable.
`cli_test.sh` has 57 scenarios and 0 failures, including the split run/campaign
cases and the richer SIGSEGV assertions. `tests/mariadb_test.sh` has 13 checks
and passes, including the transition-statistics query, its JSON output, the
stored visits and measured intervals, and the cascade deletion of
`eggembt_transitions`. The full CTest run passed 21/21 on this machine.

### What remains

Egge's review, commit, and push. `TODO.md~`, `SIGNATURE-AND-TIMESTAMP.md~`,
the lock file, the duplicate file-server source, and the untracked
`publication/svg-inkscape/` were not touched.

## 53. Update: 4 December 2026 (DeepSeek V4.1 Flash)

### The width promise covers the reports, too

The v0.1.4 width work had wrapped `eggembt help` but left ordinary reports
alone. A terminal run of `eggembt run`, `eggembt campaign`, `eggembt report`,
or `eggembt check` still produced lines of 80--174 columns, so the literal
promise of `TODO.md` item 9 (``All output to a terminal shall not exceed 79
characters'') was not yet kept. This note closes that gap.

`src/cli/TerminalWidth.h` adds a small `HardWrapBuffer` and a
`TerminalWidthGuard`. The buffer folds a physical line that is wider than 79
columns at its last space, leaves shorter lines alone, keeps ANSI sequences
and UTF-8 code points whole, and indents a continuation two spaces beyond the
original line. It does not merge continuation lines; that reflow is right for
help prose but wrong for a table or a progress line. `main` installs the
guard on standard output and standard error only when the stream is a
terminal (`isatty`). Pipes, captured test output, and redirected files stay
byte-for-byte as before.

Three streams are deliberately excluded. `export` and `import` without
`--output` write their document to standard output, and `run --stdio` and
`agent-sim` give standard output to the plug-in protocol; folding any of them
would corrupt the document or the protocol. Help keeps its own reflowing
wrapper and is wrapped even when redirected, so the help transcript in
`userdoc.md` and the width checks do not depend on a terminal.

The check was made through a pseudo-terminal with `script -qec` for `help`,
`check`, `run`, `campaign`, `report`, `diff`, `compare`, `credits`, and
`explore`; after stripping ANSI colour, no visible line exceeded 79 columns.
The colour-bearing `Time` line measured 82 bytes but 74 visible columns, which
is why the wrapper measures visible width rather than bytes. The full CTest
suite still passes 21/21, with the same 332 unit tests, 57 CLI scenarios, and
13 MariaDB checks; the existing tests capture without a terminal and therefore
see exactly the old output. `README.md` and `userdoc.md` now state the scope
of the promise and the machine-output exceptions.

## 54. Update: 4 December 2026 (DeepSeek V4.1 Flash)

### The important suggestions

`TODO.md` asked for the AI suggestions marked important. Four were
implementation work: file-log transition statistics, a 79-column regression
test, a split of firing time from transport time, and a structured death
category. All four are in.

`report MODEL --log FILE --transitions` now aggregates the file log's
`timings` with `transitionStatsFromRuns()`, the same function the MariaDB
reader uses. `logs URL --transitions` and `report --transitions` share the
table printer and the JSON builder, so the two views cannot drift. The console
keeps the v0.1.4 upper-bound table and adds a "Timing split" table with the
input-to-output and end-to-end means. `--json` carries the aggregates as
`in_out_*` and `e2e_*`. The CLI scenario `run-log-continues-and-reports`
checks the table, the split counts, and the JSON; the MariaDB check
`database-report-transitions` compares the `"transitions"` array of `report`
and `logs` over the same runs byte for byte and verifies that the new columns
are populated.

The timing split follows the event path. `PersistedTransitionTiming` keeps
`durationMs` as the event-to-event upper bound and adds `inputToOutputMs` and
`endToEndMs`, each with its own measured flag. `BeliefTracker` opens the
input-to-output interval on an accepted stimulus and consumes the tester's
send note even when the stimulus is preempted, so the queue's send matching
stays aligned; `Session` records the send time. A spontaneous output has no
input-to-output interval and a replay has no end-to-end interval, so the flags
are independent rather than one "measured" bit. The run log writes `in_out_ms`
and `e2e_ms` only when measured; a v0.1.4 log without them loads with both
unmeasured. The MariaDB schema adds `input_*` and `end_*` columns with
`ALTER TABLE ... ADD COLUMN IF NOT EXISTS`; readers test for the columns and
fall back to the old `eggembt_transitions` shape, so an existing database
stays readable.

A death now has a machine-readable category. `SutEvent` and `PersistedRun`
carry `crashKind`; the protocol's `event` message accepts `crash_kind`; the
run report, run log, JSON (`crash_kind`), and MariaDB
(`eggembt_runs.crash_kind`) carry it. The canonical values are `segfault`,
`abort`, `bus-error`, `illegal-instruction`, `floating-point-exception`,
`bad-system-call`, `signal`, `normal-exit`, and `other`. The gdb agent maps
`exited-normally` to `normal-exit`, the five named signals to their
categories, any other signal death to `signal`, and anything it does not
recognise to `other`. The console prints the kind in brackets after the
outcome, while the label keeps the human-readable `SIGSEGV (Segmentation
fault)` text. An agent that leaves the field out is not an error: the field is
simply empty.

The width test is now a guard rather than a review habit. `help-width` parses
the command list from bare `eggembt help`, runs `help COMMAND` for each, and
fails on a line longer than 79 columns. `tty-width` uses `script -qec` for
`check` and `run`, strips the carriage returns, and checks the terminal fold;
it announces a skip when `script(1)` is absent. The test found no current
violation, which is the point: it will catch the next long option or table
row.

### The long-running campaign

The long-running model has 32,252 reachable markings and 43,002 edges; its
agent (`both-fixed`) never crashes. Four campaigns each ran for 120 seconds
with `--goal-priority coverage`, `--max-runs 200`, and `--quiescence 40`:

| campaign | runs | markings | edges | transitions | events/s |
|----------|------|----------|-------|-------------|----------|
| plain | 55 | 2,044 | 2,203 | 138 | 28.8 |
| `--tsuffix 4` | 46 | 1,784 | 1,917 | 138 | 24.2 |
| `--evaporate-between-runs` | 50 | 1,699 | 1,841 | 138 | 25.3 |
| `--no-ants` | 61 | 1,473 | 1,650 | 108 | 30.8 |

The plain campaign is the best fixed-time configuration: 6.3% of the
markings, 5.1% of the edges, and all 138 transitions. The T-suffix layer and
between-run evaporation each reduce the number of runs and the coverage. The
no-ant campaign completes the most runs and processes the most events per
second, but covers the least and leaves 30 transitions unseen; without the
colony, a run is cheaper but explores less. The plain campaign's last ten runs
still found about 28 new markings per run, so the budget, not saturation,
ended it. The conclusion for the shipped configuration is to keep the coverage
priority, the ants, and no T-suffix or between-run evaporation on this model.
A single seed is still a single sample, so the result is a tuning decision,
not a statistical claim.

### Tests and documentation

The suite is 21 CTest entries: 19 unit suites with 334 tests, `cli_test.sh`
with 59 scenarios, and `mariadb_test.sh` with 14 checks. The full run passed
21/21. The new unit tests are `tst_runlogio`'s
`timingSplitAndCrashKindRoundTrip` and `oldLogWithoutSplitFieldsLoads`, plus
the protocol `crash_kind` round trip in `tst_remote`. The CLI gained
`help-width`, `tty-width`, and the file-log `report --transitions` checks; the
MariaDB suite gained `database-report-transitions`.

`userdoc.md` documents the split intervals, the crash kind, the schema growth,
the new `report --transitions` option, the help transcript, and the glossary
entries. `README.md` gains the v0.1.5 section and the updated synopsis.
`INSTALL.md` prints `v0.1.5` and the 59-scenario suite.
`docs/PLUGIN_PROTOCOL.md` documents `crash_kind` and the human-label
convention. The publication moves to `v0.1.5`, describes the split intervals
and the crash kind, records the long-running result, and is 46 pages after the
TeX Live 2025 build (pdflatex, bibtex, two more pdflatex passes; no overfull
boxes). Egge's uncommitted publication edits, including the appendix placement
and the widened ioco table, are kept.

### What remains

Egge's review, commit, and push. The backup files, the lock file, the duplicate
file-server source, `publication/svg-inkscape/`, `temp/`, and
`contrib/long-running.campaign.jsonl` were not touched.

## 55. Update: 6 December 2026 (DeepSeek V4.1 Flash)

### The scaled campaign

`TODO.md` asked for another round on the long-running test: tweak the
parameters, quadruple the campaign size and wall time, and explain why the
results are what they are. The v0.1.5 campaign used `--max-runs 200
--budget 120s`; the new one uses `--max-runs 800 --budget 480s`, with the
same `--goal-priority coverage` and `--quiescence 40`. Four configurations
were run: plain, `--tsuffix 4`, `--evaporate-between-runs`, and `--no-ants`.
Each was run with the default seed and with `--seed 7 --ant-seed 7` and
`--seed 13 --ant-seed 13`. Setting both seeds fixes the suggester's
tie-breaks and the colony's walks together.

The campaigns ran two at a time on the four-core desktop, with Firefox and
the editing session also running. Their event rates are therefore
load-dependent and not comparable with the solo v0.1.5 run (28.8 events/s).
A solo plain campaign at 120s and another at 480s were added after the paired
waves to bracket the load effect. A `--poll 1` pair was added to separate
event-wait time from per-suggestion work.

The combined run log is `contrib/long-running.campaign.jsonl`. It contains
all 28 campaigns, including the seed 13, poll, and solo runs. The first plain
and T-suffix attempts were restarted after 83--84 runs; the log keeps both
attempts, and the analysis uses the last contiguous run sequence that ends at
the campaign record. The file is untracked and was not staged.

### Results

The final campaign results, all with a 480-second budget and an 800-run
limit:

| campaign | seed | runs | markings | edges | transitions | events/s |
|----------|------|------|----------|-------|-------------|----------|
| plain | 0 | 136 | 4,096 | 4,497 | 138 | 17.74 |
| `--tsuffix 4` | 0 | 135 | 4,093 | 4,493 | 138 | 17.70 |
| `--evaporate-between-runs` | 0 | 147 | 4,025 | 4,454 | 138 | 18.81 |
| `--no-ants` | 0 | 149 | 3,140 | 3,580 | 120 | 19.15 |
| plain | 7 | 133 | 4,010 | 4,403 | 138 | 17.39 |
| `--tsuffix 4` | 7 | 133 | 4,013 | 4,406 | 138 | 17.43 |
| `--evaporate-between-runs` | 7 | 148 | 4,096 | 4,533 | 138 | 19.14 |
| `--no-ants` | 7 | 151 | 4,377 | 4,823 | 138 | 19.67 |
| plain | 13 | 143 | 4,246 | 4,668 | 138 | 18.68 |
| `--tsuffix 4` | 13 | 142 | 4,220 | 4,641 | 138 | 18.63 |
| `--evaporate-between-runs` | 13 | 163 | 4,353 | 4,834 | 138 | 21.04 |
| `--no-ants` | 13 | 165 | 4,698 | 5,188 | 138 | 21.63 |
| plain, `--poll 1` | 0 | 154 | 4,470 | 4,925 | 138 | 20.07 |
| `--tsuffix 4`, `--poll 1` | 0 | 153 | 4,468 | 4,922 | 138 | 20.04 |
| plain, solo 120s | 0 | 46 | 1,764 | 1,895 | 138 | 23.86 |
| plain, solo 480s | 0 | 185 | 5,119 | 5,667 | 138 | 24.11 |

No campaign came close to the 800-run limit: the 480-second budget stopped
every one of them, between 133 and 185 runs. The last ten runs still found
about 20 new markings per run (plain 203, T-suffix 226, evaporation 225,
no-ant seed 0 180), so the budget, not saturation, ended the campaign.

### Equal-run comparison

Fixed-wall-time totals mix guidance with throughput. The run log records each
run's fresh states and edges, so the campaigns can be compared at the same
run count:

| campaign | seed | 50 runs (m/e) | 100 runs (m/e) | 120 runs (m/e) |
|----------|------|---------------|----------------|----------------|
| plain | 0 | 1,913/2,059 | 3,250/3,546 | 3,749/4,105 |
| plain | 7 | 1,904/2,050 | 3,248/3,544 | 3,731/4,087 |
| plain | 13 | 1,917/2,063 | 3,264/3,560 | 3,752/4,108 |
| `--tsuffix 4` | 0 | 1,913/2,059 | 3,250/3,546 | 3,749/4,105 |
| `--tsuffix 4` | 7 | 1,904/2,050 | 3,248/3,544 | 3,731/4,087 |
| `--tsuffix 4` | 13 | 1,894/2,040 | 3,249/3,545 | 3,738/4,094 |
| `--evaporate-between-runs` | 0 | 1,709/1,853 | 2,931/3,220 | 3,386/3,735 |
| `--evaporate-between-runs` | 7 | 1,739/1,883 | 3,013/3,307 | 3,484/3,838 |
| `--evaporate-between-runs` | 13 | 1,732/1,878 | 3,006/3,302 | 3,484/3,840 |
| `--no-ants` | 0 | 1,285/1,431 | 2,268/2,564 | 2,568/2,924 |
| `--no-ants` | 7 | 1,910/2,056 | 3,225/3,521 | 3,718/4,074 |
| `--no-ants` | 13 | 1,897/2,043 | 3,226/3,522 | 3,722/4,078 |

### Plain and T-suffix

The default-seed plain and T-suffix campaigns are event-for-event identical
through run 134: 1,913/2,059 at 50 runs, 3,250/3,546 at 100, and 4,072/4,470
at 134. At run 135 the plain run completed 62 events and added 24 markings
and 27 edges; the T-suffix run was cut by the budget after 51 events and
added 21 and 23. The final difference (three markings and four edges) is
where the budget fell, not a guidance difference. Seed 7 is close but not
identical: at 100 runs both have 3,248/3,544, and at 120 both have
3,731/4,087; the first difference is at run 132, and the final 3/3 gap is a
small tie-break effect. Seed 13 differs slightly at equal runs
(3,249/3,545 against 3,264/3,560 at 100, and 3,738/4,094 against 3,752/4,108
at 120), which is a small tie-break effect, not the 20% run-count gap of the
120-second campaign.

The 120-second v0.1.5 result ranked plain (55 runs) above T-suffix (46 runs).
That was not a guidance result. In that wave the T-suffix campaign ran
concurrently with evaporation on the same machine, while plain ran alone;
T-suffix processed 24.2 events/s against plain's 28.8 and therefore completed
fewer runs. At 480s the two ran together and their event rates coincide
(17.74 and 17.70), so the run counts and the coverage paths coincide. The
T-suffix layer is aimed at the case where safe and bad routes share the same
recent trace; the long-running model's repair branches do not create that
condition, so the extra memory buys nothing here.

### Evaporation

Evaporation is consistently behind at equal runs:

- seed 0: 2,931/3,220 at 100 runs against plain 3,250/3,546 (9.8% fewer
  markings and 9.2% fewer edges);
- seed 7: 3,013/3,307 against 3,248/3,544 (7.2% and 6.7%);
- seed 13: 3,006/3,302 against 3,264/3,560 (7.9% and 7.2%).

It completes more runs (147 against 136) because its runs are slightly
shorter, but each run covers less. Boundary aging keeps a wrong lesson for
the whole run; per-suggestion aging lets the colony abandon a repair route
that is not paying. The long-running model is mostly a sequence of repair
branches, so the difference is systematic across seeds, not seed noise.

### The no-ant seed sensitivity

The default-seed no-ant campaign is the outlier. Its first run takes 28
events: clean pipeline, `reconcile.skip`, no deep scan. The campaign ends
with 120 of 138 transitions and 3,140 markings. The 18 missing transitions
are the late repair branches and their acknowledgements:
`t_archive_repair`, `t_summarize_repair`, `t_notify_repair`,
`t_publish_repair`, `t_seal_repair`, their five acks, `t_scan9_repair`,
`t_scan10_repair`, `t_scan11_repair`, their three acks, `t_recon9_repair`,
and `ack_recon9_repair`.

Seed 7 changes the first run: 51 events, repairs and deep scan. At 100 runs
it has 3,225/3,521 against plain 3,248/3,544, only 23 markings and 23 edges
behind. Seed 13's first run takes 70 events; at 100 runs it has 3,226/3,522
against plain 3,264/3,560, 38 markings and 38 edges behind. At 480s seed 13
finishes with 4,698/5,188, the highest final coverage, because it completes
165 runs. At equal run counts the non-default no-ant seeds are within about
one percent of plain; their fixed-time lead is throughput, not better
per-run exploration.

At 100 runs the ant configurations span 0.5% (plain), 0.1% (T-suffix), and
2.8% (evaporation) across seeds, while the no-ant control spans 42%. The
colony's shared memory makes per-run coverage stable; without it, the
tie-break seed decides which branch the first run takes, and coverage
priority can stay in the shallow branch. The v0.1.5 conclusion that more
no-ant runs do not compensate is therefore a default-seed result, not a
general property of ant-free guidance.

### Throughput controls

`--poll 1` completed 154 runs instead of 136 in the same 480 seconds (13%
more) and reached 4,470/4,925. Through 134 runs its per-run sequence is
identical to plain; the gain is the shorter wait for events, not a different
choice. The default stays 20ms because a 1ms poll busy-waits and the gain
depends on the agent and the machine.

The solo 480-second campaign completed 185 runs and reached 5,119/5,667, 36%
more runs and 25% more coverage than the paired plain campaign. At equal full
runs the paired, poll, and solo campaigns are identical; the paired numbers
are lower bounds. The 120-second solo control (46 runs, 1,764/1,895) is lower
than the v0.1.5 120-second result (55 runs, 2,044/2,203), but the first 45
runs are identical: the difference is machine speed, not guidance.

### Publication cleanup

All references to our own files were removed from the publication body. The
model ladder, the campaigns, and the implementation symbols are described by
their roles; the engineering record is named as a record, not by its
filename or section numbers. Appendix II is unchanged, including its
original transcript paths. The article now links to
<https://github.com/egge313/eggembt>, and the draft date is 6 December 2026.
The version strings are `v0.1.6` in `src/Version.h`, `cli_test.sh`,
`INSTALL.md`, `userdoc.md`, `publication/README.md`, and
`publication/kettunen2026.tex`.

### Tests and build

The suite is 21 CTest entries: 19 unit suites with 334 tests, `cli_test.sh`
with 59 scenarios, and `mariadb_test.sh` with 14 checks. The full run passed
21/21 in 107 seconds. The publication builds with TeX Live 2025 (pdflatex,
bibtex, and two more pdflatex passes) with no overfull boxes and is 48 pages.

### What remains

Egge's review, commit, and push. The untracked backup files, the lock file,
`publication/svg-inkscape/`, `temp/`, `#cli_test.sh#`, and
`contrib/long-running.campaign.jsonl` were not staged. `TODO.md` is Egge's
file and was left as modified.

## 56. Update: 6 December 2026 (DeepSeek V4.1 Flash)

### The v0.1.7 work list

The 6 December 2026 `TODO.md` listed five items: link the GitHub repository
from the publication references, reduce `README.md` to a concise introduction
with a map of every file and directory, document the kinds of logs and what
can be extracted from them (adding options where the tool lacked them), rename
the publication's `plain` configuration to `vanilla` and explain its contents,
and expand the T-suffix attempt in `contrib` so its benefit is visible. The
work is on branch `v0.1.7`; `v0.1.6` is commit `37b7985`.

### Publication: the repository reference and `vanilla`

The publication's closing pointer to the repository is now a proper BibTeX
entry, `@misc{eggembt2026}` in `references.bib`, cited as
`\cite{eggembt2026}`. `plain.bst` prints it as a numbered reference with the
URL and the note "Source code, engineering record, and publication"; the
build log has no undefined citation.

The default campaign configuration is renamed from "plain" to "vanilla",
because "plain" read as an adjective and collided with ordinary prose. The
first mention defines it: coverage priority, ants on, per-suggestion
evaporation, T-suffix off, and no between-run evaporation. Tables and the
prose around them use the new name. Two other uses of "plain" stay: the
"plain card-return" in a model description and `\bibliographystyle{plain}`.
The draft date and the implementation-version strings are `v0.1.7`.

Appendix II was not touched. The PDF was rebuilt with TeX Live 2025 on
6 December 2026: 48 pages, no overfull boxes, and no undefined references.

### README: an introduction instead of a history

`README.md` had grown into a version-by-version history of 1,533 lines. It is
now a 145-line introduction: what the tool is, a quick start, the command
list, a short "how it works", a file-and-directory map, build, test and
install notes, and a documentation map. The history stays here in the journal,
which the README names as the place to read why a decision was made.

### Logs in the manual, and a reader for the campaign log

The manual already described the run log and the campaign log separately; it
now also answers the question the TODO asked: what kinds of logs exist and
what can be extracted from each. Section 10.7 is a consolidated table of the
two logs (writer, entries, replayability, reader, the question each answers)
and a list of the extracts: traces, coverage per element, the JSON report, the
timing tables, the Graphviz views, the rebuilt pheromone, the Jaccard overlap,
continuation and reuse, and the MariaDB maintenance views. Section 8.8
documents the new reader, and Section 10.5 no longer says the campaign log is
unreadable.

The tool gained `eggembt campaign-log FILE [--runs] [--json FILE]`
(`src/io/CampaignLog.*`, `src/cli/Commands.*`, `src/main.cpp`). The default
view prints the header and one block per campaign; `--runs` adds the run
entries, oldest first; `--json` writes the header, runs, campaigns, and
warnings as one object. The reader validates the header and refuses a file
that is not a campaign log. A malformed last line is a warning — the
truncated append of an interrupted writer — while any other malformed line is
an error. All output is folded to 79 columns.

### The T-suffix fork benchmark in `contrib`

The old `s-trace-deep-route` attempt was a model without a matching agent and
a shape that did not isolate the T-suffix. It is now
`contrib/t-suffix-fork.json` (208 places, 410 transitions, 410 edges) with
`contrib/t-suffix-fork-agent.cpp`, a runnable SUT. The shape mirrors
`tests/tst_pheromone.cpp`: a five-step corridor ends at a fork whose one-step
branch `mine` crashes the SUT while `safe1` then `safe2` reaches the same
inner place alive; behind it lies a 200-place ring with a jump of 9. Every run
starts in the corridor, so every run meets the fork with the same memory. The
crash is implicit (the model does not predict it), so the colony first seeks
its reproduction; the edge channel learns the catastrophe too late, and the
sought crash's attract saturates it. The (marking, T-suffix) pair is the layer
that holds the lesson on the safe arrival.

With `--max-runs 6 --max-events 200 --goal-priority coverage
--crash-attempts 2 --seed 1 --ant-seed 1`, `--tsuffix 0` crashes five times,
keeps one long run, and covers 201 of 410 edges. `--tsuffix 4` crashes three
times, keeps two long runs, and covers all 410 edges (`coverage complete`).
Seeds 1, 2, and 3 give the same split: 201 edges without the pair layer and
410 with it. The agent is a CMake target and `cli_test.sh` asserts both
outcomes, so the contribution is part of the standard suite.

### Tests and build

The suite is 21 CTest entries: 19 unit suites with 334 tests, `cli_test.sh`
with 61 scenarios (the T-suffix fork and the campaign-log reader are new), and
`mariadb_test.sh` with 14 checks. `ctest --test-dir build` passed 21/21 in
38 seconds; the CLI suite passed 61 tests with 0 failures.

The version strings are `v0.1.7` in `src/Version.h`, `cli_test.sh`,
`INSTALL.md`, `userdoc.md`, `publication/README.md`, and
`publication/kettunen2026.tex`. The README already said `v0.1.7`.

### What remains

Egge's review, commit, and push. The untracked backup files, the lock file,
`publication/svg-inkscape/`, `temp/`, `#cli_test.sh#`, and the stale
`s-trace-deep-route-agent.cpp~` were not staged. `TODO.md` is Egge's file and
was left as modified.

## 57. Update: 7 December 2026 (DeepSeek V4.1 Flash)

### The v0.1.8 work list

The 6 December 2026 `TODO.md` had two items: make the campaign attempts
first-class in the logs — a campaign that appends to an existing `--log` left
two attempts in one file with no marker, separable only by the run-number
reset — and do the rest of the latest suggestions in
`TODO-suggestions-by-AI.md`. The open suggestions were the campaign-log
attempt marker, the relation between the contrib and publication fork
benchmarks, and a run of the contrib benchmark at more seeds. The work is on
branch `v0.1.8`; `v0.1.7` is commit `66836a2`.

### Run-log attempts

A run log now has a `session` record at the start of every attempt: the
attempt number, an ISO-8601 UTC time, the tool version, and the redacted
command line. Every `run` record also carries its `attempt`. The numbers are
file-local and assigned in reading order; a log written before the marker has
no session line and becomes attempt 1, and the next writer starts at 2 rather
than reusing the number. A second header is a supported attempt boundary, so
concatenating two logs produces a valid combined log; a header of a different
model is a warning, because its runs may not replay against the first model.

The writer chooses its next attempt by counting the attempts the reader would
see — sessions, second headers, and runs — and by trusting the highest
recorded number. Appending to a combined old log therefore continues after
its local attempts, and a hand-merged log whose numbering was kept is not
collided with. The reader groups by the markers, not by the recorded number
alone: a session line starts an attempt, and a run whose recorded number
differs from the current session's also starts one, which keeps a hand-edited
file readable.

The MariaDB backend gained `eggembt_sessions` (one row per attempt, with the
same time, tool, and command text) and an `attempt` column on
`eggembt_runs`. The schema is created in place and an old database is read as
one attempt; the next write adds the session table and the column and
continues at attempt 2. `report` replays every attempt by default, prints the
attempt table when there is more than one, and `--attempt N` selects one. A
number the log does not have is a usage error (exit 2). The report's JSON
carries the attempt list and the selected attempt, so a script can see the
boundary that a concatenation used to lose. `--runs`, `--trace`,
`--transitions`, and the JSON views all follow the selection.

### Campaign-log attempts

The campaign log's header and every run and campaign entry now carry a
`campaign` id. The first open writes 1 and each later open the next free
number, so a restarted campaign is visible as an attempt instead of only as a
run number that starts again. `campaign-log FILE --campaign N` selects one
attempt, `--last N` the last few, and `--runs` lists only the selected
attempts' runs, each prefixed `cN`. The two selectors are mutually exclusive,
and a campaign number the file does not have is a usage error.

Entries written before the id existed are assigned one in memory in file
order: runs before a campaign entry belong to it, the campaign entry closes
the attempt, and the next run opens the next. The file on disk is not
rewritten. The writer now repairs a truncated final append before its own
append, exactly as the run-log writer does: a killed fragment is dropped
instead of glued to the next entry. The reader still reports a malformed last
line as a warning and keeps the finished entries.

### The fork benchmark at ten seeds

The contrib fork benchmark was run at seeds 1–10 for `--tsuffix 0` and
`--tsuffix 4`, with six runs of 200 events. The pair layer covered all 410
edges in eight seeds, 389 in one, and 201 in the remaining one. The edge-only
campaign stayed at 200–201 edges in nine seeds and collapsed to 6 in the
tenth. The benefit therefore holds in nine of ten seeds: the exception is the
seed where both configurations stay at 201, and the collapse without the pair
layer shows that the trap is not an artefact of the larger model.

The publication now names the relation: the 1008-marking, 2010-edge model in
`tests/tst_pheromone.cpp` is the paper's benchmark, and
`contrib/t-suffix-fork.json` is its runnable 208-place, 410-edge reduction.
The edge totals are not comparable; the result is qualitative. The README
carries the same relation and the ten-seed summary.

### Documentation, version, and publication

The manual documents the session record and the attempt model in §8.3, the
campaign ids and the writer's repair in §8.8, and both readers' selection in
§10.7; the option tables, the command synopsis, and the glossary were updated.
`README.md` and `INSTALL.md` name `v0.1.8`. The publication's draft date is
7 December 2026, its implementation-version strings are `v0.1.8`, and its PDF
was rebuilt with TeX Live 2025: 48 pages, no overfull boxes, and no undefined
references. Appendix II was not touched.

### Tests and build

The run-log unit suite gained six tests: attempts across sessions, an old log
without markers, a concatenated log (same model, old files without markers,
and a differing header), the campaign ids across two opens, old campaign
entries normalized in memory, and the truncated campaign-log append repaired
by the next writer. The CLI scenarios now assert `report --attempt`, the
missing-attempt error, the concatenated log, the attempt list in the JSON,
the campaign ids, `--campaign`, `--last`, the selector conflict, and the
killed-fragment repair. The MariaDB checks assert the session rows, the
attempt column, the attempt filters, the oldest-first attempt table, the
old-schema fallback and continuation, and the cascade delete.

The suite is 21 CTest entries: 19 unit suites with 340 tests, `cli_test.sh`
with 61 scenarios, and `mariadb_test.sh` with 15 checks. `ctest --test-dir
build` passed 21/21 in 38 seconds; the PDF build had no overfull boxes.

### What remains

Egge's review, commit, and push. The untracked backup files, the lock file,
`publication/svg-inkscape/`, `temp/`, `#cli_test.sh#`, and
`s-trace-deep-route-agent.cpp~` were not staged. `TODO.md` is Egge's file and
was left as modified.

## 58. Update: 7 December 2026 (DeepSeek V4.1 Flash)

### The v0.1.9 work list

The 7 December 2026 `TODO.md` had two items: add a publication chapter about
the AI agent as an assistant test engineer, and make `git add` part of the
standing order while Egge keeps commit and push. The chapter is the only
content work; the version moves to `v0.1.9` because the branch does.

### The assistant test engineer chapter

The new Section 12 of the publication is "Having an AI agent as one's
assistant test engineer". It starts with Egge's sentence, "By now it is
obvious, that this kind of testing will not be run by humans only." The first
half is the test manager's view: what the assistant did in the project, how
the long-running campaign became the worked example, and why review and
accountability remain with the human. The second half changes to the AI's
view: what the assistant can see and do, why it could produce the campaign
matrix and the equal-run curves, and where its failure modes lie.

The long-running example is the 480-second, 800-run campaign with the
32,252-marking, 43,002-edge pipeline. The chapter records the correction of
the earlier fixed-time ranking: the T-suffix campaign had shared the machine,
completed fewer runs, and only looked worse; at equal runs it was identical
to vanilla through 134 runs. It also records the seed-sensitive no-ant
control and the throughput controls (`--poll 1` and the solo campaign). The
manager asked for equal-run comparisons and several seeds; the assistant
could run them, but could not decide which question mattered. The chapter
closes with the division of labour: the assistant supplies scale, the manager
supplies purpose, judgement, and the signature.

The introduction now names the new section, and `publication/README.md` adds
it to the chapter list. The publication version strings and draft date are
`v0.1.9` and 7 December 2026.

### Tests, version, and build

`src/Version.h`, `README.md`, `INSTALL.md`, `userdoc.md`, `cli_test.sh`, and
the publication README name `v0.1.9`. The command transcript and the campaign
log example in the manual show the new version. The PDF was rebuilt with TeX
Live 2025: 51 pages, no overfull boxes, and no undefined references. Appendix
II is byte-for-byte unchanged.

The suite is 21 CTest entries: 19 unit suites with 340 tests, `cli_test.sh`
with 61 scenarios, and `mariadb_test.sh` with 15 checks. `ctest --test-dir
build` passed 21/21 in 39 seconds.

### What remains

Egge's review, commit, and push. The tracked changes are staged; the untracked
backup files, the lock file, `publication/svg-inkscape/`, and `temp/` are not.

## 59. Update: 7 December 2026 (DeepSeek V4.1 Flash)

### The v0.2.0 work list

The 7 December 2026 `TODO.md` still carried the stale v0.1.9 chapter
request; Egge's file was left unedited. The safety suggestions in
`TODO-suggestions-by-AI.md` were still open. Three of them protect the result
directly: the MariaDB schema version, the quiescence calibration from
measured intervals, and the dry run for `logs --delete`. They are
implemented together and the branch moves to `v0.2.0`.

### A schema version for MariaDB

`eggembt_logs` now carries `schema_version` (currently 1). `run` and
`campaign` stamp it on creation and add it to an old table with `ALTER TABLE
... ADD COLUMN IF NOT EXISTS`; a reader that sees a larger number refuses the
database before any migration or read touches it, with the message "uses
database schema version N; this eggembt supports up to 1 -- upgrade eggembt
before reading it". A table without the column is the pre-versioning layout
and stays readable, and a missing table is still an empty database. `report`
and `run` exit 2 on the refusal; `logs` listing and `--transitions` exit 3.
`--delete` remains available, so a mistaken upgrade can still remove the log.

### Quiescence calibration

The session line and `eggembt_sessions.quiescence_ms` now record the
campaign's `--quiescence` timer. `report` takes each attempt's longest
measured interval, preferring end-to-end and falling back to event-to-event
for older logs, and warns when it exceeds the timer:

    warning  attempt 1: 999 ms on 'serve_coffee' exceeds the 1 ms quiescence
             a silence longer than the timer can be a false quiescence

The JSON report adds `quiescence_checks` with the timer, the maximum, the
transition, the interval kind, and `exceeds`. Attempts without a timer or
without a measured interval stay out. The manual's §6.5 names the warning
and §8.3 documents the storage and the JSON.

### A dry run for deletion

`logs URL --delete --dry-run` looks up the log and counts its runs, prints
"Would delete run log ... (N run(s))", and stops before the delete. Without
`--delete` the option is a usage error. The JSON file writes
`"dry_run":true` with `log` and `runs`; the ordinary delete keeps `deleted`.
The manual's maintenance paragraph and `help logs` document both.

### Tests, version, and build

The unit suite gained `quiescenceChecksFitTheTimer` (341 tests now), and the
attempt fixture carries per-session timers. `cli_test.sh` rewrites a log's
timer to 1 ms and its end-to-end intervals to 999 ms, then checks the warning
and `"exceeds":true`. `mariadb_test.sh` now checks the stored schema version
and timer, the report's JSON checks, the legacy column drop/restore, the
future-schema refusal (2 for readers, 3 for `logs`), and the dry run's
untouched rows. The suite is 21 CTest entries: 341 unit tests, 61 CLI
scenarios, and 16 MariaDB checks; `ctest --test-dir build` passed 21/21.

`src/Version.h`, `README.md`, `INSTALL.md`, `userdoc.md`, `cli_test.sh`, and
the publication README name `v0.2.0`; the manual's command transcript and
campaign-log example show it. The PDF was rebuilt with TeX Live 2025: 52
pages, no overfull boxes, and no undefined references. Appendix II is
byte-for-byte unchanged.

### What remains

Egge's review, commit, and push. The tracked changes are staged; the untracked
backup files, the lock file, `publication/svg-inkscape/`, and `temp/` are not.

## 60. Update: 8 December 2026 (DeepSeek V4.1 Flash)

### The v0.2.2 work list

The 7 December `TODO.md` added the figure page and another "select three"
round. The page's clarifying text is now in Section 7 of the publication and
in the manual's §14; the three suggestions are the crash-kind grouping, the
equal-run coverage curve, and the comparable timing and provenance in
`compare`. The branch and `src/Version.h` name `v0.2.2`; there never was a
v0.2.1.

### The figure page in Section 7

The four `figure2-aco-crash-*` images already in Section 7 now carry the
page's stage explanations and its worked values. Stage 01 explains why the
unresolved crash is `Seeking`, with the target deposit
$c_{\mathrm{tgt}}=2.0$ and the snapshot's $a(e_{3c})=2.00$. Stage 02 turns
the death after $k=4$ stimuli into `Forbidden`, computes the real-run
catastrophe $A_{\mathrm{cat}}=3.0(1+0.25\min(4,8))=6.0$, and names the
off-target region $\Off=\{s_3,s_{\mathrm{crash}}\}$ with $g(e)=\rho=1.0$.
Stage 03 sends the default 20 ants for at most 40 steps from
$B=\{s_2\}$ and gives the edge weight
$(a+a^++0.1)\nu\exp(-(r+g+r^+))$; Stage 04 ranks the inputs by the
suggester's $\mathrm{eff}(t)$ and separates the terms. The manual's §14
repeats the same values in prose. Page-specific web-UI wording (export
buttons, T-suffix toggles) is not copied, and the page's parameter and source
tables stay out because Appendix I already owns them.

The PDF was rebuilt with TeX Live 2025: 52 pages, no overfull boxes, and no
undefined references. Appendix II's text is byte-for-byte identical to the
previous PDF.

### Crash kinds and the equal-run curve

`campaign` and `report` now group spontaneous SUT deaths by the agent's
structured `crash_kind`. The console prints `Crashes by kind` with one row
per kind, its run count, and its first and last run; a death without a kind
is `unclassified`, and a campaign with no crash prints no table. The same
data is always present in JSON as `crash_kinds`:
`{kind, runs, first_run, last_run}`, heavier kinds first, then by name.

The coverage block also prints `Coverage at equal run counts`, the cumulative
first visits at runs 1, 10, 25, 50, 100, 250, 500, and 1000, plus the final
run. It answers whether a campaign covered more per run or merely ran longer.
The JSON key `coverage_curve` carries `{run, states, edges, transitions}` at
the same points and is always present. Both views are rebuilt from a run log,
so `report` prints the same tables and writes the same keys as the live
campaign.

### compare: timing and provenance

`compare` now prints a `Timing split` table beside the overlap analysis: the
mean event-to-event upper bound, the mean in-to-out interval, and the mean
end-to-end interval for each log, each with its measured count. The upper
bound still includes the tester's transport; the split does not, which is
what makes two agents or two SUT builds comparable. Above it, each log's
session metadata is printed: tool version, and the recorded command line with
`--agent` and its arguments. The `--json` side objects carry the same data as
`attempts` and `timing` (`upper`, `in_out`, `e2e`, each with `measured`,
`total_ms`, and `mean_ms`).

A `mariadb://user:password@...` in a recorded command line is now redacted as
`mariadb://user:***@...`. `redactCommandLine()` handles several URLs in one
line and leaves passwordless URLs alone. The run-log writer applies it before
a session line is written, the reader applies it again, and
`commandLineText()` uses it for the campaign log as well. `compare` also
redacts as it prints, so an old log cannot leak a password through the new
timing table.

### The t-suffix fork race

The `cli_test.sh` T-suffix scenario was intermittently failing on the Release
build: a run that should be `sut_crashed` became `aborted` with
`plug-in fault: could not send input "in1" ... input is not valid`. The base
commit reproduced it 5 times in 10 runs, so it was not caused by this round.

The cause was a wire race. The fork agent acknowledges `mine` and then dies;
the tracker could process the acknowledgement before the death and suggest
`in1`, which the dying SUT refused. Its `fault` could then arrive during the
same run or after the run ended; in the latter case it poisoned the next
healthy run. Three changes close it:

- `EventQueue::pushBatch()` adds several events under one lock, so a consumer
  cannot observe a prefix. The fork agent pushes the `stimulated` and `died`
  events as one batch.
- The protocol's optional `"more": true` lets an agent mark the events of one
  atomic wire batch. `AgentServer` drains its local queue and marks every
  event but the last; `RemotePlugin` buffers them and pushes the whole batch
  at once. A lone event is a batch of one, and older agents are unchanged.
- A `fault` now carries the run number. `RemotePlugin` drops a fault of
  another run, and `startRun()` clears only a fault from an earlier run. An
  unnumbered fault from an older agent is still accepted.

A hundred runs of the `--tsuffix 0` scenario all produced exactly one
completed and five crashed runs; thirty runs of `--tsuffix 4` all produced
three completed and three crashed runs with 410 of 410 edges. No aborted run
remained.

### Tests, version, and build

The unit suite gained `redactsDatabasePasswords` and
`batchedEventsArriveTogether` (343 tests now). `cli_test.sh` checks the
`v0.2.2` version, the crash-kind table and JSON, the equal-run curve and JSON,
and `compare`'s timing split, session metadata, and JSON; the gdb scenario
also checks that the SIGSEGV is grouped as `segfault`. The suite is 21 CTest
entries: 343 unit tests, 61 CLI scenarios, and 16 MariaDB checks; `ctest
--test-dir build` passed 21/21.

`src/Version.h`, `README.md`, `INSTALL.md`, `userdoc.md`, `cli_test.sh`, and
the publication README name `v0.2.2`; the manual's command transcript and
campaign-log example show it. `docs/PLUGIN_PROTOCOL.md` documents the event
batch and the fault's run number.

### What remains

Egge's review, commit, and push. The tracked changes are staged; the untracked
backup files, the lock file, `publication/svg-inkscape/`, and `temp/` are not.

## 61. Update: 8 December 2026 (DeepSeek V4.1 Flash)

`TODO.md` set five tasks for `v0.2.3`: choose three more suggestions from
`TODO-suggestions-by-AI.md`, explain the publication's 400-event sentence,
say what model difference would make `--evaporate-between-runs` shine
brighter, decide whether very long runs need a lower evaporation rate, and
run the long-running model with an exceptionally high attraction for
unresolved markings. The three suggestions selected were the machine-readable
reuse counts, the `--poll` throughput documentation, and the unchanged-version
warning test. All five items are answered below; the code, the tests, the
manual, and the publication carry the result.

### The three suggestions

**Reuse counts in the campaign JSON.** `run --json FILE` now carries a
conditional `reuse` object when `--reuse-log` replayed an older campaign:

```
"reuse": {"log": "atm-old.jsonl", "replayed": 2, "skipped": 2, "total": 4}
```

The counts are the same ones the console summary and the campaign note carry.
`SessionConfig::ReuseInfo` holds them, but the session does not: a Session
copies its configuration at construction and the reuse happens after that,
so storing the object in the config would either freeze an empty value or
break the session's "the config never changes" rule. `campaignJson` therefore
takes the optional `ReuseInfo` beside the `Session`; it is report provenance,
not steering. The `diff-and-reuse` CLI scenario writes the JSON and checks
the object.

**`--poll` as a throughput parameter.** `help campaign` now says that lower
polling values react sooner and fit more runs into a fixed budget at a higher
CPU cost; the option table and §8.5 of the manual repeat the trade-off and
the v0.1.6 measurement (`--poll 1` completed 13 % more runs in the same
budget with an identical per-run path). The default stays 20 ms. No summary
line for the mean wait was added: the existing events-per-second figure and
the equal-run curve answer the question the suggestion was aimed at, without
instrumenting every wait.

**The unchanged-version warning.** The warning already existed in
`runCommand`: when both sides declare the same non-empty `spec_version`,
`run --previous` prints `the specification version did not change` to
standard error. The `diff-and-reuse` scenario now runs the new specification
against itself and asserts the warning and the quoted `"2.0"`. It is a
warning, not an error; the exit code stays 0.

### The 400-event sentence

The publication said "the same contrast held at 400 events" without saying
which counts were compared. The 400-event test now records all three counts:
with graph seed 7 and six runs, the default per-suggestion schedule gives
three crashes, three long runs, and 1,185 edges on both seeds 1 and 2;
`--evaporate-between-runs` gives two crashes, four long runs, and 1,568
(seed 1) or 1,573 (seed 2) edges. The first sentence's 586 is the vanilla
per-suggestion campaign at 200 events (seeds 1 and 3 give 586, seed 2 gives
585); 777 is the boundary variant. "The same contrast" means the same
direction in all three counts: fewer crashes, more long runs, and more
coverage. The publication now says so and names the 400-event counts.

### What would make boundary evaporation shine brighter

The advantage of `--evaporate-between-runs` is retention over the interval
between the deposit and the decision. The five-step fork is a short interval:
the lesson is laid at the end of a run and the fork is reached about five
suggestions into the next one, so even a 10 % per-suggestion rate leaves
enough. A deep corridor lengthens that interval without changing the choice.
`makeDiamondNet()` now takes the corridor depth as a parameter;
`deepCorridorMakesBoundaryEvaporationMatter` sweeps 5, 25, 50, 100, and 200
steps with six runs of 500 events and the ring reduced to 200 positions:

```
corridor   per-suggestion            between runs
    5      crashes 2 long 1  410      crashes 2 long 1  410
   25      crashes 2 long 1  430      crashes 2 long 1  430
   50      crashes 2 long 1  455      crashes 2 long 1  455
  100      crashes 5 long 1  498      crashes 2 long 1  505
  200      crashes 5 long 1  500      crashes 2 long 2  605
```

The schedules coincide up to 50 steps and separate at 100. At 200 steps the
rate sweep gives the mechanism: the default per-suggestion repel rate 0.02
gives 5 crashes, 1 long run, and 500 edges; a four-times slower 0.005 gives
2 crashes, 2 long runs, and 605 edges, exactly the boundary result; 0.001 and
0.0002 do not improve on it. So the boundary schedule shines brightest when
a lesson must survive hundreds of suggestions before the next decision — a
deep corridor, a long prelude, a crash at the end of one run needed after a
long path in the next — and when the same decision recurs across runs. It
loses its advantage when the model's lessons go stale within a run, which is
the long-running pipeline's repair-branch case.

### Do very long runs need lower evaporation?

For the default per-suggestion schedule, yes, in that regime. Retention over
`n` suggestions is `(1 - rate)^n`; at the default 0.02 a 1,500-suggestion run
keeps about 7e-14 of a repel lesson, and the 200-step experiment already
loses it. The 0.005 run restores it. For `--evaporate-between-runs`, no: the
aging happens once per run, so retention is 0.98 whatever the run length.
The trade-off moves to staleness: the boundary schedule kept a wrong lesson
intact for the whole run and was about 10 % behind vanilla at equal runs on
the repair-heavy pipeline. Lowering the per-suggestion rate carries the same
risk. The useful question is the distance from the deposit to the decision
and the chance that the lesson is wrong, not the run length by itself.

### Exceptionally high frontier attraction

The unresolved-marking attraction is `AntConfig::depositUnexplored`, already
1.0 in the arrival rule but not reachable from the command line. Rather than
copy the 51 KB long-running model into a second file (the two copies would
drift), v0.2.3 exposes it as a campaign switch:

```
--unexplored-attraction N    0..1000, default 1.0
```

`N` scales both unexplored deposits of the arrival rule: the unexpanded
marking when the round's expansion budget is spent, and the marking with an
uncovered outgoing edge. The deposit is capped by `tauMax` 10 and
back-propagates like every other one. The console's `Guidance` block prints
`unexplored territory: deposit N per frontier arrival`; the JSON always
carries `unexplored_attraction`.

The unit test `unexploredTerritoryAttractsAndLazyExpansionIsBudgeted` now also
checks a deposit of 7.5 and the cap at 1000. The CLI scenario
`unexplored-attraction` checks the default 1 in the JSON, the console and
JSON for 7.5, and the range errors for -1 and 1001.

The long-running experiment used `contrib/long-running.json` unchanged, the
`both-fixed` agent, `--goal-priority coverage`, `--quiescence 40`,
`--budget 120s`, `--max-runs 800`, and values 0, 1, 4, 16, 64, 256, and
1000, one campaign after another. The equal-run counts:

```
 N     runs  final markings/edges   50 runs        100 runs       200 runs
 0      295  5,376/6,256           1,285/1,431    2,268/2,564    3,935/4,531
 1      245  6,278/7,007           1,913/2,059    3,250/3,546    5,438/6,034
 4      244  6,200/6,925           1,903/2,049    3,240/3,536    5,380/5,976
16      237  6,113/6,817           1,909/2,055    3,261/3,557    5,420/6,016
64      225  5,889/6,558           1,913/2,059    3,265/3,561    5,417/6,013
256     232  6,000/6,689           1,913/2,059    3,265/3,561    5,417/6,013
1000    233  6,041/6,735           1,913/2,059    3,265/3,561    5,417/6,013
```

The default row reproduces the 480-second campaign's vanilla equal-run counts
exactly at 50 and 100 runs, so the trajectory is the same even though this
machine completes many more runs in 120 seconds. The wall-clock run counts
and event rates are load-dependent and are not compared.

The result is a contrast between zero and any positive value, not a gradient.
Zero completes the most runs because each is shorter, but reaches 30 % fewer
markings at 100 runs and 28 % fewer markings (25 % fewer edges) at 200.
Values 4 and 16 are within about 1 % of the
default at equal runs, close to the seed spread. The 64, 256, and 1000
campaigns are identical run for run through 224 runs: with a five-step
back-propagation halo, 64 * 0.7^4 is already above the cap, so every edge of
the halo is at `tauMax` and the larger values cannot change the field. An
exceptionally high attraction is therefore not a tuning win on this model;
the default 1.0 already gives the frontier the signal it needs.

### Tests, version, and build

`src/Version.h` and the living references name `v0.2.3`; `README.md`,
`INSTALL.md`, `userdoc.md`, `cli_test.sh`, the publication source and README,
and the campaign-log sample carry the number. The publication is 53 pages
(was 52) and was rebuilt with TeX Live on 8 December 2026. Appendix II is
untouched.

The suite is 21 CTest entries: 345 unit tests, 62 CLI scenarios, and 16
MariaDB checks; `ctest --test-dir build --output-on-failure` passed 21/21.
`tst_pheromone` gained the 400-event contrast, the corridor sweep, and the
rate sweep; `tst_ants` gained the deposit and cap assertions. The full build
and all tests passed after the publication edit.

### What remains

Egge's review, commit, and push. The tracked changes are staged; the untracked
backup files, the lock file, `publication/svg-inkscape/`, and `temp/` are not.

## 62. Update: 8 December 2026 (DeepSeek V4.1 Flash)

`TODO.md` set two tasks for `v0.2.4`: a new "Tweaking the parameters" section
in the publication and the user manual, with the campaign boundary conditions
and the software-process context, and three more suggestions from
`TODO-suggestions-by-AI.md`. The three selected were the exposed evaporation
rates, the prelude/interlude measurement on the fork benchmark, and
`diff --require-identical`. All are implemented, tested, and documented.

### The tuning chapter

The manual has a new chapter 14, "Tweaking the parameters", and the figures
chapter moves to 15. The publication has a new
`\section{Tweaking the parameters}\label{sec:tuning}` between "Test strategy
considerations" and "The semantics of testing". Both discuss the same
material: the levers and their coupling, why retention is not learning, the
campaign boundary conditions (wall time, CPU availability, `--poll`, and the
oracle timeouts), the difference between a quick check, a standing
integration suite, a nightly campaign, and release evidence, and the fact
that a finite campaign covers only a small part of a large or infinite state
space. The required sentence appears in both, in the manual as Egge's
quoted text and in the publication as the frame for the sample argument.

The chapter is explicit that "coverage complete" is completeness over the
explored graph, not over the SUT: the model abstracts a finite graph, the
SUT need not be finite, and a crash not found is not a proof of absence. It
ends with a tuning procedure and a list of things not to tune, including the
oracle timeouts, a finding, and a prelude marker used to hide inconvenient
pheromone.

### Evaporation rates

`AntConfig` already had `evaporationAttract` and `evaporationRepel`, but the
CLI exposed only the aging schedule. `run` and `campaign` now accept
`--evaporation-attract R` and `--evaporation-repel R`, each validated from 0
to 1, and assign them to the colony. The console prints the effective pair
beside the schedule:

```
  evaporation: per suggestion
  evaporation rates: attract 0.1, repel 0.02 per aging step
```

The campaign JSON always carries `evaporation_attract` and
`evaporation_repel`. The unit test in `tst_ants` configures 0.25 and 0.4 and
checks that one aging step leaves exactly 75 % and 60 %; the CLI scenario
`evaporation-rates` checks the defaults, a 0.05/0.5 campaign, and the range
errors for -0.1 and 1.1.

The new fractional values exposed an old serializer wart: `%.17g` printed
0.05 as `0.050000000000000003`. `JsonValue::dumpTo` now uses
`std::to_chars` in general format, the shortest representation that parses
back to the same double. `wall_ms` becomes `23.457119` instead of a long
binary expansion. One CLI assertion had depended on the old expansion
(`"crash_level":0.94` matched the prefix of 0.94999...); it now checks the
exact `0.95`.

### The prelude measurement

The new `tst_pheromone` benchmark marks the five-step corridor of the fork
model as a prelude and reruns the four-run, 200-event campaign on seeds 1--3:

```
prelude corridor: 4 runs of 200 events
  seed 1: normal   crashes 2 long 2 covered 394 stimuli 412
          prelude  crashes 3 long 1 covered 201 stimuli 218
  seed 2: normal   crashes 2 long 2 covered 394 stimuli 412
          prelude  crashes 3 long 1 covered 201 stimuli 218
  seed 3: normal   crashes 2 long 2 covered 394 stimuli 412
          prelude  crashes 3 long 1 covered 201 stimuli 218
```

The prelude campaign collapses to the edge-only result. The pair layer's key
is the marking together with the recent trace, and the corridor steps are the
prefix under which the fork's two routes differ; suppressing their teaching
removes the history the pair layer needs. The test asserts the direction in
all four counts. The manual's §13.7 and the publication's fork subsection
state the numbers and the lesson: a step can be boilerplate to the SUT and
still be part of the history on which the decision depends.

### The CI diff gate

`diff` now accepts `--require-identical`. The default still exits 0 because a
difference is a result; with the switch, any difference exits 1, while a load
or write error remains 2. The `diff-and-reuse` scenario checks identical
files at 0, a difference at 1 with the switch, the default at 0, the JSON
path at 1, and a missing file at 2. Help names the flag and the three
outcomes.

### Documentation, version, and build

The manual updates §7.4 (rates and the retention trade-off), §8.3 (both
options), §8.9 (`--require-identical`), §10.1 (the new console line), §10.2
(the two JSON keys), §12.3 (the rate in the deep-corridor remedy), §13.7
(the prelude measurement), and the campaign-log sample (`wall_ms`). The
publication updates the evaporation subsection, the fork and run-length
subsections, Appendix I's rate rows, and the new tuning section. The figures
chapter is renumbered, and the sample log header names `v0.2.4`.

`src/Version.h` and the living references name `v0.2.4`; `README.md`,
`INSTALL.md`, `userdoc.md`, `cli_test.sh`, the publication source and README,
and the campaign-log sample carry the number. The publication is 56 pages
(was 53) and was rebuilt with TeX Live on 8 December 2026, with no overfull
boxes. Appendix II is byte-for-byte identical to the committed version.

The suite is 21 CTest entries and 63 CLI scenarios;
`ctest --test-dir build --output-on-failure` passed 21/21. `tst_pheromone`
gained `preludeCorridorOnTheForkBenchmark`; `tst_ants` gained the configured
rate assertions.

### What remains

Egge's review, commit, and push. The tracked changes are staged; the untracked
backup files, the lock file, `publication/svg-inkscape/`, and `temp/` are not.

## 63. Update: 9 December 2026 (DeepSeek V4.1 Flash)

### The local quiescence wait

`TODO.md` item 8 asked for per-transition long quiescence waits, at the JSON
level and on the command line. The model key is `"quiescence_ms": MS`
(1..3600000); the repeatable option is
`--transition-quiescence TRANSITION=MS`, and it overrides the model without
editing the file. The global `--quiescence` timer remains the campaign's
timer. A transition's local wait matters only while that transition is
enabled in some marking the belief still considers possible, and only for a
non-controllable step: an input the tester sends is not a silence the SUT
owes.

The agent protocol did not change. `SimulatedSut` and every existing agent
still send one `Quiescent` report when their own timer fires. The Session
now holds that report when a longer local wait applies, and re-feeds it
through `pumpOne` when the wait has elapsed since the last event on the
agent's clock. A real event cancels the held report, because the silence it
described is over. The main loop shortens its wait to the held deadline, the
idle timeout is suspended while a report is held, and no new input is sent
during the hold. This keeps the waiting local to the tester and leaves the
wire protocol and third-party agents untouched.

The report lists the effective waits in the `Guidance` block and the JSON
carries `transition_quiescence`, one `{transition, ms}` object per marked
step. `diff` reports a wait change as a tuning difference and keeps the graph
compatible. The new `tst_session` test feeds an immediate `Quiescent` report
under a 120 ms local wait and checks that the run lasts about that long,
while the same SUT ends at once with the wait off.

### The post-fix erasure

`TODO.md` item 4 asked for a way to erase pheromone on chosen transitions
after an older log's pheromone has been merged. The answer is the repeatable
`--erase-pheromone TRANSITION`. It runs after every `--log` restore and every
`--reuse-log` replay has rebuilt the teaching. For each named transition it
zeroes the attract and repel values on every edge the transition fires, and
removes the `(marking, T-suffix)` pair entries whose most recent step hash is
that transition. Those are exactly the two places the teaching lives. The
graph, the coverage, and the rest of the pheromone stay: a fixed bug should
not force the campaign to forget the coverage it earned.

The option is resolved as a usage error when the model has no such
transition, so a typo cannot be a silent no-op. Without `--log` or
`--reuse-log` the run warns that there is no merged pheromone to erase. With
a merge, the console prints the number of edge channels and pair entries
removed, and the campaign log records the same note. The intended use is the
repaired transition and the trace that led to it; the merge flags remain the
coarse instrument for a whole channel. The new `tst_ants` test deposits on
two routes, erases one, and checks that only that route's edge and pair
teaching disappear.

### The three selected suggestions

All three feed the "Tweaking the parameters" chapter.

- **The model's frontier deposit.** The root-level
  `"strategy.frontier_deposit": N` (0..1000) is the default for
  `--unexplored-attraction`; the command line is the stronger statement. The
  report's `strategy` object names the model's declaration, while
  `unexplored_attraction` always carries the effective value. The loader
  validates the range, the writer round-trips it, and `diff` reports a change
  as a strategy change. The existing long-running result still says 1.0 is
  enough there, so no shipped model changed.
- **Percentile transition reports.** The transition table now has a
  "Distribution" view beside the means: nearest-rank `p50`, `p90`, and `p99`
  of the event-to-event intervals, with the timed visit count. The JSON keys
  are `p50_ms`, `p90_ms`, and `p99_ms`. A mean hides a bimodal latency, while
  the percentiles show the tail, provided the reader keeps the sample count
  in view. The file log already keeps the raw `timings`; the MariaDB path now
  reads `run_json` and calls `transitionStatsFromRuns`, because the
  `eggembt_transitions` row keeps only one value per run and cannot answer a
  percentile. The `--since`/`--until` half of the original suggestion remains
  open.
- **The semantic-review caution in `diff`.** When the graph is unchanged but
  a label, kind, or annotation moved, the comparison prints a caution and the
  JSON sets `"semantic_review_required": true`. The crash/fixed swap keeps
  its stronger warning and its refusal. The flag is a prompt to read the
  change against the SUT, not a verdict: the replay guard sees only the moved
  labels an old run actually observed.

### Tests and documentation

The new unit coverage is in `tst_jsonnetloader` (the wait and the frontier
deposit: parse, range, round-trip), `tst_netdiff` (both tuning changes are
graph-compatible; a label change raises the semantic flag; a strategy change
does not), `tst_session` (the held report), and `tst_ants` (the erasure). The
`cli_test` scenarios cover the console and JSON surfaces of both options,
their usage errors, the model default and its command-line override, the
erasure note in the campaign log, the warning without a merge source, the
percentile keys and table, and the semantic diff flag. The suite is 21 CTest
entries and 64 CLI scenarios; the full run passed 21/21.

The manual gains the local wait in §6.5, the erasure in §7.3, the option
tables in §8.3, the percentile table in §8.3, the diff caution in §8.9, the
JSON keys in §10.2, the erasure recommendation in §13.6, and a new §14.4
"Reading the timings" beside the updated tuning chapter. The publication
adds the transition annotation, the model's frontier deposit, the local wait,
the erasure and semantic caution, and the new "The shape of a wait"
subsection. The title page no longer names an eggembt version, and the
remaining prose version references were replaced with "the current
implementation"; Appendix II is byte-for-byte identical to the committed
version.

`src/Version.h` and the living references name `v0.2.5`; `README.md`,
`INSTALL.md`, `userdoc.md`, `cli_test.sh`, the publication source and README,
and the campaign-log sample carry the number. The publication is 58 pages
(was 56) and was rebuilt with TeX Live on 9 December 2026; the Appendix I
parameter table was widened to a paragraph column so its longer frontier row
fits, and the build has no overfull boxes.

### What remains

Egge's review, commit, and push. The tracked changes are staged; the untracked
backup files, the lock file, `publication/svg-inkscape/`, and `temp/` are not.

## 64. Update: 10 December 2026 (DeepSeek V4.1 Flash)

### The poll is an idle wait, not a busy loop

`TODO.md` item 9 asked whether `--poll` really polls. It does not. The run
loop waits on `EventQueue::waitForEvents` with a timeout, and the queue is a
condition variable: an event pushed by the agent notifies the wait and is
handled at once. The option is therefore the longest idle interval before
the loop rechecks its own timers, not a sampling interval for the SUT. A
lower value does not make the agent react sooner; it only shortens the silent
stretches before the next timeout wake-up, and those wake-ups are the CPU
cost. The help text, the option table, the manual's budget section, and the
publication's throughput passage now say that. The old "react sooner" and
"busy-waits" wording is gone; no behaviour changed.

### The prelude marker, the T-suffix, and a real reset bug

`TODO.md` item 10 asked what the prelude passage is explaining and whether
prelude plus T-suffix works at all. The old measurement said the marker
collapsed the fork campaign to the edge-only result (three crashes, one long
run, 201 edges), against two crashes, two long runs, and 394 edges with the
corridor normal. That measurement was wrong.

The pair layer keys a visit by the marking and the recent trace cascade. The
cascade is kept in `run_`, and a normal transition extends it; a prelude step
does not. `Session::runOnce` reset the event queue and the tracker at every
run but not `run_`, so each run inherited the previous run's tail. With the
corridor marked prelude, the catastrophe pair at the fork was deposited under
a suffix containing the old run's ending, while the next run started its key
from an empty cascade. The lesson could never be found again, and the
campaign fell back to the edge-only result. Adding `run_.reset()` at the
start of every run fixes the contamination.

The corrected benchmark is parity on all three seeds: two crashes, two long
runs, 394 covered edges, and 412 stimuli for both the normal and the prelude
corridor (four runs of 200 events). The prelude still works because the
deciding step is not a prelude: `mine` or `safe2` is a normal transition and
remains in the T-suffix of length 4. The corridor contributes no prefix to
the key, but the route step itself still separates the two pairs at the fork.
The marker removes the setup from the teaching, not the decision from the
context. The recommendation is to use T-suffix 4 and to mark a prelude only
when the step is boilerplate to the decision as well as to the SUT, never to
hide inconvenient pheromone.

The `pre-flat` control is not an all-prelude comparison. It leaves `mine` a
normal transition, so the catastrophe's way-in is still priced at 1 and the
deposit at 3.75, against 3.0 with flat pricing. Its three crashes and 201
edges therefore do not show that a prelude must collapse the campaign.

The test `testPreludeCorridorOnTheForkBenchmark` now asserts the parity and
is the regression for the per-run reset. The publication's application and
tuning sections and the manual's §13.7 carry the corrected explanation and
the combination recommendation.

### The readers-writers contribution

`TODO.md` item 11 asked for a new test in `contrib`. The model
`contrib/rw-readers-writers.json` has eight places and six transitions: two
writers and three readers request, are granted, and release. The reachability
graph has 50 states and 148 edges, with the target `critical-section-empty`
and the error marking `writer-and-reader-overlap` (a writer and a reader
inside the critical section at once). The agent
`contrib/rw-readers-writers-agent.cpp` builds one binary with two modes.
`buggy` grants a queued writer even when readers are active; `fixed` adds the
missing `readerActive_ == 0` check. Twelve-run campaigns reach
`error_reached` in buggy mode and never reach the error in fixed mode.

The model carries the `cs_writer` inhibitor on `writer_grant`, so a writer
cannot enter while another writer is inside. An earlier draft also put an
inhibitor from `cs_readers` on `writer_grant`; that made the buggy overlap
unreachable, because the model itself refused the grant the agent was meant
to get wrong. Removing that arc leaves the agent's missing check as the only
way to the error. The target is built and registered with the CLI test, which
runs both modes and checks the console and the error marking.

### The three selected suggestions

- **Event notes in `report --trace`.** A run's event notes now follow the
  trace line, prefixed `note` and indented. The console view keeps the first
  1000 characters and appends `[truncated]`; the run log keeps the full text.
  The gdb-command CLI scenario checks that `print credit` output appears in
  the trace.
- **`--log-note` in the machine report.** The campaign JSON now has a
  `notes` array that carries the `--log-note` texts in order, together with
  the campaign's own reuse and erasure notes, so a CI job can attach a phase
  or a build identifier to the report as well as to the campaign log. The
  specification-metadata CLI scenario checks it.
- **Windowed transition reports.** `report --transitions` and `logs
  --transitions` take `--since` and `--until`. A run has no timestamp of its
  own, so the window selects whole attempts by the UTC start on the session
  line; a date-only bound covers the whole day, and an undated log is
  excluded and counted. The console prints a `Transition window` line with
  the kept, outside, and undated run counts, and the JSON adds
  `transition_window`. The file and MariaDB paths share the parser and the
  filter policy. This closes the `--since`/`--until` half of the percentile
  suggestion.

### Tests and documentation

The unit suites are unchanged except for the rewritten prelude regression.
The CLI test now has 65 scenarios, including the readers-writers model in
both modes, the window bounds and their usage errors, the trace notes, and
the JSON notes; the MariaDB test has 17 scenarios, adding the window on the
database path. The full CTest run passed 21 of 21, including
`mariadb_backend`.

The manual gains the event-note and window paragraphs, the `--log-note`
policy, the `--since`/`--until` option rows, the JSON keys, and the corrected
prelude section. The publication's application and tuning passages carry the
corrected prelude result, the event-driven poll wording, and the window
sentence. The publication is 59 pages and was rebuilt with TeX Live on 10
December 2026; the build has no overfull boxes, and Appendix II is
byte-for-byte identical to the committed version.

The living version strings in `src/Version.h`, `README.md`, `INSTALL.md`,
`userdoc.md`, and the publication README now say `v0.2.6`; the campaign-log
sample also carries the new name.

### What remains

Egge's review, commit, and push. The tracked changes are staged; the untracked
backup files, the lock file, `publication/svg-inkscape/`, and `temp/` are not.

## 65. Update: 11 December 2026 (DeepSeek V4.1 Flash)

The tasks in `TODO.md` for this round were:

6. The campaign-log view for `report`.
7. The stored-note size policy.
8. The MariaDB schema migration story.

Added before the commit:

9. Just checking: In a campaign, are the markings and edges stored?
Are they in the database, too? Can they be used in the next campaign,
even if the specification has changed? If the specification has
changed, some of the markings and edges would not be realizable but
most of the old RG could be useful. This might be a cause for a
feature, especially with pruning feature.

10. Can a log created with pairing (T-suffixes) be used as a baseline
for a vanilla run/campaign (which has no T-suffixes)? How about vice
versa? Make this a feature?

11. Yet another termination class: Usage cap, meaning runtime, number of markings, etc.

12. Standing order: Below the title of the publication, the current
version number will be given. No other references to version numbers
in the publication, though.

### The campaign-log view in `report`

`report MODEL --campaign-log FILE` prints the management diary beside a
run-log report or alone. The console and JSON printing moved out of
`cmdCampaignLog` into shared helpers, so `campaign-log` and `report` cannot
drift. The view is read-only and does not feed the step reconstruction:
with `--log`, the diary follows the replay; with no `--log`, only the diary
is shown, and the run-log switches (`--trace`, `--transitions`, `--dot`,
and the rest) are refused with `--trace needs --log`. The report's JSON adds
a `campaign_log` object with the file, header, runs, campaigns, and warnings.
The CLI scenario covers both modes, the JSON key, and the usage errors.

### The stored-note policy

A gdb command at a hot breakpoint can put megabytes into one event note.
`boundedEventNote()` now caps the stored note at 65536 bytes, backs off to a
UTF-8 boundary, and appends
`[truncated: note was N bytes; the stored-note limit is 65536 bytes]`.
`RunLogIO::runLine()` applies the policy, so the file backend and MariaDB
inherit the same form. A cut note sets `"notes_truncated":true` in the run
JSON; MariaDB adds `eggembt_runs.note_truncated` for SQL. A note that already
carries the marker is not cut again. The event keeps its full note in memory;
only the stored form is bounded. The unit tests cover the bound, the marker,
the flag, and a UTF-8 character that straddles the limit. The MariaDB test
runs an agent that emits a 100000-byte note and checks the marker and the
column.

### The schema migration ladder

The database schema version is 2. Version 1 was the layout through the
v0.2.0 columns; version 2 adds `eggembt_runs.note_truncated`. A reader
accepts version 0 or 1 and falls back to the old shape; a writer migrates an
older database in place through the idempotent `ALTER TABLE` and
`CREATE TABLE IF NOT EXISTS` blocks, then stamps every log with the version
it has just written. A database that records a newer version is refused
before any statement touches it, with the advice to upgrade eggembt. No
migration drops data. The MariaDB test covers a version-1 database that the
reader accepts and the next writer upgrades, a version-3 database that every
reader and writer refuses, and the new column's default.

### The review items

**Are the markings and edges stored?** The run log stores the steps, events,
and timing; `report` rebuilds the markings, edges, and coverage by replay,
and `--coverage-elements` is the export. The campaign log keeps aggregate
counts. MariaDB keeps the same run JSON plus the per-transition aggregates,
not a separate graph. A changed specification therefore does not inherit the
old graph: `diff` names the structural changes, and
`--previous OLD --reuse-log LOG` replays the old runs that still fit and
reuses their pheromone only. Storing every marking and edge would duplicate
the graph and age as soon as the model changes.

**Can a T-suffix log baseline a vanilla campaign?** Yes, in both directions.
The pair store is not recorded; the steps are, and the pairs are rebuilt
under the current campaign's `--tsuffix`. A T-suffix log continued without
the layer restores the coverage and ignores the pairs; a vanilla log
continued with `--tsuffix N` rebuilds them from the steps. The CLI scenario
runs both directions and checks that the report replays both runs.

**Is a usage cap a new termination class?** It is the existing family of
boundaries: `--budget` for runtime and `--max-runs`, `--max-events`, and
`--max-states` for runs, events, and markings. The manual now names them as
usage caps and says that a campaign stopped by one is incomplete; the stop
reason already names the cap. No new switch was needed.

**The publication version.** Item 12 asks for the current version below the
title and no other version references. The title block carries `v0.2.7`;
Appendix II remains a literal proof and keeps its historical version
sentence unchanged.

### Tests and documentation

The unit suite adds the stored-note bound and its UTF-8 boundary. The CLI
test now has 66 scenarios, adding the combined and diary-only `report`
views, their usage errors, and the two T-suffix baseline directions. The
MariaDB test has 19 scenarios, adding the version-1 upgrade, the version-3
refusal, and the bounded-note row. The full CTest run passed 21 of 21.

The manual gains the campaign-log view, the stored-note policy, the schema
ladder, the usage-cap wording, and the storage and T-suffix answers. The
publication's evidence trail, T-suffix section, and boundary section carry
the same statements. The PDF was rebuilt with TeX Live on 11 December 2026
for version `v0.2.7` and is 58 pages with no overfull boxes; Appendix II's
source is byte-for-byte identical to the committed version.

The living version strings in `src/Version.h`, `README.md`, `INSTALL.md`,
`userdoc.md`, and the publication README now say `v0.2.7`; the campaign-log
sample also carries the new name.

### What remains

Egge's review, commit, and push. The tracked changes are staged; the
untracked backup files, the lock file, `publication/svg-inkscape/`, and
`temp/` are not.

## 66. Update: 11 December 2026 (DeepSeek V4.1 Flash)

The tasks in `TODO.md` for this round were:

11. Regarding termination class "usage cap", does such a run show as
"stopped" with explanation? This would be good enough for me as a
termination category.

12. From previous TODO-suggestions-by-AI.md, select three new
suggestions and implement them.

### The usage-cap termination class

A capped run keeps the outcome it earned -- normally `completed`, because a
cap is the experiment's boundary and not a SUT fault -- and carries a second
fact beside it: it was stopped by a usage cap. `RunReport` and
`CampaignReport` now hold that flag, the campaign also holds the short cap
name, and the flag travels through `RunRecord`, `PersistedRun`,
`CoverageDb::endRun`, `BeliefTracker::endRun`, the run log, the campaign log
and the JSON writers. The console uses the manager's word: the run line
starts `run 1    stopped`, a lone run closes with
`Run stopped (usage cap: run limit reached)`, a campaign with
`Campaign stopped (usage cap: time budget reached)`, and the `Runs` summary
counts `N stopped (usage cap)` beside the findings. The campaign-log view
prints the same verdict, and `campaign-log` lines carry
`"verdict":"stopped"`.

Three caps are recognised. `run limit reached` and `time budget reached` are
read straight from the campaign stop reason. `state limit reached` is the
third: a campaign can honestly say `coverage complete` over a graph that
`--max-states` truncated, and it is still stopped by its own boundary. The
detail keeps the original wording (`run length limit`,
`campaign time budget reached`), so old readers and logs stay meaningful. A
run that reaches an error marking on its last allowed event stays
`error_reached`, not `stopped`: a finding outranks the cap that happened to
coincide with it. The run JSON and run log carry
`"termination":"usage-cap"`; the campaign JSON and campaign log add
`termination_reason`.

### The three selected suggestions

- **Structured diff details.** `NetChange` carries a list of
  `{field, from, to}` triples beside its prose `detail`, and `netDiffJson`
  writes each as `from_FIELD` and `to_FIELD` (spaces become underscores).
  Places, transitions, markings, the strategy and metadata all fill the
  pairs; additions and removals have no two sides and keep only `detail`.
  The crash/fixed swap keeps both sides even though its generic detail lines
  are folded into the swap sentence.
- **Coverage JSON for the net view.** `report --net-coverage FILE` writes
  `model`, `threshold`, a `places` array of `{id, visits}` and a
  `transitions` array of `{id, label?, kind, hits}`. `visits` is the number of
  reached markings that put a token on the place, and `hits` is the definite
  step count the coloured `--net-dot` drawing uses. The numbers no longer
  have to be recovered from DOT.
- **Match modes in the first view.** `check` and `explore` append a target's
  or error marking's mode when it is not `exact`, so `done (incomplete)` and
  `card-swallowed (covers)` are visible before any diff or campaign. Initial
  markings stay bare because they are always complete.

### Tests and documentation

The unit suite adds the event cap and the state-limit cap in `tst_session`,
the usage-cap round trip and campaign-log verdict in `tst_runlogio`, and the
structured `from_*`/`to_*` fields in `tst_netdiff`. The CLI test now has 67
scenarios: the stopped console forms, the JSON and campaign-log termination
fields, the structured diff JSON, the net-coverage arrays, and the match
modes in both `check` and `explore`. The full CTest run passed 21 of 21.

The manual gains the stopped wording and the `termination` keys in the
usage-cap and JSON sections, the structured diff fields, the
`--net-coverage` row and JSON shape, and the match-mode sentence. The
publication's drawings paragraph carries the net-coverage JSON, its review
paragraph carries the structured diff fields and the first-view modes, and
its boundary paragraph says that a capped run or campaign is shown as
stopped with the cap as the explanation. The PDF was rebuilt with TeX Live
2025 on 11 December 2026 for version `v0.2.8`; it is 59 pages with no
overfull boxes and no undefined references. Appendix II's source is
byte-for-byte identical to the committed version.

The living version strings in `src/Version.h`, `README.md`, `INSTALL.md`,
`userdoc.md`, and the publication README now say `v0.2.8`; the campaign-log
sample also carries the new name.

### What remains

Egge's review, commit, and push. The tracked changes are staged; the
untracked backup files, the lock file, `publication/svg-inkscape/`, and
`temp/` are not.


## 67. Update: 13 December 2026 (DeepSeek V4.1 Flash)

The tasks in `TODO.md` for this round were:

7. Upon reaching an error (transition or marking), is it possible to
continue testing? It should be. However, we need to be able to print
the trace to the error afterwards. Perhaps a new feature.

8. In reports, also show the percentage of the RG covered, if the RG
has been completely generated. Also show the percentage of the partial
RG (and naturally the number of unresolved/open markings).

9. What happens in the following? There is a deadlock in the
specification but it does not occur in the SUT. Is this reported and
how? Equally well, there is a strongly connected component but it is
never traversed in the SUT. Is it reported and how?

10. In the publication, "phase policy veto" is mentioned but is it
defined or explained anywhere? At least it comes out of the blue the
first time. "Hard veto", too, needs some explaining. In some cases, it is
stylistically better to

11. Select three new tasks from your own favourite suggestions.

Item 10 stops at "better to" in the file; the intended direction was
taken as defining the terms where they first appear and pointing the
later suggester remark back to them.

### Error continuation and the trace to the first error

A run may now pass through an error marking or an error transition and
continue. The first certain arrival is recorded as the run's first
error: `ErrorSiteKind` and `FirstError` carry the kind (marking or
transition), the name, and the step. `CoverageDb::recordFirstError`
keeps the first site only, and `adoptFirstError` carries it through a
replay. `RunRecord`, `RunReport`, and `PersistedRun` transport it, the
run log writes `first_error` on the run line, and the per-run JSON
carries the same object (`null` when there was none). The console names
every run that found one under **First errors**, even when the run ended
`completed`; a later ending decides the outcome, not the earlier error.

`report --trace N` inserts `[error: marking 'bad']` or
`[error: transition 'x']` between the steps at the recorded moment, so
the full trace shows both the find and the continuation.
`report --trace-to-error` cuts the chain after that marker, or prints
the whole run when it reached none; with `--trace N` it applies to that
run alone. The replayed report lists the same sites as a top-level
`first_errors` array with a 1-based run number. The run log and the
engine detect the site without changing the error policies or the dump
handling, so a `crash_dump` still ends the run when it crashes the SUT.

### Coverage of the graph and its known part

The coverage block now says which graph its percentages describe.
`CoverageSummary` carries `statesOpen`, `statesIncomplete`,
`boundViolations`, and `graphComplete`; the graph is complete only when
every known state was expanded, no successor was cut by the state limit,
and no bound violation dropped a firing. The console prints either
`graph        complete: the percentages describe the full reachability graph`
or a three-line partial form with the open, incomplete, and
bound-violation counts. The percentages stay the familiar
covered/known ratios; the new line tells the reader whether "known" is
the whole model.

The JSON `coverage.graph` carries `complete`, `states_open`,
`states_incomplete`, and `bound_violations` in every run and campaign
report. `report` now analyzes the model before replaying, so a finite
model's percentages describe the full reachability graph; a truncated
one says `partial` and warns that the percentages are of the known part.
This is the distinction Egge asked for: coverage can be complete over a
graph that the state limit truncated, because the two statements answer
different questions.

### Specification findings

A campaign report now has a **Specification findings** block after the
runs. For the deadlock target and every certain terminal cycle it gives
the number of graph states, the definite SUT hits, the required visits,
and the target phase. The numbers come from a `TargetBoard` refreshed
from the replayed coverage; a deadlock with zero hits is still a
specification deadlock and stays `seeking`, and a certain terminal cycle
the SUT never traversed is listed the same way. The JSON key
`specification_findings` carries `analyzed`, `graph_complete`,
`deadlocks` (`null` or `{states, hits, target, phase}`), and `livelocks`
(an array with the marking as well). A model that was not analyzed or a
graph that is incomplete says so instead of implying that no finding
exists.

The run log does not record `--deadlock-policy` or `--livelock-policy`,
so a replayed report uses the current defaults for the phase; the hit
counts are recorded facts and do not depend on the policy. This is
stated in the manual and the publication rather than hidden in the
implementation.

### Phase policy, phase veto, and hard veto

The publication now defines the terms where the target classes are
introduced. A *phase policy* is one of `veto`, `penalise`, or `ignore`,
chosen with `--satisfied-target-policy`; the default, `veto`, imposes
the *phase veto*, also called the *hard veto*: an input is refused when
every edge it can take from the current belief leads into a
`Forbidden` marking, and the plan search never routes through one. A
partial hazard is not a veto; it is the hazard term of the suggester.
The later suggester remark now says "the phase veto of
Section~
ef{sec:targets}" instead of introducing the term a second
time.

### The three selected suggestions

- **Arc change declarations.** `WeightedArc` carries the same
  `ChangeMark` as places, transitions, and markings. The JSON loader
  accepts and validates `"added"`/`"modified"` on an arc, the writer
  emits it, and the PNML writer keeps it as an XML comment because
  standard PNML has no place for it. The diff reports it as
  `arc go -> s1 (post): annotation none -> added` and keeps the
  declaration in its structured `from_annotation`/`to_annotation`
  fields.
- **Declaration validation.** When the new specification uses a
  declaration at all, `diff` checks every place, transition, arc, and
  named marking against the structural comparison. A declared
  `modified` on an unchanged element, a changed element with no
  declaration, a new element declared `modified`, and an existing
  element declared `added` are named under **Annotation check**, and
  the JSON sets `annotations_consistent` and lists `annotation_issues`.
  `--strict-annotations` turns the block into exit code 1 for CI; the
  comparison itself still exits 0. Arc matching is by place identifier,
  not by array position, so reordering the places cannot invent a
  contradiction.
- **Reproducible publication build.** `publication/build.sh` runs
  `pdflatex`, `bibtex`, and the two further passes in order, refuses an
  overfull box, and in `--check` mode builds in a temporary directory
  and verifies that the PDF carries the version in `src/Version.h`.
  CTest registers `publication_build`; a machine without TeX Live skips
  it with code 77, like the MariaDB and gdb tests. The README now names
  the script, the manual sequence, and the overrides `PDFLATEX`,
  `BIBTEX`, and `PDFTOTEXT`.

### Tests and documentation

The unit suite adds the graph-shape fields and first-error retention in
`tst_coverage`, the first-error JSON round trip in `tst_runlogio`, the
consistent and inconsistent declaration checks in `tst_netdiff`
(including the reordered-place case), the arc marks and their writer
round trip in `tst_jsonnetloader`, the PNML arc comment in `tst_pnml`,
and the first-error marking/transition and graph summary in
`tst_session`. The CLI test now has 71 scenarios: the first-error trace
and its log/JSON records, the complete and partial graph forms, the
specification findings in a live campaign and a report, the annotation
check with and without `--strict-annotations`, and the arc declaration
JSON.

The full CTest run passed 22 of 22. The manual gains the new options,
the first-error and specification-finding views, the graph shape, the
arc declarations, the annotation check, and the JSON keys. The
publication defines the phase policy, the phase veto, and the hard veto,
and adds the coverage-shape, findings, first-error, and declaration
sections. The PDF was rebuilt with TeX Live 2025 on 13 December 2026 for
version `v0.2.9`; it is 60 pages with no overfull boxes and no
undefined references. Appendix II's source is byte-for-byte identical to
the committed version. The title block carries `v0.2.9` and the build
date; no other live version reference remains in the publication.

### What remains

Egge's review, commit, and push. The tracked changes are staged;
`TODO.md` itself is not, and the untracked backup files, the lock file,
`publication/svg-inkscape/`, and `temp/` are not.

## 68. Update: 14 December 2026 (DeepSeek V4.1 Flash)

The task in `TODO.md` for this round was:

T0. There are modifications in the code, marked with a comment
"CoPilot".  They are about an improved ACO. Can you fix them? If you
can, check if they work better than our current primitive/classic ACO.

The modifications were an unfinished MMAS variant. The MMAS parts
were incomplete and partly wrong. The optimistic start was applied only to
edges present at the first deposit, so a lazy expansion added later
edges at zero. The floor was applied to the sparse (marking,
T-suffix) pair store, where it would retain every pair ever deposited;
worse, `depositPairRepel` raised the pair's attract to `tauMax`
instead of leaving it alone. Saturation and `eraseTransition` under
MMAS also erased the trail to zero, below the floor.

The finished rule is opt-in and bounded. `--ant-algorithm primitive`
(the default, with `classic` as a synonym) is the historical colony.
`--ant-algorithm mmas` starts every attractive edge at `tauMax`,
clamps attractive deposits and evaporation to
[`tauMin`, `tauMax`], and returns a saturated or erased attractive
edge to `tauMin`. `--mmas-tau-min-ratio` sets the floor as a fraction
of `tauMax` (default 0.05). The repellent channel and the pair store
keep [0, `tauMax`]: zero means that nothing bad was taught there, and
a pair floor would prevent pruning. The console's colony line names
the rule and, for MMAS, the floor; the campaign JSON carries
`ant_algorithm` and `mmas_tau_min_ratio`, the pheromone dump carries
`algorithm` and `tau_min`. `report` accepts the same two options, so
an MMAS colony can be rebuilt from a log.

`tst_ants` adds three tests: the optimistic start and the floor under
deposits and evaporation, the floor after saturation and erasure, and
the pair-repel isolation together with the pair store's pruning. The
CLI test adds the default and MMAS
console and JSON forms, the `classic` synonym, the usage errors, and
the rebuilt dump; it has 72 scenarios. The full CTest run passed 22 of
22.

The empirical answer is that MMAS is not better on our models. On the
fork benchmark of `tst_pheromone` (1000-state region, graph seed 7,
six runs of 200 events, seeds 1--3, T-suffix 0 and 4), primitive and
MMAS produced identical crashes, productive runs, and coverage; the
same held on the 200-step deep corridor. On the readers-writers model,
twenty seeds of eight 300-event runs with the T-suffix gave 64.6
covered edges on average for primitive and 64.9 for MMAS, a paired
difference of +0.3 with standard deviation 18 (ten wins, nine losses,
one tie). A zero floor and a 0.005 floor stayed within one standard
error. Atm and pots gave identical coverage. The 32,252-state
long-running pipeline gave 280/272/278 edges over three seeds for
primitive and 283/285/276 for MMAS, also mixed. The pair layer and
the event deposits dominate the initial edge values, so the
optimistic start changes little that the campaign can see.

The manual gains the two options, the primitive/MMAS explanation in
section 7.1, the output fields and the rebuild caveat in section 10.5,
and the negative result in section 12.3. The publication defines both
rules in the ant-colony section, cites Stützle and Hoos, and points the
fork result at the new paragraph. The PDF is rebuilt for `v0.2.9` (the
version bump is Egge's), dated 14 December 2026, 59 pages, no overfull
boxes, no undefined references; Appendix II is byte-for-byte
identical.

The other tasks T1--T4 and L1 are untouched. Egge's review, commit,
and push remain. The tracked changes are staged except `TODO.md`; the
untracked backup files, the lock file, `publication/svg-inkscape/`,
and `temp/` are not.

## 69. Update: 15 December 2026 (DeepSeek V4.1 Flash)

The tasks in `TODO.md` for this round were:

> T0. Let's continue the work on MMAS. Is the ants' best solution
> selection mechanism also according to MMAS? Was it implemented at all? This may be
> interesting. Read:
> docs/Comparative_Analysis_of_Four_Prominent_Ant_Colony_.pdf. I think
> the benefits of might show in L1.  We need a new section in the
> publication: "Considering which ACO variants to select". Write a
> draft. (Somehow I get the feeling we already have one of our own.)

> T1. Regarding "report --dot FILE", a better wording for
> "The drawing" would "Visualization". To be fixed in the publication
> and userdoc.md.

> T2. Regarding "The edge channel saturates, and a sought target
> outshouts it". This is something we have to put some signifant effort
> on. (1) Can we change the weight on sought targets, so that for some
> particular instance of the problem, we would overcome it? (2) Can we
> recognize the problem programmatically, especially with a new command
> line feature? Something like "--edge-channel-saturation-detection T1
> T2 T3". This is definitely worth a section in the publication, even if
> it could not be solved." -- Thank you, AI, this was a good find.

> T3. New feature: P-tail, short for "predecessor tail". Goes under
> --ptail <N>, where the default is 3. Instead calculating the T-suffix
> using all of the trace, we only use N previous transitions on the
> trace. This should solve the T-suffix problem of considering any
> difference in the trace as distinctive, which make life harder for
> pheromones. Question: Is there any case where T-suffix is more
> beneficial than P-tail?  IMHO --ptail and --tsuffix are mutually
> exclusive.

> T4. Suppose we have a large part of the RG explored, and we are only
> interested in what happens in the unexplored frontier. One of the
> options is to make one of the frontier markings a priority target and
> label the trace to it as milestones. If need be, mark the transitions
> on the trace to the frontier as prelude. Create a test for this and
> document your findings in the user manual.

> T5. I did some testing on the reader-writers example, running it like
> 35 times with vanilla and T-suffix. However, I failed to reach full
> coverage (which should have happened). Could the reason be that the
> target is about having the readers and writers in an idle
> state. Should't there be a target with 1 writer writing, and another
> with 3 readers reading?

> L1. Using the long-running test for a huge state space, do a daily
> campaign with the following objective: Try to reach full coverage with
> a daily effort of, say, max 5000 markings under a wall-clock cap. The
> next day you will continue with today's pheromones and markings. My
> hypothesis is that after a while the advance is going to be slow. IMHO
> we may need to find a way to run eggembt as quickly as possible to the
> unresolved markings first (this is a candidate for a new feature,
> something like --expansionist), and only then resume to normal
> vanilla/T-suffix order of things. Describe the longterm task test
> setup verbatim. Report daily about the findings and progress.

### T0: the ACO comparison and the missing best-ant rule

The comparison paper is real and its four algorithms are AS, ASRank, MMAS,
and ACS.  It finds ACS fastest on small TSP instances, MMAS competitive at
every scale and strongest at 1000 cities or more, and ASRank the weakest.
It also calls PACS the medium-scale winner although PACS is not one of the
four algorithms it defines; that sentence is a pointer to the family, not
a reproduced result.

The best-ant selection of MMAS is **not** implemented, and the code does
not pretend otherwise.  Our `--ant-algorithm mmas` is the bounded variant:
the attractive channel starts at `tauMax`, and evaporation, deposits,
saturation, and erasure keep it in `[tauMin, tauMax]`; the repellent
channel and the pair store keep `[0, tauMax]`.  There is no iteration-best
or global-best ant whose tour is the only one allowed to deposit.  A
coverage campaign has no scalar tour to rank: the ants are local scouts,
each walk ends at an arrival, and the useful lesson is the target,
milestone, or catastrophe that the walk found.  Ranking walks by length or
by new edges would bias the colony toward one kind of lesson.  Full MMAS
best-ant selection is therefore left as an L1 experiment, not claimed as
implemented.

The publication gains a new section, "Considering which ACO variants to
select", with the citation `abdelmoaty2024comparative`.  It separates the
trail arithmetic that transfers (the optimistic start and the bounds) from
the best-ant selection that does not, and it names the daily long-term
campaign as the testbed for the missing experiment.  The empirical result
of §68 stands: the bounded rule does not beat the primitive rule on the
measured models, because the event deposits and the pair layer dominate
the initial values.

### T1: "Visualization", not "The drawing"

`report --dot FILE` now says "Visualization" in both `userdoc.md` and the
publication.  The remaining occurrences of "drawing" are ordinary English,
not the name of the output.

### T2: the saturation is real, measurable, and now detectable

`--target-attraction N` sets the ants' deposit when they reach a
still-sought target: default 2.0, range 0 to 1000.  The deposit is capped
at `tauMax` like every other one, so the option changes how soon the cap
arrives, not what happens after both channels have arrived.

The fork sweep is the negative result.  With the edge channel only, target
attractions 0, 0.25, 0.5, 1, 2, 5, and 10 all give five crashes, one long
run, 201 covered edges, and 230 stimuli.  The shared edge is at the cap
under both channels in every row; once the target's attract and the
catastrophe's repel are both saturated, the suggester's fixed weights
decide and the deposit size no longer matters.  The unit test now asserts
that invariance rather than printing it, so a future weight change cannot
silently break the finding.

`--edge-channel-saturation-detection T...` takes one or more transition
ids, watches every edge into those transitions, and reports at the end of
the campaign how many watched edges reached the attract cap, the repel
cap, or both, with the largest values seen.  The console prints one line
per transition, the JSON carries `edge_channel_saturation`, and `report`
accepts the option and rebuilds the channels from the log before applying
the same watch.  It is a diagnostic, not a fix: it names the lesson that
is being shouted down.

The readers-writers model makes the conflict visible.  A six-run,
300-event campaign against the built-in simulator, watching the two grant
transitions, reports:

```
Edge-channel saturation
  writer_grant  20 edge(s), attract capped 19, repel capped 13, both 12;
                max attract 9, max repel 9.8
  reader_grant  18 edge(s), attract capped 18, repel capped 17, both 17;
                max attract 9, max repel 9.8
```

The `both` count is the number of edges on which the two lessons have
cancelled each other's information; that count, not the deposit weight,
is the diagnostic.  The user manual rewrites §12.1 around the fork sweep,
the saturation table, and the new option; the publication replaces the
shortcomings placeholder with §9.1.

### T3: the P-tail is a nested suffix family

`--ptail N` (1 to 8; bare `--ptail` means 3) keeps the last N steps and
stores a lesson under every suffix length 1 to N.  A lookup takes the
strongest match among those lengths, so a lesson learned under a five-step
tail is still found by an arrival that shares only its last two steps.
The layer is off until `--ptail` or `--tsuffix` is given, and the two are
mutually exclusive; giving both is a usage error.

The pair key and entry carry their `length`, the deposits store every
length from 1 to N, and a continuation or `report` rebuilds the pairs at
the campaign's length.  The JSON carries `ptail`, the pheromone dump gives
each pair's `length`, and `report --ptail N` must be given the campaign's
value.  The console names the pair layer in `Guidance`.

The answer to whether T-suffix is ever better is yes, in principle.  If a
good and a bad route share their last three steps and differ only at step
six, `--ptail 3` cannot separate them while `--tsuffix 6` can.  The fork
benchmark does not separate the two: `--tsuffix 4`, `--ptail 3`, and
`--ptail 4` each give 201 covered edges for ten seeds, with the same two
seeds at 200.  The choice is a claim about how far back the cause lies,
not a measured win on that model.  The manual gains §7.2.1 and the
publication gains "The P-tail" after the T-suffix section.

### T4: the frontier recipe works when the approach is already explored

The test `frontierTargetRecipe` builds 600 old branches at a hub, a
20-step prelude from the initial marking to the hub, and a 50-step
unexplored corridor whose first marking is the target.  Four runs of 200
events, seeds 1 and 2:

```
                         runs  target hit  covered  milestone  prelude
plain (no target)           4       no          740       -         -
intentional target          1       yes          21       no        no
target + milestone+prelude  1       yes          21       yes       0.00
```

The priority target is the decisive lever: without it every run stays in
the old branches; with it the first run ends at the frontier before the
old region is touched.  The modelling claims hold: the frontier step is
in `milestones_reached`, the prelude edges carry exactly zero attract
pheromone, and the frontier edge carries 2.25 (the target's and the
milestone's deposit).  Distance is the limit: a target 50 steps beyond the
hub is not reached before the old region while the old branches are still
fresh, because the suggester's step cost grows with the distance and a
one-step pheromone bonus cannot outweigh a 50-step detour.  The recipe is
for a target at the edge of the known graph, not a teleport across an
unexplored region.  The manual documents it in §13.8 and the publication
in §10.5.

### T5: the idle target was the missing goal, and the SUT decides the rest

Egge's diagnosis was right.  The original target, `critical-section-empty`,
describes only the idle state; the two active situations had no goal of
their own.  The model now declares `writer-active` and
`three-readers-active` as non-intentional targets.  A non-intentional
target neither ends a run nor legitimizes a terminal cycle; it enters the
target board and the ants' deposit.  Both added states are safe: the error
marking needs a writer and a reader at the same time.

The model has 50 reachable states and 148 edges; twelve states are in the
`writer-and-reader-overlap` error region, the other 38 are safe.  A
300-run campaign with the buggy mode of the agent covers all 50 states
(all 38 safe and all 12 error) and 134 edges.  The erroneous SUT enters
the overlap region even when the suggester avoids it.  The `once` target
is marked satisfied after the first run, and the phase veto then keeps the
*planner* out of the region, but it cannot stop the buggy SUT from failing
on its own; the first six runs cover all twelve error states.  The fixed
mode, which never overlaps, covers 37 of 50 states and 70 edges: it
reaches 37 of the 38 safe states, including `three-readers-active` in the
first run, but it cannot reach the twelve error states because its
behaviour is correct.  The one safe state the fixed mode misses,
`writer_queuing:2, reader_idle:3`, is an ordering state that the built-in
simulator covers; with `--satisfied-target-policy ignore`, the simulator
covers all 50 states and 147 edges.

So full coverage is possible, but only with a SUT that can actually enter
the error region; a correct SUT cannot, and its 37/50 is the honest
result.  Weakening the error target would not change that.  The manual
rewrites §13.3 and the publication rewrites §10.4 around this finding.

### L1: day 1 of the daily campaign

The setup is deliberately simple: the long-running model, the `both-fixed`
agent, coverage priority, 40 ms quiescence, a 300-second budget, and a run
cap chosen to land near 5,000 new markings.  Day 1 was:

```
./build/eggembt campaign contrib/long-running.json \
  --agent "./build/long-running-agent both-fixed" \
  --quiescence 40 --goal-priority coverage \
  --budget 300s --max-runs 180 \
  --log contrib/long-running.runs.jsonl \
  --log-file contrib/long-running.campaign.jsonl \
  --log-note "L1 daily campaign, 15 December 2026, day 1: about 5000 new markings"
```

It stopped on the run limit after 180 runs and 91.8 seconds, not on the
budget.  Coverage rose to 5,032 of 32,252 markings (16%), 5,568 of 43,002
edges (13%), and all 138 transitions.  The colony walked 11,505 rounds
and 230,100 ant walks.  A three-run continuation on a copy of the log
restored the 180 earlier runs and continued from 5,032 to 5,090 markings
and 5,635 edges, which confirms that `--log` starts a new attempt from
today's pheromones and coverage.

The 800-run shakedown before the daily series had already calibrated the
shape: 453 seconds, 12,957 markings and 15,066 edges, 44,086 ant rounds,
and 881,720 walks.  The daily run cap, not the clock, is the control; the
next days will use the same command and report the marginal yield as the
easy frontier is consumed.  The run log is `contrib/long-running.runs.jsonl`
(untracked because of its size); the tracked campaign log is
`contrib/long-running.campaign.jsonl`.

### Build and records

The version is `v0.3.1` in `src/Version.h`, the publication title, the
README, INSTALL, and the CLI test's version pin.  The publication is dated
15 December 2026 and has 64 pages, no overfull boxes, and no undefined
references; Appendix II is byte-for-byte identical to the committed
version.  The full CTest run passed all 22 tests, including `cli_test` and
`publication_build`.  The tracked changes are staged except `TODO.md`;
the untracked backup files, the lock file, `publication/svg-inkscape/`,
`temp/`, and the L1 run log are not staged.  Egge's review, commit, and
push remain.  The new M1--M5 tasks are left for the next round.

## 70. Update: 18 December 2026 (DeepSeek V4.1 Flash)

The tasks in `TODO.md` for this round were:

> T1. Change the expression "primitive" regarding ACO into "classic"
> throughout in documentation and code. The command line flag, too.

> T2. In the ACO algorithms comparison, MMAS excels for graphs larger
> than 1000. There is yet another algorthm, called PACS, which is said
> to be the best for graphs < 1000. We need to explore it as well. The
> same applies to GACS, even more so, see docs/modelling-07-00130.pdf.

> T3. This is a general comment but may prove useful. Please comment on
> this. A combination of different strategies in the ant walk may prove
> to be useful, too. Classic, MMAS, PACS, GACS, some more perhaps?
> Regarding the ACO variants, their comparison is always based on the
> Travelling Salesman Problem. Our problem is a bit different and
> specialized. The need for T-suffix and P-tail is obvious. How about
> having some forward view as well? I mean, the ants could play the
> token game ahead a couple of turns and see what is coming up there.

> T4. If we already do not have a usage cap for markings, implement
> it. It's --max-states, right?

> T5. Publication: The subsection "Scaling the longrunning campaign"
> needs results for MMAS. Each of the results needs to have the CPU time
> used.

> L1. [Unchanged] Using the long-running test for a huge state space, do a daily
> campaign with the following objective: Try to reach full coverage with
> a daily effort of, say, max 5000 markings under a wall-clock cap. The
> next day you will continue with today's pheromones and markings. My
> hypothesis is that after a while the advance is going to be slow. IMHO
> we may need to find a way to run eggembt as quickly as possible to the
> unresolved markings first (this is a candidate for a new feature,
> something like --expansionist), and only then resume to normal
> vanilla/T-suffix order of things. Describe the longterm task test
> setup verbatim. Report daily about the findings and progress.

### T1: "classic", not "primitive"

The rename is a plain substitution with one compatibility decision.  The
enum value is `AntAlgorithm::ClassicACO`, `toString` returns `classic`, the
parser accepts `classic | mmas | pacs | gacs`, and the help text, the
console's colony line, the campaign JSON (`ant_algorithm`), the pheromone
dump (`algorithm`) and the tests all use the new word.  The manual and the
publication were rewritten in the same pass; no user-facing sentence says
"primitive" any more.  The parser comment and the previous round's record
keep the word only to explain the rename.

`primitive` is not kept as an alias.  The word appeared in the v0.3.1
development cycle, no committed run log, campaign log or report spells it,
and a permanent alias would make two names for one default.  A user who
passes it gets the ordinary usage error, which the CLI test now pins:

```
eggembt run: --ant-algorithm needs classic, mmas, pacs or gacs, not "primitive"
Try: eggembt run --help
```

### T2: PACS and GACS

Both variants are implemented as additional trail rules over the same
channels and deposits.

**PACS.** The comparison paper names PACS as the medium-scale winner but
does not define it among the four algorithms it evaluates.  The
population-based method it points to defines its update over tours, and a
coverage walk is not a tour, so the implementation is explicitly a
translation.  Every walk is scored by the rewards its arrivals earned (a
sought target 3, a fresh frontier 2, a catastrophe -2, and an expansion 1);
the best `--ant-population N` walks (default 10) are kept, and an edge that
a share `q` of the population used gains `q * 1.0` of extra attractive
weight.  The share is per walk, not per visit: a walk that crosses the same
edge twice still contributes one member's share, so no walk can outweigh the
population by repetition.  The bonus is transient: it is recomputed when the
population changes, is not evaporated, and is not written to a pheromone
dump.  Only a walk with a positive net score competes; a walk that earns
nothing is not an elite, and an empty population adds no bonus.

**GACS.** The implementation follows Wang, Zhang, and Li (2026).  It keeps
the MMAS bounds and the PACS population and adds the paper's three
mechanisms: a candidate list of the `K` strongest input edges at a
branching marking (`--gacs-candidates`, default 25, 0 disables it), an
adaptive deposit weight that grows from 1 toward 3
(`omega(t) = 1 + 2 (1 - e^{-t/500})`), and stagnation smoothing toward
`tauMax` (`--gacs-stagnation` 15, `--gacs-smoothing` 0.3).  The candidate
list prunes only the tester's inputs; the SUT's own moves are offered, not
chosen.  The paper's fixed iteration horizon is replaced by 500 iterations
because a campaign has no fixed total.

The console names the rule and the applicable knobs; the campaign JSON
always carries `ant_algorithm`, `ant_population`, `gacs_candidates`,
`gacs_stagnation`, `gacs_smoothing`, `lookahead`,
`population_replacements`, `smoothing_events`, and `lookahead_checks`.
`tst_ants` gains a PACS population test and a GACS stagnation test.  The
CLI test runs both rules, checks the console and JSON forms, and checks the
usage errors.

The measurements are in the T3 section below and in the 120-second table of
the publication.  The short version is that MMAS is the only single rule
ahead of classic on the pipeline, and only by 1.8% at the budget (0.2% at
equal runs); PACS tracks classic within 1.2% and changes its first choice
only at run 356; GACS is 24.5% below classic; and the forward view costs
more than it returns.  The publication says so, and records that the
comparison paper's PACS win is not confirmed on this model.

### T3: combinations and the forward view

Egge's comment has two parts, and they take different answers.

**Combining strategies.**  The mechanisms are not mutually exclusive.
GACS is already a combination of the MMAS bounds, the PACS population, a
candidate list, an adaptive deposit weight, and stagnation smoothing, and
the forward view composes with any trail rule.  The cost is per choice:
the population is rebuilt when it changes, the candidate list ranks the
outgoing inputs, and the view searches a bounded neighbourhood for every
candidate edge.  A blind mixture would therefore confound the benefit with
the cost.  The fair protocol is a factorial experiment at equal effort:
fix the model, the seed, the wall budget, and the run cap, measure coverage
and fresh markings per CPU-second as well as per run, and keep a
combination only when it beats each component on the same evidence.  Until
that grid exists, the variants stay opt-in and the default stays classic.

**The forward view.**  The ants can play the token game ahead a few turns,
and the option is `--lookahead N` (0..8, default 0).  From the marking an
edge would enter, the ant searches the explored graph breadth-first for up
to `N` edge steps, capped at 256 markings.  A still-sought target, an
unexpanded marking or an uncovered outgoing edge within the view adds 1.0
to the edge's attractive weight; a forbidden marking adds 1.0 to its repel.
The view is a hint from the current graph and coverage, not a second
exploration.  The semantics were tightened during the round: `N` means `N`
edge steps, so a state reached at depth `N` is inspected but its outgoing
edges (step `N+1`) are not.  The first implementation scored one step too
far; the 120-second sample was rerun after the fix, so the table and the
text describe the same rule.  The PACS and GACS rows were rerun once more
after the population share was made per walk and elite membership was
restricted to positive-reward walks.

The six campaigns, all on seed 0 and ant seed 0 under the 120-second budget
and the 800-run cap, were rerun sequentially on the rebuilt v0.3.3 binary
under one campaign log:

| rule | runs | markings/edges | CPU (s) |
|---|---|---|---|
| classic | 356 | 7,970/9,033 | 106.6 |
| MMAS | 365 | 8,115/9,205 | 107.9 |
| PACS | 363 | 8,063/9,145 | 107.0 |
| GACS | 304 | 6,020/6,925 | 108.0 |
| `--lookahead 2` | 303 | 7,207/8,110 | 107.7 |
| GACS + `--lookahead 1` | 285 | 5,566/6,415 | 106.0 |

Every campaign stopped on the time budget, not the run cap.  The run counts
differ because each mechanism chooses at a different cost, while the CPU
column shows that all six consumed 106.0 to 108.0 seconds of CPU, a 1.9%
spread, so the fixed wall budget is close to equal CPU effort.  The table
supersedes the pre-flush numbers: the old ranking was mostly an artifact of
the classic rule's denormal slowdown and of clocks that differed between
waves.

MMAS is the only single rule ahead of classic: +145 markings (+1.8%) and
+172 edges (+1.9%) for 1.3 more CPU seconds (+1.2%).  Most of that final gap
is its nine extra runs.  At equal 356 runs MMAS is only 13 markings and 14
edges ahead (0.2%); its cumulative lead peaks at 64 markings at run 183
before falling to 13 at equal 356 runs.  PACS is all but
indistinguishable: its cumulative coverage is identical to classic through
355 runs, the first difference is run 356 (one
marking, two edges), and its final +1.2% in both columns is seven extra runs
at the wall-clock budget, not a per-run gain.  The population bonus did not
change a choice on this model until run 356.

The population admitted only 20 walks, twice its size: ten filled it and
ten later walks replaced members.  After that no later walk displaced a
member: walks tie at the same reward (a target is 3, a frontier 2), and an
equal score does not replace the worst.  The bonus
therefore described the same set of walks for the rest of the campaign, and
its share (at most 0.1 per edge with a full population) is small against the
established trails, which is why PACS tracks classic.  This is a real
limitation of the translation: the PACS paper's medium-scale win is not
confirmed by this model and sample.  The earlier PACS pass before the
per-walk share and positive-only rule reached 5,981/6,669 in 103.1 CPU
seconds; the stricter population on the pre-flush build reached 7,119/8,012
in 110.8 seconds; the final build reached 8,063/9,145 in 107.0 seconds.

GACS is 24.5% below classic in markings and 23.3% below in edges at the wall
budget, and 16.3%/14.5% below at equal 304 runs.  Its smoothing fired 1,278
times, so the stagnation rule was active rather than dormant.  The candidate
list and smoothing cost 0.355 CPU seconds per run against 0.299 for classic,
19% more, and GACS loses coverage even at equal runs; this is evidence
against this GACS translation on the pipeline, not a refutation of the
paper's TSP result.  The forward view does not pay for its search: two-step
look-ahead at 303 runs ends 9.6% below classic at the budget, but at equal
303 runs it is 26 markings and 24 edges ahead (0.4%).  Its breadth-first
search raises CPU cost per run from 0.299 to 0.355 seconds and cuts runs by
15%.  On GACS, one-step look-ahead ends 7.5% below GACS at the budget and
3.1% below at equal 285 runs, with 5% more CPU per run.  Neither look-ahead
gives a large enough per-run gain to repay its search.

The selection rule follows from the same evidence: classic is the default;
MMAS is the large-graph option from the literature, though here it is nearly
tied with classic; PACS when a population of paying walks is a better summary
than a single trail, which this translation did not achieve; GACS when its
candidate list and stagnation control fit the branching pattern, which they
did not on this model; and the forward view as an orthogonal experiment.  No
combination is shipped as a default before the factorial experiment supports
it.

### T4: the marking cap is `--max-markings`

No, `--max-states` is not a campaign marking cap.  It bounds the
reachability graph: it stops the tool from creating more states, so it
limits what the exploration can see, not how much the campaign has learned.
The campaign cap is the new `--max-markings N` (default 0, off).

`--max-markings N` counts the fresh markings credited during this campaign
and stops after the run that crosses `N`; that run is kept, so the final
count can exceed the cap by the run's last new markings.  The stop reason is
`marking limit reached`, the termination class is `usage-cap`, and the count
and the cap are in the campaign JSON (`new_markings`, `max_markings`), the
campaign log and the campaign-log view.  The console prints the reason and
a line such as `marking cap: 12 new, cap 2 (the crossing run is kept)`.
`--max-states` keeps its own meaning and its own stop path.

The CLI test creates a campaign that reaches the cap, checks the stop
reason, the usage-cap termination, the JSON counts, and the range error on a
negative value.  Days 2 and 3 of L1 did not reach their 5,000-marking cap:
the 240-run limit stopped them first, so the cap is headroom for the next
days, not the control yet.

### T5: MMAS rows and CPU time

The campaign report now carries the process CPU time, user plus system, in
`time.cpu_ms`; the console prints it after the wall time, and the campaign
log and its view carry `cpu_ms` beside `wall_ms`.  The measurement uses
`std::clock()` around `runCampaign`, so it excludes the time the process
spends waiting for the SUT and the agent.  On a 10-second real-agent
campaign it agreed with `/usr/bin/time` within about 2%.

The matrix also exposed a numerical artifact.  The classic rule lets an
unattended trail decay toward zero, and after enough iterations a float
reaches the denormal range, where arithmetic is much slower.  The colony
now flushes a trail below `1e-30` to zero; the value is far below the
`+0.1` base of the weight, so no choice changes.  A 100-run probe cut
classic's CPU from 32.4 to 28.3 seconds with an identical coverage curve.
MMAS never sees the artifact because its floor is 0.5, but the flush
changed the classic rows enough that the whole 480-second matrix was
rerun on the final binary.

The publication's long-running subsection was rebuilt around that
480-second matrix: classic and MMAS for vanilla, `--tsuffix 4` and
`--evaporate-between-runs`, each with the default seed pair (seed 0, ant
seed 1) and with `--seed 7 --ant-seed 7` and `--seed 13 --ant-seed 13`,
plus the three no-ant controls.  Every one of the 21 campaigns reached the
800-run limit before the 480-second budget, so the coverage columns are an
equal-run comparison and the CPU columns give the cost of those 800 runs.
The CPU time ranges from 197.6 to 321.2 seconds and the wall time from 219.0
to 411.7 seconds; the difference is waiting for the agent, the SUT, and the
co-running campaign.

At 800 runs MMAS is 0.1% below classic on vanilla, 0.3% above it with the
T-suffix and 0.7% above it with between-run evaporation; the paired
coverage differences run from -24 to +187 markings.  MMAS costs 5.2 more
CPU seconds on vanilla, 5.2 on the T-suffix and 1.5 on evaporation.  The
bounded trails therefore buy no coverage at equal runs on this model; the
case for MMAS remains the large-graph literature and its small lead in the
120-second screen, not this table.  The T-suffix is neutral: all pairs are
identical through 45 runs, with first differences at run 46 (classic seed
13), 48 (MMAS seed 0), 132 and 159 (seed 7), 255 (MMAS seed 13), and 530
(classic seed 0); the largest final gap is 44 markings (0.3%), and the
classic mean is 0.2% lower while the MMAS mean is 0.1% higher.
Between-run evaporation is 1.7% behind vanilla at 800 runs under classic
and 1.0% behind under MMAS, but it uses about 15% less CPU, because the
trails age once per run instead of once per suggestion.

The no-ant control is the seed-sensitive row.  Seed 0 ends at 10,430
markings and 12,539 edges with 130 of 138 transitions, 19% below classic
vanilla; seeds 7 and 13 end within 0.3% of classic vanilla and cover all
138 transitions.  Its CPU time is about 205 seconds, roughly 30% below
the vanilla ant campaigns.  The colony's benefit on this model is
therefore the recovery from an unlucky first branch, not a higher
per-run yield, and it costs about a third more CPU.

The unresolved-frontier screen was rerun on the same binary with the
matrix's other seed pair, seed 0 and ant seed 1.  Its default row
reproduces the classic vanilla equal-run counts, and the table reports runs
and CPU beside every row.  The 64, 256, and 1000 rows are identical through
308 runs; N=0 ends at 5,521/6,429 after 305 runs and 107.3 CPU seconds,
while the default ends at 7,023/7,887 after 290 runs and 106.6 CPU
seconds.  At equal runs 0 is 30% behind in markings at 100 runs, so the
benefit is zero against any positive value, not a gradient.

The old table stopped on the 480-second budget after 133 to 185 runs.
The final build reaches the 800-run limit in every row.  The earlier
poll and solo throughput controls described the old wall-clock cut and
are not quoted in the new subsection; the new rule is that a wall-clock
difference is not a guidance difference, and the CPU column is reported
beside every coverage result.  The equal-run table at 50 and 100 runs
still reproduces the earlier values exactly.

### L1: days 2 and 3 of the daily campaign

Day 2 kept the setup and continued from day 1's run log:

```
./build/eggembt campaign contrib/long-running.json \
  --agent "./build/long-running-agent both-fixed" \
  --quiescence 40 --goal-priority coverage \
  --budget 300s --max-runs 240 --max-markings 5000 \
  --log contrib/long-running.runs.jsonl \
  --log-file contrib/long-running.campaign.jsonl \
  --log-note "L1 daily campaign, 15 December 2026, day 2: about 5000 new markings"
```

The replay restored the 180 runs of day 1 and started a new attempt.  Day 2
added 240 runs, 3,864 fresh markings and 4,584 edges in 111.9 seconds (103.5
seconds of CPU), reaching 8,896 of 32,252 markings (28%) and 10,152 of 43,002
edges (24%), with all 138 transitions again.  The run limit stopped it, not
the marking cap.  The marginal yield fell from 28.0 to 16.1 fresh markings
per run as the easy frontier was consumed, which is the slow-down the
hypothesis predicted, but the daily yield is still far from exhausted.  The
run log is `contrib/long-running.runs.jsonl` (untracked); the tracked campaign
diary is `contrib/long-running.campaign.jsonl`.

Day 3 used the same command with the day 3 note:

```
./build/eggembt campaign contrib/long-running.json \
  --agent "./build/long-running-agent both-fixed" \
  --quiescence 40 --goal-priority coverage \
  --budget 300s --max-runs 240 --max-markings 5000 \
  --log contrib/long-running.runs.jsonl \
  --log-file contrib/long-running.campaign.jsonl \
  --log-note "L1 daily campaign, 17 December 2026, day 3: about 5000 new markings"
```

It added 240 runs, 2,718 fresh markings and 3,291 edges in 97.7 seconds
(88.4 seconds of CPU, campaign 35), reaching 11,614 of 32,252 markings
(36%) and 13,443 of 43,002 edges (31%), with all 138 transitions again.
The run limit stopped it, not the marking cap, so the cap remains
headroom; the entry carries `new_markings` 2,718 and `max_markings` 5000.
The marginal yield fell from 16.1 to 11.3 fresh markings per run, and the
daily addition has more than halved since day 1 (5,032, 3,864, 2,718).
The run log now holds 660 runs.

Day 4 will use the same command and the same cap.  The frontier still
pays, but the gain is shrinking quickly and the marking cap is not yet
the binding limit.

### Build and records

The version is `v0.3.3` in `src/Version.h`, the publication title, the
README, INSTALL, and the CLI test's pin.  The publication is dated
18 December 2026 and has 67 pages, no overfull boxes, and no undefined
references; Appendix II is byte-for-byte identical to the committed
version.  The full CTest run passed all 22 tests, including `cli_test` and
`publication_build`.  The tracked changes are staged except `TODO.md`;
the untracked backup files, the lock file, `publication/svg-inkscape/`,
`temp/` and the L1 run log are not staged.  Egge's review, commit, and
push remain.  T6 (the Heawood agent) and the L2/L3 long-term series are
left for the next round.

## 71. Update: 19 December 2026 (DeepSeek V4.1 Flash)

The tasks in `TODO.md` for this round were:

> T12. [New] Implement Scratch and Persistent from
> docs/question-egge-claude.md and run them long-running against Classic
> and MMAS.

> T13. [New] The new documents in docs formulate better what this is all about:
> Our problem is not a TSP problem but pursuing for coverage in exploration.

> L1. [Unchanged] Using the long-running test for a huge state space, do a daily
> campaign with the following objective: Try to reach full coverage with
> a daily effort of, say, max 5000 markings under a wall-clock cap. The
> next day you will continue with today's pheromones and markings. My
> hypothesis is that after a while the advance is going to be slow. IMHO
> we may need to find a way to run eggembt as quickly as possible to the
> unresolved markings first (this is a candidate for a new feature,
> something like --expansionist), and only then resume to normal
> vanilla/T-suffix order of things. Describe the longterm task test
> setup verbatim. Report daily about the findings and progress.

### T12: Scratch and Persistent, and the clean long-running wave

Two trail rules were added from `docs/question-egge-claude.md`:
`--ant-algorithm scratch` and `--ant-algorithm persistent`.  Both replace
the saturating `1/(1 + hits)` novelty on input edges with

    novelty(e) = (1 + n_cov(e) + eta * n_ant(e))^(-kappa)

where `n_cov(e)` is the edge's definite real-run coverage count and
`n_ant(e)` is its virtual visits in the current colony iteration.  The
virtual counts reset at the start of every `iterate()`, not the learned
coverage counts.  After an ant traverses a controllable input edge,
`n_ant(e)` increments once and `local_updates` advances; the SUT's own
environment moves get neither a virtual visit nor a local update.
`scratch` leaves the learned channels untouched.  `persistent` also pulls
the attractive channel toward `a0`, `a(e) <- (1 - xi) * a(e) + xi * a0`,
clamped to `[0, tauMax]`; it never touches the repel channel.  Both rules
use the ACS pseudo-random-proportional choice on input edges: with
probability `q0` the ant takes the heaviest input edge, otherwise it
samples proportionally as before.  `q0=0` is pure sampling; environment
moves keep their own rule.  The coverage saturation wipe still applies to
Scratch and Persistent; only the novelty factor is replaced, and the
bounded trails remain MMAS/GACS only.  Classic, MMAS, PACS, GACS, and the
forward view keep their previous behavior.

The defaults are `xi=0.1`, `a0=0`, `q0=0.3`, `kappa=1.0`, and `eta=0.5`.
The CLI accepts `xi` in 0..1, `a0`, `kappa`, and `eta` in 0..100, and `q0`
in 0..1; out-of-range values are usage errors.  The console guidance line
appends `(xi ..., a0 ..., q0 ..., kappa ..., eta ..., local updates N)`
for these rules.  Campaign JSON carries `ant_algorithm`, `xi`, `a0`,
`q0`, `kappa`, `eta`, and `local_updates`; the pheromone dump carries
`algorithm` and the five knobs; `report --ant-algorithm` accepts the new
rule names.  Tests were added to `tst_ants.cpp` and `cli_test.sh`
including `q0=0`, `q0=0.3`, the console line, JSON fields, the pheromone
dump, and range errors.

The clean T12 wave ran sequentially on 19 December 2026
(`temp/v034/t12clean/`), seed 0 and ant seed 0, `--max-runs 800
--quiescence 40 --goal-priority coverage`, 120-second budget.  All ten
campaigns stopped on the time budget after 228 to 256 runs, well under
the 800-run cap.  Final markings/edges, CPU seconds, and local updates:

- `classic`: 253 runs, 6,392/7,145, 100.7 CPU s, 0 updates.
- `classic --tsuffix 4`: 244 runs, 6,230/6,956, 101.8 CPU s, 0.
- `MMAS`: 250 runs, 6,373/7,118, 101.8 CPU s, 0.
- `Scratch q0=0`: 247 runs, 6,288/7,023, 101.5 CPU s, 1,113,985.
- `Scratch q0=0 --tsuffix 4`: 241 runs, 6,171/6,887, 102.0 CPU s,
  1,079,865.
- `Scratch q0=0.3`: 246 runs, 6,184/6,917, 101.3 CPU s, 1,117,970.
- `Scratch q0=0.3 --tsuffix 4`: 228 runs, 5,850/6,527, 97.8 CPU s,
  1,017,911.
- `Persistent q0=0`: 256 runs, 6,468/7,231, 104.1 CPU s, 1,163,799.
- `Persistent q0=0.3`: 255 runs, 6,284/7,043, 103.6 CPU s, 1,171,470.
- `Persistent q0=0.3 --tsuffix 4`: 238 runs, 5,973/6,681, 100.7 CPU s,
  1,080,517.

At equal 228 runs classic has 5,928/6,608, MMAS 5,956/6,636 (+28/+28,
+0.47%/+0.42%), Scratch with `q0=0` 5,950/6,630 (+22/+22, +0.37%/+0.33%),
and Persistent with `q0=0` 5,960/6,640 (+32/+32, +0.54%/+0.48%).  The
default greedy draw `q0=0.3` loses at equal 228 runs: Scratch is
5,858/6,538 (-70/-70, -1.18%) and Persistent 5,806/6,486 (-122/-122,
-2.06%).  At 100 runs both pure-sampling rows are 96 markings (3.0%)
ahead of their greedy counterparts; at 228 pure sampling is ahead by
1.6% under Scratch and 2.6% under Persistent.  At 250 runs classic has
6,349/7,095, Persistent `q0=0` 6,356/7,102 (+7), and MMAS 6,373/7,118
(+24/+23).  The persistent pull toward `a0=0` adds no consistent edge
over Scratch: at 100 runs Persistent `q0=0` is 9 markings behind it, at
228 it is 10 ahead.  Final run-count gaps dominate most final totals:
Persistent `q0=0` has three runs over classic at 256 against 253, and
Scratch `q0=0` has three fewer than MMAS at 247 against 250.  CPU per
run stays in a 0.40--0.43 second band across the rows, and local updates
run about 4,500 times per run.  T-suffix 4 changes no choice in these
short rows: each suffix row matches its non-suffix counterpart run for
run through every complete run of the suffix row (243 for classic, 240
for Scratch `q0=0`, 227 for Scratch `q0=0.3`, 237 for Persistent
`q0=0.3`), and its final lower total is the wall-cut last run.

The original T12 wave on 18 December (`temp/v034/t12/`) was also
sequential at 120 seconds and stopped on the time budget after 259 to
309 runs; all ten campaigns have the same equal-run curves as the clean
wave through every complete clean run.  Its final results (runs,
markings/edges, CPU s) were: classic 259, 6,491/7,261, 104.6;
classic-ts4 309, 7,281/8,201, 110.5; MMAS 269, 6,668/7,468, 106.8;
Scratch `q0=0` 299, 7,109/8,001, 109.8; Scratch `q0=0` ts4 305,
7,197/8,107, 110.4; Scratch `q0=0.3` 309, 7,175/8,095, 110.6; Scratch
`q0=0.3` ts4 308, 7,168/8,087, 111.0; Persistent `q0=0` 307,
7,241/8,156, 111.0; Persistent `q0=0.3` 307, 7,137/8,052, 110.2;
Persistent ts4 303, 7,077/7,981, 110.0.  The earlier 17 December
v0.3.3 screen (`temp/v032/t3/`) has 356 classic runs (355 complete plus
a wall-cut 356th), 7,970/9,033 in 106.6 CPU s and 365 MMAS runs (364
complete), 8,115/9,205 in 107.9 CPU s; the clean wave matches both
curves through all its complete runs (252 and 249) and has 253 and 250
runs at 100.7 and 101.8 CPU seconds.  The difference is host load and
runs completed per wall second, not a change in classic or MMAS: the
busy desktop was carrying about load 7.6.  The limits are one seed
(seed 0, ant seed 0), wall-budget truncation of the last run, host load
across waves, and only equal-run comparisons; the clean wave is a
sample, not a ranking.  No material coverage win appears, so Scratch
and Persistent remain opt-in experiments; `q0=0` was the better
measured setting on this seed than the default `q0=0.3`.

### T13: Coverage in exploration, not tour construction

The publication's Section 7 now opens with the new subsection "Coverage
in exploration, not tour construction" (`sec:coverage-exploration`).
It states the problem directly: a coverage campaign has no fixed list
of cities to visit once and no tour length to minimize.  Its graph is
the reachability graph of a Petri net, discovered while the campaign
runs; what the colony pursues is coverage in exploration---markings,
edges, transitions, and declared targets that have not been covered
yet---with open-ended runs, SUT moves, growing states, and rewards that
lose value once covered.  A deposit is a local lesson about an arrival,
not a share of a global route length.

The subsection cites the lines of work that fit the problem better than
TSP construction: Wagner, Lindenbaum, and Bruckstein's distributed
covering by ant-robots with evaporating traces (`wagner1999distributed`)
(IEEE Transactions on Robotics and Automation 15(5):918--933, 1999,
DOI 10.1109/70.795795); Korf's real-time heuristic search
(`korf1990real`; Artificial Intelligence 42(2--3):189--211, 1990,
DOI 10.1016/0004-3702(90)90054-4); Rezvanian, Vahidipour, and
Sadollah's overview of ACO for dynamic optimization
(`rezvanian2024overview`; IntechOpen chapter, 2024, DOI
10.5772/intechopen.111839, ISBN 9781837691807/9781837691814); and
Kaur, Kaur, and Budwal's review of ACO in model-based software testing
(`kaur2018application`; International Journal of Computer Sciences
and Engineering 6(3):370--374, 2018, DOI 10.26438/ijcse/v6i3.370374).
The TSP literature remains the largest source of named mechanisms, but
its results transfer as trail arithmetic and mechanisms, not as a
complete recipe.  The bibliography was cleaned up in the same pass:
the misdated `Kaur_Kaur_Budwal_2025` entry was replaced by the
corrected `kaur2018application`, the three verified references above
were added (`rezvanian2024overview`, `wagner1999distributed`,
`korf1990real`), and the duplicate `Wagner1999Distributed` and unused
`Wagner2000ANTS` and `Yanovski2003Distributed` entries were removed.

The manual's Section 7.1 gained the same framing paragraph, a heading
naming "Classic, MMAS, PACS, GACS, Scratch, and Persistent trails", the
Scratch/Persistent semantics and option ranges, and updated guidance
and JSON descriptions.  The option tables in Section 8.3 and the report
table list the new algorithm names and five knobs; Section 10.2 names
the new JSON fields; Section 12.1 states that the saturation wipe is
unchanged under Scratch/Persistent and that they remain experiments.
The publication's Definition of saturation gained the same note, and
Appendix I lists the new defaults and symbols.

### L1: day 4 of the daily campaign

The setup is the same command with the day 4 note:

```
./build/eggembt campaign contrib/long-running.json \
  --agent "./build/long-running-agent both-fixed" \
  --quiescence 40 --goal-priority coverage \
  --budget 300s --max-runs 240 --max-markings 5000 \
  --log contrib/long-running.runs.jsonl \
  --log-file contrib/long-running.campaign.jsonl \
  --log-note "L1 daily campaign, 18 December 2026, day 4: about 5000 new markings"
```

The note says 18 December 2026, but campaign entry 36 in the tracked
`contrib/long-running.campaign.jsonl` is timestamped
`2026-12-19T06:49:10Z` with runs from `06:47:56Z` to `06:49:10Z`, so day
4 actually ran on 19 December 2026.  The append-only record keeps the
note verbatim; the discrepancy is reported rather than rewritten.  The
run log `contrib/long-running.runs.jsonl` is untracked and now holds
900 runs.  Day 4 added 240 runs, 2,265 fresh markings, and 2,745 edges
in 74.97 seconds of wall time and 67.56 seconds of CPU (mean run
311.86 ms, 127.89 events/s).  It reached 13,879 of 32,252 markings
(43%) and 16,188 of 43,002 edges (38%), with all 138 transitions and
137 of 137 places again.  The run limit stopped it, not the 5,000-marking
cap or the 300-second budget; the frontier is still paying, but the
per-run yield fell from 11.3 to 9.4 new markings (daily additions
5,032, 3,864, 2,718, and 2,265 over 900 runs).  The publication and the
manual's Section 13.9 report the same day 4 figures and the setup
verbatim; `journal.md` §69--71 records the series.

### Build and records

The product version is `v0.3.4` in `src/Version.h`, and the publication
title, README, INSTALL, CLI test's version pin, and documentation
references were updated accordingly.  The publication is dated
19 December 2026 and was rebuilt with 70 pages, no overfull boxes, and
no undefined references; Appendix II's source is byte-for-byte identical
to the committed version.  The full CTest run passed all 22 tests,
including `cli_test` and `publication_build`.  The tracked changes are
staged except `TODO.md`; the untracked backup files, lock files,
`publication/svg-inkscape/`, `temp/`, and the L1 run log are not staged.
Egge's review, commit, and push remain.  T6 (the Heawood agent), T14,
and the L2/L3 long-term series are left for the next round.

## 72. Update: 20 December 2026 (DeepSeek V4.1 Flash)

The tasks in `TODO.md` for this round were:

> T9. [New] Tabu search and AOC can be combined. Try to implement it
> based on docs/tabu-search-and-aco.pdf. Priority: 1.
> Cf. docs/tabu-search-egge-claude.md.

> T14. [New] Publication: Explain what you mean by "trail rule".

> L1. [Unchanged] Using the long-running test for a huge state space, do a
> daily campaign with the following objective: Try to reach full coverage
> with a daily effort of, say, max 5000 markings under a wall-clock cap. The
> next day you will continue with today's pheromones and markings. My
> hypothesis is that after a while the advance is going to be slow. IMHO we
> may need to find a way to run eggembt as quickly as possible to the
> unresolved markings first (this is a candidate for a new feature,
> something like --expansionist), and only then resume to normal
> vanilla/T-suffix order of things. Describe the longterm task test setup
> verbatim. Report daily about the findings and progress.

### T9: Tabu-guided colony

`AntAlgorithm::Tabu` (`--ant-algorithm tabu`) is a selectable trail rule
following the transfer discussion in `docs/tabu-search-egge-claude.md`.
The source paper's tabu search optimises a candidate solution with local
moves; a coverage campaign has no tour or candidate solution to improve,
so only the short-term memory and aspiration criterion transfer.  Each
ant gets its own ring of the last `k` traversed edge ids
(`--tabu-tenure N`, default 5, range 0..1000000; 0 disables the memory).
The ring starts empty for every ant and every colony iteration.  The
SUT's environment moves occupy slots in the ring, but only controllable
input edges are ever penalised.  A remembered input edge has its choice
weight multiplied by `--tabu-penalty R` (default 0.15, range 0..1)
unless aspiration excuses it.  A penalty of 1 switches the penalty off;
a penalty of 0 is a hard ban, leaving the existing uniform fallback when
every candidate has zero weight.  The soft default avoids an all-tabu
dead end: a uniform multiplier preserves the relative probabilities of
an all-tabu pool.

Aspiration excuses a remembered input edge when the edge itself is
uncovered, its target is an unexpanded marking or a still-sought target,
or its target has an uncovered outgoing edge into a non-forbidden marking.
A forbidden target is never excused.  The rule touches input choices
only: environment weights, the suggester, and live run control are
unchanged.  The colony records `tabu_penalties` and `tabu_aspirations`
in the campaign JSON, prints `tabu (tabu tenure ..., penalty ...,
penalties ..., aspirations ...)` in the Guidance line, and carries the
rule name and `tabu_tenure`/`tabu_penalty` in the pheromone dump.  The
CLI validates both ranges and `report` accepts `tabu` when rebuilding a
dump.

`tests/tst_ants.cpp` covers the defaults and algorithm predicates,
per-ant memory reset, neutral settings (tenure 0, penalty 1, classic),
the hard-ban weight, ring expiry at tenure 1 versus 2, environment edges
left unpenalised, and aspiration (uncovered edge, unexpanded target,
uncovered outgoing edge, sought target, and forbidden target not
excused).  `cli_test.sh` adds Tabu console/JSON/pheromone/campaign tests,
range errors, and confirms that `--expansionist` remains an unknown
option.  T15 was not implemented.

### T14: trail rules in the publication and manual

Publication Section 7 ("The ant colony", "Channels and the environment")
now defines a *trail rule*: the complete rule selected by
`--ant-algorithm`, fixing channel initialization, deposits, evaporation,
bounds, and any population, candidate-list, novelty, local-update, or
memory layer.  It is the policy under which all ants of a campaign walk,
not a single walk or edge; the T-suffix, the P-tail, and the forward view
are orthogonal layers that compose with every trail rule, and classic is
the default.  The section explains the Tabu rule (short-term memory,
aspiration, input-only scope, and the absence of local-search transfer),
the weight definition and `Choose` state gain the Tabu factor, the
selection paragraph marks Tabu as opt-in pending an equal-CPU benchmark,
and Appendix I lists `$k_{\mathrm{tabu}}$` and `$\phi$`.  The existing
`1240327` bibliography entry is cited; no bibliography entry was removed.

The manual's Section 7.1 defines trail rules, renames the variant heading
to include Tabu, and documents the Tabu semantics and option ranges.
Section 8.3 lists `--tabu-tenure` and `--tabu-penalty`, the report table
and Section 10.2/10.3 prose name the Tabu rule, JSON fields, activity
counters, and pheromone-dump knobs, and Section 12.1 notes that Tabu
leaves saturation and the channel cap unchanged.  Egge's uncommitted
edits to `userdoc.md` and `publication/kettunen2026.tex` were preserved.

### L1: day 5 of the daily campaign

The setup was the same command with the day 5 note:

```sh
./build/eggembt campaign contrib/long-running.json \
  --agent "./build/long-running-agent both-fixed" \
  --quiescence 40 --goal-priority coverage \
  --budget 300s --max-runs 240 --max-markings 5000 \
  --log contrib/long-running.runs.jsonl \
  --log-file contrib/long-running.campaign.jsonl \
  --log-note "L1 daily campaign, 20 December 2026, day 5: \
about 5000 new markings"
```

Campaign entry 37 in the tracked `contrib/long-running.campaign.jsonl`
is timestamped `2026-12-20T03:20:26Z` with runs from `03:19:21Z` to
`03:20:26Z`, so day 5 ran on 20 December 2026 as its note says.  The
untracked run log `contrib/long-running.runs.jsonl` now holds 1,140
runs.  Day 5 added 240 runs, 1,859 fresh markings, and 2,339 edges in
65.10 seconds of wall time and 56.29 seconds of CPU (mean run 270.8 ms,
longest 708.8 ms, 145.8 events/s).  It reached 15,738 of 32,252 markings
(49%) and 18,527 of 43,002 edges (43%), with all 138 transitions and 137
of 137 places again.  The run limit stopped it, not the 5,000-marking
cap or the 300-second budget; the per-run yield fell from 9.4 to 7.7 new
markings, and the daily additions are now 5,032, 3,864, 2,718, 2,265,
and 1,859 over 1,140 runs.  The publication and manual Section 13.9
report the same day 5 figures and setup; `journal.md` §69--72 records
the series.

### Build and records

The product version is `v0.3.5` in `src/Version.h`, and the publication
title, README, INSTALL, CLI test version pins, and documentation
references were updated accordingly.  The publication is dated
20 December 2026 and was rebuilt with 71 pages, no overfull boxes, and
no undefined references; Appendix II's source is byte-for-byte identical
to the committed version.  The full CTest run passed all 22 tests,
including `cli_test`, `publication_build`, and `mariadb_backend`.  The
tracked changes are staged except `TODO.md` and Egge's `TODO-done.md`;
the untracked backup files, lock files, `contrib/file-server.campaign.jsonl`,
`contrib/long-running.runs.jsonl`, `publication/svg-inkscape/`, and
`temp/` are not staged.  Egge's review, commit, and push remain.  T6,
T8, T10, T15, T16, F2, and the L2/L3 long-term series are left for later.

## 73. Update: 20 December 2026 (DeepSeek V4.1 Flash)

The tasks in `TODO.md` for this round were:

> T17. [New] The minimum level for novelty is 0.01, and the minimum
> value for channels in MMAS is 0.05. Do they have a mutual impact ?

> L0. [House rule] Run all the long running tests head to head, so that
> they are all in the same day.

> L1. [Unchanged] Using the long-running test for a huge state space,
> do a daily campaign with the following objective: Try to reach full
> coverage with
> a daily effort of, say, max 5000 markings under a wall-clock cap. The
> next day you will continue with today's pheromones and markings. My
> hypothesis is that after a while the advance is going to be slow. IMHO
> we may need to find a way to run eggembt as quickly as possible to the
> unresolved markings first (this is a candidate for a new feature,
> something like --expansionist), and only then resume to normal
> vanilla/T-suffix order of things. Describe the longterm task test
> setup verbatim. Report daily about the findings and progress.

> L3. [Modified] Start an additional long-running test for all the
> alternative ACOs plus tabu search with P-tail and T-suffix. Keep up
> with the original one.

> L4. Just run the long tests once daily. Do not overanalyse. Do
> not worry about other load on the machine, except in obvious situation
> (i.e. results worse than 25% off from what is expected). This is the
> long-running tests: the results will smooth out eventually, even in a
> couple of days.

> L5. [New] For each day, write an analysis and tables of the results into
> docs/long-running-history.md.

### T17: MMAS floor and the saturated novelty minimum

`AntColony::inputWeight` keeps the two minima as separate factors.  With
the default `--tau-max 10` and `--mmas-tau-min-ratio 0.05`, an MMAS edge
has an attractive floor `tauMin = 0.5`; when the edge is saturated its
novelty is still `0.01`.  The weight before repulsion is therefore
`(0.5 + 0.1) * 0.01 = 0.006` at the default exponents, six times the
classic `(0 + 0.1) * 0.01 = 0.001`.  The two minima multiply; neither
replaces the other.  Scratch and Persistent replace the `0.01` novelty
with their count-based term and are not bounded by `tauMin`, so neither
minimum enters their weight.  No engine change was needed.

`tests/tst_ants.cpp` gains `MMASSaturatedWeightKeepsBothFloors`, which
sets up a chain, saturates one edge under MMAS with no evaporation, and
checks `tauMin() == 0.5`, the saturated edge's weight
`(0.5 + 0.1) * 0.01`, and the fresh edge's weight `10.0 + 0.1`.  The
manual Section 7.1 and the publication Section 7 state the same
interaction.

### L3: alternative trail rules with P-tail and T-suffix

`contrib/long-running-l3.sh DAY "DATE TEXT" [JOBS]` starts the additional
daily suite for the five alternative trail rules (MMAS, PACS, GACS,
Scratch, Persistent) and Tabu, each with `--ptail 3` and with
`--tsuffix 4`.  Every variant keeps its own campaign diary
`contrib/long-running-l3/<rule>-<pair>.campaign.jsonl` (tracked) and its
own replay log `<rule>-<pair>.runs.jsonl` (untracked); the console output
goes to `temp/long-running-l3/`.  The script runs four campaigns at a
time by default, using the same model, agent, `--quiescence 40`,
`--goal-priority coverage`, 300-second budget, 240-run limit, and
`--max-markings 5000` as L1, plus `--ant-algorithm` and the pair flag.

Day 1 ran on 20 December 2026, the same day as L1 day 5, with:

```sh
./contrib/long-running-l3.sh 1 "20 December 2026" 4
```

All twelve campaigns finished cleanly against `v0.3.6`; each diary has
one campaign entry timestamped between `2026-12-20T04:33:58Z` and
`2026-12-20T04:37:54Z`, matching its note date.  All twelve stopped on
the 5,000-marking cap rather than the 240-run limit or the 300-second
budget, covered all 138 transitions and 137 places, and recorded
5,000--5,016 new markings.  Runs were 179--236, wall time 95.2--170.2
seconds under four-way concurrency, and CPU time 68.1--95.4 seconds.
Tabu had the lowest CPU time (68.1--68.5 s) and tied MMAS and PACS at 179
runs; Persistent used 187--188 runs, Scratch 185, and GACS 236.  GACS
found the most edges, 5,704--5,715, against 5,539--5,576 for the other
rules.  P-tail 3 and T-suffix 4 gave identical counts for MMAS, PACS,
Scratch, and Tabu on day 1; Persistent with T-suffix 4 used one more run
and found three more edges, and GACS with P-tail 3 found 11 more markings
and 11 more edges.  The results are within the expected first-day range,
so no rerun was made.

### L5: daily history document

`docs/long-running-history.md` was created.  It records the shared setup,
the L1 and L3 commands, and day-by-day tables and short analysis.  The
existing L1 days 1--5 were backfilled from
`contrib/long-running.campaign.jsonl` and `journal.md` §69--72 (day 5
itself was reported in §72), including the date discrepancy in day 4's
note; L3 day 1 is recorded with tables of coverage, runs, wall and CPU
time, plus the per-run timing table and a short analysis.  The daily
drill is to append the day's section to this file under the L5 rule; L0
and L4 are met by running L1 and L3 on the same day and keeping the
day-1 analysis brief instead of overanalysing concurrent-machine noise.

### Build and records

The product version is `v0.3.6` in `src/Version.h`; the publication
title, README, INSTALL, and CLI test version pins were updated.  The
publication is dated 20 December 2026 and was rebuilt with 72 pages, no
overfull boxes, and no undefined references; Appendix II is unchanged.
The full CTest run passed all 22 tests after the version pin fix,
including `tst_ants`, `cli_test`, `publication_build`, and
`mariadb_backend`.  The tracked changes are staged except `TODO.md` and
Egge's `TODO-done.md`; the untracked backups, lock files,
`contrib/file-server.campaign.jsonl`, `contrib/long-running.runs.jsonl`,
`contrib/long-running-l3/*.runs.jsonl`, `publication/svg-inkscape/`,
and `temp/` are not staged.  Egge's review, commit, and push remain.
T6, T8, T10, T15, T16, F2, and the L2 series are left for later; the L1
and L3 diaries continue tomorrow.

## 74. Update: 22 December 2026 (DeepSeek V4.1 Flash)

The tasks in `TODO.md` for this round were:

> T17. [New, former F2] Feature: We need to introduce temporal logic to
> the specification. A satisfied TL equation matches the bonus of a
> target. A failed TL equation matches the effect of an error. Report
> unfinished equations as well.

> T18. [New] Publication: Check the sanity of the changes proposed by
> Claude regarding tabu search. Possibly remove your own editing.

> L0. [House rule] Run all the long running tests head to head, so that
> they are all in the same day.

> L1. [Unchanged] Using the long-running test for a huge state space, do
> a daily campaign with the following objective: Try to reach full
> coverage with a daily effort of, say, max 5000 markings under a
> wall-clock cap. The next day you will continue with today's pheromones
> and markings. My hypothesis is that after a while the advance is going
> to be slow. IMHO we may need to find a way to run eggembt as quickly as
> possible to the unresolved markings first (this is a candidate for a new
> feature, something like --expansionist), and only then resume to normal
> vanilla/T-suffix order of things. Describe the longterm task test setup
> verbatim. Report daily about the findings and progress.

> L3. [Modified, Restart] Start anew an additional long-running test for
> all the ACOs plus tabu search with P-tail/T-suffix/without plus classic
> plus no-ants. Keep it up alongside with the original long-running.

> L4. Just run the long tests once daily. Do not overanalyse. Do not worry
> about other load on the machine, except in obvious situation (i.e.
> results worse than 25% off from what is expected). This is the
> long-running tests: the results will smooth out eventually, even in a
> couple of days.

> L5. [New] For each day, write an analysis and tables of the results
> into docs/long-running-history.md.

### T17: temporal properties

Temporal logic is implemented as a finite-trace linear temporal logic
(LTLf) over the model's places.  A root-level `properties` array holds
entries `{name, kind, formula}`; `kind` is `require` (default), `forbid`,
or `seek`.  An atom is a place id `p` or a threshold `p >= n` for a whole
number `n >= 1`.  The connectives are `NOT` (`!`), `AND` (`&&`), `OR`
(`||`), and `IMPLIES` (`->`); the temporal operators are `G` (`ALWAYS`),
`F` (`EVENTUALLY`), `X` (`NEXT`), and `U` (`UNTIL`).  Precedence is
implication (right-associative) lowest, then disjunction, conjunction,
until (right-associative), the unary operators, and atoms.  A real place
id wins over an operator word of the same spelling.  The parser stores a
canonical form: uppercase Boolean words, the short temporal operators,
minimal parentheses, and `p` for `p >= 1`; a colliding operator takes its
alternate spelling.  `src/model/Temporal.h/.cpp` contains the syntax tree,
parser, canonical printer, and evaluator.

The formula is evaluated from the start of each run's finite trace using
the three-valued belief valuation: an atom is true when it holds in every
possible marking, false when it holds in none, and unknown otherwise.
While the run is open, unresolved future positions are unknown; at the end
of the finite trace, `X` is false at the last position and `G`, `F`, and
`U` take their finite-trace meanings.  A definite verdict latches at the
first step where it becomes certain.  For `require`, definite true is
`satisfied` and definite false is `violated`; for `forbid` the two swap;
for `seek`, true is `satisfied` and false or unresolved at the end is
`unfinished`.  An unresolved `require` or `forbid` at the end is also
`unfinished`.

A satisfied `require` or `seek` acts as the bonus of a target: the run
continues with a note, and the campaign deposits the target amount of
attract pheromone on every believed state.  A violated `require` or
`forbid` acts as an error: `RunOutcome::PropertyViolated` is appended
(the string is `property_violated`), the line detail names the property
and formula, the campaign verdict is `fail`, it is counted in `faults`,
and the process exits with code 1.  A final settle check runs on the
closed finite trace, so a violation decided there overrides an earlier
outcome and records any unfinished notes.  `rep.usageCap` is set only for
a capped campaign whose outcome is `Completed`.

`src/engine/TemporalMonitor.h/.cpp` drives the evaluation and latches
verdicts.  `Net`, `JsonNetLoader`, and `JsonNetWriter` carry the model
properties; `CoverageDb`, `RunLog`, and `RunLogIO` retain per-run verdicts;
`Session` applies satisfaction, violation, and the final check;
`CampaignLog` records the temporal verdicts and treats
`property_violated` as `fail`.  `Report` prints a **Temporal properties**
table and lists non-satisfied verdicts; JSON reports carry per-run
`properties` entries `{name, kind, formula, status, step}` with status
`pending`, `satisfied`, `violated`, or `unfinished`, and the aggregate
`temporal_properties` `{name, kind, formula, satisfied, violated,
unfinished, pending}`; `report --json` carries `temporal_properties` and
`temporal_runs` instead of the live run list.  `CMakeLists.txt` adds the
new sources and `tst_temporal`.  `tests/tst_temporal.cpp`,
`tests/tst_jsonnetloader.cpp`, `tests/tst_runlogio.cpp`, and the
`temporal-properties` block of `cli_test.sh` cover parsing, canonical
printing, collisions, truth tables, belief uncertainty, latch and final
check, verdict kinds, JSON, logs, and replay.

### T18: publication cleanup

The working `kettunen2026.tex` had a pasted block from Claude between
`%% Claude's suggested text` and `%% Existing text` containing a duplicate
variant table, repeated rule, experiment, and protocol paragraphs, and
editorial notes.  The whole block was removed, and the useful material
was reconciled into `\section{Considering which ACO variants to select}`:
the transfer introduction, `tab:variants` (with the caption reference
corrected to `sec:aco`), and new MMAS, PACS/GACS, ACS Scratch/Persistent,
and Soft tabu paragraphs.  The classic/MMAS subsection received
`\label{sec:mmas}` for the table's reference.  The already-cleaned
`\subsection{The soft tabu}` remains as the single description of the
ring of the last `k` traversed edges, the soft penalty, aspiration, and
lack of cross-walk memory.  Duplicate forward-view, experiment, and
protocol paragraphs from the paste were skipped because equivalent
sections already exist later.

The Scratch/Persistent citation was corrected to Dorigo and Stützle and
the Eyckelhof and Snoek traffic-jam citation sentence was retained in the
literature review.  The new `eyckelhof2002ant` entry in
`publication/references.bib` was kept, no bibliography entry was deleted,
and the file's missing final newline was added.

### Publication, user manual, and version

The publication gained `\subsection{Temporal properties}` after the belief
sets, with the property syntax, precedence, canonical form, belief-based
finite-trace evaluation, verdict table, target bonus and error effect,
the final settle check, and the JSON/report/log fields.  The draft date
is 21 December 2026 and the title block carries `Version v0.3.7` only
(there is no other version in the body except the static Appendix II
`v0.1.0`).  `src/Version.h`, `README.md`, `INSTALL.md`, and the CLI test
pins were updated to `v0.3.7`.  The application section's L1 text now
includes day 6 and its L3 text describes the restarted twenty-campaign
series; the selection paragraph records the L3 day-1 Tabu numbers with
the marking-cap caveat.

`userdoc.md` now documents the `properties` syntax in §2.3,
`property_violated` in the outcome list and exit-code row, a new §6.13 on
temporal properties and unfinished equations, the report table and JSON
keys, the run and campaign log fields, the glossary entry, and day 6 plus
the restarted L3 suite in §13.9.

### L1: day 6 (21 December 2026)

L1 continued head-to-head with the restarted L3 using the same model,
agent, quiescence, priority, and limits.  Campaign 38 ran 240 runs from
`04:58:20Z` to `04:59:42Z` (entry timestamp `2026-12-21T04:59:42Z`) with
note "L1 daily campaign, 21 December 2026, day 6: about 5000 new
markings".  It added 1,578 markings and 2,058 edges, reached 17,316 of
32,252 markings (54%) and 20,585 of 43,002 edges (48%), covered all 138
transitions and 137 places, found zero faults, and stopped on the run
limit.  Wall time was 82.5 s, CPU time 73.2 s, mean run 343.1 ms, and
longest run 695.7 ms.  The yield fell to 6.6 new markings per run; the
series now totals 1,380 runs and 17,316 markings.

### L3: restarted day 1 (21 December 2026)

`contrib/long-running-l3.sh` was rewritten for the restarted series of
twenty campaigns: MMAS, PACS, GACS, Scratch, Persistent, and Tabu each
with `--ptail 3`, with `--tsuffix 4`, and without a pair layer, plus
`classic` and a `no-ants` control.  The old twelve-campaign pilot diaries
were restarted from campaign 1 (the pilot is superseded and its summary
is kept in `docs/long-running-history.md`), and the eight new variants
have new tracked diaries.  The day-1 invocation was:

    ./contrib/long-running-l3.sh 1 "21 December 2026" 4

All twenty campaigns finished cleanly with zero faults, covered all 138
transitions and 137 places, and started between `04:59:48Z` and
`05:03:54Z`; campaign entries ended between `05:02:03Z` and `05:06:06Z`.
The nineteen ant-running campaigns stopped on the marking cap in 179--236
runs, and the no-ants control stopped on the run limit after 240 runs
with 4,415 markings and 5,131 edges (89.6 s CPU).  Classic recorded 179
runs, 5,009 markings, 5,542 edges, and 77.0 s CPU.  Tabu used 74.8--75.5
s CPU and PACS 74.3--75.1 s in 179 runs with the same 5,009 markings and
5,542 edges; MMAS used 77.2--78.3 s, Scratch 78.0--78.2 s, and Persistent
78.8--79.4 s in 179--188 runs.  GACS used 236 runs and 99.3--100.6 s CPU
but found the most edges, 5,704--5,715.  PACS, Scratch, and Tabu gave the
same counts in all three pair modes; MMAS without a pair layer used four
more runs and found 12 more markings and 24 more edges; Persistent with
T-suffix 4 or without a pair layer used one more run and found three more
edges than P-tail 3; GACS with P-tail 3 found 11 more markings and 11
more edges than the other two modes.  No 25% load anomaly was apparent.

### L5: day-by-day history

`docs/long-running-history.md` gained L1 day 6 (tables, timing, and short
analysis), the restarted L3 setup and the full day-1 tables and analysis,
and a clearly marked superseded-pilot section preserving the 20 December
twelve-campaign figures.  `userdoc.md` §13.9 was updated with day 6 and
the restarted L3 suite.  The daily L1 and L3 diaries continue unchanged.

### Build and records

The publication was rebuilt with `sh build.sh`: `v0.3.7`, 74 pages, no
overfull boxes and no undefined references; Appendix II remains the
committed static `v0.1.0` text.  `cmake --build build -j4` had nothing to
do after the last source build, and the full CTest run passed 23 of 23
tests, including `tst_temporal`, `cli_test`, `publication_build`, and
`mariadb_backend`.  The standalone CLI test also reported 78 tests, 0
failures.  The intended source, test, documentation, publication, script,
and tracked diary changes are staged; `TODO.md`, `TODO-done.md`, the run
logs, backups, lock files, `contrib/file-server.campaign.jsonl`,
`publication/svg-inkscape/`, and `temp/` are not staged.  Egge's review,
commit, and push remain.

## 75. Update: 22 December 2026 (DeepSeek V4.1 Flash)

The task in `TODO.md` for this round was:

> T19. [New] Temporal logic and ACO: Implement Claude's suggestion "Ants
> as predictors". Cf. docs/temporal-logic-and-aco.md.

### T19: ants as temporal predictors

Claude's item 2 is implemented before item 1: each ant carries one temporal
residual per declared property along its virtual walk and deposits lessons
on definite verdicts, but the residual is not yet a pheromone memory key.
`TemporalResidual` in `src/model/Temporal.h/.cpp` is a canonical LTLf
derivative monitor.  `observe()` consumes one valuation and returns True,
False, or Unknown on the open prefix; `atEnd()` gives the finite-trace
truth on the empty suffix; `key()`, `text()`, equality, and structural
interning expose the canonical residual for diagnostics and for the later
product-state key.  Boolean and constant simplification and interning
canonicalize the formulas, so `p OR q` equals `q OR p`, `p -> q` equals
`NOT p OR q`, and `F (p OR q)` equals `F (q OR p)`.  A residual tree has a
node cap: 512 nodes, raised to `max(512, 2 * initial tree size)` and
hard-limited at 16384 nodes.  When a derivative would exceed the cap the
residual becomes the conservative Unknown, sets `capped()`, and never
reports a definite verdict.  The intern map is cleared at 65536 entries to
bound memory.

`AntConfig::temporalMonitor` defaults to true, and the constructor parses
each property into an initial residual.  Each ant keeps a pending,
satisfied, or violated state per property and a cap flag.  It observes the
start marking and every arrival before the ordinary `arrive()` rule, using
exact graph markings (`minTokens = maxTokens`, not a belief range).  The
verdict kinds follow the real-run table: definite True satisfies `require`
and `seek`; definite False satisfies `forbid`; definite False violates
`require` and definite True violates `forbid`.  A satisfied property
deposits the target amount times `adaptiveOmega()` with the existing
`depositAttract()` and back-propagation and the walk continues; a violated
`require` or `forbid` deposits the catastrophe amount times
`adaptiveOmega()` with `depositRepel()` and back-propagation, latches that
property, subtracts 2 from the walk and iteration scores, and ends the ant.
A walk that runs out of steps leaves pending residuals unfinished: ants
never call `atEnd()`, so an open prefix never invents a finite-trace
verdict.  Each definite verdict increments `temporalViolated` or
`temporalSatisfied`; the first cap per ant increments `temporalResidualCaps`.

The CLI adds the opt-out `--no-ant-monitor`, which is the control of the
first experiment.  On a model with properties and the monitor on, the
console guidance line appends `(temporal monitor: V violated, S satisfied)`
and `, caps C` when a cap was hit.  The campaign JSON always carries
`ant_temporal_monitor`, `ant_temporal_violations`,
`ant_temporal_satisfactions`, and `ant_temporal_caps`, and the pheromone
dump carries `ant_temporal_monitor`.

`contrib/temporal-predictor.json` is the first-experiment model: six
places, five transitions, initial token in `ready`, forbid property
`no-unsafe = F unsafe`, and require property `answer-request = G (pending
-> X done)`.  Input `fast` enters `unsafe`, `safe` enters `safe_end`, and
`request` enters `pending`, where the SUT chooses `ack` to `done` or
`nack` to `failed`.  For seeds 1--10, the comparison ran:

    ./build/eggembt campaign contrib/temporal-predictor.json --simulate \
      --quiescence 40 --deadlock-policy until_covered --threshold 10 \
      --max-runs 30 --sim-seed S --ant-seed S --sim-weight ack=9 \
      --sim-weight nack=1 [--no-ant-monitor] --no-color \
      --json OUT.json --log-file OUT.jsonl

With the monitor on, 100 real runs had 1 property failure (seed 1, run 2,
`answer-request`); 9 of 10 campaigns had no violation in 10 runs; the 154
ant temporal violations were all repellent lessons against the bad paths.
Per seed, the monitor failed only seed 1 (first at run 2); the other nine
seeds had 0 failures in 10 runs.  With `--no-ant-monitor`, 110 real runs had
93 property failures, all `no-unsafe`; the first failure came at run 1, 2,
or 3 (mean 1.7), 8--10 failures per campaign, and 0 ant temporal
violations.  Per seed the control failed 10, 9, 10, 10, 10, 9, 8, 9, 10,
and 8 of 11 runs, with the first failure at runs 1, 2, 1, 1, 1, 2, 3, 2,
1, and 3.  The control repeatedly takes the forbidden `fast` shortcut
because a real-run property violation ends the run but deposits no
repellent lesson of its own.  With the monitor the ants predict `unsafe`
and pose the repel on the way in before a real run reaches it; the one
remaining failure is the response property in the `nack` branch before
that branch was learned.

Tests added six blocks to `tests/tst_ants.cpp`: repel and attract with
back-propagation, satisfaction continues and latches, the forbid dual,
start-state observation, unfinished walks depositing nothing, and the
switch plus cap.  `tests/tst_temporal.cpp` gained randomized equivalence
checks of `observe`, `atEnd`, `key`, `text`, and equality against
`evaluateTemporal` (including unknown belief values), explicit residual
cases, canonical syntax independence, and both the initial-size raise and
the growth cap.  `cli_test.sh` gained the `ant-temporal-monitor` block for
the help text, console line, campaign JSON, pheromone dump, and the
`--no-ant-monitor` control.  `tst_ants`, `tst_temporal`, and `tst_session`
passed; the full CTest run passed 23 of 23 tests, including `cli_test`,
`publication_build`, and `mariadb_backend`, and the standalone
`sh cli_test.sh` reported 79 tests, 0 failures.

`userdoc.md` gained the ants-as-predictors paragraph in §6.13, the
`--no-ant-monitor` option, the guidance/console and JSON/pheromone field
descriptions, the deposit bullet, the glossary residual entry, and the
`v0.3.8` banner.  The publication gained the temporal-residual subsection
and the first-experiment subsection with the table, the residual cap in
the defaults table, and the symbol-table row; the title block carries
`Version v0.3.8` and `Draft of 22 December 2026` (Appendix II remains the
static `v0.1.0`, and no bibliography entry was changed).  `src/Version.h`,
`README.md`, `INSTALL.md`, and the CLI version pins are `v0.3.8`.  The
publication was rebuilt with `sh build.sh`: `v0.3.8`, 77 pages, no
overfull boxes, and no undefined references.  The intended source, test,
documentation, publication, script, model, and tracked diary changes are
staged; `TODO.md`, `TODO-done.md`, run logs, backups, lock files,
`contrib/file-server.campaign.jsonl`, `contrib/long-running*.jsonl`,
`publication/svg-inkscape/`, and `temp/` are not staged.  Egge's review,
commit, and push remain.

## 76. Update: 25 December 2026 (DeepSeek V4.1 Flash)

The task in `TODO.md` for this round was:

> T22. [New] Continue T20 with task A of deepseek-temporal-plan-md.

### T22: stable residual contract

Task A of `deepseek-temporal-plan-md.md` is the shared residual contract
for the three temporal-ACO features (T20 items 1, 3, and 4).  It adds no
CLI flag and changes no engine behavior; the new features are still
unimplemented and off, and the default output is unchanged.

`TemporalResidual::operator==` now compares `capped_` before the root
nodes, so a capped conservative Unknown differs from an ordinary Unknown.
`key()` mixes the cap flag into its deterministic structural fingerprint.
The new `stableId(net)` returns an opaque, unambiguous canonical string:
operator tags and parentheses delimit the tree, atom names are
length-prefixed, and capped, uncapped Unknown, invalid, and normal
residuals carry distinct prefixes.  It never uses a pool pointer or an
interning index, so separately built residuals with the same net and
formula have the same id; syntax-equivalent residuals such as `p OR q`
and `q OR p` agree, while an atom at a place named `TRUE` differs from
the constant `TRUE` even though `text(net)` prints both as `TRUE`.

The new constant predicates are `isConstant()`, `constantTruth()`, and
`isDefiniteConstant()`: the first includes the conservative Unknown, the
last covers only TRUE and FALSE.  `isMemoryless()` recognizes a top-level
safety invariant `G phi` with a propositional body.  The free function
`normalizeResidualTuple()` turns a vector of property residuals into a
stable `TemporalResidualTuple` of `(propertyIndex, id)` entries: invalid
residuals, definite constants, and memoryless safety residuals are
dropped; pending residuals, ordinary Unknown, and capped Unknown stay,
with their declared slot index retained so equal ids in different
properties cannot collide.  Thus a `G NOT q` tuple reduces to no
residual obligation, leaving only the marking in a product key.

`TemporalResidual::accepting(kind)` gives the accepting-state predicate:
Require and Seek accept when `atEnd()` is True, Forbid when it is False,
and Unknown, capped, and invalid residuals never accept.  Observing the
current marking stays the caller's job, so `F s1` is not accepting before
`s1` is observed.  `acceptingProduct()` applies the predicate to a
non-empty matching list of residuals and kinds.  `TemporalVacuityTracker`
records whether a residual ever left its initial residual and latches
that fact.  `extractTemporalAntecedent()` recognizes the response shapes
`G (A -> B)` and `G (NOT A OR B)` when A is propositional, returning A as
a standalone formula; `evaluateTemporalAntecedent()` evaluates that
antecedent on a belief valuation (True, False, or Unknown, with only
definite True counting as triggered).

Four new test blocks in `tests/tst_temporal.cpp` cover capped-aware
equality, fingerprint, and stable ids (including separate pools and the
place-named-`TRUE` collision); constants, memoryless detection, and tuple
normalization; accepting state and product predicates including `F q`
timing; and vacuity tracking plus antecedent extraction/evaluation.  The
full CTest run passed 23 of 23 tests, including `tst_temporal`,
`cli_test`, `publication_build`, and `mariadb_backend`.  No engine, CLI,
documentation, version, or publication file changed.  `TODO.md` and
`TODO-done.md` were not edited or staged.

## 77. Update: 26 December 2026 (DeepSeek V4.1 Flash)

The task in `TODO.md` for this round was:

> T23. [New] Continue T20 with task B of deepseek-temporal-plan-md.

### T23: property suffix (phase 4)

Phase 4 of `docs/eggembt_temporal_logic_plan.md` section 7 adds a second
pair-store lane keyed by `(marking, normalized stable residual tuple)`
alongside the existing `(marking, trace hash)` lane.  `SuffixKind` is
`Trace` by default; `AntConfig::suffixKind` selects `Trace` or `Property`.
The CLI option `--suffix-kind trace|property` is accepted by `run`,
`campaign`, and `report`, documented in the help texts, and rejects other
values with `--suffix-kind needs trace or property, not "..."`.
`--suffix-kind property` cannot be combined with `--tsuffix` or `--ptail`
and enables the pair layer on its own, ignoring the trace lengths; trace
and P-tail remain the default and their gating is unchanged.

`PropertyResidualContext` in `src/engine/AntColony.h` keeps one
`TemporalResidual` per declared property, preserving invalid-formula slots
as invalid placeholders.  It resets from the net or from a colony's parsed
initial residuals, observes a valuation or an exact graph marking, and
produces its key tuple through T22's `normalizeResidualTuple()`:
`(propertyIndex, stableId(net))` entries drop invalid residuals, definite
`TRUE`/`FALSE` constants, and memoryless safety residuals (`G phi` with a
propositional body).  Pending, ordinary Unknown, and capped Unknown remain;
a capped residual keeps the distinct `r1:capped:` id prefix.  An empty
tuple is valid, so a model whose only property is memoryless like
`G NOT q` collapses its key to the marking alone.  `stableId` is a
canonical string built only from operator tags, length-prefixed atom names,
and cap markers; it never uses a pool pointer or an intern index.
`propertyPairs_` is a separate map with deterministic FNV-1a hashing over
the state bytes, property-index bytes, and id bytes, plus exact key
equality.  The existing trace pair store is untouched.

Property pair deposits use the same channel limits as trace pairs:
`tauMax` clamp, `evaporationAttract`/`evaporationRepel`, the `1e-4`
evaporation floor and erase-below-floor pruning, and `age(true)` sparing
matured Forbidden targets.  `pairCount()` sums both stores, and
`pairEntries()` sorts by state, then kind (trace before property), then
trace `(length, tsuffix)` or property tuple lexicographically as
`(propertyIndex, id)`.  Trace rows emit the existing trace fields; property
rows add `kind: "property"`, a `residuals` array of
`{property_index, id}` objects, and no trace fields.  Trace-only methods
remain inert in property mode, and property methods remain inert when the
property lane is off.  In property mode `eraseTransition()` wipes only the
edge channels and leaves the property store (which has no trace suffix to
erase) alone; its `pairs` count is 0.  Property-mode ants carry a residual
context over their walk, observe the start and every arrived state
including suppressed prelude/interlude steps, and only deposit ordinary
edge channels; the session deposits the property pairs at milestones,
catastrophes, and seeks.  The suggester scores property pairs only when
the property lane is on and a context is supplied.  T19's temporal monitor
is independent and its predictions stay separate from the real-run
`properties` verdicts.

Live runs reset the run context from the colony's initial residuals,
observe the initial marking and every credited target before suppression,
and land milestone/final catastrophe/seek deposits in the property store.
`rebuildPheromones()` replays the recorded initial marking and every
recorded step target before suppression through the same context, so
restoring a run with the feature on rebuilds the same tuple keys as the
live run.  Persistence is additive: run/campaign JSON and the pheromone
dump emit `"suffix_kind":"property"` only for the non-default property
kind, and property pair rows carry the residual array.  The public report
replay rebuilds property pairs when given `--suffix-kind property`, just
as trace pairs need their trace length.  The residual node caps and
interning limits are T22's, and there are no new dependencies.

Tests added seven blocks to `tests/tst_ants.cpp`:
`suffixKindConfigAndGating`, `propertyPairStoreKeysOnStableResidualTuples`,
`propertyPairSteersTheSuggesterAndWeight`,
`propertyPairsSeparateForkRoutesWhereEdgesCannot`,
`propertyResidualTupleDropsMemorylessAndConstants`,
`propertyPairSlotAlignmentAndCappedResidual`, and
`propertyPairsEvaporatePruneSpareAndErase`.  They check parsing and gating,
canonical tuple keys, empty tuples, invalid slots, capped residuals,
store separation, tau clamp, evaporation `0.90^10`/`0.98^10` and pruning
to zero, matured Forbidden sparing, erase behavior, pairEntries order,
and suggester steering.  In the fork model (`S -a-> A={s1,p} -a2-> M`,
`S -b-> B={s2} -b2-> M` with `F s1`, `G (p -> F q)`, `G NOT p`) route A's
tuple has one entry (property 1, the evolved `F q` obligation) while
route B's has two (properties 0 and 1); `G NOT p` is dropped on both.
The two keys stay separate, while a catastrophe at M back-propagates
equally to both `a2` and `b2` edges.

`tests/tst_session.cpp` gained `propertySuffixForkSeparatesLiveRoutes` and
`propertyPairLayerFollowsTheRunAndTheRestore`.  In the live fork campaign
(two runs, two events per run, milestone rank 2 on both arrivals at the
shared marking M) both runs finish and land two distinct property pair
rows at M: route B's two-entry tuple has attract 3.0 and route A's
one-entry tuple 2.43 (3.0 after two 0.90 evaporation steps); the incoming
`a2` and `b2` edge channels are equal at the cap 10.0, confirming the
edge channel cannot separate the routes.  Replaying the recorded route A
and route B logs with 100 percent carry-over rebuilds the same tuples at
3.0 each.  The milestone/catastrophe test uses a pending `F q` on the crash
net: live attract/repel are 3.0/3.75, restore at 50 percent gives
1.5/1.875 with the same residual tuple, and 100 percent restores the live
store exactly; trace mode still produces only trace rows and the default
off case produces none.  `cli_test.sh` gained the
`suffix-kind-property` block covering help, validation messages, default
omission of `suffix_kind`, property run/campaign JSON, pheromone dumps,
and `report --suffix-kind property` rebuilding the same key at 50 percent
(attract 1.5).

Verification: `tst_ants`, `tst_session`, and `tst_temporal` passed; the
full CTest run passed 23 of 23 tests in 82.11 seconds (including
`cli_test`, `publication_build`, and `mariadb_backend`); the standalone
`sh cli_test.sh` reported 80 tests, 0 failures.  Against a clean build of
HEAD `5b59699`, default runs (plain, `--tsuffix 4`, `--ptail 3`), a
`--tsuffix 4` campaign, and `report` rebuilds produced byte-identical
pheromone dumps and run logs and matched console/JSON/JSONL output after
masking only the nondeterministic timing fields (`duration_ms`,
`wall_ms`, `cpu_ms`, `events_per_s`, console ms and events/s); no
default output carried `suffix_kind`.  Changed files are
`src/engine/AntColony.h/.cpp`, `src/engine/Session.h/.cpp`,
`src/engine/Suggester.h/.cpp`, `src/cli/Commands.cpp`,
`src/cli/Report.cpp`, `tests/tst_ants.cpp`, `tests/tst_session.cpp`,
`cli_test.sh`, and this journal.  Phase 5 (`--suggest-property-goals`)
and T20 items C--H remain pending.  `TODO.md`, `TODO-done.md`, backups,
lock files, run logs, and untracked artifacts were not edited or staged.

## 78. Update: 30 December 2026 (DeepSeek V4.1 Flash)

The task in `TODO.md` for this round was:

> T24: [New] Subdivide task C of 'deepseek-temporal-plan.md' into at
> least three manageable parts: a, b, and c, etc. Do C.a.

### T24: lane C split; C.a real-run coverage core and persistence

`deepseek-temporal-plan.md` section C is split into three parts.  C.a is
the real-run coverage core and additive per-run persistence, implemented
here.  C.b is the campaign aggregate report: columns in the console
`Temporal properties` table and additive fields in `temporal_properties`
JSON.  C.c is ant virtual visits plus the bounded `(edge, residual)`
count-based novelty for Scratch/Persistent.  C.b and C.c remain pending.
The HEAD skeleton in `AntColony` is unchanged apart from repairing the
optional residual-pointer parameters of `localUpdate` and `weight` in
the `.cpp` so the tree compiles again; they are unused until C.c.

`TemporalMonitor` now records coverage only when constructed with the
opt-in switch: per property it tracks the initial residual and the
residual after every consumed trace position (refining the latest
position in place when a same-step settle narrows the belief), emits
sorted distinct stable residual ids (never pool or interning indices),
latches vacuity through `TemporalVacuityTracker`, and marks response
shapes `G (A -> B)` / `G (NOT A OR B)` with propositional A as
antecedent-applicable and triggered only on a definite True belief.
Invalid formulas contribute no residual id (not the `invalid`
placeholder) and stay vacuous.  The reached set is capped at 4096 ids.
Verdicts, latched steps, and deposits are unchanged on and off.

`SessionConfig::propertyCoverage` (also settable through
`AntConfig::propertyCoverage`) enables the monitor and is copied to the
colony during normalization.  The CLI accepts `--property-coverage` on
`run`, `campaign`, and `report` (report requires `--log`), rejects
unknown values as flags, documents it in the help texts, and echoes
`"property_coverage":true` only when on in the campaign/report JSON and
pheromone dump.  Real-run `TemporalResult` coverage travels in
`PersistedRun` through replay and `adoptTemporalResults`.  Run logs,
campaign logs, campaign/report JSON `properties`, and report
`temporal_runs` carry additive per-property fields only when a run
recorded coverage: `residuals_reached`, `distinct_residuals`, `vacuous`,
`antecedent_applicable`, and `antecedent_triggered`.  The run-log format
and database schema versions stay 1/2 because the keys are optional;
older logs read as coverage-unrecorded, and an unordered or duplicated
`residuals_reached` array is canonicalized on load while malformed
arrays are refused.  With the switch off every new field and config key
is absent.

Tests added `monitorCoverageRecordsResidualsAndVacuity`,
`monitorCoverageAntecedentNeedsDefiniteTrue`,
`monitorCoverageRefinesLastPositionAndHandlesInvalid`, and
`sessionCoverageRecordsRealRunsAndRestoreAdopts` (with a
`residualIdsFor` oracle) in `tests/tst_temporal.cpp`; they cover the
default-off monitor and session, residual sets and vacuity, definite
antecedents, same-step refinement, invalid formulas, real-run recording,
run-sink persistence, restore/adopt parity, and the two config
spellings.  `tests/tst_runlogio.cpp` gained
`temporalCoverageRoundTrip` (run-log round trip, additive on-disk shape,
legacy entries, id canonicalization, malformed arrays, campaign log) and
checks that the pre-existing legacy temporal log has no recorded
coverage.  `cli_test.sh` gained the `property-coverage` block covering
help for all three commands, run/campaign flags, report replay and
report `--property-coverage` dump echo, `--property-coverage needs
--log`, config echo, residual/vacuity/antecedent JSON and log fields,
and absence of every new key when the flag is off.

Verification: full CTest passed 23 of 23 tests in 65.63 seconds
(including `tst_temporal`, `tst_runlogio`, `tst_session`, `cli_test`,
`publication_build`, and `mariadb_backend`); standalone `sh cli_test.sh`
reported 81 tests, 0 failures.  Against a clean build of HEAD `3e07090`
with only the `AntColony.cpp` compile-signature repair, default-off
plain, `--tsuffix 4`, `--ptail 3` runs, a campaign, and a report replay
matched console, JSON, run-log, and campaign-log outputs after masking
only timing values, timestamps, and event times; pheromone dumps were
identical and no default output carried `property_coverage` or any
coverage field.  Changed files are `deepseek-temporal-plan.md`,
`src/engine/TemporalMonitor.h/.cpp`, `src/engine/Session.h/.cpp`,
`src/engine/AntColony.cpp`, `src/io/RunLogIO.cpp`,
`src/io/CampaignLog.cpp`, `src/cli/Commands.cpp`, `src/cli/Report.cpp`,
`tests/tst_temporal.cpp`, `tests/tst_runlogio.cpp`, `cli_test.sh`, and
this journal.  `TODO.md`, `TODO-done.md`, backups, lock files, run logs,
and untracked artifacts were not edited or staged.

## 79. Update: 30 December 2026 (DeepSeek V4.1 Flash)

The task in `TODO.md` for this round was:

> T26. [New] Do C.b of 'deepseek-temporal-plan.md'.

### T26: C.b campaign aggregate coverage

`temporalAggregates()` in `src/cli/Report.cpp` now accumulates the
persisted real-run coverage facts per property across the campaign while
keeping the existing grouping by name, kind, and canonical formula.  Only
runs whose `TemporalResult` has `coverageRecorded` contribute: older logs
and runs made with `--property-coverage` off are ignored, so a campaign
with no recorded coverage keeps the historical aggregation and output.
For each property the aggregate keeps the sorted, deduplicated union of
the per-run stable `residuals_reached`, its `distinct_residuals` count,
`vacuous` true only when every recorded run stayed vacuous, and the OR of
`antecedent_applicable` and `antecedent_triggered`.

When at least one run recorded coverage, the console **Temporal
properties** table gains three columns: `distinct` (the union count),
`vacuous` (`yes` or `no`), and `antecedent` (`triggered`, `not
triggered`, or `-` when no response antecedent applies).  A property with
no recorded coverage in a mixed campaign shows `-` in all three columns.
`temporalPropertiesJson()` adds the five matching fields
`residuals_reached`, `distinct_residuals`, `vacuous`,
`antecedent_applicable`, and `antecedent_triggered` to a property's
`temporal_properties` object only when that property has recorded
coverage.  With no recorded coverage the table has its original seven
columns and the JSON objects keep exactly the original seven keys, so
default-off, legacy, live, and replayed reports stay unchanged and
in parity.

`userdoc.md` documents the per-run and aggregate coverage behavior, the
new console columns, and the additive JSON fields, and adds the
`--property-coverage` rows to the run and report option tables.
`deepseek-temporal-plan.md` marks C.b done.  `src/Version.h` is now
`v0.4.3` (with the historical `v0.3.8` comment preserved), and the
version references in `README.md`, `INSTALL.md`, `userdoc.md`, and the
`cli_test.sh` pins plus the publication title block (`Version v0.4.3`,
`Draft of 30 December 2026`) were updated.

Tests: `cli_test.sh` gained the `property-coverage-campaign` block.  It
compares the live `Temporal properties` table and extracted
`temporal_properties` JSON against a run-log replay; replays two
synthetic recorded runs to check the sorted residual union, count,
vacuous AND, and antecedent OR; replays mixed recorded and legacy runs to
check ignored facts, per-property omission, the `not triggered` console
state, and the `-` columns; and replays a log with no recorded coverage
to check the historical table and JSON.  The existing default-off block
also asserts the new console columns are absent.  The C.a campaign JSON
now asserts its aggregate coverage fields.

Verification: full CTest passed 23 of 23 tests in 71.33 seconds
(including `cli_test`, `publication_build`, and `mariadb_backend`);
standalone `sh cli_test.sh` (without the optional agent variables)
reported 82 tests, 0 failures.  Against a clean build of HEAD `c520183`,
default-off run, campaign, and report outputs for the coverage model and
the drink-machine model matched after masking only timing values
(`duration_ms`, `mean_run_ms`, `wall_ms`, `cpu_ms`, `events_per_s`,
split transition timings, the timing-driven quiescence-check selection,
and console times), timestamps/event times, and the intentional version
string change from `v0.3.8` to `v0.4.3`; pheromone dumps were identical
and no default output carried coverage fields, coverage columns, or
`property_coverage`.  The publication build passed its title/version
check.  Changed files are `src/cli/Report.cpp`, `src/Version.h`,
`README.md`, `INSTALL.md`, `userdoc.md`, `deepseek-temporal-plan.md`,
`publication/kettunen2026.tex`, `cli_test.sh`, and this journal.
C.c (ant virtual visits and `(edge, residual)` novelty) remains pending.
`TODO.md`, `TODO-done.md`, backups, lock files, run logs, and untracked
artifacts were not edited or staged.

## 80. Update: 30 December 2026 (DeepSeek V4.1 Flash)

The tasks in `TODO.md` for this round were:

> T27. [New] Do C.c of 'deepseek-temporal-plan.md'.

> L0. [House rule] Run all the long running tests head to head, so that
> they are all in the same day.

> L1. [Unchanged] Using the long-running test for a huge state space, do a daily
> campaign with the following objective: Try to reach full coverage with
> a daily effort of, say, max 5000 markings under a wall-clock cap. The
> next day you will continue with today's pheromones and markings. My
> hypothesis is that after a while the advance is going to be slow. IMHO
> we may need to find a way to run eggembt as quickly as possible to the
> unresolved markings first (this is a candidate for a new feature,
> something like --expansionist), and only then resume to normal
> vanilla/T-suffix order of things. Describe the longterm task test
> setup verbatim. Report daily about the findings and progress.

> L3. [Modified, Restart] Start anew an additional long-running test for all the
> ACOs plus tabu search with P-tail/T-suffix/without plus classic plus no-ants. Keep it up
> alongside with the original long-running.

> L4. [House rule] Just run the long tests once daily. Do not overanalyse. Do
> not worry about other load on the machine, except in obvious situation
> (i.e. results worse than 25% off from what is expected). This is the
> long-running tests: the results will smooth out eventually, even in a
> couple of days.

> L5. [New] For each day, write an analysis and tables of the results into
> docs/long-running-history.md.

### T27: C.c ant virtual visits and (edge, residual) novelty

`AntColony` now keeps two bounded maps keyed by `(edge, normalized
residual tuple)`, each capped at 65,536 distinct pairs.  When
`--property-coverage` is on, `Session::runOnce()` increments the real map
for every credited real-run step using the arrival tuple from
`runResiduals_`; these are the definite real-run visits.  Ant traversals of
controllable input edges increment only the separate virtual map in
`localUpdate()`, and `iterate()` clears that map at the start of every
iteration.  The virtual map is never merged into the real map, and
`restorePheromones()` passes `rebuildPropertyCoverage=false` so its scratch
coverage does not enter the campaign.  `restore()` rebuilds the real pair
counts from the recorded steps through `rebuildPheromones()`, matching the
live campaign.

`choiceWeight()`, `inputWeight(edge, propertyContext)`, and `weight()` now
compute and pass the arrival residual tuple when coverage or the property
pair layer needs it.  For Scratch and Persistent only, with coverage on and
a non-empty normalized tuple, the count-based novelty uses the
`(edge, tuple)` real and virtual counts in place of the historical edge
counts and edge ant visits.  An empty tuple means all residual obligations
are trivial constants, memoryless, or invalid and falls back to the
historical edge term.  With coverage off, the pair layer is inert and
weights are byte-identical to the previous behavior.  `runAnt()` tracks the
property residual context when either the pair layer or coverage is on and
observes every arrived marking, including prelude/interlude steps, using the
same arrival tuple for the virtual count and subsequent choices.  The
constant `AntColony::kMaxPropertyCoveragePairs` is public so tests can check
the cap.  No new dependencies were added.

Tests added three blocks to `tests/tst_ants.cpp`:
`propertyCoveragePairNoveltyAndVirtualVisits`,
`propertyCoverageEmptyTupleFallsBackToEdgeCount`, and
`propertyCoveragePairsAreBounded`.  They verify the pair-count weight for
Scratch, separation of different tuples on one edge, per-iteration reset of
virtual pair counts without touching the real counts, default-off
historical weights and inert accessors, empty-tuple fallback, and the
65,536-key cap with existing keys still incrementing and new keys ignored.
`tests/tst_session.cpp` gained
`propertyCoveragePairsTrackRealRunsAndRestore`, which runs a real
`--property-coverage` Scratch campaign, checks the credited real pair count
and virtual zero, checks `restore()` reconstructs the same real pair count
with zero virtual count, checks coverage off records no pair, and checks
`restorePheromones()` leaves the main coverage pair map empty.

`userdoc.md` documents the bounded real and virtual `(edge, tuple)` counts
and their use in Scratch/Persistent novelty.  `deepseek-temporal-plan.md`
marks C.c done.  `src/Version.h` is now `v0.4.4`, with the historical
version comments kept, and the version references in `README.md`,
`INSTALL.md`, `userdoc.md`, `cli_test.sh`, and the publication title block
(`Version v0.4.4`, `Draft of 30 December 2026`) were updated.

### L1: day 7 (30 December 2026)

L1 continued head-to-head with L3 day 2 using the same setup as day 6.
Campaign 39 ran 240 runs from `06:26:28Z` to `06:27:40Z` (entry timestamp
`2026-12-30T06:27:40Z`) with the note "L1 daily campaign, 30 December 2026,
day 7: about 5000 new markings".  It added 1,448 markings and 1,928 edges,
reached 18,764 of 32,252 markings (58%) and 22,513 of 43,002 edges (52%),
covered all 138 transitions and 137 places, found zero faults and crashes,
and stopped on the 240-run limit.  Wall time was 72.5 s, CPU time 65.1 s,
mean run 301.8 ms, and longest run 390.5 ms.  The yield fell to 6.0 new
markings per run; the series now totals 1,620 runs, 18,764 markings, and
22,513 edges.

### L3: restarted day 2 (30 December 2026)

The day-2 invocation was:

    ./contrib/long-running-l3.sh 2 "30 December 2026" 4

All twenty campaigns finished cleanly with zero faults and zero crashes.
First runs started between `06:27:46Z` and `06:38:38Z`, and campaign entries
are timestamped between `06:30:43Z` and `06:41:12Z`; the notes agree on
30 December 2026.  Every campaign ran 240 runs and stopped on the run limit,
since none reached the 5,000-marking cap.  The nineteen ant-running
campaigns covered all 138 transitions and 137 places; the no-ants control
reached 7,390 markings, 8,826 edges, 126 transitions, and 131 places.

Classic added 3,860 markings and 4,580 edges in 114.9 s CPU.  The ant
variants added 3,183--3,900 markings and 3,903--4,620 edges; GACS added the
least and MMAS with `--tsuffix 4` the most.  The no-ants control added 2,975
markings and 3,695 edges in 98.9 s CPU.  Pair-layer differences stayed
small and showed no consistent ordering.  `docs/long-running-history.md`
gained the day-7 and L3 day-2 tables and analysis; the day-1 note was also
corrected there and in `userdoc.md` to record that the no-ants control had
120 transitions and 128 places on day 1.  `userdoc.md` §13.9 now continues
through L1 day 7 and L3 day 2.

### Verification

Full CTest passed 23 of 23 tests in 50.01 seconds, including `tst_ants`,
`tst_session`, `cli_test`, `publication_build`, and `mariadb_backend`; the
standalone `sh cli_test.sh` reported 82 tests, 0 failures.  Against a clean
build of HEAD `16cede2` (`v0.4.3`), default-off runs (plain, `--tsuffix 4`,
`--ptail 3`, Scratch, and Persistent), a campaign, and a report replay
produced identical pheromone dumps and run logs and matched output after
masking only timing values, timestamps/event times, and the intentional
version change from `v0.4.3` to `v0.4.4`; no default output carried
property-coverage fields.  The publication built as `v0.4.4` and the
publication check passed.  Changed files are `src/engine/AntColony.h/.cpp`,
`src/engine/Session.h/.cpp`, `tests/tst_ants.cpp`, `tests/tst_session.cpp`,
`src/Version.h`, `README.md`, `INSTALL.md`, `cli_test.sh`, `userdoc.md`,
`deepseek-temporal-plan.md`, `publication/kettunen2026.tex/.pdf`,
`docs/long-running-history.md`, `journal.md`, the tracked L1 diary and run
log, and the tracked L3 diaries and run logs.  `TODO.md`, `TODO-done.md`,
`contrib/file-server.campaign.jsonl`, backups, lock files, and untracked
artifacts were not edited or staged.

## 81. Update: 31 December 2026 (DeepSeek V4.1 Flash)

The task in `TODO.md` for this round was:

> T28. [New] Do D of 'deepseek-temporal-plan.md'.

### T28: D product-goal suggester (`--suggest-property-goals`)

`Suggester` gained the opt-in `--suggest-property-goals` tier
(`GoalTier::PropertyGoal`) and the three `SuggesterConfig` fields
`suggestPropertyGoals` (default `false`), `propertyGoalCap` (default 4096)
and `penaltyPropertyGoal` (default 0).  `SessionConfig::suggestPropertyGoals`
spells the same switch for API callers; `normalized()` resolves either
spelling into the suggester copy, and `Session::runOnce()` builds the live
`PropertyResidualContext` itself when the switch is on but neither the
property suffix nor `--property-coverage` asked the colony for one.

On each suggestion with the switch on and a non-empty aligned residual
context, `Suggester::suggest()` first checks whether the current product
state already accepts.  If it does, no product goal pulls anywhere; if it
does not, a lazy forward search starts from every marking in the current
belief at the current residual context and walks the explored graph over
`(marking, residual)` product states, observing each arrival marking and
stopping expansion at accepting products.  Acceptance uses the existing
`acceptingProduct()` contract: every Require/Seek residual must have
`atEnd() == True`, every Forbid residual must have `atEnd() == False`, and
`F s1` accepts only after `s1` has been observed by the residual, never
merely because the current marking is `s1`.  Invalid, Unknown and capped
residuals never accept.  The visited product graph is capped at
`propertyGoalCap` distinct states; if the cap is hit, the partial graph and
any accepting states found before the cap are discarded and the ordinary
marking-only backward distance is left untouched, exactly as if the switch
were off.  Otherwise a small backward BFS from the accepting products gives
the exact product distance for each candidate edge's arrival product state
`(target, observed residual)`, and the candidate scores one plus that
distance plus `penaltyPropertyGoal`.  A product goal outranks ordinary
target and coverage tiers on equal cost, and `GoalTier` is ordered `Rare`,
`PropertyGoal`, `Target`, `NewTransition`, `Edge`, `Frontier`, `None`.
Predicted violations are never turned into goals; only accepting products
are used, and the existing satisfied-target veto and error-marking policy
still govern forbidden targets and plans through them.

With the switch on, the console guidance adds `property goals: accepting
temporal product states (--suggest-property-goals)` and the campaign/report
JSON adds `"suggest_property_goals":true`; both are absent when the switch
is off, so default output and behaviour stay byte-identical.  The new flag
is accepted by `run` and `campaign` and documented in their help.

Tests added four blocks to `tests/tst_suggest.cpp`
(`propertyGoalAcceptingProductStates`,
`propertyGoalDoesNotSeekPredictedViolations`,
`propertyGoalRespectsAllProperties`, and
`propertyGoalCapFallsBackToMarkingOnly`) covering Require/Seek/Forbid
acceptance, unobserved `F s1`, the already-accepting product, all-property
filtering, and the cap fallback at caps 0, 1 and 2.  `tests/tst_session.cpp`
gained `suggestPropertyGoalsSteersTheFirstInput`, which runs a symmetric
three-branch model with `Seek F s2` and checks that the switch alone,
without the property suffix or coverage, builds the residual context and
steers the first input from `a` to `b`.  `cli_test.sh` gained the
`suggest-property-goals` block covering help text, the opt-in guidance and
JSON field, default-off absence, the first-input difference in replayed
reports, and the campaign JSON echo.

`userdoc.md` documents the switch, its tier and cap, and the JSON field;
`deepseek-temporal-plan.md` marks D done and `docs/eggembt_temporal_logic_plan.md`
records the implementation.  `src/Version.h` is now `v0.4.5` with the
historical version comments kept, and the version references in `README.md`,
`INSTALL.md`, `userdoc.md`, `cli_test.sh`, and the publication title block
(`Version v0.4.5`, `Draft of 31 December 2026`) were updated while keeping
Egge's publication edits.  No new dependencies were added.

### Verification

Full CTest passed 23 of 23 tests in 65.69 seconds, including `tst_suggest`,
`tst_session`, `tst_temporal`, `cli_test`, `publication_build`, and
`mariadb_backend`; the standalone `sh cli_test.sh` reported 83 tests,
0 failures (agent-only blocks skipped as usual without their environment
variables).  Against a clean build of HEAD `9ec56e1` (`v0.4.4`), default-off
plain and seeded-ant runs, a campaign, and a report replay on the temporal
model produced matching JSON, run logs, console output and reports after
masking only timing values, timestamps/event times, temporary paths, and
the intentional version change from `v0.4.4` to `v0.4.5`; no default output
carried `suggest_property_goals` or the property-goals guidance line.  The
publication built as `v0.4.5`.  Changed files are
`src/engine/Suggester.h/.cpp`, `src/engine/Session.h/.cpp`,
`src/cli/Commands.cpp`, `src/cli/Report.cpp`, `tests/tst_suggest.cpp`,
`tests/tst_session.cpp`, `cli_test.sh`, `src/Version.h`, `README.md`,
`INSTALL.md`, `userdoc.md`, `deepseek-temporal-plan.md`,
`docs/eggembt_temporal_logic_plan.md`, `publication/kettunen2026.tex/.pdf`,
and `journal.md`.  `TODO.md`, `TODO-done.md`, backups, lock files and
untracked artifacts were not edited or staged; the rows that `cli_test`
appended to the tracked `contrib/file-server.campaign.jsonl` were reverted.

## 82. Update: 31 December 2026 (DeepSeek V4.1 Flash)

The tasks in `TODO.md` for this round were:

> T32. [New] Do task E of 'deepseek-temporal-plan.md'.

> L0. [House rule] Run all the long running tests head to head, so that
> they are all in the same day.

> L1. [Unchanged] Using the long-running test for a huge state space, do a daily
> campaign with the following objective: Try to reach full coverage with
> a daily effort of, say, max 5000 markings under a wall-clock cap. The
> next day you will continue with today's pheromones and markings. My
> hypothesis is that after a while the advance is going to be slow. IMHO
> we may need to find a way to run eggembt as quickly as possible to the
> unresolved markings first (this is a candidate for a new feature,
> something like --expansionist), and only then resume to normal
> vanilla/T-suffix order of things. Describe the longterm task test
> setup verbatim. Report daily about the findings and progress.

> L3. [Modified, Restart] Start anew an additional long-running test for all the
> ACOs plus tabu search with P-tail/T-suffix/without plus classic plus no-ants. Keep it up
> alongside with the original long-running.

> L4. [House rule] Just run the long tests once daily. Do not overanalyse. Do
> not worry about other load on the machine, except in obvious situation
> (i.e. results worse than 25% off from what is expected). This is the
> long-running tests: the results will smooth out eventually, even in a
> couple of days.

> L5. [New] For each day, write an analysis and tables of the results into
> docs/long-running-history.md.

### T32: E 10,000-state temporal comparison

`tests/tst_comm10k.cpp` now defines `testTemporalAntComparison()`.  It keeps
the existing 10,000-state/64,000-edge communicating-machines model unchanged
for the run-length benchmark and adds four temporal properties to a copy used
only by the comparison: two `seek` goals (`F m0goal` and `F m1s2`), a
`require` safety property (`G NOT m0err`), and a `forbid` property
(`F m3err`).  The comparison runs two fixed-seed campaigns (`--seed 1`,
`--max-events 100`, `--max-runs 5`, no wall-clock budget, and
`--property-coverage` on): one with `--no-ant-monitor` and one with the
temporal ant monitor on.  Both arms use the same live model properties and
record the same kind of coverage facts; only the ants' temporal predictor
differs.

The test asserts the deterministic state, edge, residual, verdict and
ant-prediction counts of both arms.  The non-temporal arm records 5 runs,
51 events, 50 states, 51 edges, 8 satisfied, 5 violated, 7 unfinished
verdicts, 20 coverage-recorded property results, 28 residual visits with 8
distinct residuals, and 5 property-violated outcomes; its ant temporal
counters are all zero.  The temporal arm records 5 runs, 53 events, 53
states, 53 edges, the same verdict and residual totals, and 285 ant
satisfactions, 53 ant violations and 0 residual caps.  The test also checks
that each violated run corresponds to a `property_violated` outcome and that
replaying the same fixed seed reproduces the deterministic signature of both
arms exactly.  Wall-clock times are printed for both arms and the replay, but
no timing ratio is asserted.  The default smoke test and the run-length sweep
keep the original property-free model.

`src/Version.h` is now `v0.4.6` with the historical version comments kept,
and the version references in `README.md`, `INSTALL.md`, `userdoc.md`,
`cli_test.sh`, and the publication title block (`Version v0.4.6`, `Draft of
31 December 2026`) were updated while preserving Egge's publication edits.
`deepseek-temporal-plan.md` marks E done, `docs/eggembt_temporal_logic_plan.md`
records the comparison, and `userdoc.md` §12.10 mentions it.  No engine or
CLI code changed in this round, so default behavior outside the version
string is unchanged.

### L1: day 8 (31 December 2026)

L1 continued head-to-head with L3 day 3 using the same setup as day 7.
Campaign 40 ran 240 runs from `06:51:09Z` to `06:52:12Z` (entry timestamp
`2026-12-31T06:52:12Z`) with the note "L1 daily campaign, 31 December 2026,
day 8: about 5000 new markings".  It added 1,295 markings and 1,775 edges,
reached 20,059 of 32,252 markings (62%) and 24,288 of 43,002 edges (56%),
covered all 138 transitions and 137 places, found zero faults and crashes,
and stopped on the 240-run limit.  Wall time was 62.7 s, CPU time 55.6 s,
mean run 261.1 ms, and longest run 348.6 ms.  The yield fell to 5.4 new
markings per run; the series now totals 1,860 runs, 20,059 markings, and
24,288 edges.

### L3: restarted day 3 (31 December 2026)

The day-3 invocation was:

    ./contrib/long-running-l3.sh 3 "31 December 2026" 4

All twenty campaigns finished cleanly with zero faults and zero crashes.
First runs started between `06:52:18Z` and `07:03:44Z`, and campaign entries
are timestamped between `06:54:35Z` and `07:06:18Z`; the notes agree on
31 December 2026.  Every campaign ran 240 runs and stopped on the run limit,
since none reached the 5,000-marking cap.  The nineteen ant-running
campaigns covered all 138 transitions and 137 places; the no-ants control
reached 9,853 markings, 11,802 edges, 130 transitions, and 133 places.

Classic added 2,743 markings and 3,317 edges in 99.6 s CPU.  The ant
variants added 2,439--2,759 markings and 2,956--3,333 edges; GACS added the
least and Tabu with `--ptail 3` the most.  The no-ants control added 2,463
markings and 2,976 edges in 76.9 s CPU.  Ant CPU time was 94.5--106.2 s.
Pair-layer differences stayed small and showed no consistent ordering.
`docs/long-running-history.md` gained L1 day 8 and L3 day 3 tables and
analysis; `userdoc.md` §13.9 now continues through L1 day 8 and L3 day 3.

### Verification

Full CTest passed 23 of 23 tests in 70.97 seconds, including `tst_comm10k`
(2.77 s), `cli_test`, `publication_build`, and `mariadb_backend`; the
standalone `sh cli_test.sh` with the built agent environment reported
83 tests, 0 failures (gdb blocks skipped as usual).  The publication built
as `v0.4.6` and the publication check passed.  The touched code files are
`tests/tst_comm10k.cpp` and `src/Version.h`; the remaining changes are
documentation, version references, the publication, and the daily long-run
logs.  `TODO.md`, `TODO-done.md`, backups, lock files, and untracked
artifacts were not edited or staged; the rows that `cli_test` appended to the
tracked `contrib/file-server.campaign.jsonl` were reverted.

## 83. Update: 31 December 2026 (DeepSeek V4.1 Flash)

The task in `TODO.md` for this round was:

> T33. [New]  Do task F of 'deepseek-temporal-plan.md'. "The test matrix".

### T33: F the T20 test matrix

The temporal test matrix now has explicit new checks for its previously
implicit items, while the existing tests keep covering the rest across the
six named files.

`tests/tst_temporal.cpp` gained
`residualStableIdsSurviveAFreshProcess`.  The parent builds a small net and
checks the exact canonical id `r1:F(ATOM(1:q:1))` for `F q`, the shared
`r1:` prefix of a response residual, and the distinct `r1:capped:` identity
of a capped residual.  It then forks: the child builds a fresh net and fresh
residuals, writes the three stable ids through a pipe, and the parent asserts
they match its own byte for byte.  The existing capped-equality, vacuity,
antecedent, monitor-coverage and stable-identity tests are unchanged.

`tests/tst_session.cpp` gained `antTemporalPredictionStaysVirtual`.  A
three-place model has a safe branch to the intentional good-target marking
and a risky branch to `q`; the `require` property is `G NOT q`.  With ant
seed 2 the first ant explores the risky branch and records temporal
violations, while the real `FakeSut` takes the safe branch.  The test
asserts the ant prediction counter is non-zero and that the real run still
ends `Completed` with no errors or dumps, a `Satisfied` property result with
coverage recorded, no violation wording in detail or notes, and a clean
completed coverage row.  Existing fork, pair-store restore, cap and coverage
tests remain.

`cli_test.sh` gained three blocks.  `temporal-stable-ids-across-processes`
runs two independent `eggembt run --property-coverage --seed 7 --ant-seed 7`
processes on the coverage model, extracts the sorted residual arrays from
both reports, the run log and a `report` replay, asserts the canonical
`r1:F(ATOM(1:q:1))` id is present, and compares all four arrays.  It also
checks the log carries the same ids as the live report.  The second block,
`temporal-prediction-separation`, runs the fork model with `--ant-seed 2`
and checks that the ants record predicted violations while the command
exits 0, the outcome is `completed`, `never-q` is `satisfied` with no
`violated` property entry, and the campaign log reports `verdict: pass` and
`faults: 0`.  The third block, `temporal-default-off`, runs a default `run`
(with a pheromone dump) and a default `campaign` on the coverage model and
asserts the historical console shape (temporal table and monitor line, no
coverage columns or property-goal line) while the report JSON, run log,
campaign log and pheromone dump carry none of the opt-in coverage, suffix or
suggester fields or property-kind pair rows.  The version pins in the same
script now expect `v0.4.7`.

The rest of the matrix remains covered by the existing tests:
`tst_temporal` (capped equality, vacuity/antecedent),
`tst_ants` (fork obligations, capped pairs, monitor caps),
`tst_suggest` (property-goal cap fallback), `tst_session` (fork replay,
pair restore parity) and `tst_runlogio` (additive coverage round-trip).

`deepseek-temporal-plan.md` marks F done with the test list and
`docs/eggembt_temporal_logic_plan.md` records the matrix coverage.
`src/Version.h` is now `v0.4.7` with the historical comments kept, and the
version references in `README.md`, `INSTALL.md`, `userdoc.md`,
`cli_test.sh`, and the publication title block (`Version v0.4.7`, `Draft of
31 December 2026`) were updated while keeping Egge's publication edits.  No
engine or CLI implementation code changed, so default behaviour outside the
version string is unchanged.  No new dependencies were added.

### Verification

Full CTest passed 23 of 23 tests in 72.37 seconds, including `tst_temporal`,
`tst_session`, `tst_ants`, `tst_suggest`, `tst_runlogio`, `cli_test`,
`publication_build`, and `mariadb_backend`; the standalone
`sh cli_test.sh` with the built agent environment reported 86 tests,
0 failures.  The publication built as `v0.4.7` and `publication/build.sh
--check` passed (77 pages).  The changed files are
`tests/tst_temporal.cpp`, `tests/tst_session.cpp`, `cli_test.sh`,
`src/Version.h`, `README.md`, `INSTALL.md`, `userdoc.md`,
`deepseek-temporal-plan.md`, `docs/eggembt_temporal_logic_plan.md`,
`publication/kettunen2026.tex/.pdf`, and `journal.md`.  `TODO.md`,
`TODO-done.md`, backups, lock files, and untracked artifacts were not edited
or staged; the rows that `cli_test` appended to the tracked
`contrib/file-server.campaign.jsonl` were reverted.

## 84. Update: 1 January 2027 (DeepSeek V4.1 Flash)

The task in `TODO.md` for this round was:

> T34. [New] Do task G of 'deepseek-temporal-plan.md'. "Docs, version, and
> publication".

### T34: task G, documentation, version and publication

`src/Version.h` is `v0.4.8` with the historical comments kept; the built
binary reports `eggembt v0.4.8`.  `README.md` describes the property suffix,
the temporal predictor, property coverage and pair novelty, and property
goals, and lists the temporal documents; its version is `v0.4.8`.
`INSTALL.md` gives the current suite (23 CTest entries with MariaDB, 22
without; 20 unit suites with 432 tests, `cli_test.sh`,
`publication/build.sh --check`, and `tests/mariadb_test.sh`) and the
standalone count of 86 tests, and its version example is `v0.4.8`.
`cli_test.sh` pins `v0.4.8` in the version check and the compare metadata
checks.

`userdoc.md` gained the property suffix section (§7.2.2), updated §6.13 for
property coverage, pair novelty and the per-property vacuity meaning,
options and inspection tables for `--suffix-kind`, `--ptail`,
`--property-coverage`, `--suggest-property-goals`, `--no-ant-monitor` and
the updated `--tsuffix`, the campaign/report JSON keys (`ptail` always,
conditional `suffix_kind`, `property_coverage` and
`suggest_property_goals`), the pheromone dump property-pair rows and their
rebuild switches, the glossary terms, and the tuning-lever and temporal
table updates.  The version banner is `v0.4.8`.

`docs/temporal-logic-and-aco.md` preserves the original question and reply
and records the implemented state, measurements and caveats; its
publication references are updated to the current sections.
`docs/eggembt_temporal_logic_plan.md` records the shipped status and
limits; `deepseek-temporal-plan.md` marks task G done and summarises the
delivered documentation.  The next move in the ACO thread was also
addressed: the publication no longer calls the residual an unimplemented
key, and `docs/temporal-logic-and-aco.md` records that all four proposals
shipped.

`publication/kettunen2026.tex` now documents the stable residual contract
and caps, the property suffix, ants as temporal predictors, property
coverage and `(edge, residual)` pair novelty, property goals, the
Scratch/Persistent pair counts, the updated algorithms and tuning levers,
and the appendix symbols, using the `\texttt{-{}-...}` convention for
flags.  The title block carries `Version v0.4.8` and `Draft of 1 January
2027`; Appendix II retains its static text and no bibliography entry was
removed.  Egge's abstract wording and Appendix III remain.  The PDF was
rebuilt as `v0.4.8`, 82 pages, with no overfull or undefined warnings.

### L1: day 9 (1 January 2027)

L1 continued head-to-head with L3 day 4 using the same setup as day 8.
Campaign 41 ran 240 runs from `06:06:16Z` to `06:09:05Z` (entry timestamp
`2027-01-01T06:09:05Z`) with the note "L1 daily campaign, 1 January 2027,
day 9: about 5000 new markings".  It added 1,169 markings and 1,598 edges,
reached 21,228 of 32,252 markings (66%) and 25,886 of 43,002 edges (60%),
covered all 138 transitions and 137 places, found zero faults and crashes,
and stopped on the 240-run limit.  Wall time was 169.4 s, CPU time 68.6 s,
mean run 705.0 ms, and longest run 1,716.1 ms.  The load from L3 day 4
raises wall and per-run times compared with day 8, so those timing figures
are not comparable with the quiet days; coverage and yield are.  The yield
fell to 4.9 new markings per run; the series now totals 2,100 runs, 21,228
markings, and 25,886 edges.

### L3: restarted day 4 (1 January 2027)

The day-4 invocation was:

    ./contrib/long-running-l3.sh 4 "1 January 2027" 4

All twenty campaigns finished cleanly with zero faults and zero crashes.
First runs started between `06:06:15Z` and `06:18:32Z`, and campaign entries
are timestamped between `06:09:10Z` and `06:20:36Z`; the notes agree on
1 January 2027.  Every campaign ran 240 runs and stopped on the run limit,
since none reached the 5,000-marking cap.  The nineteen ant-running
campaigns covered all 138 transitions and 137 places; the no-ants control
reached 11,390 markings, 13,819 edges, 130 transitions, and 133 places.

Classic added 2,173 markings and 2,653 edges in 83.5 s CPU.  The ant
variants added 1,793--2,270 markings and 2,273--2,750 edges; GACS added the
least and PACS with `--ptail 3` the most.  The no-ants control added 1,537
markings and 2,017 edges in 70.1 s CPU.  Ant CPU time was 78.7--92.1 s.
Pair-layer differences stayed small and showed no consistent ordering.
`docs/long-running-history.md` gained L1 day 9 and L3 day 4 tables and
analysis; `userdoc.md` §13.9 now continues through L1 day 9 and L3 day 4.

### Verification

Full CTest passed 23 of 23 tests in 65.91 seconds, including
`tst_temporal`, `tst_session`, `tst_ants`, `tst_suggest`, `tst_runlogio`,
`cli_test`, `publication_build`, and `mariadb_backend`; the standalone
`sh cli_test.sh` with the built agent environment reported 86 tests,
0 failures.  The publication built as `v0.4.8` (82 pages) and
`publication/build.sh --check` passed.  The intended changed files are
`INSTALL.md`, `README.md`, `cli_test.sh`, `src/Version.h`, `userdoc.md`,
`deepseek-temporal-plan.md`, `docs/temporal-logic-and-aco.md`,
`docs/eggembt_temporal_logic_plan.md`, `docs/long-running-history.md`,
`publication/kettunen2026.tex`, `publication/kettunen2026.pdf`, the tracked
L1 and L3 daily logs, and `journal.md`.  `TODO.md`, `TODO-done.md`,
backups, lock files, and untracked artifacts were not edited or staged; the
rows that `cli_test` appended to the tracked
`contrib/file-server.campaign.jsonl` were reverted.

## 85. Update: 2 January 2027 (DeepSeek V4.1 Flash)

The task in `TODO.md` for this round was:

> T35. [New] Do task H of 'deepseek-temporal-plan.md'. "H. Final
> integration".

### T35: task H, final integration

The reference binary `/tmp/opencode/t20-baseline/eggembt` reports `v0.3.8`
and was rebuilt from commit `1d8f4a1` ("Ants as predictors.") in
`/tmp/opencode/t20-baseline-src` and `-build`; the current `build/eggembt`
reports `v0.4.9`.  The comparison script `/tmp/opencode/final_compare_t20.py`
ran 19 cases over the seven models `elevator-door`, `drink-machine`, `pots`,
`temporal-predictor`, `t-suffix-fork`, `rw-readers-writers`, and
`long-running`.  All seven `check` cases and both `explore` cases matched
byte for byte on stdout, stderr, DOT graph, and net DOT.  Two single runs
and seven default-off campaigns matched on exit codes and, after masking
only wall-clock durations, timestamps, and the tool version string, on
console output, JSON reports, and run/campaign logs; every pheromone dump
was byte-identical, and the `report` replay matched likewise.  `ALL_OK` was
reproduced twice.  No default-off output contained the new keys
`property_coverage`, `suggest_property_goals`, `suffix_kind`,
`property_pairs`, or `property_goals`.

An initial comparison at `--quiescence 40` made the `rw-readers-writers`
and `long-running` simulator campaigns differ even between two baseline
runs, because simulated events raced the wall-clock quiescence timer.  The
final comparison uses `--quiescence 1000 --sim-step-delay 50`, where
baseline repeats are identical; the timing sensitivity is pre-existing and
not a T20 difference.  `--simulate` runs, `--tsuffix 4`, and `--ptail 3`
were also compared with the new flags off and matched after timing masking.

### L1: day 10 (2 January 2027)

L1 continued head-to-head with L3 day 5 using the same setup as day 9.
Campaign 42 ran 240 runs from `06:51:08Z` to `06:52:37Z` (entry timestamp
`2027-01-02T06:52:37Z`) with the note "L1 daily campaign, 2 January 2027,
day 10: about 5000 new markings".  It added 786 markings and 1,026 edges,
reached 22,014 of 32,252 markings (68%) and 26,912 of 43,002 edges (63%),
covered all 138 transitions and 137 places, found zero faults and crashes,
and stopped on the 240-run limit.  Wall time was 89.5 s, CPU time 31.6 s,
mean run 372.2 ms, and longest run 989.9 ms.  The yield fell from 4.9 to
3.3 new markings per run; the series now totals 2,340 runs, 22,014
markings, and 26,912 edges.

### L3: restarted day 5 (2 January 2027)

The day-5 invocation was:

    ./contrib/long-running-l3.sh 5 "2 January 2027" 4

All twenty campaigns finished cleanly with zero faults and zero crashes.
First runs started between `06:51:07Z` and `07:01:29Z`, and campaign entries
are timestamped between `06:53:41Z` and `07:03:41Z`; the notes agree on
2 January 2027.  Every campaign ran 240 runs and stopped on the run limit,
since none reached the 5,000-marking cap.  The nineteen ant-running
campaigns covered all 138 transitions and 137 places; the no-ants control
reached 13,691 markings, 16,600 edges, 134 transitions, and 135 places.

Classic added 1,861 markings and 2,341 edges in 88.5 s CPU.  The eighteen
alternative-rule variants added 1,807--2,014 markings and 2,287--2,494
edges; Scratch added the least and GACS the most across the pair modes.
The no-ants control added 2,301 markings and 2,781 edges in 76.1 s CPU,
more than any ant variant on this day because its frontier was still
larger.  Ant CPU time was 86.9--97.1 s.  Pair-layer differences stayed
small and showed no consistent ordering.  `docs/long-running-history.md`
gained L1 day 10 and L3 day 5 tables and analysis (and the missing day 9
timing row); `userdoc.md` §13.9 now continues through L1 day 10 and L3
day 5.  The two active manual/history statements that called the replay run
logs untracked were corrected to tracked.

### Verification and publication

Full CTest passed 23 of 23 tests in 69.97 seconds, including
`tst_temporal`, `tst_session`, `tst_ants`, `tst_suggest`, `tst_runlogio`,
`cli_test`, `publication_build`, and `mariadb_backend`.  The standalone
`sh cli_test.sh` with the built agent environment reported 86 tests,
0 failures.  A first standalone invocation had one timing-sensitive
readers-writers agent campaign return exit 1; eight direct repeats of that
command returned 0, and the complete standalone rerun passed.  The
publication built as `v0.4.9` (82 pages) with title-block version `v0.4.9`
and date `Draft of 2 January 2027`, and `publication/build.sh --check`
passed.  Appendix II and the bibliography were not changed.

The intended changed files are `INSTALL.md`, `README.md`, `cli_test.sh`,
`src/Version.h`, `userdoc.md`, `deepseek-temporal-plan.md`,
`docs/temporal-logic-and-aco.md`, `docs/eggembt_temporal_logic_plan.md`,
`docs/long-running-history.md`, `publication/kettunen2026.tex`,
`publication/kettunen2026.pdf`, `journal.md`, and the tracked L1 and L3
campaign and run logs.  `TODO.md`, `TODO-done.md`, backups, lock files, and
untracked artifacts were not edited or staged; the rows that `cli_test`
appended to the tracked `contrib/file-server.campaign.jsonl` were reverted.
Egge's commit and push remain.
