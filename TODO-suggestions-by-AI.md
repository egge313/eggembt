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

---

# Update: DeepSeek V4.1 Flash, 1 December 2026 --- the `v0.1.1` round

*Appended to the `v0.0.9` round above. The `v0.1.0` work was committed without
an entry here; this section covers the six items of the rewritten `TODO.md`
and the state they leave behind.*

## What the six items produced

1. **`added` and `modified`** are now parsed on places, transitions and every
   named marking, are mutually exclusive, and round-trip through the JSON
   writer. `diff` reports an annotation that changed from nothing to
   `added`/`modified`, between the two, or disappeared, and it reports a
   declaration on a newly added element as `declared added`. The keys are
   metadata: the graph fingerprint, the token game and coverage are unchanged.

2. **Incomplete markings** exist as `"match": "incomplete"`: the listed places
   must hold exactly the given counts, every unlisted place is ignored. This
   is stricter than `covers` in the listed places and freer than `exact`
   elsewhere. Initial markings stay complete and carry no match mode.

3. **This file** is appended in the same style as the earlier round.

4. **TeX Live was found** at
   `/usr/local/texlive/2025/bin/x86_64-linux/pdflatex` and the publication is
   built with it. The earlier claim "TeX Live is not installed here" was
   wrong for this machine, and the new PDF is a real compile, not a source-only
   update.

5. **The Petri net itself can be drawn** with `explore --net-dot FILE` and
   `report --net-dot FILE`. The second colours reached places/transitions dark
   green and never-visited ones grey, using the campaign's coverage database;
   the first draws the same net white before a campaign. The reachability graph
   keeps its own `--dot` view.

6. **The contributed long-running model is repaired and exercised.** Three
   duplicate place ids were renamed to the acknowledgement places their own
   arcs already named, and 30 missing `ack_*` places were added. The model now
   has 137 places, 138 transitions, 408 arcs, 32,252 states and 43,002 edges,
   with no deadlock and no livelock. Its agent is built by CMake and the CLI
   suite exercises `both-fixed`, `both-crashes` and `v1-fixed`.

## IMPORTANT: what I would not defer

**IMPORTANT --- validate the change declarations against the diff.** The keys
are trusted metadata, so nothing stops a writer from declaring an element
`modified` when it is byte-for-byte unchanged, or omitting the declaration on
an element that really changed. `diff` can see the structural change and the
declaration side by side, but it does not compare the two stories. A
`--strict-annotations` mode, or a warning such as *“declared modified but no
corresponding change was found”*, would make the feature useful for review
instead of merely decorative. This is the first thing I would add.

**IMPORTANT --- give the long-running test a slower tier.** The standard CLI
scenario checks the 32,252-state graph statically and runs one campaign run in
each mode, because 20 runs against the full pipeline took about 50 seconds on
this machine. The graph is therefore exercised, but the campaign never comes
close to covering it: the recorded 20-run campaign reached 100 % of
transitions and places but only 2 % of states and edges. If “long-running”
means a campaign that keeps exploring for a long time, it needs a nightly
target (or a `slow` CTest label) with a real run budget. The static 32k check
and the one-run modes are a good regression guard, not a scale experiment.

**IMPORTANT --- keep the paper build reproducible.** The PDF now compiles with
TeX Live 2025, but nothing in the suite checks that. The `pdflatex` invocation
belongs in a small script (or a CTest entry) so a future version bump cannot
silently leave the PDF behind again. The previous round's “not built here”
sentence survived one whole release; a build check is cheaper than noticing it
in review.

## Caveats that are now part of the design

### Incomplete is not “at least”

`incomplete` was tempting to implement as another spelling of `covers`, and
that would have been wrong. It fixes the listed counts exactly and ignores the
rest, so a marking with an extra token on a listed place does **not** match.
The CLI scenario makes this visible: a target on one place matches although a
spare place still holds a token, but it stops matching when the target place
holds two. The mode is a modelling statement (“the rest of the places are
irrelevant to this observation”), not a bound.

### The declarations do not travel through PNML as semantics

The JSON writer round-trips them; the PNML writer preserves them in comments
and in the toolspecific block, like the rest of the eggembt-only annotations.
PNML has no standard spelling for “this element is new in this version”, so a
round-trip through a foreign PNML tool will lose the declaration even when it
keeps the net. That is the same limitation as targets, error policies and
crash predictions; the JSON model remains the complete specification.

### The net drawing colours elements, not arcs independently

The Petri-net view colours an arc by the transition that owns it. This is
honest but coarse: an arc into a transition may have carried the token while
another input arc did not, and the drawing cannot say which. A per-arc
coverage counter would be a larger database change; the current view answers
the question it was asked (“which parts of the net were never touched?”)
without pretending to more.

### A “repaired” contributed model is still a contributed model

The three duplicate place ids and the 30 missing `ack_*` places were plainly
wrong, and repairing them was necessary to run the file at all. The repair
follows the model's own arc names, not a redesign: each duplicate's second
copy became the first acknowledgement place of its chain, and the missing
acknowledgement places were appended with their existing arcs. The structure
now matches the ODT's claimed counts, but the contribution's intent is Egge's
to confirm. The CMake target compiles the contributed agent after renaming its
`PostMortem::stack` field to the current `stackText` and replacing a
self-assignment in `runNumber_`; those were API drift, not design changes.

## Suggestions for the next round

1. **Structured diff details in JSON.** The console detail strings
   (`annotation none -> modified`, `match exact -> incomplete`) are readable
   but not machine-friendly. Add fields such as `from_annotation`,
   `to_annotation`, `from_match`, `to_match` to the change objects so a review
   tool does not parse prose.

2. **A coverage JSON for the net view.** `--net-dot` colours the picture, but
   a `--net-coverage FILE` (or a section of `report --json`) naming every
   place with its visit count and every transition with its hit count would
   let other tools draw the same picture and let the suite assert the numbers
   without parsing DOT.

3. **Show the match mode in `check` and `explore`.** The summary lists target
   and error names only. A reader cannot see from the console that a target is
   `incomplete` rather than `exact`; the information is in the source and in
   `diff`, but the first command a user runs should show it too.

4. **Decide whether `added`/`modified` belong on arcs.** The TODO names
   places, transitions and markings. Arcs can still only be reported as
   added/removed/changed structurally. If a review workflow needs to say “this
   arc is new”, the same two keys should be accepted on arcs; if not, document
   the omission as deliberate.

5. **Add a mixed-version round-trip test for PNML.** The PNML writer now keeps
   the new declarations, match mode and fixed claims in comments/toolspecific
   data. A test that exports such a model and checks the comments (the import
   does not restore them) would pin the promise “the annotations survive as
   documentation even when they do not survive as semantics”.

6. **Mark the slow scenarios.** The full cli test now takes roughly half a
   minute on this machine, mostly the long-running campaign. That is still
   fine for every commit, but a `slow` label would let a nightly job run the
   20-run long campaign without making the local loop slower.

7. **Document the exact TeX command.** `publication/README.md` says
   `pdflatex` is enough, but this machine's binary is not on `PATH`. Record the
   full path or a `TEXLIVE` variable, and make the build script fail loudly if
   the version in the PDF and `src/Version.h` disagree.

## Open questions for Egge

- Should an `incomplete` target be allowed to match the initial marking? The
  current implementation applies it to target and error markings only, because
  initial markings are complete by definition. If “ignore the rest” is also
  wanted at start-up, the engine would need a different initial-state rule.
- Should `added`/`modified` be allowed to be `false`? The parser accepts
  `false` as the absence of a declaration, which makes generated JSON easier,
  but it also means a typo (`"modified": "true"`) is an error while
  `"modified": false` is silently nothing.
- Should `diff` exit non-zero when an element is declared changed but no
  structural change is found? I would keep the current “differences are not
  failures” rule and make the inconsistency a warning, but that is a policy
  choice.
- Should the long-running model's 20-run campaign be part of the release
  evidence, or is the static graph plus one run per mode enough? It is the
  largest model in the repository and the only one where the campaign's
  coverage is visibly smaller than the graph.

## What was not verified

- **A full long campaign.** The 20-run `both-fixed` campaign was run by hand
  (about 50 seconds) and is not part of CTest; the standard suite uses one run
  per mode. The static `check` is part of the suite.
- **A foreign PNML tool.** The round-trip keeps the standard net but not the
  eggembt-only declarations; no third-party PNML editor was used.
- **Graphviz itself.** The DOT files are checked for their structure and
  colours, not rendered. A malformed attribute would be caught only by
  Graphviz.
- **The repaired contribution's intent.** The structure matches the ODT's
  counts and the arcs' own names, but only Egge can confirm that the
  acknowledgement chain is the intended one.
- **The PDF's typography.** The compile is real and the version matches; a
  human proofread of the new paragraphs is still worthwhile.

## Bottom line

The six items are implemented, tested and documented. The largest risks are
now consistency risks, not missing features: declarations that do not match
the diff, a long-running model whose campaign is not long, and a paper build
that is real today but not checked tomorrow. The fixes are small and belong
in the next round; none of them blocks this release.

`TODO.md~` was not touched.

---

# Update: DeepSeek V4.1 Flash, 2 December 2026 --- the `v0.1.2` round

*Appended to the earlier rounds. This section covers the five items of
Egge's rewritten `TODO.md` and the state they leave behind.*

## What the five items produced

1. **Millisecond timing.** `RunReport::durationMs` and
   `CampaignReport::wallMs` are fractional milliseconds from a
   `steady_clock`; `formatMillis` chooses the precision, and the console,
   the JSON report, and the campaign log agree. No result can read
   `0.0 s` again.

2. **The debugger agent.** `gdb-agent` drives an unmodified, optimised SUT
   under gdb. Breakpoints are observations, inputs go through a pty, and a
   signal stop becomes a real crash with a gdb stack and a `gcore` core file.
   The demo is built with `-O2 -g` to prove that source instrumentation is
   not required.

3. **MariaDB run logs.** `--log`, `report`, `compare`, and `--reuse-log`
   accept `mariadb://[user[:password]@]host[:port]/database[/log][?socket=PATH]`.
   The schema has `eggembt_logs` and `eggembt_runs`, the full run JSON sits
   beside queryable columns, passwords are redacted, and files still work
   without libmariadb. A guarded test starts a private server.

4. **The Oxford comma.** The living documents and the publication were
   swept for lists of three or more items; pairs were left alone, and Egge's
   blockquotes were not edited.

5. **The stochastic claim.** The publication now defines the walk, the
   transition kernel, the pheromone field process, and the joint Markov
   chain, instead of asserting a vague "stochastic process on the graph".

## IMPORTANT: what I would not defer

**IMPORTANT --- test the database with real authentication and TLS.** The
private test server runs with `--skip-grant-tables`, so it exercises the
schema, the queries, the redaction, and the error paths, but it does not
verify a real account, a password handshake, or an encrypted connection.
Before the database backend is called "real-world", run the same suite
against a server with a normal account and, ideally, TLS. The URL parser
already accepts the password; the remaining question is whether the client
settings and the server's authentication plugin agree.

**IMPORTANT --- put the publication build in the suite.** The PDF now has 34
pages and `v0.1.2`, but nothing checks that it matches `src/Version.h` or
that it still compiles. The earlier "TeX Live is not installed" sentence
survived a whole release; a small script or a CTest entry that runs
`pdflatex`, `bibtex`, and two more passes would catch the next drift. It can
skip when `pdflatex` is absent, exactly as the MariaDB and gdb tests do.

**IMPORTANT --- give the database schema a version.** The log format version
is stored, but the table layout is not. A future column, index, or constraint
change would need a migration and an explicit compatibility rule. Either add
a `schema_version` row or column, or state in `userdoc.md` that the tables are
recreated rather than migrated. The current code is safe for a fresh log; it
is not yet a promise to an existing database.

**IMPORTANT --- report unresolvable breakpoints.** `gdb-agent --observe
LABEL=SYMBOL` currently fails at start-up when gdb cannot place the
breakpoint, which is honest. An optimised build can also resolve a symbol to
several locations or to none. A warning that names the label, the symbol,
and gdb's answer would save a debugging session, and a small test could pin
the message.

## Caveats that are now part of the design

### Timing precision is not timing accuracy

`steady_clock` makes durations monotonic and fractional, so a run measured
twice cannot go backwards and a sub-millisecond run keeps three decimals.
It does not make the measured interval a property of the SUT alone: process
start-up, the pty, the debugger, and the operating system's scheduler are
inside the number. The millisecond display is the right resolution for
comparing seeds and runs; it is not a real-time guarantee.

### The debugger is an agent, not a second engine

`gdb-agent` translates breakpoints and signals into the same protocol events
as any other agent. The tracker does not know that gdb is underneath, and
the campaign logic is unchanged. That is the strength of the design and its
limit: the agent can only observe what gdb can stop on, and a fully inlined
function, a stripped binary, or a signal gdb chooses not to stop for may
produce no event at all. Function-entry breakpoints are the most portable
choice, and the agent says so.

### The database is a backend, not a service

Each command opens its own connection, creates the schema if needed, reads
or writes its rows, and closes. There is no daemon, no pool, and no
background writer, which keeps the tool's "no hidden state" promise. The
price is that a campaign is not a transaction: each run row is committed as
it ends, so a crash of the tester loses at most the run in progress, exactly
as the file backend does. A future bulk-import mode would need a transaction
and a duplicate policy; the current writer does not pretend to have one.

### The Oxford comma rewards a careful reader, not a regex

A regular expression can find `, X and Y`, but it cannot tell a series of
three from a pair or from a clause. The pass therefore combined a generated
candidate list with a manual read of every hit. The rule now holds in the
living documents; the next writer still has to apply it, because no test
can decide whether "the tester and the SUT take turns" wants a comma.

## Open questions for Egge

- Should `gdb-agent` be installed by default on POSIX, as it is now, or stay
  a build-tree example like the other agents? Installing it makes the
  debugger path available after `cmake --install`, but it is also the only
  installed program that needs an external tool at run time.
- Should the database backend grow a small maintenance command, such as
  listing the named logs or deleting one? SQL can do both, but a
  `report --list-logs` would keep the user out of the client.
- Should `--observe` allow several breakpoints for one label, for example a
  function and a source line that the optimiser kept apart? The protocol
  would not change; only the agent's map would.
- Is the 56-scenario CLI suite still the right size for every commit? It now
  takes about 39 seconds, mostly the long-running campaign and the debugger
  scenario. A `slow` label could keep the local loop shorter without losing
  the coverage.

## What was not verified

- **A real MariaDB account, password authentication, and TLS.** The private
  server used `--skip-grant-tables`, so authentication was not exercised.
- **A remote database.** Every database test used a Unix socket in a
  temporary directory, not a host and port over the network.
- **Another gdb version or platform.** The agent was exercised with gdb 15.1
  on Linux; macOS, the BSDs, and older gdb releases were not tried.
- **A fully inlined or stripped SUT.** The demo keeps function symbols so
  that the breakpoints resolve; the failure mode of a missing location is
  handled, but not measured.
- **The PDF's typography by a human.** The compile is real, the log has no
  overfull box, and the version matches, but a proofread of the new Markov
  paragraph is still worthwhile.
- **The Oxford-comma pass by a second reader.** The candidate list and the
  manual read are recorded, but a human may still prefer a different comma
  in a long sentence.

## Bottom line

The five items are implemented, tested, documented, and published. The
mechanical state is good: 21 CTest entries, 332 unit tests, 56 CLI
scenarios, 10 database checks, and a 34-page PDF. The residual risks are
environmental and editorial: real database authentication, other debugger
platforms, and a style rule that no test can enforce. None of them blocks
this release.

`TODO.md~` was not touched.

# Suggestions after v0.1.3 (3 December 2026)

The four open questions are answered and item 2 is implemented. The next
round's suggestions are about making the new surfaces safe and visible, not
about adding more mechanics.

## IMPORTANT: show the event notes in `report`

The breakpoint commands' output is in the run log, but `report --runs` and
`report --trace N` still print only the chain of labels. A user who wants the
evidence has to open the JSON by hand. Add a `report --notes` view, or make
`--trace N` print each event's note under the chain, indented and with a
clear `note:` prefix. The log already carries the data, so this is a display
change only; it would make the gdb feature usable without a JSON reader.

## IMPORTANT: bound the note and say so

A gdb command such as `bt full` or `info locals` can produce megabytes in one
event. The file backend writes it into one JSON line, and the database keeps
it in `run_json`; both are correct, but neither warns. Decide whether a note
has a size limit, truncate with an explicit marker, and document the limit.
A campaign with a command at a hot breakpoint can otherwise grow the log much
faster than the runs themselves.

## IMPORTANT: a dry run for `logs --delete`

Deletion is irreversible and currently prints only after the rows are gone.
A `--dry-run` that shows the log, its run count, and the database would let a
careful user check the URL before the destructive call. A `--yes` guard is
optional; the explicit log name is already a good safety property, and a dry
run complements it without adding a prompt for scripts.

## Consider deduplicating identical locations

`--observe LABEL=SYMBOL` repeated with the same symbol now creates two
breakpoints for one label. gdb reported one stop in the tested case, but the
intent is unclear. Deduplicate exact `(label, location)` pairs with a warning,
and consider warning when two distinct candidates resolve to the same address,
because only one of them will normally report.

## Schema migration is now more urgent

The earlier suggestion stands and matters more with `logs --delete`: the table
layout still has no version marker. A future column or constraint change
needs either a migration story or an explicit statement that the tables are
recreated. The maintenance command makes users treat the database as durable,
so the schema should be explicit about what a future release will do.

## The publication's Appendix I typesetting

The rebuilt 35-page PDF succeeds, but a few verbatim lines in Egge's Appendix
I are overfull. The text was not changed. If the appendix is meant to be a
literal transcript, `fancyvrb` with `breaklines` would wrap the lines without
altering a character; if the proof is meant to be copied from the PDF, a
wider verbatim measure is the alternative. This is cosmetic, not a build
failure.

## Smaller notes

- The `logs` listing prints the graph fingerprint in full; a short prefix
  would be easier to scan, with `--json` keeping the full value.
- `logs` uses the log count in `(N log(s))`; the singular could read
  `(1 log)` without extra machinery.
- The gdb agent's help says commands run at "every breakpoint hit"; it might
  also say that a command which resumes the inferior (`continue`, `run`) is
  not supported, because the driver owns the resume.
- A test could pin the exact warning text for an unresolved candidate, not
  only its presence, so the message cannot drift silently.

## Bottom line

v0.1.3 is mechanically complete: 21 CTest entries, 332 unit tests, 57 CLI
scenarios, 12 database checks, and a 35-page publication. The remaining risks
are output volume from gdb commands, the irreversibility of deletion, and the
fact that the evidence in a note is not yet visible in the report.

# Suggestions after v0.1.4 (4 December 2026)

The release split the commands, renamed the run-time outcome, added transition
statistics, enriched the debugger's deaths, capped the help width, and rewrote
the publication's strategy and semantics chapters. The next round is about
making the new evidence usable and the new distinctions enforceable.

## IMPORTANT: show transition statistics for file logs too

`logs --transitions` reads only the MariaDB backend. The run log already keeps
`timings`, so `report MODEL --log RUNS.jsonl --transitions` could print the
same table without a database, and `--json` could write it for scripts. This
would make the feature available to users who never configure MariaDB, and it
would let a test compare the file and database paths on the same runs.

## IMPORTANT: a test for the 79-column promise

The width check is currently a manual `awk` probe. Add a `cli_test.sh` scenario
that loops over `help` and every `help COMMAND`, fails on a line longer than 79
columns, and names the offending command. The wrapper is easy to break with a
new long option, and the test is cheap. It would turn a review habit into a
regression guard.

## IMPORTANT: separate firing time from transport time

The current interval runs from the event that last moved the SUT to the event
that identified the step. It includes transport, scheduling, and timer grain,
so it is an upper bound, not a firing time. A better measurement is available
without changing the protocol much: the agent already stamps events with `t`,
and the tracker knows when it sent the input. Record the send time and the
agent's capture time, then report both the end-to-end interval and the
input-to-output interval. Label the columns honestly; keep the current
interval as the upper bound.

## Consider percentile and windowed transition reports

Mean, minimum, and maximum hide a bimodal latency. Add a histogram or the
50th, 90th, and 99th percentiles per transition, and let `logs --transitions`
take `--since` and `--until` (or a log filter) for a weekly report. The raw
rows are already in `eggembt_transitions`; the work is the query and the
display, not a schema change.

## Calibrate quiescence from the measured intervals

The transition statistics can warn when `--quiescence` is shorter than the
observed upper tail of a transition's interval. A campaign could print a note
when a measured step exceeds the timer, or when a run's quiescence outcome
follows a transition whose maximum is close to the timer. This would turn the
new numbers into a practical defence against false quiescence.

## Surface the death kind as a field, not only a label

The gdb agent now puts `SIGSEGV (Segmentation fault)` in the death label and
the full record in the note. A report that wants to group crashes by kind
(segfault, abort, bus error, illegal instruction, floating-point exception,
normal exit) has to parse the label. Add a structured `crash_kind` or
`signal` field to the event or the run report, keep the human label, and let
the JSON consumer group without string matching.

## A small conformance prototype

The publication now says exactly what a conformance mode would need. A useful
next step is a narrow prototype, not a full ioco implementation: for a finite
graph, enumerate suspension traces up to a bound, build the canonical tester
for one test purpose, and report pass, fail, or inconclusive per test case.
Keep the current campaign as the sampling instrument. The prototype would test
the claim that the belief tracker already contains most of the closure, and it
would expose the input-enabledness and refusal questions in code rather than
only in prose.

## Unit-test the timing round trip

`tests/mariadb_test.sh` covers the database path, but there is no unit test
that a `PersistedTransitionTiming` with `measured: false` survives the JSON
round trip, or that a log without `timings` still loads. Add a small case to
`tst_runlogio.cpp`; it is the kind of schema detail that drifts silently.

## Smaller notes

- The `logs --transitions` console table prints raw milliseconds; reuse the
  `formatMillis` helper so the units match the campaign report.
- The help wrapper merges continuation lines by indentation and length
  heuristics. A comment in `Commands.cpp` should state the rule, so a future
  help edit knows what the wrapper will do.
- The `run` usage error names `campaign`; the `campaign --help` text could
  mention `run` once, so a reader who starts from the wrong command finds the
  other one.
- The publication's new ioco chapter cites Tretmans's 1996 and 2008 works;
  a short paragraph on timed ioco and on the ISO conformance-testing framework
  would help a reader who wants the standards context.

## Bottom line

v0.1.4 is mechanically complete: 21 CTest entries, 332 unit tests, 57 CLI
scenarios, 13 database checks, and a 45-page publication. The remaining risks
are the manual width check, the transport-inclusive timing interval, and the
gap between the publication's conformance vocabulary and the code's sampling
behaviour. None of them blocks this release.

## Follow-up: the width guard now covers terminal reports

The v0.1.4 help wrapper was only half of item 9: `run`, `campaign`, `report`,
`check`, `diff`, and `compare` still printed lines wider than 79 columns to a
terminal. `src/cli/TerminalWidth.h` now folds every human line when stdout or
stderr is a TTY, while `export`/`import` documents and the stdio protocol stay
untouched. The remaining gap is the automated regression test suggested above:
a `cli_test.sh` scenario can run the commands through `script -qec` when
`script` is available and skip otherwise. The manual pseudo-terminal scan is
clean, but it is still a review habit rather than a guard.

## Follow-up: v0.1.5 closes the important queue

The four important suggestions from the v0.1.4 review are implemented:
`report --transitions` for file logs, the 79-column regression test, the split
between firing time and transport time, and the structured crash kind. The
timing round-trip test is in `tst_runlogio.cpp`. What follows is the next
round, not a reopening of those items.

## IMPORTANT: aggregate crash kinds in the campaign report

The run report and the JSON now carry `crash_kind`, but the campaign summary
still lists runs one by one. Add a small table grouped by kind (attempts,
crashes, first run, last run) to the console and a `crashes` object to
`--json`, so a fixed build can be compared with an unfixed one without a
script over the run array. The database already has the column; the campaign
path should use it.

## IMPORTANT: compare the split intervals across agents and builds

The input-to-output interval is the only view that excludes tester transport,
so it is the right number for comparing two agent implementations or two SUT
builds. The run log does not record which agent produced it, so the comparison
has to be done by hand. Add the agent command line (redacted like a MariaDB
password) to the log header, then let `compare` show the split means side by
side. Keep the upper bound as the default view for continuity.

## Calibrate quiescence from the measured intervals

A SUT whose output takes longer than the campaign's quiescence is read as
silent, and the run can end in a false quiescence. The end-to-end interval now
measures exactly that path. `report` can warn when a measured interval exceeds
the quiescence recorded for the campaign, and the campaign can suggest a
larger value from a pilot run. Store the quiescence in the log header so the
check does not depend on the command line being remembered.

## Consider a schema version for MariaDB

The migration uses `ALTER TABLE ... ADD COLUMN IF NOT EXISTS`, which is
MariaDB syntax and not portable to MySQL. The tool is MariaDB-only, so this is
not a bug, but the schema has no version marker. Add `schema_version` to
`eggembt_logs`, write it on creation, and let a reader refuse a future version
with a clear message instead of discovering a missing column later. This also
gives the fallback path a date.

## Smaller notes

- The crash-kind vocabulary lives in the gdb agent, the protocol document, and
  the user document. Put the canonical strings in one header constant and add
  a unit test that every value survives the protocol and the log.
- `durationMs` now names one of three intervals. Keep the JSON key for old
  readers, but document it as the event-to-event upper bound everywhere,
  including the C++ field comment.
- `tty-width` checks `check` and `run`. Add `report`, `campaign`, `diff`,
  `compare`, `credits`, and `explore` once a cheap fixture exists for each;
  the fold is shared, but the table shapes are not.
- The help-width test extracts commands with `sed` from the bare listing. A
  command whose summary wraps before its name would be missed. A hidden
  `--list-commands` would make the guard independent of the formatting.
- The gdb agent maps `SIGTERM` and `SIGKILL` to `signal`. Say in the run report
  that an external kill is not necessarily a SUT fault, so a crash count is
  not read as a defect count.
- The long-running conclusion rests on one seed per configuration. Run three
  seeds per configuration before treating the ranking as stable, and record
  the per-seed spread beside the means.

## Bottom line

v0.1.5 is mechanically complete: 21 CTest entries, 334 unit tests, 59 CLI
scenarios, 14 database checks, and a 46-page publication. The remaining risks
are the single-seed tuning conclusion, the ease of misreading the three timing
flags, the MariaDB-only migration syntax, and the duplicated crash-kind
vocabulary. None of them blocks this release.

## Follow-up: v0.1.6 answers the seed question

The v0.1.5 suggestion to run three seeds per configuration has been done for
the long-running model. The result is stronger than expected: the ant
configurations are stable across seeds at equal run counts (plain 0.5%,
T-suffix 0.1%, evaporation 2.8% spread), while the no-ant control spans 42%
because its first run takes a different branch. The default-seed no-ant
result was an outlier, not a baseline. Future campaign reports should print
the seed count and the equal-run curve beside the final coverage, not only the
fixed-time total.

## Make the campaign log a first-class artifact

The scaled experiment needed per-run records from several campaigns. The
`--log` file already has them, but a campaign that appends to an existing log
leaves two attempts in one file with no attempt marker; the first attempt and
the restart can only be separated by the run-number reset. Add a campaign id
or a session-start record to the log header, and let `report` select one
attempt. This would also make the combined log a supported input instead of
a concatenation.

## Report coverage at equal run counts

Fixed-wall-time rankings confound guidance with throughput. Add a `--json`
summary that includes the cumulative states and edges at a few run counts
(for example, 50, 100, and the final run), or let `report` compute the curve
from the run log. The long-running comparison needed a separate script to
produce the equal-run table; the tool should not hide the distinction between
"more coverage per run" and "more runs per minute."

## Treat `--poll` as a throughput parameter

`--poll 1` completed 13% more runs in the same budget with an identical
per-run path. The default 20ms is a compromise between latency and CPU use.
Document the trade-off in `help campaign`, and consider a campaign summary
line that reports the mean event wait so a user can see when polling is the
bottleneck. Do not change the default without measuring the agent's CPU cost.

## Keep the no-ant control multi-seed in the documentation

The v0.1.5 README and journal both read the default-seed no-ant campaign as a
general result. The v0.1.6 section corrects it, but the older text remains.
A short pointer at the old claim is enough; do not rewrite history. For the
next model, run the no-ant control with at least three seeds before drawing a
conclusion about the colony.

## Smaller notes

- The 480-second campaign is still budget-limited: the last ten runs found
  about 20 new markings per run. A saturation experiment needs a longer
  budget or a smaller model, not a larger `--max-runs`.
- The solo 480-second campaign completed 185 runs against the paired 136.
  Report whether a campaign ran alone or shared the machine; the event rate
  is not portable.
- The first run's branch explains much of the no-ant spread. A `--trace`
  view of the first run would make that visible without a separate analysis.
- The publication's Appendix II transcript still contains repository paths
  by design. Keep the body free of them; the appendix is a historical
  record.

## Follow-up: v0.1.7 answers the log question

`TODO.md` item 3 asked what kinds of logs exist and what can be extracted
from them. The manual now has Section 10.7, and the campaign log has a
reader (`eggembt campaign-log`). The run log remains the only replayable log;
the campaign log now has both a human view and `--json`.

## Give the campaign log an attempt marker

The v0.1.6 suggestion to mark campaign attempts is still open. A long-lived
`--log-file` now gets a readable list of campaigns, but every entry still
looks alike, so a restarted attempt is only visible by its run number
resetting. Add a campaign id to the header and to each entry, and let
`campaign-log --campaign N --runs` select one. A `--last N` filter would help
the same files.

## Relate the contrib benchmark to the publication table

The publication's fork table measures the 1,008-state benchmark in
`tests/tst_pheromone.cpp`; `contrib/t-suffix-fork.json` is the 208-place,
410-edge runnable version. The two now show the same qualitative result but
different absolute numbers. A sentence in the publication or the README that
names the relation would stop a reader from comparing 585 edges with 410.

## Run the contrib benchmark at more seeds

It is deterministic at seeds 1--3: 201 of 410 edges without the pair layer
and 410/410 with it. Run at least ten seeds before the example is quoted as a
general T-suffix result. The three configurations in `tst_pheromone` (no
ants, edge channel only, pair layer) remain the stronger evidence; the
contribution demonstrates the last two through a real agent.

## Smaller notes

- The README now ends with a documentation map. Keep the journal as the only
  change history; a new "Changes" section would recreate the bloat.
- `campaign-log` treats a malformed last line as a warning. Say in `help`
  that the warning is expected after a kill and is not data loss.
- The campaign log carries `--log-note`, but the run log does not. A reader
  who wants one evidence file should be told to keep both, as Section 10.7
  now says.
- The remaining uses of "plain" are ordinary adjectives (a plain target,
  plain text, `\bibliographystyle{plain}`); do not rename them in a future
  cleanup.

## Follow-up: v0.1.8 makes the attempts visible

`TODO.md` item 1 asked for an attempt marker when a campaign appends to an
existing run log, a way for `report` to select one attempt, and support for a
combined log. The run log now writes a `session` record at every open and an
`attempt` on every run; the numbers are file-local and count in reading
order. An old log has no marker and reads as attempt 1, and a second header
(a concatenated file) starts a new attempt. `report` replays every attempt by
default and `--attempt N` replays one; the console and the JSON both list the
attempts. The MariaDB backend stores the same sessions in
`eggembt_sessions` and the number in `eggembt_runs.attempt`, and an old
database keeps working as one attempt.

The campaign log now carries a `campaign` id on the header and every entry,
so the other half of the suggestion is closed too. `campaign-log --campaign N`
selects one attempt and `--last N` the last few; old entries get an id in
memory in file order, and the writer drops a killed final fragment before its
next append.

The limits that remain are deliberate:

- Attempt numbers are file-local. Two files both start at 1; copying their
  lines into one file is supported when the recorded numbers are kept
  distinct, but the log does not name the source file. The session's command
  line often does. A path in the session record would make it exact.
- A concatenated log whose second header names a different model is accepted
  with a warning. `report` then tries to replay runs that may not fit and
  reports the failures one by one. Refusing the mixed file would be stricter
  and would lose the runs that do fit; the warning is the compromise.
- A log written before v0.1.8 has no session time, tool, or command. The
  reader leaves those fields empty rather than inventing a backfill.
- The database's attempt is a column on the run row, not a separate foreign
  key. `logs --transitions` still sums a whole log; a per-attempt sum is a
  `WHERE attempt=N` in SQL, and `report --attempt` is the command-line route.

## The contrib benchmark now has ten seeds

The publication and the README now name the relation: the 1,008-state,
2,010-edge model in `tests/tst_pheromone.cpp` is the paper benchmark, and
`contrib/t-suffix-fork.json` is its runnable 208-place, 410-edge reduction.
The absolute edge totals are not comparable.

At seeds 1–10 the runnable version separates the configurations in nine
seeds: `--tsuffix 4` covers 410 edges in eight seeds, 389 in one, and 201 in
the remaining one; the edge-only campaign covers 200–201 in nine seeds and
collapses to 6 in one. The exception, seed 6, is a seed where both stay at
201. The `tst_pheromone` table remains the stronger evidence because it also
has the no-ant control; the contribution demonstrates the edge-only and pair
configurations through a real agent, which is a different claim.

## Smaller notes

- The `report` attempt table appears only when the log has more than one
  attempt. A script that always wants the list reads `attempts` in the JSON.
- `campaign-log --campaign N` follows the ids in the file, oldest first. In a
  hand-renumbered file that is the recorded id, not a count of session
  records; the help says "the id, oldest first".
- The run log still does not carry `--log-note`; the campaign log does. A
  single evidence file for a manager is therefore still the campaign log plus
  the run log, as Section 10.7 says.
- The warning text for a truncated campaign-log line is the same shape as the
  run log's. Keep the two in step if one is ever reworded.
- The new unit tests cover the file log's concatenation and old markers. A
  database fixture written by an older binary is not checked in; the test
  drops the session table and the attempt column instead, which exercises the
  reader's fallback but not a real historical dump.

## Follow-up: v0.2.0 closes the safety three

The three suggestions selected from this file's earlier rounds are
implemented: the MariaDB schema version, the quiescence calibration, and the
`logs --delete` dry run.

`eggembt_logs.schema_version` is 1. The writer stamps it on creation and adds
it to an old table; a database with a larger number is refused with the
version it found and the supported maximum, while a table without the column
is the pre-versioning layout and stays readable. This is a marker, not a
migration engine: a future column change still has to decide what its new
number means. The refusal is tested by setting the column to 2 and checking
exit 2 for `report` and `run` and exit 3 for `logs`; `--delete` stays
available.

The session line and `eggembt_sessions.quiescence_ms` record the timer.
`report` warns when an attempt's longest measured interval exceeds it, and
`quiescence_checks` carries the same data in JSON. The check prefers
end-to-end and falls back to the older event-to-event upper bound. It is a
warning, not a verdict: a long interval can still be a genuinely slow
transition that the model allows, so the tool does not fail the campaign.

`logs URL --delete --dry-run` prints the target and its run count and stops;
the JSON carries `dry_run`, `log`, and `runs`. Deletion still has no `--yes`
prompt, because the explicit log name is the guard and scripts should not
block.

The limits that remain are deliberate:

- The check is per attempt and reports only the single longest interval. A
  distribution of intervals, or a per-transition comparison with the timer,
  would say more but would make the warning harder to read.
- `report --attempt N` checks only that attempt; the default checks all.
- The schema marker is in `eggembt_logs`, so a database with several logs
  shares one version. Per-log versions would complicate a future migration
  whose tables span logs.
- A dry run cannot prove that the delete will succeed; it stops before the
  foreign-key cascade and the actual statement.

## Follow-up: v0.2.2 closes the comparison three

The three suggestions selected from this file's earlier rounds are
implemented: the crash-kind grouping, the equal-run coverage curve, and
`compare`'s timing split with provenance.

`campaign` and `report` now print a `Crashes by kind` table and write
`crash_kinds`; `unclassified` is the bucket for an agent that did not report
a `crash_kind`. The same report prints `Coverage at equal run counts` and
writes `coverage_curve`: cumulative first visits at 1, 10, 25, 50, 100, 250,
500, and 1000 runs, plus the final run. `compare` prints the tool and command
line of each log, a `Timing split` table for the upper, in-out, and
end-to-end intervals, and writes `attempts` and `timing` to JSON. A database
password in a recorded command line is redacted as `***` on write, read, and
display.

The T-suffix scenario exposed a pre-existing protocol race rather than a new
bug: a stimulus acknowledgement and the death that followed it could reach
the tracker separately, so the tracker sent one more input into a dying SUT.
Events can now travel as an atomic batch (`"more": true`), the local queue
has `pushBatch()`, and a fault names its run so a late refusal cannot abort
the next run. The scenario is deterministic in a hundred Release runs.

The limits that remain are deliberate:

- `crash_kinds` aggregates one campaign. Cross-campaign crash-kind overlap
  would need a product of two run logs, which `compare` does not build.
- The coverage curve uses fixed checkpoints. A campaign longer than 1000 runs
  gets the final point but no new checkpoints between 1000 and the end; a
  logarithmic or user-supplied list would extend it.
- `compare`'s timing split is an aggregate over transitions. A per-transition
  table would show which step changed, at the cost of a much larger report.
- Redaction recognises the `mariadb://` scheme and a colon before the `@`.
  It does not percent-decode userinfo or redact other schemes; adding them
  means sharing the URL parser's grammar rather than growing the scanner.
- The event batch is optional. An agent that sends a stimulus and a death as
  separate ordinary messages can still race the tracker; `AgentServer` and
  the fork agent use the batch, and the protocol document tells wrapper
  authors why they should too.

The journal's §60 has the implementation and test details.

## Follow-up: v0.2.3 closes three suggestions

The `v0.2.3` round selected three items from the suggestion backlog and closed
them:

- **Machine-readable reuse counts.** `run --json` now emits
  `"reuse": {"log", "replayed", "skipped", "total"}` when `--reuse-log`
  ran. The object is intentionally conditional, like the reuse itself.
- **`--poll` as a throughput parameter.** `help campaign`, the option table,
  and the manual's budget section now state the trade-off and the v0.1.6
  measurement; the default stays 20 ms.
- **The unchanged-version warning test.** The `diff-and-reuse` CLI scenario
  runs a specification against itself and asserts the warning. No code
  changed; the warning already existed.

The round also answered the two evaporation questions in `TODO.md`. A
200-step corridor separates the schedules (per-suggestion 5 crashes/1 long
run/500 edges; boundary 2/2/605), and a four-times slower per-suggestion
repel rate reproduces the boundary result. The 400-event claim is now stated
with all three counts. The long-running experiment with
`--unexplored-attraction` 0, 1, 4, 16, 64, 256, and 1000 showed that zero is
clearly worse, 1-16 are within the seed spread, and 64, 256, and 1000 are
identical run for run because the back-propagation halo is capped.

Two follow-ups come out of that work:

1. **Expose the evaporation rates.** The engine's `AntConfig` has separate
   attract and repel rates, and the long-run answer depends on the repel
   rate, but the CLI exposes only the timing (`--evaporate-between-runs`),
   not the rates. Add `--evaporation-attract R` and `--evaporation-repel R`
   (or one `--evaporation R` for both), validate them, print them in the
   `Guidance` block and the JSON, and document the plateau: lowering the
   rate helps only when the decision is far from the deposit, and it keeps
   stale lessons longer. The deep-corridor test already measures the effect;
   the option is the missing user surface.
2. **Record the frontier deposit in the model's strategy.** `"strategy"`
   already carries `goals` and `errors`. A model that depends on a particular
   frontier pressure could declare `"frontier_deposit": 4.0`, with the CLI
   overriding it, so the setting travels with the specification instead of
   the shell history. This is a small loader change; do it only if a second
   model needs a non-default value, since the long-running result says 1.0
   is already enough there.

The rest of the backlog is unchanged. In particular, the campaign-log view
for `report` and the semantic-review caution in `diff` are still open.

## Follow-up: v0.2.4 closes three suggestions

The `v0.2.4` round selected three items from the backlog and closed them:

- **Expose the evaporation rates.** `--evaporation-attract R` and
  `--evaporation-repel R` are validated (0..1), printed in the `Guidance`
  block, and emitted as `evaporation_attract` and `evaporation_repel` in the
  campaign JSON. The defaults stay at 0.10 and 0.02.
- **Measure the prelude/interlude effect on the fork benchmark.** Marking the
  five-step corridor as a prelude gives three crashes, one long run, and 201
  covered edges on four runs of 200 events, against two crashes, two long
  runs, and 394 edges with the corridor normal; seeds 1--3 agree. The pair
  layer needs the corridor steps as its trace prefix, so the marker is not
  free.
- **Add `diff --require-identical`.** The default exit code stays 0 because a
  difference is a result; the switch makes a difference exit 1 for CI, while
  a load or write error stays 2.

The round also changed JSON number formatting to the shortest round-trip
form (`std::to_chars`), so a configured rate prints as `0.05` rather than
`0.050000000000000003`, and added the "Tweaking the parameters" chapter to
the manual and the publication.

The remaining suggestions stand. The strongest next candidates are the
campaign-log view for `report`, a stated policy for `--log-note` in the
machine output, and the semantic-review caution in `diff`.

## Follow-up: v0.2.5 closes three suggestions and two TODO items

The `v0.2.5` round selected three suggestions from the backlog, all feeding
the "Tweaking the parameters" chapter, and closed `TODO.md` items 4 and 8.

- **The model's frontier deposit.** `"strategy.frontier_deposit": N`
  (0..1000) is the default for `--unexplored-attraction`; the command line
  still wins when both are present. The campaign JSON names the model's
  declaration in `strategy.frontier_deposit` and the effective value in
  `unexplored_attraction`. The long-running result still says 1.0 is enough
  there, so no shipped model changed its value.
- **Percentile transition reports.** `report --transitions` and the JSON
  now carry nearest-rank `p50_ms`, `p90_ms`, and `p99_ms` beside the mean,
  and the console prints a "Distribution" table. The percentile needs the
  raw per-visit timings, so the MariaDB path now reads `run_json` and calls
  `transitionStatsFromRuns`; the aggregate `eggembt_transitions` rows keep
  only one value per run and cannot answer the question. The `--since` /
  `--until` half of the original suggestion remains open.
- **The semantic-review caution in `diff`.** When the graph is unchanged
  but a label, kind, or annotation moved, the comparison prints the caution
  and the JSON sets `"semantic_review_required": true`. The crash/fixed
  swap keeps its stronger warning and refusal.

`TODO.md` item 8 asked for per-transition long quiescence waits at the JSON
level and on the command line. A transition may now declare
`"quiescence_ms": MS` (1..3600000), and the repeatable
`--transition-quiescence TRANSITION=MS` overrides it. The Session holds a
`Quiescent` report while a transition with a longer local wait is enabled in
some believed marking; the report is fed when the wait has elapsed and is
cancelled by any real event. The wait is local to the tester: the agent
protocol and `start_run` are unchanged, so a third-party agent needs no new
field. The campaign report lists the waits and the JSON carries
`transition_quiescence`.

`TODO.md` item 4 asked for a CLI parameter to erase pheromone on chosen
transitions after an older log's pheromones are merged. The repeatable
`--erase-pheromone TRANSITION` runs after every `--log` restore and every
`--reuse-log` replay: it zeroes the transition's attract and repel edge
channels and drops the `(marking, T-suffix)` pairs whose most recent step is
that transition. Coverage and the rest of the teaching stay; the console
reports the counts and the campaign log records the note. Without a merge
source the option warns that there is nothing to erase. The intended use is
the fixed bug and the trace that led to it, not a whole channel; the merge
flags remain the coarse tool.

The remaining suggestions stand. The campaign-log view for `report` and a
stated policy for `--log-note` in the machine output are still the strongest
next candidates.

## Follow-up: v0.2.6 closes three suggestions and three TODO items

The `v0.2.6` round selected three suggestions and closed `TODO.md` items 9,
10, and 11.

- **Event notes in `report --trace`.** The trace view prints each non-empty
  note under its event, prefixed `note` and indented, so the gdb command
  output is readable without opening the run log. The console view keeps the
  first 1000 characters and appends `[truncated]`; the log keeps the full
  text. The stored-note size limit from the companion suggestion is still
  open, because the file and database still accept an arbitrarily large
  note.
- **`--log-note` in the machine report.** The campaign JSON now has a
  `notes` array that carries the `--log-note` texts in order, together with
  the campaign's own reuse and erasure notes. The campaign log keeps its own
  copy, so a phase or a build identifier reaches both readers.
- **Windowed transition reports.** `report --transitions` and `logs
  --transitions` take `--since` and `--until`. A run has no timestamp, so the
  window selects whole attempts by the UTC start on the session line; a date
  bound names a whole day, and an undated log is excluded and counted. The
  console prints a `Transition window` line and the JSON adds
  `transition_window`. This closes the `--since`/`--until` half of the
  percentile suggestion.

`TODO.md` item 9 asked whether `--poll` really polls. It does not: the loop
waits on a condition variable, an arriving event wakes it at once, and the
option is only the longest idle stretch before the loop rechecks its own
timers. The help, option table, manual, and publication now say so; the old
"react sooner" and "busy-waits" wording is gone.

`TODO.md` item 10 asked what the prelude passage explains. The old result
(three crashes, one long run, 201 edges) was the symptom of a missing
per-run reset of the trace cascade: the previous run's tail survived into
the next run's pair key, so the catastrophe lesson could never be looked up.
With `run_.reset()` at the start of every run, the normal and prelude
corridors are equal on seeds 1--3: two crashes, two long runs, 394 covered
edges, and 412 stimuli. The deciding step (`mine` or `safe2`) stays in the
T-suffix, which is why prelude plus T-suffix 4 works; the marker removes the
setup from the teaching, not the decision from the context. The v0.2.4
measurement in this file is superseded by that finding. The publication and
manual now recommend T-suffix 4 with a prelude only for genuine setup.

`TODO.md` item 11 asked for a readers-writers test in `contrib`. The model
has 8 places, 6 transitions, 50 states, and 148 edges; its
`writer-and-reader-overlap` error is reachable only through the agent's
buggy grant rule, while the fixed mode checks `readerActive_ == 0`. Both
modes are built and exercised by the CLI test.

The remaining suggestions stand. The campaign-log view for `report`, the
stored-note size policy, and the MariaDB schema migration story are the
strongest next candidates.

## Follow-up: v0.2.7 closes three suggestions and answers the review items

The `v0.2.7` round selected the three suggestions behind `TODO.md` items 6,
7, and 8, then answered the review items 9, 10, and 11 and the publication
order 12.

- **Campaign-log view in `report`.** `report MODEL --campaign-log FILE`
  prints the diary's header, campaigns, and runs, either below a run-log
  report or alone. The view reuses the `campaign-log` printer, so the two
  commands cannot drift; `--json` adds a `campaign_log` object to the report,
  and the step reconstruction still reads only the run log.
- **Stored-note limit.** A stored event note keeps at most 64 KiB of text,
  backs off to a UTF-8 boundary, and ends with a marker that names the
  original size and the limit. The run entry carries
  `"notes_truncated": true`; MariaDB stores the same JSON and adds
  `eggembt_runs.note_truncated`. The console trace view keeps its shorter
  1000-character summary.
- **Schema migration ladder.** The database schema is version 2. A reader
  accepts version 0 or 1 and refuses a newer one; a writer migrates an older
  database in place with additive statements, then stamps every named log
  with the version it has written. No step drops data. The MariaDB test
  covers a version-1 upgrade and a version-3 refusal.

### The review items

**Are the markings and edges stored?** The run log stores the steps, events,
and timings; `report` rebuilds the markings, edges, and coverage by replay,
and `--coverage-elements` is the export. The campaign log keeps aggregate
counts. MariaDB keeps the same run JSON plus the per-transition aggregates,
not a separate graph. A changed specification therefore does not inherit the
old graph: `diff` names the structural changes, and
`--previous OLD --reuse-log LOG` replays the old runs that still fit and
reuses their pheromone only.

**Can a T-suffix log baseline a vanilla campaign?** Yes, in both directions.
The pair store is not recorded; the steps are, and the pairs are rebuilt
under the current campaign's `--tsuffix`. A T-suffix log continued without
the layer restores coverage and ignores the pairs; a vanilla log continued
with `--tsuffix N` rebuilds them from the steps. The CLI test now exercises
both directions.

**Is a usage cap a new termination class?** It is the existing family of
boundaries: `--budget` for runtime and `--max-runs`, `--max-events`, and
`--max-states` for runs, events, and markings. The manual now names them as
usage caps and says that a campaign stopped by one is incomplete; the stop
reason already names the cap. No new switch was needed.

### The publication version

Item 12 asks for the current version below the title and no other version
references. The title block carries `v0.2.7`; Appendix II remains a literal
proof and keeps its historical version sentence unchanged.

### Tests and documentation

The unit suite adds the stored-note bound and its UTF-8 boundary. The CLI
test now has 66 scenarios, adding the combined and diary-only `report` views,
their usage errors, and the two T-suffix baseline directions. The MariaDB
test has 19 scenarios, adding the version-1 upgrade, the version-3 refusal,
and the bounded-note row. The full CTest run passed 21 of 21.

The manual gains the campaign-log view, the stored-note policy, the schema
ladder, the usage-cap wording, and the storage and T-suffix answers. The
publication's evidence trail, T-suffix section, and boundary section carry
the same statements; the PDF was rebuilt on 11 December 2026 for version
`v0.2.7` and is 58 pages with no overfull boxes. Appendix II's source is
byte-for-byte identical to the committed version.

### What remains

Egge's review, commit, and push. The tracked changes are staged; the
untracked backup files, `publication/svg-inkscape/`, and `temp/` are not.

## Follow-up: v0.2.8 closes three suggestions and the usage-cap task

The `v0.2.8` round selected the first three suggestions in the list above --
structured diff details, a coverage JSON for the net view, and the match mode
in `check` and `explore` -- and answered `TODO.md` items 11 and 12.

- **Structured diff details.** Every changed element in the diff JSON now
  carries its compared aspects as `from_*`/`to_*` pairs beside `detail`, with
  spaces in the field name turned into underscores. A review tool no longer
  parses the console sentence to learn that an annotation or a match mode
  moved.
- **Net-coverage JSON.** `report --net-coverage FILE` writes the per-place
  visits and per-transition hits that colour the `--net-dot` drawing, with
  the model name and threshold. Other tools can redraw the picture, and the
  suite asserts the numbers without parsing DOT.
- **Match modes in the first view.** `check` and `explore` append a target's
  or error marking's non-exact mode, so `done (incomplete)` and
  `card-swallowed (covers)` are visible at once. Exact markings stay bare.

### The usage-cap termination class

`TODO.md` item 11 asked whether a usage-capped run can be shown as stopped
with an explanation. It now is: the outcome stays honest (`completed`, or
`error_reached` when a finding coincided with the cap) while the console
prints `stopped` and the cap, the `Runs` summary counts the capped runs, and
the run JSON, campaign JSON, run log and campaign log carry
`"termination":"usage-cap"` (the campaign side adds `termination_reason`).
The recognised caps are `run limit reached`, `time budget reached`, and
`state limit reached` for a complete campaign over a truncated graph.

### Tests and documentation

The unit suite adds the event cap, the state-limit cap, the termination
round trip and the campaign-log verdict, and the structured diff fields. The
CLI test now has 67 scenarios, including the stopped console forms, the JSON
termination keys, the new diff fields, the net-coverage arrays, and the match
modes. The full CTest run passed 21 of 21.

The manual and the publication carry the stopped wording, the structured
diff fields, the net-coverage JSON and the first-view modes. The publication
PDF was rebuilt on 11 December 2026 for version `v0.2.8` and is 59 pages with
no overfull boxes; Appendix II is byte-for-byte identical to the committed
version.

### What remains

The next suggestions in the list above -- arc change declarations, the PNML
round trip, the slow-test label, and the TeX command note -- remain open.
Egge's review, commit, and push are the only steps left for this round; the
tracked changes are staged, and the untracked backup files, the lock file,
`publication/svg-inkscape/`, and `temp/` are not.


## Follow-up: v0.2.9 closes three suggestions and five TODO items

The `v0.2.9` round selected the arc-declaration suggestion, the
declaration-check open question, and the TeX build suggestion, and it
answered `TODO.md` items 7, 8, 9, and 10.

- **Arc change declarations.** Arcs accept the same `"added"` and
  `"modified"` metadata as places, transitions, and named markings. The
  loader validates the two keys, the JSON writer keeps them, the PNML
  writer records them as comments, and `diff` reports them on the arc.
- **Declaration validation.** When the new specification uses any
  declaration, `diff` checks every place, transition, arc, and marking
  against the structural result. The console prints an **Annotation
  check**, the JSON sets `annotations_consistent` and
  `annotation_issues`, and `--strict-annotations` makes a contradiction
  exit 1 for CI. The comparison itself still exits 0.
- **Reproducible publication build.** `publication/build.sh` is the
  documented entry point. It builds in the required order, refuses an
  overfull box, and `--check` builds in a temporary directory, reads the
  version from `src/Version.h`, and verifies it in the PDF. CTest runs
  the check and skips it with 77 when TeX Live is absent.

### The TODO items

`TODO.md` item 7 asked whether testing can continue after an error and
whether the trace to the error can still be printed. A run may now pass
through an error marking or transition and continue. The first certain
site is recorded as `{kind, name, step}` in the run record, the run log,
and the run/campaign JSON; `report --trace-to-error` cuts at it, and a
full `--trace N` marks the same moment in the chain. The console names
the site under **First errors**, and a `completed` run can still carry a
found error.

Item 8 asked for the covered percentage of the full RG and of the
partial RG, including the open markings. The coverage block now says
whether its percentages describe a complete graph or the known part,
and a partial graph counts open (not expanded) states, incomplete
states, and bound violations. The same four facts are
`coverage.graph` in JSON: `complete`, `states_open`,
`states_incomplete`, and `bound_violations`. `report` analyzes the model
before replaying, so a finite model is reported as complete.

Item 9 asked what happens to a specification deadlock or terminal cycle
the SUT never visits. Both are specification findings, so both are
reported with their graph state count, definite SUT hits, required
visits, and target phase. A deadlock with zero hits is still `seeking`,
not absent. The JSON key is `specification_findings`, with
`analyzed` and `graph_complete` beside the findings. A replayed report
uses the current default target policies because the run log does not
record the campaign's deadlock/livelock policy; the hit counts are
unaffected.

Item 10 asked where "phase policy veto" and "hard veto" are explained.
The publication now defines a phase policy (`veto`, `penalise`, or
`ignore`, chosen with `--satisfied-target-policy`), the phase veto, and
its synonym the hard veto in the target section. The later suggester
remark points back to that definition instead of introducing the term
again.

### Tests and documentation

The unit suite adds the graph-shape fields and first-error retention in
`tst_coverage`, the first-error JSON round trip in `tst_runlogio`, the
declaration checks in `tst_netdiff` (including reordered places), the
arc marks in `tst_jsonnetloader`, the PNML comment in `tst_pnml`, and
the first-error and graph-summary views in `tst_session`. The CLI test
now has 71 scenarios. The full CTest run passed 22 of 22.

The manual and the publication carry the new options, views, fields,
and caveats. The PDF was rebuilt on 13 December 2026 for version
`v0.2.9`; it is 60 pages with no overfull boxes, and Appendix II is
byte-for-byte identical to the committed version.

### What remains

The PNML mixed-version round-trip test and the slow-test label from the
list above remain open, as do the broader validation questions that
need a policy decision. Egge's review, commit, and push are the only
steps left for this round; the tracked changes are staged, and the
untracked backup files, the lock file, `publication/svg-inkscape/`, and
`temp/` are not.

## Follow-up: v0.3.0 closes the CoPilot ACO task

T0 asked for the CoPilot-marked ACO modifications to be fixed and for
a check whether they beat the primitive/classic colony. The variant
was an unfinished MMAS. It now compiles and is exposed as
`--ant-algorithm primitive|classic|mmas` with `--mmas-tau-min-ratio`
(default 0.05). The optimistic start and the floor apply only to the
attractive edge channel; the repellent channel and the sparse pair
store keep [0, `tauMax`], because a pair floor would prevent pruning.
The pair-repel bug that raised a pair's attract to `tauMax` is fixed.

The check is negative on the measured models. On the fork and deep
corridor benchmarks the two rules produce the same crashes, productive
runs, and coverage. On readers-writers, twenty seeds gave 64.6
covered edges for primitive and 64.9 for MMAS, with a paired standard
deviation of 18 (10 wins, 9 losses, 1 tie); zero and 0.005 floors
stayed within one standard error. Long-running was mixed. The
primitive rule therefore remains the default, and the new option is a
way to test the trail rule rather than an improvement to adopt.

The manual and the publication document both rules and the negative
result. `tst_ants` pins the initialization, bounds, saturation,
erasure, pair isolation, and pair pruning; `cli_test` covers the
console, JSON and rebuild forms. CTest passed 22 of 22. The publication is 59 pages with
no overfull boxes and an unchanged Appendix II.

## Follow-up: v0.3.1 closes T0--T5 and starts the daily campaign

The round closed the six TODO items T0--T5 and started the long-term
campaign (L1): the ACO-variant section and the missing MMAS best-ant answer
(T0), the "Visualization" wording (T1), target attraction and edge-channel
saturation detection (T2), the P-tail (T3), the frontier recipe (T4), and
the readers-writers targets (T5).  The details and the verbatim tasks are in `journal.md` §69.
The measured headline is that the bounded MMAS rule still does not beat the
primitive rule, the P-tail is a modelling choice rather than a measured win,
and the readers-writers model reaches all 50 states with the buggy SUT but
only 37 with the fixed one.

Four gaps are worth naming before the next round.

1. **The non-intentional target hits are invisible.**  The campaign console
   lists the error targets, and a run's `good_target` is filled only when an
   intentional target ends the run.  A non-intentional target such as
   `three-readers-active` can be covered without any target counter moving.
   T5 therefore had to infer the hit from the state's `first_run`, not from
   the target report.  Add a per-target hit count (and first/last run) for
   every board class to the console and the campaign JSON, and keep
   `good_target` as the run-ending target only.
2. **Full MMAS best-ant selection is still absent.**  It is the natural L1
   experiment: deposit only from the walk with the largest new-coverage
   gain, run it beside the primitive and bounded rules on the same seeds,
   and compare markings per wall-clock minute.
3. **The L1 series has one day.**  The next days must use the same command
   and report the marginal yield; a run cap is only a proxy for the daily
   marking budget.
4. **The publication's T5 subsection now says "what the SUT can reach".**
   It should stay that way: the fixed SUT's 37/50 is a property of the SUT,
   not a coverage failure of the colony.

### M1: primitive becomes classic

Rename the canonical value to `classic` in the enum, the console, the JSON,
the help text, the manual, the publication, and the tests.  Keep
`primitive` as a deprecated alias for at least one release: every v0.3.1
run log and campaign log spells it `primitive`, and a reader that refuses
the old spelling cannot replay the record.  The alias should be accepted
silently but printed as `classic`, or with a one-line deprecation note; do
not rewrite old logs in place.  The choice between a hard rename and a
permanent alias is a compatibility decision, not a code detail.

### M2: PACS needs a definition before it needs a benchmark

The comparison paper names PACS as the medium-scale winner but does not
define it among its four algorithms, so the first task is to find the
original PACS description and write down what it would mean for coverage.
A plausible translation is a probabilistic best-ant update: with some
probability deposit only from the best walk, otherwise from the ordinary
set.  That is close to the missing MMAS experiment and should be measured
on the same seeds, not on TSP tours.  Until the definition exists, the
publication's sentence about PACS should remain a pointer, not a claim.

### M3: combining strategies needs a protocol

"Combine different strategies" can mean a portfolio (run A for half the
budget, B for the other half), an alternation (A/B/A/B), or a per-run
choice.  Each changes what "equal effort" means.  Pick two strategies with
different failure modes (for example classic + T-suffix and bounded MMAS +
P-tail), fix the total run and wall-clock budgets, and compare states,
edges, and crashes per minute on the same seeds.  A combination that only
wins on one seed is not a result; the run-length experiment already showed
that seed spread can exceed the effect.

### M4: a marking cap is the L1 control the run cap approximates

A campaign stop that counts new markings is the direct form of the daily
budget: `--max-new-markings N` (or `--max-markings N` if the name is kept
short) stops when the campaign's cumulative first visits reach N, with the
stop reason "marking limit reached" in the console, the campaign log, and
the JSON.  It is not `--max-states`: that option bounds the explored graph,
not the campaign's learning.  Implement it before day 2 if the series is to
be compared across days, and keep `--max-runs` as the secondary guard.

### M5: the long-running scaling table needs MMAS rows and CPU time

Rerun the scaled long-running table with `--ant-algorithm mmas` beside the
default, and report the CPU time of each campaign, not only wall time.  The
campaign's `time` block already carries the elapsed milliseconds; add the
process CPU time (user + system) from `getrusage` or `/usr/bin/time` to the
same record.  The current table's rows are not comparable across machines
without it, and the MMAS question is exactly a scale question: the bounded
rule may matter more at 32,252 states than on the 50-state readers-writers
model.  Report the stop reason and the run count beside every timing, or
the CPU number invites the same equal-wall-clock mistake the earlier
long-running section warns about.

## Follow-up: v0.3.3 closes T1--T5 and day 3 of the daily campaign

The round closed the five TODO items T1--T5 and continued the daily
campaign (L1): the `primitive` -> `classic` rename (T1), the PACS and
GACS rules (T2), the combination comment and the forward view (T3), the
marking cap (T4), and the MMAS/CPU extension of the long-running scale
experiment (T5).  The details and the verbatim tasks are in `journal.md`
§70.

The final sequential 120-second wave on the rebuilt binary left MMAS only
1.8% ahead of classic at the budget and 0.2% ahead at equal runs; PACS was
1.2% ahead but identical to classic through 355 runs (its first different
choice was run 356), GACS was 24.5% below classic, and the forward view
cut the run count by 15%.  The 480-second matrix reached the 800-run limit
in all 21 campaigns and reports CPU time beside every row; MMAS stayed
within 0.3% of classic per configuration.  Day 3 of L1 added 2,718
markings in 240 runs and stopped on the run limit, not the 5,000-marking
cap.

Five gaps are worth naming before the next round.

1. **PACS's population still freezes on ties.**  Its population admitted
   only 20 walks (ten fills and ten replacements) during the whole campaign;
   a later walk never displaced a member because walks tie at the same
   arrival reward.
   With a full population the bonus share is at most 0.1 per edge against
   trails up to 10, which is why PACS changed its first choice only at run
   356.  Add a recency or diversity tie-break, refresh the population per
   iteration, score by fresh coverage, or raise the population weight;
   measure the change on the same seed and budget.
2. **GACS is a hurting bundle, not three measured mechanisms.**  Its
   candidate list, adaptive weight, and smoothing ended 24.5% below classic
   at the budget and 16.3% below at equal 304 runs, while smoothing fired
   1,278 times.  Run ablations with smoothing off, the candidate list off
   (or a larger K), and the adaptive weight off to separate the parts; on
   this pipeline the candidate list is the likely culprit.  Do not ship
   GACS or claim its paper result until the parts are measured.
3. **The forward view costs more than it returns.**  Two-step look-ahead
   was 0.4% ahead of classic at equal 303 runs but 9.6% behind at the
   fixed budget because its breadth-first search raised CPU per run by 19%
   and cut the run count by 15%.  One-step look-ahead on GACS was 3.1%
   behind GACS at equal runs.  Try one step only, restrict the view to
   still-sought targets and uncovered edges, cache or precompute the view,
   and report look-ahead checks per choice; the 3.0 million checks in 303
   runs need a cheaper implementation to pay for themselves.
4. **The 480-second matrix is now capped by runs, not time.**  All 21 rows
   reached 800 runs before the 480-second budget, so the table is
   equal-run by construction and the wall-clock cap no longer binds.  The
   CPU time still ranges from 197.6 to 321.2 seconds across seeds and
   configurations, so paired seeds remain the safer comparison.  The next
   grid should lower the run cap or raise the budget to expose the
   frontier, and it still lacks PACS, GACS, and the forward view at this
   scale; add them before calling any combination better.
5. **L1's daily yield is shrinking and the run cap binds first.**  The
   daily additions were 5,032, 3,864, and 2,718 markings, and day 3's
   marginal yield fell to 11.3 per run while the 5,000-marking cap stayed
   headroom.  Keep the command fixed and report which limit binds; if the
   frontier becomes the bottleneck, try Egge's `--expansionist` idea (run
   to unresolved markings first, then resume the normal order).
