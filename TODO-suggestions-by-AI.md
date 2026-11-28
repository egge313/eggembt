# TODO suggestions by AI

*Written by DeepSeek V4.1 Flash on 28 November 2026, for the `v0.0.9` work.*

This is not a second TODO list and it is not a commitment. It records what the
machine thinks about the eight items Egge wrote in `TODO.md`, which caveats
are now part of the design, and what would be worth doing next. The
implementation record is in `journal.md` §§42--47; the user-facing description
is in `userdoc.md` chapters 8 and 13; the mathematical account is in
`publication/kettunen2026.tex` section 8.

## What the eight items produced

| item | result | where |
|------|--------|-------|
| 1. specification and SUT versions in the JSON, shown in reports | root-level `spec_version` and `sut_version`; `check`, the `Testing` line, the JSON report and the campaign log carry them | `src/model/Net.h`, `src/io/JsonNetLoader.cpp`, `src/cli/Report.cpp` |
| 2. a campaign log with the command line, a verdict and a settable location | JSON-lines campaign log beside the run log; `--log-file`, `--log-note`, model key `log_file`; header, run and campaign entries | `src/io/CampaignLog.{h,cpp}`, `src/cli/Commands.cpp` |
| 3. accept a new specification version, compare it, reuse old pheromone when the difference is small | `eggembt diff OLD NEW`; graph fingerprint; `run NEW --previous OLD --reuse-log LOG`; scratch replay, no coverage inheritance | `src/model/NetDiff.{h,cpp}`, `src/engine/Session.cpp` |
| 4. a "Test strategy considerations" chapter | publication section 8 and user manual chapter 13 | `publication/kettunen2026.tex`, `userdoc.md` |
| 5. journal the work and record AI feedback | journal §§42--47 and this file | `journal.md` |
| 6. merge only the good or only the bad channel | `--merge-good-only`, `--merge-bad-only`; mutually exclusive; applies to `--log` and `--reuse-log`; `merge_channels` in JSON | `src/engine/Session.{h,cpp}`, `src/engine/AntColony.cpp` |
| 7. prelude and interlude transitions with no pheromone effect | `"prelude": true`, `"interlude": true`; coverage and milestones stay, deposits and the pair cascade do not | `src/model/Net.h`, `src/engine/AntColony.cpp`, `src/engine/Session.cpp` |
| 8. an erroneous edit of the ATM and an examination of pheromone reuse | the `erroneous-edit` CLI scenario: a sequential label swap replays 2 of 4 old runs, a concurrent swap replays 4 of 4 | `cli_test.sh` |

## Caveats that are now part of the design

### The fingerprint is structural, not semantic

`graphFingerprint` hashes places and bounds, transitions and their weighted
normal and inhibitor arcs, and the named initial markings with their tokens.
It ignores labels, kinds, target and error annotations, the strategy, the
metadata and the pheromone roles. Equal fingerprints mean that every old edge
and initial marking still exists. They do **not** mean that a label means the
same action in the SUT. The comparison can say "the graph is unchanged"; it
cannot say "the specification still means the same thing".

This is not a defect to be fixed by a better hash. A hash of the labels would
only detect that two strings differ, not that the mapping from actions to
labels is semantically right. That judgement belongs to the specification
writer and the programmer.

### Replay is a guard, not an oracle

A recorded run is replayed against the new net: its initial marking must
exist, and every recorded input or observation must be possible in the state
the replay has reached. This is stronger than the fingerprint, because it
checks what the old run actually saw. It is still not a proof. It notices a
label change only where an old run observed the moved label and only when the
label is no longer possible in that marking. The ATM experiment shows both
sides: the sequential swap is partly caught (2 of 4 runs), the concurrent swap
is invisible (4 of 4 runs), because both labels remain possible in the marking
`authed`.

### Coverage is not inherited

`--reuse-log` reuses pheromone, not coverage. The old runs replay into a
scratch `CoverageDb`; the scratch record is what `rebuildPheromones` walks, and
the main database stays untouched. The old campaign's states, edges, target
phases and crash experiments do not leak into the new one. This is deliberate:
the new specification must earn its own coverage, and an old edge that still
exists is not evidence that the new SUT was tested there.

### Two logs, two purposes

The run log is the engine's replayable record of every step; `report` reads it
and refuses a log whose fingerprint does not match the model. The campaign log
is the management-facing diary: command line, versions, verdict, coverage,
notes. `report` does not read the campaign log, and the campaign log does not
contain the steps. They can disagree in the sense that one records what the
engine did and the other records how the campaign is judged; the run log is
authoritative for replay, the campaign log for audit.

### Merge flags choose memory, not truth

`--merge-good-only` and `--merge-bad-only` decide which channel a rebuild
reconstructs. They do not validate the old teaching. After a SUT fix, the old
bad channel may describe crashes that no longer exist, so `--merge-good-only`
is reasonable. After a noisy goal history, `--merge-bad-only` keeps the crash
lessons and drops the old goals. A crash that is still `seeking` normally
deposits attract on the way back to its site; with `--merge-bad-only` that
attract is left out, so the same run falls through to the catastrophe repel
and the bad channel still learns to avoid the site. Neither flag makes the
result correct; both make it selective.

### Prelude and interlude are modelling claims

A prelude or interlude step still fires, still counts as coverage and still
reports a milestone, but it deposits no edge or pair pheromone and does not
price a catastrophe's way in. The backward walk continues through it, so a
lesson behind a prelude corridor still reaches the meaningful edges. The
marker changes neither the state space nor the oracle. Marking a productive
step as a prelude removes its teaching; marking a setup step as normal lets
the colony learn the setup. The key is a claim about what is boilerplate, not
a tuning switch for inconvenient pheromone.

### Versions are opaque strings

`spec_version` and `sut_version` are free-form. The tool does not parse them,
order them, or infer that `1.10` is newer than `1.9`. If ordering matters,
use a format that sorts, such as an ISO date (`2026-11-28`) or zero-padded
components. The only automatic version check is a warning when both sides of
`--previous` declare the same non-empty `spec_version`: the comparison is then
between two edits of the same version, and the version bump is probably
missing.

### The campaign log is not read by `report`

That is a feature, not an omission: `report` must reconstruct coverage from
the steps, and the campaign log has no steps. But it means a user who wants to
read the management record needs `cat`, `jq`, or a future viewer. The file is
JSON Lines precisely so ordinary tools can read it.

## Suggestions for the next round

These are ordered by value per unit of risk. None is required for the eight
items to count as done.

1. **Add machine-readable reuse counts to the campaign JSON.** The console
   prints `Reusing pheromones from FILE: N of M run(s) replayed, K skipped`,
   and the campaign log gets a note, but `run --json` has no structured reuse
   object. Add something like
   `"reuse": {"log": "...", "replayed": 2, "skipped": 2}`. A CI job should not
   have to parse the console or the note text. Low cost; no behavioural
   change.

2. **Decide where `--log-note` lives in the machine output.** The notes are in
   the campaign-log header and campaign entry, but not in the `--json` report.
   Either add `"notes": [...]` to the campaign JSON or state in the manual that
   notes are deliberately only in the campaign log. Right now the two
   machine-readable outputs differ without a stated reason.

3. **Add a `diff` flag for CI.** Differences are a result, not a failure, so
   the default exit code is 0. A `--fail-on-change` (or `--require-identical`)
   flag would let a pipeline reject an unreviewed specification edit while
   keeping the default. Low cost; the semantics are already there.

4. **Add a read-only campaign-log view.** `report` cannot read the campaign
   log, but a small `eggembt log FILE` (or `report --campaign-log FILE`) that
   prints the header, the run entries and the campaign entries would make the
   two-log design easier to explain. Keep it read-only and keep `report`'s
   step-based reconstruction separate. Medium cost; mostly presentation.

5. **Measure the prelude/interlude effect on the fork benchmark.** Item 7
   says the marker "may have a bearing on the corridor in the fork benchmark".
   The current tests pin the mechanics: no edge or pair deposit, milestone
   still reported, catastrophe way-in flat, interlude keeps the ordinary price
   on the preceding step. They do not measure the corridor campaign. A short
   experiment — mark the five-step corridor as a prelude, rerun the four-run
   fork benchmark, compare crash discovery and coverage — would answer the
   motive directly. This is the most interesting unmeasured claim in the
   batch.

6. **Test the campaign log across a version bump.** The `campaign-log` CLI
   scenario appends a second note and checks that there is still one header.
   It does not record one campaign with `spec_version 1` and a second with
   `spec_version 2` into the same file. Add that case and assert that each
   entry carries its own versions. Low cost; it pins the reason the versions
   are repeated in every entry.

7. **Test the unchanged-version warning.** `run --previous` warns when both
   sides declare the same non-empty `spec_version`. The warning is in the
   code and the manual, but no CLI scenario asserts it. Add one line to
   `diff-and-reuse`. Low cost.

8. **Consider a one-line semantic-review caution in `diff`.** The headline
   "reachability graph: unchanged ... structurally compatible" is accurate,
   but a reader may stop there. When the change list contains a label, kind,
   target or error change, print one line such as
   `note: labels or annotations changed; structural compatibility is not semantic compatibility`.
   The change list already names them; the caution makes the limit harder to
   miss. Low cost; pure output.

9. **Record the tool version in the run-log header.** The campaign log has
   `"tool": "v0.0.9"`; the run log has the format version and the graph
   fingerprint but not the product version. If a future replay changes, the
   tool version is useful provenance. Adding an optional header key is a
   format change, so decide whether it is worth a format-version bump or a
   tolerated extra key. Low urgency.

10. **Rebuild the publication PDF with TeX Live.** The source is dated
    28 November 2026 and names `v0.0.9`, but TeX Live is not installed in this
    environment. The tracked PDF may be stale. A compile check should also
    confirm the new section's `\S` references, the `\texttt{spec\_version}`
    and `\texttt{sut\_version}` spellings, and the section numbering after the
    insertion.

11. **Document a rotation policy for the campaign log.** The file is
    append-only and grows with every run. It is safe to start a new file at a
    campaign boundary; it is not safe to edit or truncate the middle. A short
    note in §8.8 would prevent someone from "cleaning" the audit trail.

## Open questions for Egge

- Should `report` ever read the campaign log, or is the separation worth a
  separate `log` command?
- Should `--reuse-log` work without `--previous` when the old specification is
  gone? The log carries a fingerprint, so a fingerprint check and a replay are
  technically possible, but the comparison could no longer show what changed.
  The current answer is "no: `--reuse-log` needs `--previous`".
- Should `diff` fail in CI by default? The current answer is "no: differences
  are a result, not a failure". A flag would preserve both views.
- Should a prelude or interlude step still count as coverage? The current
  answer is "yes: the step happened and the graph must see it; only the
  teaching is suppressed". The alternative would hide real coverage.
- Should the campaign log be the default record, with the run log only when
  replay is wanted? The current answer is "no: the run log is the engine's
  record and the campaign log is the manager's; neither replaces the other".

## What was not verified

- **The publication PDF.** No TeX Live in this environment; no successful
  compile is claimed. The source and `publication/README.md` agree on
  `v0.0.9`.
- **The fork benchmark with a prelude corridor.** The mechanics are tested;
  the campaign-level effect is not measured.
- **A real SUT.** The item 8 experiment uses `--simulate` and the built-in
  simulator, so "the SUT accepted the change" means the simulator followed
  the edited model. A real SUT could reject a wrong label at run time as a
  deviation; that is a different observation, not a stronger semantic check.
- **Long campaigns and large merges.** The reuse tests use short logs (four
  ATM runs) and unit-level scenarios. The behaviour at hundreds of runs,
  with evaporation and maturation, is exercised by the existing restore tests
  but not by a cross-version campaign at scale.
- **Seed sensitivity of the 2-of-4 count.** The `erroneous-edit` scenario is
  deterministic at `--sim-seed 5` and four runs, and the count was checked
  three times. Other seeds choose other runs; the qualitative result (the
  sequential swap is partly caught, the concurrent swap is invisible) is the
  claim, not the exact count.

## Bottom line

Items 1--8 are implemented, documented and tested. The mechanical part is in
good shape: the suite is 20 CTest entries, 19 unit suites (320 tests) and 49
CLI scenarios, all green, and the version is `v0.0.9` throughout the living
files. The residual risk is semantic, not mechanical. The tool can compare
structure, replay observations, merge pheromone and record what happened; it
cannot decide that a label means the same action or that a specification still
describes the product. That responsibility is Egge's and the programmer's, and
the new chapter says so in the tool's own voice.

The two most valuable next steps are the fork-benchmark measurement of the
prelude/interlude marker and a TeX Live build of the publication. Neither is
blocked by the code.

`TODO.md~` was not touched.
