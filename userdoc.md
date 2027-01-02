# Egge's Model-Based Tester (eggembt) — The User Manual

* Author: **Esa Kettunen** alias **Egge**
* Affiliation: **Egge Collective**, currently comprising one (1) person
* Contact: esa.kettunen@gmx.com

This file has been mostly written by two AIs, GLM-5.3-Flash and
DeepSeek V4.1 Flash. The original draft and a preliminary
implementation for the eggembt program were written by yet another AI,
Claude Sonnet 5.5 Medium, and later worked on by GLM and
DeepSeek. Some figures were provided with the help of Google Gemini.
Some test example specifications (Petri nets) were written by Kimi,
and its C++ SUT agent created by Copilot. In some cases DeepSeek
debugged and fixed those tests. The idea to use the ACO variants Scratch 
and Persistent came from Claude.

All of the work is based on Egge's ideas and prompts, though. The software, its tests,
and documentation have been reviewed, edited, and corrected by Egge.

The first version of this manual was written on 17 November 2026.

The manual was originally a recompilation of the daily records
documented in `journal.md`. Also read `README.md` for a short
overview, and `INSTALL.md` for installation instructions.

Two conventions:*

- *Every blockquote (`>`) in this manual is a text Egge actually sent, quoted
  byte for byte. Nothing is invented; the explanations around the quotes are
  this manual's own words.*
- *Fenced blocks show real tool output, captured from the examples shipped in
  `examples/`.*

---

## 1. What is model-based testing?

When you test a piece of software in the traditional way, you write
**test cases** by hand: step 1, press this; step 2, expect that. Two
problems arise. First, you only ever test what you happened to think
of — the paths you did not think of stay untested forever. Second,
every change to the system makes your pile of test scripts older and
wronger.

**Model-based testing** takes another approach. Before testing, you write down how
the system should behave — once, precisely, as a small machine. This
description is called the **model**. A tool then does two jobs with it:

1. It **analyzes the model itself**, finding dead ends and terminal cycles in
   your description before you ever touch the real system.
2. It **generates and executes tests against your real system** (or a
   simulation of it), driving it through sequence after sequence of
   interactions and checking *every event* against the model. Anything the
   system does that the model cannot explain is reported as a candidate bug;
   everything the model and system agree on is accumulated as **coverage** —
   a precise answer to "what have we actually tested?"

Your effort goes into one model instead of hundreds of scripts, and the tool
explores systematically instead of following your hunches.

However, a model alone is not yet a strategy. The simplest way to explore the model is a
blind walk: take an enabled move at random, record what happened, restart,
repeat. That walk is blindfolded with respect to coverage — it carries no
memory of where it has been, so it keeps returning to the same easy states
and edges while a deep branch waits. eggembt's baseline is one step better:
it records coverage per state, edge, and transition and plans toward the
nearest uncovered item. The ant colony adds memory — attractive pheromone
marks routes that led to something new or to a declared goal, repellent
pheromone marks catastrophes, and evaporation lets stale lessons fade.
Targets, error states, and milestones add intent: they say what "worth
reaching" means, not only "not seen yet". The rest of this manual separates
those layers: §5 defines the targets, §7 the colony, §8.5 the strategy, and
§12 where the heuristics stop helping.

In eggembt the model is a low-level **Petri net** (§2), the tool is the command
`eggembt`, and the "system under test" — SUT for short — can be your real
program, a device, or the built-in simulator that lets you try everything without any
system at all.

It should be noted that eggembt does not address data at all. However,
it is possible to invoke data oriented tests via the command hooks
(§9). For this reason eggembt is best applied in the testing of
systems with concurrency or whenever the logical branching of the system
needs to be examined.

---

## 2. The model: a Petri net

### 2.1 The pieces

A Petri net has three kinds of parts:

- **Places** — situations or facts ("a coin has been inserted", "the door is
  open"). Drawn as circles.
- **Tokens** — small markers sitting in places. Which places hold how many
  tokens right now is the **marking** — the model's current situation. Think
  of the marking as "where we are".
- **Transitions** — actions that move tokens ("insert coin", "serve coffee").
  Drawn as bars between places. A transition may fire when its input places
  hold the required tokens; firing takes tokens from some places and puts
  tokens into others.

Runs start in an **initial marking**, and every firing moves the marking
somewhere else. That is the whole machine.

### 2.2 The three kinds of transitions

In a test, the tester and the SUT take turns. The model says who owns which
action:

- **controllable** — an *input*: the tester sends this to the SUT (a key
  press, a command, a request). The run decides when to send it.
- **observable** — an *output*: the SUT produces this and the run must see it
  (a message, a served coffee, a closed-door event). The run waits for it.
- **internal** — a step with no counterpart in the SUT: the model's own
  bookkeeping (an obstruction happening on its own, a timer the model
  abstracts). Internal transitions are **silent** by default — they fire in
  the model but appear in no trace. An internal transition with
  `"traced": true` is visible: it needs a `label` that the SUT reports the
  step as.

Transitions carry a **label** — the word actually exchanged with the SUT on
the wire, like `coin.insert` or `coffee.served`. The `id` is for the model
file; the label is for the SUT.

### 2.3 The annotations that make it a *test* model

Beyond the plain machine, a model can declare what is good, what is bad, and
what is worth noting:

- **Target markings** (`markings.target`) — situations the campaign seeks
  (§5).
- **Error markings** (`markings.error`) — situations the SUT must never
  reach (§6). Each can carry options:

  ```json
  {"name": "jammed", "match": "covers", "tokens": {"fault": 1},
   "policy": "until_covered", "target_hits": 3, "crash_dump": "snapshot"}
  ```

  `match` is `"exact"` (default: the marking must be *exactly* these tokens;
  unlisted places hold 0), `"covers"` (at least these tokens; other places
  are free) or `"incomplete"` (the listed places hold *exactly* these counts;
  every unlisted place is ignored — “ignore what is in the rest of the
  places”). An initial marking is always complete and has no `match`.
  `policy` is `"until_covered"` (default: an error until it has
  been covered `target_hits` times) or `"once"` (an error on every arrival).
  `crash_dump` collects a post-mortem: `"none"` (default), `"snapshot"` (ask
  the SUT's agent for a state dump) or `"crash"` (crash the SUT on purpose
  for a post-mortem); `max_dumps` limits the dumps over the whole campaign
  (default 1).
- **Error transitions** — a transition can itself be forbidden:
  `"error": true`, optionally with `"crash_dump"` and `"max_dumps"` (§6).
- **Milestones** — a transition the campaign wants to step on during the way:
  `"milestone": true` or a rank `"milestone": 2`. Reaching one is a success
  worth advertising, but it does *not* end the run (§7).
- **Rare transitions** — a move the SUT makes only rarely. Mark it with
  `"rare": true` (the defaults) or with an object:

  ```json
  {"id": "glitch", "kind": "observable", "label": "glitch",
   "rare": {"p": 0.001, "attempts": 100, "wait-for": 60000}}
  ```

  `p` (default 0.001) is descriptive only — the tool cannot verify the SUT's
  real odds, so it is reported but never used for scheduling. `attempts`
  (default 100) is the campaign's budget of attempts to see the move;
  `wait-for` (default 0 ms) is how long to dwell at the enabling state.
  `"rare": false` means no marker. The transition must be visible: an
  untraced internal step cannot be rare because the tester would never see
  it. The marker does nothing unless the campaign is run with `--hunt-rare`
  (§8.5).
- **Local quiescence waits** — `"quiescence_ms": MS` on a transition says
  that this step may legitimately stay silent longer than the campaign's
  global `--quiescence` timer. While such a transition is enabled in a
  possible state, the Session holds the SUT's quiescence report until MS has
  passed since the last event; a real event cancels the held report. The
  key is tuning, not structure: it changes no token game and no graph
  fingerprint, and the campaign JSON carries the effective waits (§6.5,
  §8.3).
- **Crash predictions** — a transition or a target/error marking can predict
  a *nondeterministic* SUT crash: `"crash": "sometimes"` (a class word:
  `random`, `rare`, `sometimes`, `often`, `always`), a bare number
  (`"crash": 0.7`, an explicit probability) or an object
  `{"class": "rare", "p": 0.3, "attempts": 7, "crash_dump": "snapshot"}`.
  A predicted crash is a *target* the campaign tries to reproduce until the
  experiment behind it is certain it is deterministic (§6.11).
- **Fixed claims** — `"fixed": true` records that a known bug at this
  transition is repaired; `"fixed": "#deadbeef"` adds a reference, normally
  an ID or a pointer into a bug tracker, and an array or repeated `"fixed"`
  keys may carry several references. The key is metadata, not a target: it
  changes no token game, no coverage, and no graph fingerprint. A spontaneous
  SUT crash attributed to the transition disproves the claim, and the
  campaign, the run JSON and `report` say so (§6.7, §10.1). `"fixed"` and
  `"crash"` are opposite claims about the same bug and cannot both appear on
  one transition. When a specification evolves from a crash prediction to a
  fixed claim (or back), `diff` reports a crash/fixed swap and
  `--reuse-log` refuses the merge (§8.9, §13.6).
- **Temporal properties** — a root-level `"properties"` array declares
  finite-trace linear temporal logic formulas over the model's places:

  ```json
  {"properties": [{"name": "safe", "kind": "require", "formula": "G NOT q"},
                  {"name": "goal", "kind": "seek", "formula": "F done"}]}
  ```

  `name` must be unique, `kind` is `"require"` (default), `"forbid"`, or
  `"seek"`, and `formula` uses place atoms (`p`, or `p >= n` for a whole
  number n ≥ 1), Boolean connectives (`NOT`/`!`, `AND`/`&&`, `OR`/`||`,
  `IMPLIES`/`->`) and temporal operators (`G`/`ALWAYS`, `F`/`EVENTUALLY`,
  `X`/`NEXT`, `U`/`UNTIL`). The loader validates the formula and stores its
  canonical spelling. A satisfied property is the bonus of a target; a
  violated obligation ends the run as `property_violated`; unresolved
  formulas are reported as unfinished (§6.13).
- **The testing strategy** — a root-level `"strategy"` object says what the
  campaign should weigh more, without changing the SUT: `{"goals":
  "balanced" | "targets" | "coverage", "errors": "balanced" | "seek" |
  "avoid"}` and, optionally, `"frontier_deposit": N` (0–1000) as the default
  for `--unexplored-attraction`. It is advice, not part of the system; the
  command line can override each part (§8.5).
- **Change declarations** — a place, a transition, an arc, or a named
  marking can carry `"added": true` or `"modified": true` in a new
  specification version. The two keys are mutually exclusive. They are
  metadata: they change no token game, no coverage, and no graph
  fingerprint, but `diff` reports them on the element, including an
  annotation that changed from nothing to `added`/`modified` or between the
  two (§8.9). When the new specification uses any declaration, `diff` also
  checks every place, transition, arc, and named marking against the
  structural comparison: an unchanged element declared `modified`, a
  changed element with no declaration, a new element declared `modified`,
  and an existing element declared `added` are named under
  `Annotation check`.
- **Specification and SUT metadata** — root-level strings `"spec_version"`
  and `"sut_version"` name the revision the model belongs to and the product
  it was written for. Both are free-form (`"1.4"`, `"2026-11-28"`,
  `"build-4711"`), may be omitted, and must not be empty. `check`, the
  `Testing` line, the JSON report, and every campaign-log entry carry them;
  `diff` compares them (§8.8, §8.9). A root-level `"log_file"` names the
  campaign log; a relative path is resolved against the model file's
  directory, so a specification can keep its history next to itself.
- **Prelude and interlude** — `"prelude": true` marks a step that belongs to
  the sequence leading into the actual work; `"interlude": true` marks the
  same phenomenon inside it. The step still fires, still counts as coverage
  and still reports a milestone, but it teaches no pheromone: no edge or pair
  deposit, no advance of the (marking, T-suffix) cascade, and no contribution
  to a catastrophe's way-in price. The keys are mutually exclusive; an
  ordinary transition has neither. The distinction is a modelling claim, not
  a run-time mode (§7.3, §13.7).
- **Command hooks** — a transition can carry a shell command that runs when
  its step is certainly fired: `"command": "collect.sh"` (a synchronous
  command) or an object
  `{"run": "verify.sh", "mode": "async", "times": 5, "when": "ready"}`.
  `sync` (default) blocks the run while the command runs (`--hook-timeout`
  bounds it), `async` is fire-and-forget; `times` caps the executions over
  the whole campaign; `when` names a place that must hold a token in every
  believed state after the step. The step must be *visible* (an untraced
  internal transition cannot carry a command). What the command prints and
  how it ends is recorded in the run and reported (§9); a failing command
  is a note, the run continues (§9).
- **Synchronized events** — `"sync": true` on a transition of the SUT's own
  moves (observable, or traced internal) holds the SUT there until the
  tracker has handled the event and acknowledged it. It needs the campaign
  switch `--sync-events` (default off) and a plug-in that can acknowledge;
  without the capability the run goes on unsynchronized and says why. Slower,
  but a post-mortem then sees the stack the event left behind (§8.2, §11).
- **Lifecycle inputs** — a *controllable* transition whose label is exactly
  `start`, `restart`, `stop`, `pause`, or `resume` is reserved: the tester
  still sends the label, and the SUT's own control does the work (the reason
  the feature exists: an SUT that is started by hand cannot be restarted from
  the command line). The engine adds the lifecycle meaning on top:

  ```json
  {"id": "restart", "kind": "controllable", "label": "restart"}
  ```

  `start` and `restart` *without post arcs* land the run at its initial
  marking — the SUT is back at its beginning — and are covered as a
  transition (they have no edge of their own); with post arcs the arcs say
  where the run lands. `resume` without post arcs continues where the `pause`
  suspended the run. `stop` and `pause` only close the gate. While paused only
  `resume`, `stop`, and `restart` are offered; while stopped only `start` and
  `restart`; silence is expected (no quiescence failure, no idle abort). A model with an
  arc-less `start` or `restart` begins every run with the gate down, so the
  campaign presses that control before it tests anything. The words are
  case-sensitive and reserved only on controllable transitions: on an
  observable or internal transition `"start"` stays an ordinary label.
- **`"unpredictable": true`** — this move belongs to a human operator, not to
  the tester and not to the machine. The tool cannot say when it happens
  (§6, catastrophe pricing).
- Places can carry `"bound"` (a token limit), and arcs can be
  `"type": "inhibitor"` (the transition may fire only while that place is
  **empty**).

### 2.4 A worked example

`examples/drink-machine.json`, in full:

```json
{
  "version": 1,
  "name": "drink-machine",

  "places": [
    {"id": "idle"},
    {"id": "paid"},
    {"id": "brewing_coffee"},
    {"id": "brewing_tea"}
  ],

  "transitions": [
    {"id": "insert_coin",  "label": "coin.insert",    "kind": "controllable"},
    {"id": "press_coffee", "label": "button.coffee",  "kind": "controllable"},
    {"id": "press_tea",    "label": "button.tea",     "kind": "controllable"},
    {"id": "press_refund", "label": "button.refund",  "kind": "controllable"},
    {"id": "serve_coffee", "label": "coffee.served",  "kind": "observable"},
    {"id": "serve_tea",    "label": "tea.served",     "kind": "observable"}
  ],

  "arcs": [
    {"from": "idle", "to": "insert_coin"},       {"from": "insert_coin", "to": "paid"},
    {"from": "paid", "to": "press_coffee"},      {"from": "press_coffee", "to": "brewing_coffee"},
    {"from": "paid", "to": "press_tea"},         {"from": "press_tea", "to": "brewing_tea"},
    {"from": "paid", "to": "press_refund"},      {"from": "press_refund", "to": "idle"},
    {"from": "brewing_coffee", "to": "serve_coffee"}, {"from": "serve_coffee", "to": "idle"},
    {"from": "brewing_tea", "to": "serve_tea"},  {"from": "serve_tea", "to": "idle"}
  ],

  "markings": {
    "initial": [{"name": "start", "tokens": {"idle": 1}}],
    "target":   [{"name": "idle", "tokens": {"idle": 1}}]
  }
}
```

Read it as a story: the machine starts **idle**; a coin pays it (**paid**);
then the user presses coffee or tea (the machine brews), presses refund
(back to **idle**), or presses nothing; a brewed drink ends with the drink
served and the machine **idle** again.

`eggembt check` validates the model and describes it:

```
Model  drink-machine
  4 places, 6 transitions (4 inputs, 2 outputs, 0 traced and 0 silent internal)
  initial markings: start
  target markings:  idle
  error markings:   none
  strategy: goals balanced, errors balanced

Reachability graph
  4 states, 6 edges (explored completely)
  deadlocks: 0
  terminal cycles without a target marking (livelocks): 0
```

`examples/elevator-door.json` shows the richer annotations (bounds, inhibitor
arcs, a covers-matched error marking with a snapshot post-mortem), and
`examples/atm.json` a larger model with several initial markings and a crash
post-mortem — its check prints the error marking's options in one line:

```
  error markings:   card-swallowed (covers)
    card-swallowed: until_covered, 1 hits, post-mortem crash (at most 1)
```

`check` and `explore` append a target's or error marking's match mode when it
is not `exact`; an exact marking is still printed by name alone, and an
initial marking never carries a mode.

`examples/pots.json` is the largest asynchronous example: the Plain Old
Telephone Service split into four processes. The SSI (subscriber signalling,
incoming) talks to the calling subscriber, the CCI (call control, incoming)
routes the call into the network, and the SSO and CCO do the same for the
outgoing side. Their local states are places (`ssi_dialing`,
`cci_ringing`, ...), and the messages between them are places of their own
(`msg_setup`, `msg_iam`, `msg_release`, ...). The four inputs
`pots.off_hook`, `pots.digit`, `pots.answer` and `pots.busy` drive the
subscriber side; `pots.on_hook`, `pots.timeout_setup` and
`pots.timeout_answer` release or time it out. Two segments of the model end
in error markings (`pots_error`, `pots_no_answer`), two target markings name
the healthy outcomes (`talking`, `busy`), and the transition
`cci_release_ack` carries the example fixed claim `"#pots-42"`. Its simulated
campaign covers all 22 transitions and both timeout errors in three runs.

PNML is accepted too: `eggembt check examples/coffee-pnml.pnml` and
`eggembt run examples/coffee-pnml.pnml --simulate` work beside the JSON files
(Egge's open item, quoted verbatim):

> PNML import.

PNML itself has no targets, error markings, bounds, or crash predictions. To
test against such a model, convert it once with `eggembt import` (§8.7) and
add the testing annotations to the JSON result.

---

## 3. The reachability graph

This is one of the concepts to be careful with, so take it slowly.

### 3.1 What it is

The **reachability graph** is the answer to the question: *everything that
can happen in this model, and every way to get there — what does that look
like?* The tool computes it by playing out the model on paper:

1. Start from every initial marking.
2. In the current marking, find every transition that may fire.
3. Fire it, write down the marking you land in, and draw an arrow from where
   you were to where you landed.
4. Repeat for every marking you have written down, until no new marking
   appears.

The result is a graph:

- one **node** per reachable marking ("reachable" = can happen, starting
  from the start, by *some* sequence of moves — hence the name); a marking is
  the Petri-net word for a state of the model;
- one **edge** per possible firing, labelled with the transition that fires.

The reachability graph is the complete map of the model's behaviour. In
Petri-net terminology it is also called the model's **state space**: the two
names mean the same graph, whose nodes are the reachable markings. Every
question of the form "can the model end up in situation X?" has a definite
answer in it.

### 3.2 What the analysis of the graph reports

`eggembt check` and `eggembt explore` walk the graph and report:

- **Deadlocks** — states where *nothing* can fire any more. The machine is
  stuck by definition. In `drink-machine` there are none; in a model where a
  place can deadlock (say, a card swallowed with no way out) the count is
  the number of such dead ends.
- **Terminal cycles without a target marking (livelocks)** — a *cycle* of
  states that the model can enter but never legitimately leave: a closed loop
  the specification itself can spin in forever. `examples/heartbeat-livelock.json`
  contains exactly one, and `check` warns about it:

  ```
  warning examples/heartbeat-livelock.json: $.markings.target: no target markings: every specification deadlock will end a run as quiescence
  Model  heartbeat-livelock
    2 places, 2 transitions (0 inputs, 2 outputs, 0 traced and 0 silent internal)
    initial markings: start
    target markings:  none
    error markings:   none
    strategy: goals balanced, errors balanced

  Reachability graph
    2 states, 2 edges (explored completely)
    deadlocks: 0
    terminal cycles without a target marking (livelocks): 1
  warning 1 terminal cycle(s) without a target marking found: by definition livelocks of the specification
  warning an initial marking lies inside such a cycle: declare a target marking (e.g. the idle state), otherwise every move counts as entering a livelock and is vetoed
  ```

  These are findings about the **model**, found before any SUT is touched.
  Fixing them is model work: declare a target marking, break the cycle, add
  the missing output. §6.12 explains how these static findings relate to the
  run outcomes `quiescence` and `livelock`.

`eggembt explore MODEL --dot` writes the reachability graph for Graphviz, so
you can look at it. `eggembt explore MODEL --net-dot FILE` instead draws the
Petri net itself — places, transitions, arcs — before any campaign; `report
--net-dot FILE` draws the same picture coloured by what the campaign reached
(§10.5).

### 3.3 How the graph is built during a campaign

During a campaign the graph is grown **lazily**: states the runs actually
reach get expanded as needed, so a campaign can start before the whole graph
exists. `--max-states N` (default 1000000) bounds it; when the bound is hit,
the graph is **truncated** — the tool marks which parts are incomplete and
never reports a finding from an incomplete part, so truncation costs
completeness, not correctness.

The coverage block says which graph its percentages describe. The graph is
**complete** only when every known state was expanded, no successor was cut
by the state limit, and no bound violation dropped a firing. Otherwise the
line is **partial** and counts the open (known but not expanded) states, the
incomplete states, and the bound violations; the percentages are then of
the known part, not of the model. A campaign can honestly say coverage
complete over a truncated graph, because the two statements answer
different questions (§10.1). The JSON `coverage.graph` carries the same
four facts: `complete`, `states_open`, `states_incomplete`, and
`bound_violations`.

---

## 4. Trace, run, campaign, round

Four words the rest of this manual leans on.

**Trace.** A run's **trace** is the ordered list of its **steps** — each step
one transition fired: an input sent, an output observed, an internal step the
model took. The trace is the run's story. It is what gets recorded in the run
log, what a **backtrace** replays backwards
(`start > coin.insert > button.coffee > coffee.served`), and what the T-suffixes
of §7 hash.

**Run.** A **run** is one encounter with the SUT: start in an initial
marking, interact — send inputs, watch outputs — and end. Every end has a
name (§6, §10): `completed`, `deviation`, `quiescence`, `livelock`,
`error_reached`, `sut_crashed`, `aborted`, `property_violated`.

**Campaign.** A **campaign** is everything one `eggembt campaign` invocation
does: a sequence of runs (by default up to `--max-runs 20`) until the coverage
is complete or a limit is hit. Each run starts from an initial marking and is
steered — the colony and the suggester decide which input to send next.
`eggembt run` is the same machinery stopped after exactly one run: its
`--max-runs` must be 1, and a larger number is a usage error that names
`eggembt campaign`.

**Round.** A **round** is one invocation of the campaign. `eggembt campaign`
with `--log FILE` *continues* an earlier round: the log holds every run of
every round, the new invocation replays them, and the pheromone teaching of
the earlier rounds is rebuilt, toned down (§7.3). `FILE` may also be a
`mariadb://` URL (§8.3): the rounds then continue in the named log of a
MariaDB database instead of a file. One warning about the word:
the console line `ant colony: 9 round(s), 180 ant walk(s)` counts the
*colony's own iterations* inside this campaign — a different sense of
"round" than the carry-over's rounds (the campaign rounds of successive
invocations).

**Certain versus ambiguous — read this once.** The tool watches *events*, it
cannot see inside the SUT. Usually it knows exactly which edge the run took
(it sent the input, or exactly one edge explains the event): a **definite
step**, credited exactly, and named in backtraces. Sometimes several edges
explain the same event: an **ambiguous stretch** — the run certainly went on,
but the exact edge is not certain; coverage is credited transition-wise, and
backtraces render the stretch as `...`. Milestones, error transitions, and the
T-suffixes (§7.1) act on *definitely credited* steps.

---

## 5. Targets

A **target marking** is a situation the campaign *seeks*: the ant colony
steers runs toward it (§7), and reaching it counts as covering it after
`--threshold` visits (default 1). The name replaced an older, misleading one
("final marking") in the batch of 17 November 2026 — a final marking reads
like net-theory's "final state", a legitimacy property, but the concept here
is the tester's *target*: a marking the campaign steers into.

Two kinds, with different jobs:

- A **plain target marking** — like `idle` in `drink-machine` — is a normal
  situation the campaign should make sure it can reach and revisit. It
  **never ends a run**: runs end on coverage, limits, or errors.
- An **intentional target marking** (`"intentional": true`), a "good target
  state", is the campaign's *purpose*: the moment the SUT is certainly in
  one, the campaign ends successfully — the stop reason names it ("the good
  target marking 'X' was reached").

Targets also give the tester a vocabulary of "good" situations, and the
absence of them has a consequence you should know (it is one of the warnings
in §3.2): with no target markings declared, *every* deadlock of the model is
a fault target. The campaign seeks it once like any other target, and a
quiescent SUT there ends the run as `quiescence`, because nothing in the
model declares that dead end a legitimate finish.

Targets have a complement. Egge's open item said (quoted in its original
wording; the concept is now spelled "off-target" after the rename):

> 5. Optionally, states from which no final marking is reachable as a further repellent region.

That is the **off-target region**: states from which no target marking is
reachable any more. Whatever wanders in there can never come out to a
legitimate end — a run that enters has to be restarted. The colony sets a
modest repellent pheromone on every edge into the region (it is *set*, never
accumulated, and never evaporates — static knowledge about the explored
model), so runs learn to keep out, while still-sought states (an error
marking, a deadlock, a livelock the board is deliberately heading for) and
states that can still reach unknown territory stay excused. A target marking
also decides whether a terminal cycle is a legitimate steady state or a
specification livelock; §6.12 works that through.

---

## 6. The different kinds of errors

"Error" is not one thing here. There are several kinds, from different
sources, with different consequences — a beginner should keep them apart.
The outcome names below are the words the report uses; §10 shows where they
appear.

### 6.1 Findings about the model, before any testing

The loader and the static analysis (§3.2) report problems of the model
itself: unknown or misused keys, no target markings, deadlocks, terminal
cycles, an initial marking inside a livelock. These are not SUT faults — fix
the model or declare the markings that express your intent.

### 6.2 Error markings — `error_reached`

The SUT arrives at a situation the model declares forbidden (`markings.error`
or, matching it, a state the marking covers). If the run is still there when
it stops, the outcome is `error_reached`, and the detail names the marking —
e.g. the elevator's `jammed`, or the ATM's `card-swallowed`. Per marking you
choose
(§2.3): how it matches (`exact`/`covers`), its policy (`until_covered` — an
error until covered `target_hits` times — or `once` — an error every time),
and whether reaching it collects a **post-mortem**: a `snapshot` (the agent
is asked for a state dump) or a `crash` (the SUT is crashed on purpose so its
state can be examined). `max_dumps` (default 1) bounds the dumps across the
whole campaign, so the same error is not collected twenty times.

An important shift of view: an error marking is a *declared* error — the
campaign seeks such situations on purpose (the ants steer toward them) until
they are covered, because finding them is the point of testing. Once its
policy says it is covered, it becomes a **satisfied target** and its states
are forbidden; by default the suggester then refuses to enter them again
(§8.5 shows the `--satisfied-target-policy` relaxation).

A run can pass through an error and leave it again. The first certain
arrival is still recorded as the run's **first error** — its site (marking
or transition) and step — and if the run later ends elsewhere, its outcome
follows that ending. The console names the site under **First errors**, and
`report --trace-to-error` prints the steps up to it, or the whole run when
it reached none (§10.1, §10.5). The run log and the JSON reports keep the
same record (§10.7).

### 6.3 Error transitions

The same idea one level smaller: a single transition can be forbidden
(`"error": true` on the transition, optionally with `"crash_dump"`). It is
caught when the step is *certainly* taken, exactly like an error marking;
the detail names the transition, and the first-error record and views cover
it too. (A `policy` key on a transition currently has no effect and draws a
warning.)

### 6.4 Deviations — `deviation`

The classic model-based bug: the SUT does something the model cannot explain.
The run observes an event no enabled transition can produce — the SUT is
contradicting the specification. The run ends immediately. From the real
output of a campaign against `drink-machine` with a simulator that misbehaves
after two events:

```
  run 1    deviation  3 events, 2 inputs, +3 states +2 edges  observed "printer.jam", which the model does not know (expected: coffee.served)
  run 2    deviation  3 events, 2 inputs, +1 states +1 edges  observed "printer.jam", which the model does not know (expected: tea.served)
```

Read it as a dialogue: the tester waited for `coffee.served`, the SUT said
`printer.jam`. Either the SUT is wrong or the model is incomplete — the
report gives you both halves of the question. `--dump-on-deviation` can
collect a post-mortem at the moment of the contradiction.

### 6.5 Run-time quiescence — `quiescence`

The SUT goes silent — and silence is meaningful, because the tool reports
**quiescence**: after `--quiescence` milliseconds without any event (default
500), the agent says "nothing more will come". If every marking still
possible is an ordinary deadlock of the model, the run is stranded exactly
where the model says nothing can happen. The outcome is `quiescence`, not
`deadlock`: the tool observed silence, it did not prove a deadlock. The
silence may equally be a forever loop, a slow operation, or a quiescence
timer that fired too early. `--dump-on-quiescence` collects a post-mortem;
`--dump-on-deadlock` is still accepted as the old alias. A silent SUT where
the model expects output is *not* this outcome — §6.12 sorts the terms out.
The timer travels in the run log, and `report` warns when a measured interval
exceeds it (§8.3): that is the signature of a silence read too early.

A model with one known-slow step can give that step more time without
slowing every other run. `"quiescence_ms": MS` on a transition, or the
repeatable `--transition-quiescence TRANSITION=MS`, sets a local wait: when
the global timer fires while that transition is enabled in some state the
belief still considers possible, the Session holds the report until MS has
passed since the last event. A real event cancels the held report, so the
wait delays the oracle only where the model says silence is plausible. This
is calibration, not a way to finish a hung run: a step that never answers
still ends as quiescence, just later. The campaign's `Guidance` block lists
the effective waits, and the JSON carries `transition_quiescence` (§8.3,
§10.2). The wait is outside the agent protocol, so a third-party agent needs
no change.

### 6.6 Run-time livelocks — `livelock`

The SUT keeps *talking* but nothing progresses: no new state, no stimulus, no
target marking, event after event. With `--livelock-timeout MS` (default 0 =
off) and at least `--livelock-min-events` events (default 3) in the window,
the run ends as a livelock. Real output from `heartbeat-livelock`, whose SUT
can only tick and tock:

```
  run 1    livelock  315 events, 0 inputs, +2 states +2 edges  314 events over 400 ms without progress (no new state, no stimulus, no target marking)
```

This is a run-time heuristic. The static terminal-cycle finding and the role
of targets and milestones in it are §6.12.

### 6.7 SUT crashes — `sut_crashed`

The SUT dies, or the connection to it breaks. The run ends as `sut_crashed`.
The same outcome occurs *on purpose* when a post-mortem policy says `crash`
(§6.2): the tester crashes the SUT at the error to collect its state. Either
way the way in is taught to the colony as a catastrophe (§6.10) — unless the
crash is still being *reproduced*: a crash is treated as a target until the
experiment behind it is certain it is deterministic, and while it is, the way
in is marked attractive instead (§6.11).

A spontaneous death can also refute a repair claim. When the transition's
`"fixed"` annotation says the bug is repaired, and the death is attributed to
that transition rather than to a crash prediction or an error marking, the
run reports `fixed disproved` and the campaign gains a **Fixed claims
disproved** table. The run's JSON carries `fixed_disproved`, and a `report`
restored from the run log shows the same table, because the crash attribution
travels with the run. A clean run does not prove the repair; it only fails to
refute it (§2.3, §8.9).

A crash need not be reported by a wrapper at all. The **debugger agent**
(§8.2) runs the SUT under gdb, and gdb's signal stop *is* the death: the agent
reports `Died`, and the post-mortem comes from the debugger rather than from
the SUT — a stack and a real core file. That path also works for an
unmodified, optimised program, and it detects a segfault the program cannot
report about itself.

### 6.8 Aborts — `aborted`

Infrastructure problems, not (necessarily) the SUT's fault. The run aborts
when the event queue overflows (events were lost), when a sent input is never
acknowledged (`--ack-timeout`, default 5000 ms), when the SUT stays silent
while it owes output (`--idle-timeout`, default 10000 ms), or when the agent
cannot start or faults mid-run. The outcome is `aborted`; a campaign that
aborts too many runs in a row stops itself ("too many aborted runs in a
row") and the tool exits with the infrastructure code 3. Reaching
`--max-events` is not an abort: the run keeps the outcome `completed`, is
shown as `stopped`, and carries the detail "run length limit" (§12.10).

### 6.9 "Not complete" — a status, not a fault

A campaign that ends without covering everything it explored is not a fault
of the SUT — it is a coverage status. Normally the tool exits 0; with
`--require-complete` you can enforce completeness (for a CI pipeline) and the
tool exits 4 instead.

### 6.10 Catastrophe pheromones — what a found error teaches

Every fault found in the SUT (a crash, a run stranded in quiescence) marks
the **way in** as repellent on the reachability graph: the base deposit is
3.0, *priced by the way in* — it grows by 0.25 per input the run spent
getting there, counted up to 8 inputs, all capped at the pheromone ceiling
`tauMax` 10. A crash one input away is marked 3.0 × (1 + 0.25) = 3.75; a
crash eight inputs deep is marked 3.0 × (1 + 0.25 × 8) = 9.0. The reasoning
is the wall clock: reaching a deeper error state costs more campaign time,
so its way in deserves harder repel. `--flat-catastrophe` keeps the deposit
at 3.0 always, and a way in that crosses an `"unpredictable"` (human)
transition is flat too — a human's reaction time says nothing reproducible
about the SUT. The same lessons also land in the (marking, T-suffix) pairs of
§7.1 and are rebuilt, toned down, from the run log (§7.3). One exception
exists since the crash predictions: a crash that is still being *reproduced*
teaches the opposite while it seeks — the way in is marked attractive,
because the campaign must come back and reproduce the crash (§6.11).

### 6.11 Crash predictions — a crash is a target until it is certain

Sometimes an SUT crash is *nondeterministic*: it happens randomly, rarely,
sometimes, or often — but not always. Any of these indicate a bug. So the
model can **predict** such a crash, with its probable class, and the campaign
treats the crash as a **target**: it keeps coming back to the place, counts
how often the crash actually happens, and only stops when the experiment
behind the prediction is *certain* the crash is deterministic — or when
trying further is pointless.

**Where you declare one.** On a transition (a crash while handling that
stimulus) or on a target or error marking (a crash while the SUT is certainly
in that situation):

```json
{"id": "strike", "kind": "controllable", "label": "strike",
 "crash": "sometimes"}
```

The value is a **class word** — `random`, `rare`, `sometimes`, `often`,
`always` — a bare number (`"crash": 0.7` is shorthand for `{"p": 0.7}`, your
own estimate of the probability), or an object with everything at once:

```json
"crash": {"class": "rare", "p": 0.3, "attempts": 7,
          "crash_dump": "snapshot", "max_dumps": 2}
```

`crash_dump` and `max_dumps` are the post-mortem machinery of §6.2: each dump
a prediction takes counts against its own budget. The step must be **visible**
to the tester (an untraced internal step can never be attributed), an error
transition cannot carry one (it fails certainly, not probably), and neither
can an initial marking (nothing is observed before the campaign starts the
SUT there) or a policy `avoid` marking (what the tester avoids is never
sought).

**The experiment.** While the prediction is unresolved, every definite visit
of the predicted place is one **attempt**, and every death attributed to the
prediction is one **crash** — including the visit the dying step itself made,
counted exactly once. The tool re-evaluates the prediction after every count.
Behind the numbers sits a small Bayesian estimate of the crash probability —
Egge's wording: "Credibility level on a binomial distribution." — with the
class word as the prior. It reaches one of three ends:

- **deterministic** — every attempt so far crashed (a deterministic crash has
  no misses) *and* the credibility is high enough (`--crash-level`, 0.95 by
  default) that the crash probability is at least 0.90 in the future. The
  crash is now treated like any other found fault: the way in is marked
  repellent (§6.10) and the campaign moves on.
- **exhausted** — the give-up budget ran out without certainty. The class
  word sets the budget, a stronger claim needing fewer reproductions:
  `always` 2, `often` 4, `sometimes` 8, `rare` 20, `random` 20; `"attempts"`
  in the prediction overrides it. With at least one crash the bug is real:
  treated like a crash. With none it never showed: **unobserved** — the
  campaign stops seeking and teaches nothing.
- **seeking** — still a target: the way in is marked *attractive*, because
  the campaign must come back and reproduce the crash.

A crash **nobody predicted** — the SUT simply died somewhere — gets an
**implicit** entry at the last step the run certainly credited: the neutral
class, the budget of `--crash-attempts` (default 6). It goes through the same
experiment. Exhaustion can land in the middle of a run (the status is
re-evaluated after every count), so a campaign that dies on every run reads
"6 attempt(s), 5 crash(es)" at its budget: the crash that resolved the
experiment went uncounted.

**Reading the report.** The console (and `eggembt report`) prints a `Crash
predictions` table after the run lines — per crash site its prediction, the
status of its experiment (`seeking` / `deterministic` / `exhausted` /
`unobserved`), its attempts, crashes, and dumps. Every attributed crash also
leaves a run note ("the crash was attributed to t:strike (deterministic: 1
attempt(s), 1 crash(es))"). The two knobs are `--crash-level L` (the
credibility, 0.5–1.0; 1.0 would make certainty unreachable) and
`--crash-attempts N` (the budget for crashes nobody predicted). The
experiment state travels with the run log, so a continued campaign picks the
experiments up where they stood.

### 6.12 Specification deadlock vs SUT quiescence

`deadlock` and `livelock` are the oldest words in the tool and the easiest to
misread, because each names two different things: a shape in the **model**
(the specification and its reachability graph), and a behaviour of the **SUT**
in one run. The report keeps `deadlock` for the model and calls the run-time
silence `quiescence`. This section separates them, then follows the
consequences through the strongly connected components of the graph.

| term | level | meaning in one line |
|------|-------|---------------------|
| **specification deadlock** | model | a reachable ordinary marking with no enabled transition |
| **SUT quiescence** | run | the real system goes silent; this may be a deadlock, a loop, a slow operation, or a tight timer |
| **specification livelock** | model | a terminal cycle without a target marking — the model may spin forever |
| **SUT livelock** | run | the SUT keeps sending events, but a run makes no progress for the timeout |

The outcome `quiescence` is the narrow overlap of the first two: the SUT is
silent *and* every marking the tool can still believe is an ordinary
deadlock. The outcome `livelock` is the fourth, measured against a timeout.
The static findings appear in `check` and `explore`, and after a campaign
in the **Specification findings** block; they are not run outcomes. Calling
the run-time outcome quiescence matters because the observation is weaker
than the name: only the model's agreement lets the tool narrow the belief
to dead ends.

**Specification deadlock.** A specification deadlock is a reachable marking
of kind `Normal` in which no transition is enabled. "Normal" is the technical
part: a marking that matches a target marking, or an error marking, is not
ordinary. It has a declared meaning even when nothing can fire from it, so it
is not a deadlock. If a marking matches both a target and an error, the error
wins. The graph reports a deadlock only for a state that was actually
expanded; a cut-off frontier from `--max-states` is never mistaken for one
(§3.3).

`check` prints the count (the `deadlocks: 0` line in §3.2 is this line for a
clean model), `explore` lists the states, and both do this before any SUT is
touched. A static finding is model advice, not a run failure: `check`
returns 0. The campaign turns **all** deadlocks of the graph into **one**
target, because a dump and a restart are expensive whichever dead end is
reached.

A deadlock in the specification need not occur in the SUT. The finding is a
fact about the model, so it is reported either way: the campaign's
**Specification findings** block gives the number of graph states, how many
times the SUT definitely reached the target, the required visits, and the
target phase. Zero hits still means `seeking`, not "no deadlock": the SUT
simply has not taken that path. A certain terminal cycle is listed the same
way, with its own hits and phase. The JSON `specification_findings` carries
the same numbers; if the model was not analyzed or its graph is incomplete,
the block says so.
`--deadlock-policy` defaults to `once`: the campaign steers into a deadlock
once to confirm the SUT can reach it, then marks its states forbidden and
plans around it (§8.5). Only if the SUT is quiescent exactly in such an
ordinary dead end does the run end as `quiescence`, with the detail "the SUT
is quiescent in a state where the model has a deadlock". That outcome is a
failure exit (1); `--dump-on-quiescence` collects a post-mortem.

**SUT quiescence.** This is the observation, not the verdict: the real system
went silent and the quiescence timer expired. What the tool reports depends
on what the model expected at that moment:

- **The model is deadlocked, too.** The quiescence report narrows the belief
  to ordinary dead ends, so the run ends as `quiescence` — the model agrees
  that nothing could happen.
- **Every possible state requires output or an internal step.** Silence is a
  contradiction, not a deadlock: the run ends as `deviation` with "no output
  arrived, but the model requires one in every possible state". This is the
  usual face of a hung SUT.
- **No quiescence report arrives at all.** After `--idle-timeout` (default
  10000 ms) the run ends as `aborted` with "no event from the SUT for ... ms
  although one was expected". Infrastructure problem by the tool's
  classification, not a specification deadlock.
- **The model waits for an input.** Silence is normal here; the SUT is
  waiting for the tester. The campaign sends the next input. If the SUT never
  acknowledges it, `--ack-timeout` ends the run as `aborted`.
- **The belief is ambiguous.** The `quiescence` verdict requires every state
  still possible after the quiescence report to be an ordinary dead end. One
  remaining target state, one remaining error state, or one enabled
  controllable transition there prevents it.

Read `quiescence` as "the SUT stopped, and the model agrees nothing could
happen there", not as "the SUT has a deadlock". A forever loop inside one
state, a slow operation, and a timer that fired too early look identical on
the wire; §12.6 says how to tune the timer.

**Specification livelock.** The static form is a **terminal cycle**: a
strongly connected component (SCC) that

1. contains a cycle — more than one state, or a single state with a self-loop;
2. cannot be left — no edge, controllable or not, goes out of it; and
3. contains no target marking.

A **strongly connected component** is a maximal set of states in which every
state can reach every other. Contract each SCC to one node and the graph
becomes a DAG; a *terminal* component is a sink of that DAG. A cycle never
crosses components, so it always lies inside one SCC. `explore` reports the
counts and the findings:

```
Reachability graph
  2 states, 2 edges, 2 expanded
  0 target, 0 error states; 1 strongly connected components, 1 with a cycle

Deadlocks  none

Livelocks  1
  terminal cycle, 2 state(s)
    tick:1
    tock:1
```

This is `examples/heartbeat-livelock.json`: the model can tick and tock
forever and has no target marking. An ordinary single state with no enabled
transition is a deadlock, not a livelock; a single state with a self-loop
*is* a cycle and can be one. A non-cyclic component is never reported.

The finding means "the specification permits endless behaviour that never
reaches a declared legitimate end". That can be a modelling mistake or a
deliberate design. The campaign warns only about **certain** findings: the
analysis works on the explored graph, and a component is uncertain when one
of its states is incomplete or had a firing dropped by a place bound. An edge
into an unexpanded state counts as an exit, so a component next to unexplored
territory is not called terminal. `check` counts every finding; `explore`
marks the uncertain ones "not certain: exploration was incomplete".

For the campaign, each certain terminal cycle is a **livelock target** of its
own. `--livelock-policy` defaults to `once`: seek a definite visit, then
forbid the states. This is coverage of a known terminal cycle, not a verdict about the
SUT; a run that enters the cycle and follows it is still doing exactly what
the model allows. If the reachable graph is one strongly connected component
and declares no target at all, the whole graph is one terminal cycle (the
exception is a single dead state, which is the deadlock case) — which is why
that warning is so common. An initial marking inside such a cycle gets its
own warning: every run starts in the cycle and cannot avoid it.

**SUT livelock.** The run-time form is a judgement about one run: the SUT
keeps producing events, but nothing in the run progresses. It is off by
default because periodic behaviour can be legitimate. With
`--livelock-timeout MS` greater than zero, and at least
`--livelock-min-events` observed events (default 3) since the last progress,
the run ends as `livelock`:

```
  run 1    livelock  315 events, 0 inputs, +2 states +2 edges  314 events over 400 ms without progress (no new state, no stimulus, no target marking)
```

Progress is one of four things: a stimulus was sent, the belief contains a
state not seen earlier in the run, the belief may be in a target marking, or
the SUT fell quiet. Only observed events count towards the window; a
stimulus or a quiescence report resets it. The outcome is a failure exit (1),
and `--dump-on-livelock` collects a post-mortem.

A SUT livelock does **not** require a specification livelock. The SUT can
refuse to take an exit that the model offers, spinning in a perfectly
non-terminal SCC; the static analysis will say nothing about it, while the
timeout notices. Conversely, a specification livelock does not force a
`livelock` outcome: with the timeout off, every event can be legal, the run
ends for some other reason — a run limit (`--max-events`), a stop, a
deviation elsewhere — and the report never says `livelock`. The static
finding and the run-time outcome answer different questions.

The run-time test is a heuristic. It deliberately treats "the belief may be
in a target marking" as progress, because a target is where the campaign
wants to be — but only a target state in the *current belief* counts, not a
target somewhere in the same SCC. A SUT looping among off-target states of a
target-containing SCC can therefore still be flagged if it never actually
reaches the target. And a slow but honest SUT can be declared stuck; choose
the timeout longer than any legitimate autonomous activity (§12.6).

**What an SCC means for the campaign.** Three questions decide everything,
and they are independent: *is the component cyclic?*, *can it be left?*, and
*does it contain a target marking?* A milestone never enters this test. In
one sentence: a cyclic SCC is a livelock only when it is terminal and has no
target marking; a target legitimizes it, a milestone does not, and a
non-terminal SCC is never a livelock.

| SCC | target inside? | static finding | consequence |
|-----|----------------|----------------|-------------|
| cyclic, has an exit | either | none — not terminal | an ordinary loop; the run-time watch may still flag a SUT that refuses the exit |
| cyclic, terminal | no | specification livelock | warning; a certain one is a livelock target, sought once and then forbidden |
| cyclic, terminal | yes | none — legitimate steady state | not a deadlock; a plain target does not end a run, an intentional one ends the campaign |
| one state, no edge, nothing enabled | no, `Normal` | specification deadlock | deadlock target; a quiescent SUT there ends the run as `quiescence` |
| one state, no edge, nothing enabled | target or error | none | a target is a legitimate end; an error is `error_reached`; neither is a deadlock |
| one state, only a self-loop | no | specification livelock | not a deadlock (the self-loop is enabled); same livelock-target handling |

**Targets.** A target marking inside a terminal cycle legitimizes the whole
component: the model says being there is the point, so the cycle is a
legitimate steady state and the static analysis stays silent. This is true
for a plain target as well as an intentional one. The difference is only what
happens in a run: a plain target never ends a run, while an intentional
target ends the whole campaign when the SUT is *certainly* in it (§5). The
static test does not care which; it asks whether a legitimate marking exists,
not whether the campaign will stop there. The test is local: only a target
state *inside* the component counts. A target elsewhere does not legitimize
a terminal SCC, and if an edge leads there the component has an exit and is
not terminal in the first place.

Some consequences are easy to miss. First, a target state is never a
deadlock, even with no outgoing edge, because `isDeadlock` requires kind
`Normal`. Second, the run-time watch only sees a target that is possible
*now*: being somewhere in a target-containing SCC does not suspend it. One
edge case: if a marking matches both a target and an error, the error wins,
so it does not legitimize anything.

**Milestones.** A milestone is a **transition** annotation, not a marking:
`"milestone": true` or a rank. A certain step through it deposits positive
pheromone (1.5 × rank) around the belief, is listed in the run and coverage,
and the run continues. It is a success on the way, never an end.

Because the terminal-cycle test only asks for `StateKind::Target` among the
component's states, a milestone **cannot** legitimize a terminal cycle. A
targetless terminal cycle with a milestone in it is still a specification
livelock: the warning stays, the campaign still treats it as a livelock
target, and the milestone's attract deposit competes with that lesson. Once
the livelock target is satisfied, its states are forbidden; by default the
suggester will not plan into them, and an ant that arrives there dies, so
the milestone's positive deposit does not win. If the loop is legitimate,
declare a target marking in it — a milestone is not a substitute.

A milestone in a **non-terminal** cycle is harmless in this respect: the
component has an exit, so there is no livelock finding, and the milestone is
an ordinary reward on the way. The run-time watch has no milestone category
either: the first step into a new state counts as progress because the state
is new, but looping over the same milestone states forever does not.

**Internal cycles.** One more SCC consequence is optional. The
`explore --internal-cycles` option also reports cycles made only of internal
transitions (divergence: the system can spin without any visible progress).
It is off by default because environment-like internal behaviour that
toggles back and forth is legitimate in many models. These findings are not
campaign livelock targets; they are a diagnostic. The ordinary terminal-cycle
test still counts internal edges like any other edge.

**Reading a report.** The short version:

- `check` says "deadlocks: N": the model has ordinary states with no move. If
  such a state is a legitimate end, declare a target marking there; otherwise
  add the missing transition.
- The `check` line "terminal cycles without a target marking (livelocks)"
  counts above zero: decide whether the loop is a legitimate steady state.
  If yes, put a **target marking** in it — a milestone is not enough. If no,
  break the cycle or add the missing output or exit. An initial marking
  inside it is urgent.
- Run ends `deviation` with "no output arrived": the SUT went silent where the
  model expected output. That is the everyday hung-SUT case, but the report
  calls it a deviation.
- Run ends `aborted` with "no event from the SUT": silence outlasted the idle
  timeout before any quiescence report; infrastructure by classification.
- Run ends `quiescence`: the SUT stopped exactly at a model deadlock; the
  model agrees, and the run is failed there.
- Run ends `livelock`: the SUT kept talking without progress long enough.
  Check the timeout first — it is a heuristic. A static terminal cycle is a
  likely place for it, but neither necessary nor sufficient.

---

### 6.13 Temporal properties — `property_violated` and unfinished equations

A model can state finite-trace linear temporal logic (LTLf) properties over
its places, in a root-level `"properties"` array (§2.3). Each entry has a
unique `name`, a `kind`, and a `formula`; the `kind` describes what a
definite truth means.

**Syntax.** An atom is a place id `p` (true when the place has at least one
token) or `p >= n` (at least n tokens; n ≥ 1). The connectives are `NOT`
(`!`), `AND` (`&&`), `OR` (`||`), and `IMPLIES` (`->`); temporal operators
are `G` (`ALWAYS`), `F` (`EVENTUALLY`), `X` (`NEXT`), and `U` (`UNTIL`).
Precedence from lowest to highest: `IMPLIES` (right-associative), `OR`,
`AND`, `U` (right-associative), unary `NOT`/`G`/`F`/`X`, atoms. A place id
wins over an operator word with the same spelling. The loader stores a
canonical form: uppercase Boolean words, short temporal operators, minimal
parentheses, and `p` for `p >= 1`; an operator whose word collides with a
place id takes its alternate spelling.

**Evaluation.** The formula is evaluated from the start of each run's trace
over the belief sets (§4), not over one guessed marking. An atom is true
when it holds in every possible marking of the belief, false when it holds in
none, and unknown otherwise. While the run is open, unresolved future
positions are unknown. At the end of the finite trace, `X` is false at the
last position and `G`, `F`, and `U` have their finite-trace meanings. A
definite verdict latches at the credited step where it first became certain;
the reported `step` is that step.

The three kinds and their verdicts:

| kind | definite true | definite false | undecided at the end |
|------|---------------|----------------|----------------------|
| `require` | satisfied | violated | unfinished |
| `forbid` | violated | satisfied | unfinished |
| `seek` | satisfied | unfinished | unfinished |

A `seek` property is a test goal: it is never an error, and a definite false
on an open prefix stays pending until the end can rule it out. A `require`
is a checked obligation; `forbid` is its dual.

**Effects.** A satisfied property is the bonus of a target (§5): the run
continues and carries a note, and when the ants are on the campaign deposits
the target amount of attract pheromone (2.0 by default) on every marking the
belief still considers possible. A violated `require` or `forbid` has the
effect of an error (§6.2): the run ends as `property_violated`, the detail
names the property and its canonical formula, the campaign verdict is
`fail`, the campaign counts it in `faults`, and the process exit code is 1
(§8.1). A final check after the last settle runs on the closed finite trace,
so a violation decided there overrides any earlier outcome. An unfinished
formula is reported in the run notes and the temporal table but does not
fail the run.

**Ants as predictors.** When the colony is on and the temporal monitor is
enabled (the default; `--no-ant-monitor` switches it off), every ant carries
one residual formula per property along its virtual walk over the exact
model markings (§7.1). A residual is what the formula still owes after the
markings consumed so far; it is built by the derivative of the formula with
constant and Boolean simplification, not by replaying the trace. The ant
observes the start marking and every arrival. Only a definite verdict (True
or False, not unknown) deposits anything: a satisfied `require`, `forbid`,
or `seek` deposits the target amount of attract pheromone with
back-propagation and the walk continues; a violated `require` or `forbid`
deposits the catastrophe amount of repel pheromone with back-propagation,
latches that property, ends that ant with the catastrophe score, and counts
in `ant_temporal_violations`. A walk that runs out of steps leaves its
residuals pending and deposits nothing: ants never apply the end-of-trace
check, so a finite-prefix verdict that would need the end is not invented.
Residual trees are capped (512 nodes, raised for a large initial formula up
to the hard limit 16384); over the cap the residual becomes the conservative
unknown and never deposits. The console guidance line adds
`(temporal monitor: V violated, S satisfied)` when the model has properties
and the monitor is on (with `, caps C` when a cap was hit); the campaign
JSON always carries `ant_temporal_monitor`, `ant_temporal_violations`,
`ant_temporal_satisfactions`, and `ant_temporal_caps`, and the pheromone
dump carries `ant_temporal_monitor`. The residual is also a pheromone
memory key: `--suffix-kind property` keys the pair store on the normalized
tuple of stable residual ids (§7.2.2). `--property-coverage` records the
real-run residual coverage, vacuity, response antecedents and `(edge,
residual)` pair counts described below; `--suggest-property-goals` lets the
suggester treat accepting product states as goals. `--no-ant-monitor` only
switches off the ants' predictive deposits; the property suffix, property
coverage and suggester keep their own residual contexts.

**Where to see it.** The run line shows `property_violated` in the outcome
slot; the console report prints a **Temporal properties** table of counts
and a **Temporal property reports** list of every non-satisfied verdict
(§10.1). Every run in the JSON report carries `properties` entries
`{name, kind, formula, status, step}` with `status` one of `satisfied`,
`violated`, `unfinished`, or `pending`, and the top level carries the
aggregate `temporal_properties` (§10.2). The verdicts travel in the run log
and the campaign log, so `report` rebuilds them after the model has run
and the campaign diary retains them (§10.5, §10.7). A violated property
is a fault, not an infrastructure error; `unfinished` is not a fault.

**Residual coverage (`--property-coverage`).** With this opt-in switch on
`run` or `campaign`, each real run also records, per property, the bounded
set of stable residual ids it reached from the initial residual through
every consumed trace position, whether that property was vacuous (its
residual never left the initial one), and for a response shape `G (A -> B)` or
`G (NOT A OR B)` with propositional `A` whether the antecedent applied and
was definitely true at some position. Ants are never counted as real
coverage; `report` replays the recorded facts regardless and accepts the
switch for rebuilding its colony configuration. The facts are additive and
appear only for recorded runs: the per-run and per-property JSON entries
gain `residuals_reached`, `distinct_residuals`, `vacuous`,
`antecedent_applicable`, and `antecedent_triggered`, and travel through the
run log, campaign log, restore and replay. A campaign aggregates the
recorded runs per property:
the sorted union of reached residuals, `distinct_residuals`, `vacuous` true
only when no recorded run left the initial residual, and the OR of
`antecedent_applicable` and `antecedent_triggered`. When at least one run
recorded coverage, the console table adds `distinct`, `vacuous`, and
`antecedent` columns and `temporal_properties` carries the same five fields;
with no recorded coverage both are unchanged and omit them. With the switch
off, no coverage field or config key is written.  While the switch is on,
the colony also counts bounded `(edge, normalized residual tuple)` pairs:
every credited real-run step increments the pair of its edge and arrival
tuple, and each colony iteration separately counts its ants' virtual
traversals of input edges under their arrival tuple.  The virtual counts
reset every iteration and never enter the real coverage counts.  Scratch and
Persistent (below) use these pair counts in place of the edge counts when
the arrival tuple is non-empty; an empty tuple means every property has
collapsed to a trivial constant or memoryless residual and keeps the
historical edge term.  Both maps are capped at 65,536 distinct pairs, and
`restore` reconstructs the real pair counts from the recorded steps.

**Property goals (`--suggest-property-goals`).** With this opt-in switch on
`run` or `campaign`, the suggester may treat an accepting temporal product
state as a goal.  It keeps the live run's aligned residual context (parsing
it for this switch alone when neither the property suffix nor
`--property-coverage` asked for it) and advances it on every consumed trace
position.  Starting from the current belief and residual, it searches the
explored graph forward over `(marking, residual)` product states and finds
the reachable states whose properties all accept under the finite-trace
rules: `require` and `seek` accept when their residual is true at the end,
`forbid` accepts when it is false at the end, and `F s1` accepts only after
`s1` has been observed by the residual, not merely because the current
marking is `s1`.  These accepting product states form a goal tier after
rare transitions and ahead of the ordinary target and coverage tiers for
equal-cost ties; the ordinary backward distance and its marking-only goals
remain untouched when no product goal is found or the current product state
already accepts.  The search is lazy per suggestion and bounded at 4096
distinct product states (the `SuggesterConfig::propertyGoalCap` field):
if it would exceed the cap, all product goals of that query are discarded
and the ordinary marking-only distance is used, as if the switch were off.
Predicted violations are never invented as goals; only accepting states are
used, and the existing error-marking and satisfied-target policies still
decide whether a forbidden state may be entered or planned through.  With
the switch off, suggestions, output and JSON are unchanged.  When on, the
console guidance adds `property goals: accepting temporal product states
(--suggest-property-goals)` and the campaign JSON carries
`"suggest_property_goals":true`.

---

## 7. The ant colony

### 7.1 The idea, and what it does

Real ants find food without a plan: they wander, and they lay pheromone on
the ground as they walk. A path travelled by many ants smells stronger; more
ants choose strong-smelling paths; the smell fades over time, so abandoned
paths stop attracting. Out of many blind walks and one simple rule — *follow
the smell, and strengthen what you use* — a colony finds good paths.

The colony in this manual is one point in the ACO family. Its reference
problem is not the travelling salesman's: a coverage campaign has no fixed
list of cities to visit once and no tour length to minimize. What the
colony pursues is **coverage in exploration** — markings, edges,
transitions, and declared targets that have not been covered yet — over a
reachability graph that grows while the campaign runs, with rewards that
lose their value once the element is covered. The TSP literature remains
the source of named ACO mechanisms, and those mechanisms can be tested
here; TSP comparisons are useful only for what transfers. The literature
on ant-robot coverage, real-time heuristic search, dynamic ACO, and
model-based-testing ACO describes this exploration objective more
directly.

eggembt runs such a colony over the reachability graph. Every iteration
(default 20 ants, each up to 40 steps), an ant walks from a start marking and
chooses among the edges by a weight that mixes three things:

- **pheromone** — the attract channel raises an edge's weight; the repel
  channel and the static off-target region lower it;
- **novelty** — *unexplored territory smells interesting*: every edge's
  weight carries its own novelty, `1/(1 + hits)` (0.01 when the edge is
  saturated), and an ant that reaches a state with an uncovered outgoing edge
  — or one that cannot be expanded within the round's budget — deposits 1.0
  there and ends its walk, the deposit back-propagating along its way in
  (the amount is set by `--unexplored-attraction N`);
- **offered versus taken** — one of Egge's open items, quoted verbatim:

  > Record how often each SUT move is offered versus taken, and feed it to the ants and the robustness estimate.

  The tool counts, per label, how often the SUT was *offered* a move (the
  session waited for it) and how often it was actually *taken*; the take
  rate weights the ants' environment moves — an observable transition the
  SUT rarely takes is walked by the ants rarely, too.

The choice itself, written out with the defaults in brackets: an ant first
decides between the SUT's own moves and the tester's inputs (probability 0.5
each when both exist), then draws from that pool in proportion to weight.

    weight(edge) = (attract + 0.1)^alpha · novelty^beta · exp(-lambda · (repel + region))
    novelty      = 1 / (1 + hits)        (0.01 when the edge is saturated)
    alpha = beta = lambda = 1            (the defaults)

Environment moves use the observed take rates in place of the formula, and
the (marking, T-suffix) layer (§7.2) adds its pair channels to `attract` and
`repel` for input edges. A round may expand at most 200 new states.

The frontier deposit is 1.0 by default. `--unexplored-attraction N` sets it
anywhere from 0 to 1000: a higher value makes the unresolved frontier
compete more strongly with still-sought targets (which deposit 2.0) and
milestones (1.5 per rank), so the ants spend more walks at the edge of the
explored graph. The deposit is capped by `tauMax` 10 like every other one,
so once a large value saturates the whole five-step back-propagation halo, a
still larger one changes nothing. The console's `Guidance` block and the
JSON report both name the effective value.

The sought target's deposit is 2.0 by default. `--target-attraction N` sets
it anywhere from 0 to 1000; `--goal-priority targets` multiplies the
effective deposit by 1.5. The deposit is capped by `tauMax` like every other
one, so a larger value mostly makes the cap arrive sooner. The fork sweep in
§12.1 shows the consequence: 0, 0.25, 0.5, 1, 2, 5 and 10 give the same
six-run campaign, because the target's attract and the catastrophe's repel
both reach the cap on the shared edge. Lower the value when the target's
pull should lose to a catastrophe *before* the edge saturates; after
saturation the weight no longer decides.

What the ants find changes the landscape the next real run is steered by:

- **sought targets** deposit 2.0;
- **milestones** deposit 1.5 × rank (§2.3), once per definitely credited
  step — a success on the way, not an end;
- **catastrophes** repel, priced by the way in (§6.10);
- **predicted property verdicts** deposit the same target or catastrophe
  amount as a satisfied or violated temporal property when an ant meets a
  definite verdict along its walk, with the same back-propagation (§6.13);
- the **off-target region** is set to 1.0 on every edge into it (§5);
- **back-propagation** marks the way *in* to any of these — at least the
  previous 5 nodes, fading by 0.7 per step of distance — so the approach to
  a good state is advertised, not just the state itself;
- everything **evaporates** per iteration: attract loses 10%, repel loses
  2%; no deposit exceeds the ceiling `tauMax` 10;
- edges covered to the threshold are **saturated** and lose their attraction
  — outright under the classic rule, down to `tauMin` under MMAS; the
  colony moves the campaign on instead of flogging covered ground.

**Trail rules.** The named colony variants are called *trail rules*. A trail
rule is the complete rule selected by `--ant-algorithm`: how the learned
channels start, how deposits and evaporation update them, whether bounds
apply, and any population, candidate-list, novelty, local-update, or memory
layer the variant adds to the choice. It names the policy under which all
ants of a campaign walk, not a single walk or edge; the T-suffix, the
P-tail, the property suffix, and the forward view are orthogonal layers
that compose with every trail rule. The property suffix replaces the trace
key rather than composing with `--tsuffix`/`--ptail`; the T-suffix and
P-tail remain mutually exclusive with each other. The default is `classic`.

**Classic, MMAS, PACS, GACS, Scratch, Persistent, and Tabu trails.** The
default colony is the *classic* rule: both channels start at zero, only
deposits raise them, and a saturated edge loses its attraction outright.
`--ant-algorithm mmas` applies the
Max-Min Ant System's optimistic start and bounds to the attractive channel:
every edge starts at `tauMax`, and evaporation and saturation keep it between
`tauMin` and `tauMax`. The floor is `--mmas-tau-min-ratio R` (default 0.05,
so `tauMin` is 0.5 with the default `tauMax` 10). The repel channel keeps its
`[0, tauMax]` range, because zero means "no catastrophe was taught here";
the sparse `(marking, T-suffix)` pair store also keeps `[0, tauMax]`, because
a floor there would retain every pair ever deposited. The MMAS floor and the
saturated novelty minimum are separate factors. With the defaults a saturated
MMAS edge keeps `attract = 0.5` and still has `novelty = 0.01`, so its weight
base is `(0.5 + 0.1) * 0.01 = 0.006`, six times classic's
`(0 + 0.1) * 0.01 = 0.001`; the two minima multiply and neither replaces the
other. Scratch and Persistent replace the `0.01` novelty and are not bounded
by `tauMin`, so neither minimum enters their weight.

`--ant-algorithm scratch` and `--ant-algorithm persistent` follow the
count-based novelty and local update of Egge's question document. Both
replace the saturating `1/(1 + hits)` novelty with

    novelty(e) = (1 + n_cov(e) + eta * n_ant(e))^(-kappa)

where `n_cov(e)` is the edge's definite real-run coverage count and
`n_ant(e)` is its virtual visits during the current colony iteration;
`n_ant` resets at the start of every iteration.  With
`--property-coverage` on and a non-empty normalized arrival residual tuple,
both counts are instead the real and virtual counts of that `(edge, tuple)`
pair; an empty tuple keeps the historical edge counts, and with the switch
off the pair layer is inert.  Defaults: `eta` 0.5
(`--eta R`, 0..100), `kappa` 1.0 (`--kappa R`, 0..100). This novelty does
not drop to a fixed 0.01 floor: a heavily covered edge loses weight
gradually as its counts grow. The coverage saturation rule still wipes a
saturated edge's attraction during aging, so the formula replaces the
novelty factor only, not the cap. After an ant traverses a tester input
edge, `n_ant(e)` increments once and the counter `local_updates` advances;
the SUT's own moves get neither a virtual visit nor a local update. Under
`scratch` the learned channels are untouched. Under `persistent` the same
event also pulls the attractive channel toward `a0`:

    a(e) <- (1 - xi) * a(e) + xi * a0

with defaults `xi` 0.1 (`--xi R`, 0..1) and `a0` 0 (`--a0 R`, 0..100),
clamped to `[0, tauMax]`. It never touches the repel channel, so the
catastrophe lesson is not decayed by the walk.

Both rules add the ACS pseudo-random-proportional choice on input edges:
with probability `q0` (`--q0 R`, 0..1, default 0.3) the ant takes the
heaviest candidate input edge; otherwise it samples proportionally as
before. `q0 0` is pure sampling, and the environment's moves keep their
own rule and do not consult `q0`.

`--ant-algorithm tabu` adds a within-walk short-term memory and aspiration
to input choices. It does not add tabu search's local search: there is no
tour or candidate solution to perturb here. Each ant keeps its own ring of
the last `k` edge ids it traversed (`--tabu-tenure N`, default 5; 0 disables
the memory; the SUT's moves occupy ring slots but are never penalised). When
a candidate input edge is in the ring, its weight is multiplied by
`--tabu-penalty R` (default 0.15, 0..1; 1 switches the penalty off and 0 is
a hard ban with the ordinary uniform fallback if every candidate has zero
weight), unless aspiration excuses it. An edge aspires if it is itself
uncovered, if its target is unexpanded or a still-sought target, or if that
target has an uncovered outgoing edge into a non-forbidden marking; a
forbidden target is never excused. Environment moves keep their own weights,
and the suggester and live run control never consult the ring. The soft
default avoids killing an all-tabu ant: an equally penalised pool keeps the
same relative probabilities, so the temporal memory only reweights choices
that differ.

`--ant-algorithm pacs` adds a population of elite walks. Every walk is
scored by the rewards its arrivals earned (a sought target 3, a fresh
frontier 2, a catastrophe -2, and an expansion 1), and the best
`--ant-population N` walks (default 10) are kept. Only a walk with a
positive score competes, and an edge counts once per walk even if the walk
crosses it twice. An edge used by a share of that population gains up to
1.0 of extra attractive weight, scaled by the share, so a route that
repeatedly pays is preferred without waiting for the edge channels to
evaporate into the same shape. This is a translation, not the published
PACS: the comparison paper names PACS only as a population-based ACO and
does not define its update; its reported evaluation is on the TSP. Here the
population is a bonus over the same edge channels, because a test run is
not a tour and its reward is not a path length.

`--ant-algorithm gacs` follows the GACS of Wang, Zhang, and Li (2026).
It keeps the MMAS bounds and the elite population, and adds three
mechanisms. A candidate list keeps the `--gacs-candidates K` strongest
input edges at a branching marking (default 25; 0 disables the pruning),
the TSP paper's nearest-neighbour list translated to the current
weights. The deposit weight grows with the iteration count from 1
toward 3 (the paper's `omega(t)` in [1,3]); the fixed horizon of 500
iterations is the point at which the curve is within 1/e of its maximum,
because a campaign has no fixed iteration total. When the total arrival
reward fails to improve for `--gacs-stagnation N` iterations (default
15), the attractive channel is smoothed toward `tauMax` by
`--gacs-smoothing R` (default 0.3), the paper's stagnation rule with
`Istag = 15` and `lambda = 0.3`. The candidate list does not prune the
SUT's own moves: the SUT offers those, the tester cannot choose them.

`--lookahead N` gives every choice a forward view. Before the ant weighs an
edge, it walks the model breadth-first up to N steps (0..8, default 0) from
the marking the edge would enter, and adds 1.0 to the attractive weight when
that view contains a still-sought target, an unexpanded marking, or an
uncovered outgoing edge; a forbidden marking in the view adds 1.0 to the
repel. The search is capped at 256 markings, so one choice cannot turn into
a full exploration. The view is a hint, not a second oracle: it only sees
the model's current graph and the coverage database, and its counter
(`lookahead_checks`) shows in the JSON.

The rule does not change which events deposit: every ant still lays its
lessons at arrival. It changes the arithmetic those lessons live in, and
the variants add a population or a forward view on top. All are visible in
the output: the `Guidance` block ends the colony line with `classic`,
`mmas`, `pacs`, `gacs`, `scratch`, `persistent` or `tabu` (with the floor,
population, candidate list, smoothing events, Scratch/Persistent knobs and
local updates, Tabu tenure, penalty, penalties and aspirations, or
look-ahead checks that apply), the campaign JSON carries `ant_algorithm` and
the variant's knobs, and the pheromone dump carries `algorithm`, `tau_min`,
the Scratch/Persistent knobs, the Tabu knobs, and `ant_temporal_monitor`.
When the model declares temporal properties and the monitor is on, the
colony line also ends with `(temporal monitor: V violated, S satisfied)`
(and `, caps C` if a residual hit its growth cap); `--no-ant-monitor` leaves
that monitor off for the ants-without-monitor control.

The measurement is the reason the variants stay opt-in. On the 1000-state
fork benchmark behind §7.4 classic, MMAS, PACS, and GACS produce exactly
the same crashes, productive runs, and coverage, with and without the
T-suffix: the pair layer and the event deposits dominate the initial edge
values. On the 50-state readers-writers model, twenty seeds of eight
300-event runs with the T-suffix give 64.9 covered edges on average for
MMAS and 64.6 for classic, with a paired standard deviation of 18 edges:
ten wins, nine losses, and one tie, which is noise, not an improvement. A
zero floor and a 0.005 floor move the mean by less than one standard
error. The 32,252-state long-running pipeline is where the scale effect
shows: on the 17 December 2026 six-campaign screen at 120 seconds, seed 0
and ant seed 0, classic reached 7,970 markings and 9,033 edges in 106.6
CPU seconds, MMAS 8,115/9,205 in 107.9, PACS 8,063/9,145 in 107.0, GACS
6,020/6,925 in 108.0, the two-step forward view 7,207/8,110 in 107.7,
and GACS with one-step look-ahead 5,566/6,415 in 106.0. Every campaign
stopped on the time budget after 285 to 365 runs, and all six consumed
106.0 to 108.0 CPU seconds. MMAS is 1.8% ahead of classic in markings and
1.9% in edges, but at equal 356 runs its lead is only 0.2%, and most of
the final gap is nine extra runs. PACS is 1.2% ahead at the budget yet
identical to classic through 355 runs; its bonus changed its first choice
at run 356, and its final advantage is seven extra runs. GACS is 24.5%
below classic at the budget and 16.3% below at equal 304 runs, with 1,278
smoothing events. The forward view does not pay for its search: two-step
look-ahead is 9.6% below classic at the budget because it completes 15%
fewer runs, though 0.4% ahead at equal 303 runs; one-step look-ahead on
GACS is 7.5% below GACS at the budget and 3.1% below at equal 285 runs.

The clean 19 December 2026 rerun completed fewer runs per wall second
(classic 253 runs, 6,392/7,145 in 100.7 CPU seconds; MMAS 250 runs,
6,373/7,118 in 101.8) but reproduced the 17 December classic and MMAS
curves run for run through every complete run (252 and 249), so the
difference is host speed, not the rule. At equal 228 runs classic has
5,928/6,608, MMAS +0.47%, Scratch with q0=0 +0.37%, Scratch q0=0.3
-1.18%, Persistent q0=0 +0.54%, and Persistent q0=0.3 -2.06%. At equal
250 runs Persistent q0=0 is 6,356/7,102 against classic 6,349/7,095 and
MMAS 6,373/7,118, and its final 6,468/7,231 after 256 runs is mostly
three extra runs. Scratch and Persistent q0=0 stay within 0.6% of
classic and MMAS; the q0=0.3 greedy draw loses 1.6% to 3.0% against pure
sampling at equal runs, and the persistent pull adds no consistent edge
over Scratch. T-suffix 4 changes no choice in these short rows (identical
run for run through 227 to 243 complete runs), and the about 4,500 local
updates per run are visible in the JSON. All ten campaigns stopped on
the time budget after 228 to 256 runs. One seed is a sample, not a
ranking, so every variant remains an experiment rather than a new
default. The Tabu rule is likewise opt-in: its within-walk memory and
aspiration are implemented, while the equal-CPU benchmark that would decide
whether it beats classic or Scratch is still to run.

The colony steers through the **suggester**, the part that decides which
input the next run sends; `--seed N` seeds the run's random tie-breaks
(0 keeps the deterministic order; the same seed reproduces a campaign) and
`--ant-seed N` seeds the colony's walks. `--no-ants` switches the colony off,
leaving coverage-only guidance.

### 7.2 The T-suffix — (marking, T-suffix) pairs as a finer pheromone basis

Pheromones keyed by *marking* alone have a blind spot: all arrivals at one
situation are lumped together. A catastrophe suffered *via one route*
condemns that marking for *every* route. The T-suffix is the refinement —
Egge's text, verbatim:

> Yet another feature, which can be optionally on or off: To each marking, add a list of truncated traces, each of which is called a T-list, from which we arrived to the marking. The length of the list is N. By default, N is 4. The Nth element of the T-list is a mini-hash created from the current trace. The (marking, T-list) pairs are now the basis for pheromone generation instead of mere markings.

The quote keeps the word of its time; the feature is called **T-suffix**
since v0.0.2, and this manual uses that name (`journal.md` §27 records the
rename).

In plain words: every marking now remembers *how you got there* — not the
whole trace, but a small list of fingerprints of its recent steps. The
**T-suffix** of an arrival is that list; a **(marking, T-suffix) pair** is "this
situation, arrived at this way". Pheromones can then be kept per pair, so
learning becomes **route-sensitive**.

**The element of the list is the suffix cascade.** A run's trace is its
sequence of steps s_1, …, s_m, each hashed by `stepHashOf()` of the
transition that fired — the transition's label if it has one, else `"I:"` +
transition id for a silent internal step, hashed by FNV-1a (`stepHash`).
With `kTraceSeed` (0x5EED5EED) as the hash of an empty suffix, element k
after m steps is

    H_k(m) = mix(H_{k-1}(m-1), s_m)     for k = 1..N,     H_k(0) = kTraceSeed

where `mix` folds one step into a 32-bit carry: xor with the step, multiply
with 0x9E3779B9, xor-shift 15, multiply with 0x85EBCA6B, xor-shift 13,
multiply with 0xC2B2AE35, xor-shift 16 — a Murmur-style final avalanche,
written out so every platform and replay produces the same values. So
H_1(m) = mix(kTraceSeed, s_m) depends only on the last step, H_2(m) on the
last two, …, and H_N(m) is the mini-hash created from the current trace,
truncated to its last N steps — the Nth element of the T-suffix. Two arrivals
at a marking share the first j elements of their T-suffixes exactly when their
traces' last j steps agree. The recurrence lets one rolling pass per
arriving step maintain the whole list (`h_[i]` holds element i+1):

    carry = kTraceSeed
    for i in 0..len-1:
        older = h_[i]               // h_[i] held H_{i+1}(m-1)
        h_[i] = mix(carry, s_m)     // becomes H_{i+1}(m)
        carry = older               // H_{i+1}(m-1) is H_i(m-1) for the next i

One arriving step updates all N elements in O(N); pricing a candidate edge
extends the list by the edge's step — the same pass on a copy, O(N) per
candidate. At reset (a run's begin) all N elements are kTraceSeed, and a
trace shorter than an element's length hashes deterministically: with m
steps taken, element i+1 has been updated min(i+1, m) times and holds the
hash of the whole trace so far — the missing deeper history contributes
kTraceSeed, the hash of nothing. Entries at or beyond the configured length
stay kTraceSeed, so a pair key is determined by the length alone.

A concrete example from `drink-machine`. The marking `idle` can be reached
by two routes:

- trace A: `coin.insert`, `button.coffee`, `coffee.served`
- trace B: `coin.insert`, `button.tea`, `tea.served`

Element 1 hashes only the last step — `coffee.served` for A, `tea.served`
for B — so the two arrivals have *different* pairs even though the marking
is the same. Two arrivals whose traces end in the same steps share exactly
those elements of their lists.

What it changes mechanically: with the layer on (`--tsuffix N`, 0..8; 0 = off,
the default — Egge's "By default, N is 4" is `--tsuffix 4`), the session's
milestone and catastrophe deposits also land in a per-pair store under the
arrival pair — flat, capped at `tauMax`, the same amounts as the edge
deposits, evaporating with them, pruned when both channels fall to nothing.
The ants and the suggester weigh an edge under the pair of the arrival
context it would create, so a catastrophe suffered via one route repels only
that route. The edge channels stay exactly as they were: the pairs are a
finer layer *beside* them. And a continued campaign replays the recorded
steps over the same cascade, so the rebuilt pair keys match the live ones.

### 7.2.1 The P-tail — a shorter, nested suffix

The T-suffix is an exact-match key: two arrivals at a marking share a
lesson only if their whole N-element lists agree. When runs differ in their
early steps but share the recent ones, the full list treats them as
different situations and the lesson never transfers. The **P-tail**
("predecessor tail") is the truncation: `--ptail N` (1..8; bare `--ptail`
means 3) keeps the last N steps, and the store is *nested*. A deposit lands
under every suffix length 1..N, and a lookup takes the strongest match
among those lengths. A lesson learned under a five-step tail is therefore
still found by an arrival that shares only its last two steps; the shorter
the shared tail, the weaker the evidence, but the lesson is not lost.

The layer is off until `--ptail` or `--tsuffix` is given. The two describe
the same trace history and are mutually exclusive: a campaign that gives
both is a usage error. `--ptail` without a value means 3, so `--ptail` and
`--ptail 3` are the same. The JSON report carries `ptail`, and the
pheromone dump gives each pair's `length`. A continued campaign rebuilds the pairs at the same length;
`report --ptail N` must be given the campaign's value.

Which one to choose is a claim about how far back the cause lies. P-tail is
the better default when a run's exact prefix is noise and the recent steps
carry the lesson. T-suffix is better when the discriminating step is older
than N: if a good and a bad route share their last three steps and differ
only at step six, `--ptail 3` cannot separate them, while `--tsuffix 6`
(or a P-tail of at least six) can. The fork benchmark does not separate
them: `--tsuffix 4`, `--ptail 3` and `--ptail 4` each give 201 covered
edges for ten seeds, with the same two runs at 200 edges. The choice is
therefore a modelling decision, not a measured win on that model. A third
pair-store key, unrelated to the trace history, is the property suffix of
§7.2.2.

### 7.2.2 The property suffix — residual tuples as the pair key

A temporal residual is a canonical formula, not a trace. `--suffix-kind
trace|property` (default `trace`) therefore chooses what the pair store is
keyed on. `trace` is the historical T-suffix/P-tail layer above. `property`
keeps a separate property-pair store, keyed on

    (marking, normalized tuple of (property_index, stable residual id))

and ignores the trace suffix lengths. The property index keeps each
property's declared slot even when another slot is dropped, so two residuals
with the same id in different properties cannot collide. A stable id is the
canonical, process-independent serialization of the residual (for example
`r1:F(ATOM(1:q:1))`, or `r1:capped:` for a capped residual); it never uses
an intern-table pointer or a process-local pool index, so a live run and a
rebuilt report agree across processes.

**Normalization.** The tuple is rebuilt from the live residual vector by
`normalizeResidualTuple()`. Invalid residuals, definite constants (`TRUE`,
`FALSE`), and memoryless safety residuals (`G` with a propositional body)
are dropped; genuine pending residuals and both the ordinary and the capped
unknown stay (with distinct stable ids). An empty tuple is valid: a model
whose only property is `G NOT q` collapses its property-suffix key to the
marking alone and gains nothing from this layer. The property store is
independent of `--no-ant-monitor`: the suffix still carries its residual
context when the ants' predictive deposits are switched off.

**Use and caps.** `--suffix-kind property` cannot be combined with
`--tsuffix` or `--ptail`; giving both is a usage error. The layer is off by
default (`trace`), and with `--suffix-kind trace` the trace layer behaves
exactly as before, byte for byte. Under `property`, a real-run milestone,
catastrophe or sought-crash attract deposit also lands in the
property-pair store at the arrival marking and tuple, flat and capped at
`tauMax` like a trace pair. The property pair entries evaporate with the
same rates, are pruned when both channels fall below `10^{-4}`, and respect
the matured-target exception.
`--erase-pheromone TRANSITION` still wipes the transition's edge channels;
a property pair has no last-step component to match, so its entries are
left to evaporate. Ant walks and the suggester carry the same aligned
residual context, looking up the pair of the tuple the candidate arrival
would create. In a continued campaign or a `report` rebuild, the recorded
steps are walked again from the initial marking (including prelude and
interlude steps) so the rebuilt tuple keys match the live ones.

**Observing it.** The JSON report of `run` or `campaign` carries
`suffix_kind` (`"property"`) only when the property kind is selected; it is
absent for the default trace kind. The pheromone dump carries `suffix_kind` and the property pair rows in
its `pairs` array as `{"state": ..., "kind": "property",
"residuals": [{"property_index": I, "id": "..."}], "attract": ...,
"repel": ...}` (§10.5). A report rebuild gives it `report --suffix-kind
property` alongside the recorded log.

### 7.3 The carry-over — several rounds saved, merged, toned down, optionally aged

The feature as Egge phrased it (it arrived as a "Feature:" line; the
sentence itself is verbatim):

> Pheromones from several rounds are saved and merged (and toned down in the next one).

Three claims, each already true of a part of the tool, now true together:

- **Saved.** Every run of every round is appended to the run log (`--log
  FILE`) — not as pheromone state, but as *recordings*: the initial marking,
  the steps taken (or the live events), the outcome, the dumps. This closes
  an open item, quoted verbatim:

  > Persist pheromone, or rebuild it from the run log.

- **Merged.** A continued campaign replays all earlier rounds' runs. Their
  coverage merges immediately, and each recording's pheromone teaching is
  *rebuilt* onto the same edges and pairs — deposits accumulate, exactly as
  they did when the runs were live. Several rounds merge; nothing is
  averaged away.

- **Toned down.** Every deposit the rebuild lays — milestones,
  catastrophes, and the (marking, T-suffix) pairs alike — is scaled by
  `--restored-pheromones N` (0..100, default **50**). The reasoning:
  inherited knowledge is second-hand and possibly stale — the SUT may have
  changed since the earlier round — so a fresh round should weigh what it
  learns itself higher and keep exploring. `100` keeps the old full
  strength; `0` ignores the inherited teaching entirely. The factor applies
  *per deposit, before the ceiling*, so a much-marked edge still ends capped
  at the same ceiling while the single-visit marks around it fade. And it
  does **not compound** across rounds: the log stores recordings, not
  pheromone state, so every continuation re-derives the knowledge at log
  strength times the factor — a three-round-old run contributes exactly the
  same toned-down deposit as a one-round-old one.

Example with the pinned numbers: a rank-2 milestone deposits 1.5 × 2 = 3.0
live; rebuilt into a continued campaign at the default 50 % it deposits
1.5. Two restored runs of the same milestone merge to 1.5 + 1.5 = 3.0 —
merged as before, each toned down.

**Aging the merge.** The toned-down merge above freezes every deposit at its
rebuilt strength. If the earlier runs are many, or the SUT has moved on, the
old teaching should fade instead — but not everything should fade equally.
`--evaporate-restored-pheromones` (default **off**) lets the rebuilt
pheromone age once at every boundary between restored runs:

- The order is chronological. Before the second restored run is replayed,
  the teaching rebuilt from the first run ages once; before the third, the
  teaching of the first two ages once; and so on. The newest restored run
  therefore enters at full rebuilt strength, and an older run has faded by
  one step for every later restored run.
- The step is the colony's ordinary aging step: attract loses 10 %, repel
  2 %, and a saturated edge loses its attract. `--restored-pheromones N`
  still applies to every rebuilt deposit first; the merge aging is on top of
  that factor.
- **Matured findings are spared.** A target, error marking, deadlock or
  livelock whose phase is `satisfied` (§5) has reached its "visited N
  times" criterion. The pheromone deposits that lead into such a state —
  the incoming edge channels and the `(marking, T-suffix)` pair entries —
  do not evaporate. The direct way in keeps its lesson for later runs,
  while the weaker back-propagated traces behind it still age. Saturation
  is not evaporation: a saturated edge's attract is still wiped.
- **What is not matured.** A milestone is a transition reward, not a target
  with a visit count, so its attract ages normally unless it lies on the
  way into a state that is itself matured. A crash experiment
  that is still `seeking` is not `satisfied` either: its way in ages until
  the experiment resolves. An error marking, deadlock, livelock or
  intentional target marking is matured by its own policy count —
  `once`, `until_covered`/`target_hits`, or `avoid` (count 0). Plain,
  non-intentional target markings are idle states for the livelock
  analysis, not campaign targets, and are not spared.

With the switch off, the historical merge is unchanged: no aging happens
between restored runs. The switch concerns only the merge. It does not
change the live campaign's aging (`--evaporate-between-runs`, §7.4), and
`report` keeps rebuilding the log without it. If the model's static
analysis is enabled (`--no-analyze` is not given), a merge with this switch
runs it before the restored runs, so terminal livelocks already have their
target findings when maturation is checked.

**One channel or both.** The rebuilt teaching has two independent channels:
the good one (attract: milestones and sought targets) and the bad one
(repel: catastrophe lessons). `--merge-good-only` rebuilds only the good
channel; `--merge-bad-only` rebuilds only the bad one. The flags are mutually
exclusive and apply to both a continued `--log` and a `--reuse-log` from an
older specification (§8.9). The console's `Guidance` block names the choice
(`channels: good only (--merge-good-only)`), and the JSON report always
carries `merge_channels` (`good-and-bad`, `good-only`, or `bad-only`). The
off-target region is derived from the graph, not from the log, so it is
unaffected.

The choice is a strategy decision, not a correctness switch. After a SUT fix,
the old bad channel may describe crashes that no longer exist, so
`--merge-good-only` keeps the goals but drops the stale fears. After a noisy
goal history, `--merge-bad-only` keeps the crash lessons but drops the old
goals. A crash that is still `seeking` normally deposits attract on the way
back to its site; with `--merge-bad-only` that attract is left out, so the
same run falls through to the catastrophe repel and the bad channel still
learns to avoid the site.

**Erasing a fixed lesson.** The merge flags choose a channel; they cannot
remove one transition's lesson from a channel that is otherwise good. After a
bug fix, the old campaign's pheromone still pulls the ants toward the
repaired site, and the trace that led to the bug is exactly the context the
fix invalidates. `--erase-pheromone TRANSITION` (repeatable) is the surgical
form. It runs after every restored run has rebuilt the teaching, zeros the
attract and repel channels of every edge that transition fires, and drops
the `(marking, T-suffix)` pair entries whose most recent step is that
transition. The graph, the coverage, and the rest of the pheromone stay: the
way to the fixed site is re-learned, but the old coverage is not thrown
away. The console reports the counts, and the campaign log records the same
note. Use it on the fixed transition and on the trace leading to it; use
`--merge-bad-only` or `--merge-good-only` when a whole channel is suspect.
An erase is not validation: it removes a lesson, not a test result.

### 7.4 Evaporation — per suggestion or at the run boundary

The pheromone is not permanent. Every suggestion the tool makes ages the
colony once: the attract channel loses 10 %, the repel channel 2 %, and an
edge that is already saturated loses its attract outright. That is the
historical setting and it stays the default.

The rates themselves are switches: `--evaporation-attract R` and
`--evaporation-repel R`, each a fraction from 0 to 1, defaulting to 0.10 and
0.02. They apply to whichever schedule is in force, per suggestion or at the
run boundary. The console prints the effective pair beside the schedule
(`evaporation rates: attract 0.1, repel 0.02 per aging step`), and the JSON
carries them as `evaporation_attract` and `evaporation_repel`, so two
campaigns are comparable only when the pair agrees. A rate of 0 stops that
channel's aging; it does not switch the channel off, and saturation and the
matured-target exception still apply. Change a rate only as a hypothesis:
the shallow fork has a plateau, and the deep corridor shows where it ends.

The repel channel's 2 % is the one that matters for a lesson learned the
hard way: a catastrophe. Its half-life is about 34 suggestions. In a short
run that is plenty — the next run starts with the lesson still loud. In a
long run it is not: a run that makes 200 suggestions keeps only
0.98^200 ≈ 1.8 % of what the beginning of the run taught. The benchmark in
`tst_pheromone` (§12.1 repeats its numbers) makes this concrete: on the
1000-state diamond, six runs of 200 events crash the SUT **three** times and
cover 586 edges when the colony ages per suggestion; with
`--evaporate-between-runs` they crash **twice**, keep four runs productive
and cover **777** edges. At 400 events the same direction holds in all
three counts: per-suggestion aging gives three crashes, three long runs, and
1,185 edges; boundary aging gives two crashes, four long runs, and
1,568–1,573 edges. It is a contrast in crashes, productive runs, and
coverage, not the same edge counts.

A sweep of the rate itself (`journal.md` §31) finds the same outcome from
`--evaporation-repel 0.005` to `0.10` per suggestion on this benchmark: the
fork is reached only about five suggestions after the lesson is laid, so the
short interval survives even a fast decay, and the pair layer plus the safe
route's attract protect the choice twice. The per-suggestion default is on a
plateau for this shape, not on a cliff.

The plateau ends when the interval grows. A 200-step corridor to the same
fork (six runs of 500 events, the ring reduced to 200 positions to keep the
experiment cheap) gives per-suggestion aging **five** crashes, one long run,
and 500 edges, while boundary aging gives **two** crashes, two long runs,
and 605 edges. Running the same corridor with a four-times slower
per-suggestion repel rate (`--evaporation-repel 0.005` instead of 0.02)
recovers the boundary result exactly — two crashes, two long runs, 605 edges
— so the mechanism is retention, not the boundary rule itself.

That answers the long-run question. For the default per-suggestion schedule,
yes: a run that makes many suggestions needs a lower repel rate, because
retention over `n` suggestions is `(1 - rate)^n` and the default 2 % leaves
almost nothing of a lesson laid 1,500 suggestions earlier. For
`--evaporate-between-runs`, no: the aging happens once per run, so the
retention is 98 % regardless of the run's length. The trade-off moves to
staleness, which is why the default stays per-suggestion: at equal runs,
boundary aging was about 10 % behind vanilla on the repair-heavy
long-running model (§12.3). Lowering the rate would carry the same risk.
The question is not how long the run is but how far the decision is from
the deposit and how likely the lesson is to be wrong.

`--evaporate-between-runs` changes *when* the aging happens, not whether the
ants walk: at every suggestion the ants still walk and still inspect the
pheromone, but neither channel ages. Once a run has finished — its final
settle included, so every deposit has landed — the colony ages exactly
once. A run, however long, then costs the lesson one 2 % step instead of
one per suggestion.

Which one to use? The per-suggestion aging is right when the campaign is
made of many short runs: a lesson from run *k* reaches run *k+1* almost
undiminished anyway, and the quick decay keeps the colony responsive to a
changing SUT. The boundary aging is right when runs are long and the lesson
must survive from one run to the next — which is exactly the case the
benchmark measures. The automatic test
(`agingCanWaitForTheRunBoundary`, `tst_ants`) pins the mechanics: 200
walking iterations without aging leave a deposit at exactly its value, one
`age()` leaves exactly 98 % of it, and 200 per-suggestion agings leave
1.8 % — the arithmetic behind the difference above.

The flag is a campaign switch, not a model property, and `report` is not
affected: a rebuilt campaign lays the recorded deposits and does not
simulate the aging history of the live one (it never did).

---

## 8. Using the tool

This chapter assumes `eggembt` is on your `PATH`. How to build, test and
install it — prerequisites, `cmake --install`, platform notes, troubleshooting
— is the subject of `INSTALL.md`.

### 8.1 The commands

```
eggembt v0.4.9 - model-based testing with Petri-net specifications

Usage: eggembt <command> [options]

Commands:
  check MODEL      validate a model and show what it describes
  explore MODEL    explore the reachability graph: deadlocks, livelocks,
                   Graphviz output
  run MODEL        one test run against a system (an agent, or the built-in
                   simulator)
  campaign MODEL   test runs until everything explored is covered or a limit is
                   hit
  report MODEL     replay a run log, or one attempt, and show the coverage
                   reached so far; --campaign-log adds the diary, or shows it
                   alone
  logs URL         list the named run logs in a MariaDB database, or delete one
  campaign-log FILE  read the --log-file campaign diary, attempt by attempt
  diff OLD NEW     compare two specification versions and report what changed
  compare MODEL    mutual overlap of two run logs' coverage (Jaccard, CSV for
                   plots)
  export MODEL     write the model as standard PNML, with the eggembt extras as
                   comments
  import MODEL     convert PNML or JSON to the eggembt JSON model, ready for
                   annotation
  agent-sim MODEL  serve a simulated SUT over standard input/output (an agent
                   for 'run')
  version          print the version
  credits          print the credits
  help [COMMAND]   this text, or help for one command

Exit codes: 0 ok, 1 faults found (deviation, quiescence, livelock,
property_violated), 2 usage or
model error, 3 infrastructure problems (agent, connection), 4 coverage
incomplete (--require-complete).
```

Help text is wrapped to 79 columns. When standard output or standard error is
a terminal, every other human-readable line is folded at 79 columns too: the
fold keeps the original line as a unit, and each continuation is indented two
spaces beyond it. Machine-readable documents from `export` and `import`, and
the plug-in protocol on standard output, are never folded.

Exit codes (the help states them; they are exact):

| code | meaning |
|------|---------|
| 0 | ok |
| 1 | faults found — a run ended `deviation`, `quiescence`, `livelock`, or `property_violated` |
| 2 | usage or model error (bad arguments, a model that does not load) |
| 3 | infrastructure problems (agent, connection) |
| 4 | coverage incomplete, with `--require-complete` |

Note the split: `error_reached` and `sut_crashed` do **not** exit 1 by
themselves — those are situations the campaign *seeks* (declared errors,
post-mortems). The faults that fail the process are the ones where the SUT
contradicted the model or hung, or where it violated a temporal property
(§6.13).

### 8.2 Choosing the SUT

`eggembt run MODEL` and `eggembt campaign MODEL` need exactly one of:

- `--simulate` — the built-in simulated SUT, which conforms to the model.
  Start here: it proves the model end to end with no system at all.
- `--agent "CMD ARGS"` — start a program that speaks the protocol on
  stdin/stdout (a wrapper around your SUT; `examples/agents/ref_agent.cpp`
  is a worked C++ example — Egge's item, verbatim: "A reference agent shim
  for C++ SUTs." — and `eggembt agent-sim MODEL` serves the simulated SUT as
  such an agent).
- `--connect HOST:PORT` — connect to an agent that listens.
- `--listen [ADDR:]PORT` — wait for an agent to connect
  (`--accept-timeout SEC`, default 60).
- `--stdio` — speak the protocol on the tool's own stdin/stdout.

**The debugger as the agent.** `gdb-agent` (built on POSIX beside the tester)
is an agent whose instrumentation is gdb itself, not a wrapper's own reports.
It starts the SUT under gdb, maps the model's labels to breakpoints
(`--observe coffee.served=brew_coffee`), and turns each breakpoint stop into
an `Observed` event. `--observe` may be repeated for one label, so a function
and a source line that the optimiser kept apart are both set; a candidate
that does not resolve is a warning as long as another candidate for that
label did. `--command LABEL=GDB-COMMAND` adds a gdb command that runs at every
breakpoint hit of the label, in the order given: `print credit`,
`set var credit=42`, `bt`, and any other console command work. The SUT stays
stopped while they run, and their console output (gdb's stdout and stderr)
becomes the event's `note` in the run log; only then does the driver resume
the inferior. The commands may inspect or modify the SUT, so a breakpoint can
do more than observe. `--input coin=coin` writes a stimulus to the SUT's
terminal (a pty), and `--stdout-events` reports the SUT's own lines as events.
A signal stop becomes a `Died` event. Its label names the signal and gdb's
meaning ("SIGSEGV (Segmentation fault)"), so the run's outcome detail, the
console report, the JSON report, and the run log all say what kind of crash
it was. The event also carries a machine-readable `crash_kind` — `segfault`,
`abort`, `bus-error`, `illegal-instruction`, `floating-point-exception`,
`bad-system-call`, `signal`, `normal-exit`, or `other` — so a JSON consumer
groups deaths without parsing the label; the console puts the kind in
brackets after the outcome. The event's note keeps the stop record:
reason, signal, meaning, core field, exit code, and breakpoint number when
present. An agent that does not classify its deaths leaves the field empty.
A normal exit and an exit by signal are reported as different deaths, and any
stop reason the agent does not otherwise recognise still becomes a `Died`
event instead of leaving the session waiting. The post-mortem is collected
with gdb: the stack
(`-stack-list-frames`) plus a real core file (`gcore`) that gdb can reopen.
Nothing is added to the SUT's source, and the
SUT may be optimised: function-entry breakpoints survive optimisation best,
while a fully inlined function may have no breakpoint location at all. gdb
must be installed and must be allowed to trace its own child (a parent does
not need the `ptrace_scope` relaxation that attaching to an unrelated process
would). A debugger-driven run is slower than an instrumented one. The worked
demo is `examples/gdb`: an `-O2 -g` coffee machine with a real segfault.

A plug-in may also offer **synchronized events**: it advertises the capability
in its hello (`"sync": true`), and when a run is synchronized it holds the SUT
at a marked event until the tracker acknowledges it. `--simulate` and
`eggembt agent-sim` can do this; an agent that cannot keeps the run
unsynchronized, and the run notes why. The model marks the events with
`"sync": true` and the campaign opts in with `--sync-events` (§2.3, §8.3).

A plug-in may also restrict the **initial markings** it can realise: its
hello lists their names (`"initials": ["start", "drivein-start"]`). The
tracker then rotates only over the listed markings; an explicit `--initial`
the plug-in does not list aborts the run and names what the plug-in does
offer, instead of starting the SUT in the wrong state. An agent that omits
the field is asked for every initial marking, exactly as before. The
capability matters most for a wrapper that can only start its SUT one way:
without it, the model's other initial markings would be a promise the
wrapper silently breaks.

**What a plug-in must contain.** An agent is a process that speaks the line
protocol in `docs/PLUGIN_PROTOCOL.md`: it sends `hello`; answers `start_run`
with `run_started`; acknowledges every `stimulate` with a `stimulated`
event; reports everything the SUT does that the model names as `observed`
events, in capture order; sends one `quiescent` event after the run's
silence timeout; sends exactly one `Died` if the SUT dies on its own; answers
`post_mortem`; and cleans up on `stop_run`/`shutdown`.
`examples/agents/ref_agent.cpp` is a complete worked wrapper around a
hand-written coffee machine (built on the generic `AgentServer`), and
`eggembt agent-sim MODEL` serves the built-in simulator behind the same
protocol. In-process plug-ins implement `ISutPlugin`
(`src/engine/SutPlugin.h`) instead. The protocol document's §5 is the
author's checklist.

**Missing or extra events.** The tracker treats a missing report and an
unexpected report differently. The full table is in
`docs/PLUGIN_PROTOCOL.md` §3, under "Missing or extra messages"; in short:

| the plug-in ... | the tracker ... |
|---|---|
| never answers `start_run` | aborts the run ("did not answer start_run in time") |
| never acknowledges a `stimulate` | aborts after `--ack-timeout` (default 5 s) |
| reports neither output nor quiescence while output is due | aborts after `--idle-timeout` (default 10 s) |
| reports quiescence although every possible state requires output | ends as `deviation`: "no output arrived ..." |
| reports an unknown or disabled observed event | ends as `deviation`, naming the expected labels |
| reports an unsolicited or duplicate stimulated event | ignores it as preempted; the belief is unchanged and the run continues |
| reports an extra quiescent event | narrows the belief to the quiet states; if they are all dead ends, the run is in `quiescence` |
| lets the SUT die without a `Died` event | a closed transport is a fault; otherwise the silence trips the idle timeout |
| never answers `post_mortem` | waits 60 s, records the failure; a snapshot run continues without a dump, a crash request still ends the run |
| reports events of an older run or after `stop_run` | drops them |
| floods the event queue | aborts the run ("event queue overflow: events were lost") |
| sends unknown fields | ignores them (the protocol may grow) |
| sends an unknown message type | treats it as a fault and aborts |

### 8.3 The options, with their defaults

Campaign shape:

| option | default | meaning |
|--------|---------|---------|
| `--max-runs N` | 20 (campaign), 1 (run) | runs per campaign; `eggembt run` accepts only 1 and points to `eggembt campaign` otherwise |
| `--max-markings N` | 0 (off) | stop after N newly covered markings in this campaign; the run that crosses the cap is kept (§8.5) |
| `--max-events N` | 10000 | events per run; reaching it ends the run normally and marks it stopped ("run length limit", §8.5, §12.10) |
| `--threshold N` | 1 | visits after which a state/edge counts as covered |
| `--initial NAME` | all | start only from this initial marking; repeatable |
| `--seed N` | 0 | seed for random tie-breaks; 0 = deterministic order; same seed reproduces a campaign |
| `--no-analyze` | off | skip the static analysis of the model |
| `--max-states N` | 1000000 | limit of the reachability graph (§3.3); not a marking cap, use `--max-markings` for that |
| `--budget DURATION` | 0 (no limit) | wall-clock budget for the whole campaign: a bare number is seconds, or use `ms`, `s`, `m`, `h` (`500ms`, `90s`, `10m`, `2h`); the campaign stops there as a normal stop (§8.5) |
| `--sync-events` | off | hold the SUT at the model's `"sync"` events until the tracker has handled and acknowledged them (§2.3); needs a plug-in that can acknowledge |
| `--hunt-rare` | off | hunt the transitions the model marks `"rare"`: they outrank every other goal, an enabled rare move gets its `wait-for` as a dwell, and the campaign stays incomplete while one is unseen with attempts left (§8.5) |

Timing:

| option | default | meaning |
|--------|---------|---------|
| `--quiescence MS` | 500 | silence before the agent reports quiescence (§6.5) |
| `--transition-quiescence TRANSITION=MS` | off | a longer local wait for one slow transition: hold the SUT's quiescence report until MS has passed since the last event; repeatable, 1–3600000 (§6.5) |
| `--poll MS` | 20 | the longest idle wait for events per loop; an arriving event wakes it at once, so a lower value only rechecks the loop's own timers sooner (§8.5) |
| `--idle-timeout MS` | 10000 | abort if the SUT is silent while it owes output |
| `--ack-timeout MS` | 5000 | abort if an input is never acknowledged |
| `--livelock-timeout MS` | 0 (off) | run-time livelock detection window (§6.6) |
| `--livelock-min-events N` | 3 | events required inside that window |
| `--hook-timeout S` | 60 | seconds a synchronous command hook may run before it is killed (§9); 1–3600 |

Policies and post-mortems:

| option | default | meaning |
|--------|---------|---------|
| `--deadlock-policy P` | once | `until_covered` \| `once` \| `avoid` — how a static deadlock is treated: seek it until covered / seek it once / never seek it and treat it as a catastrophe from the start |
| `--livelock-policy P` | once | same for static livelocks |
| `--satisfied-target-policy P` | veto | what a satisfied target means to the suggester: `veto` refuses moves into it and plans around it, `penalise` allows it but keeps the hazard penalty, `ignore` treats it as an ordinary state (§8.5) |
| `--dump-on-deviation M` | none | post-mortem on a deviation: `none` \| `snapshot` \| `crash` |
| `--dump-on-quiescence M` | none | … on run-time quiescence; `--dump-on-deadlock` is an accepted alias |
| `--dump-on-livelock M` | none | … on a run-time livelock |
| `--crash-level L` | 0.95 | credibility for "certain deterministic" crash predictions (§6.11); 0.5–1.0 |
| `--crash-attempts N` | 6 | give-up budget of the crash experiment for crashes nobody predicted (§6.11) |

Guidance (the ant colony, §7):

| option | default | meaning |
|--------|---------|---------|
| `--no-ants` | off | switch the colony off |
| `--no-ant-monitor` | off | let the ants ignore temporal properties; the default carries the residuals and deposits definite predictions; independent of the property suffix, coverage and suggester switches (§6.13) |
| `--property-coverage` | off | record and aggregate per-property real-run residual coverage, vacuity and response antecedents, and count `(edge, residual)` real and virtual pairs for Scratch/Persistent novelty (§6.13) |
| `--suggest-property-goals` | off | let the suggester treat accepting temporal product states as goals; lazy and bounded per query at 4096 product states, falling back to marking-only distance on cap (§6.13) |
| `--suffix-kind K` | trace | pair-store key kind: `trace` (the T-suffix/P-tail history) or `property` (normalized stable temporal residual ids); `property` needs no `--tsuffix`/`--ptail` and is incompatible with them (§7.2.2) |
| `--ant-seed N` | 1 | seed of the colony's walks |
| `--ant-algorithm A` | classic | `classic` \| `mmas` \| `pacs` \| `gacs` \| `scratch` \| `persistent` \| `tabu`; MMAS starts the attractive channel at `tauMax` and keeps it above the floor, PACS adds a population of elite walks, GACS adds a candidate list, adaptive deposits and stagnation smoothing, Scratch/Persistent use count-based novelty and a local update, Tabu adds a recent-edge memory and aspiration to input choices (§7.1) |
| `--mmas-tau-min-ratio R` | 0.05 | the MMAS/GACS floor as a fraction of `tauMax`, 0–1 (§7.1) |
| `--xi R` | 0.1 | Scratch/Persistent local-update rate toward `a0`, 0–1 (§7.1) |
| `--a0 R` | 0 | Scratch/Persistent baseline the local update pulls the attractive channel toward, 0–100 (§7.1) |
| `--q0 R` | 0.3 | Scratch/Persistent probability of greedy exploitation on an input edge, 0–1; 0 is pure sampling (§7.1) |
| `--kappa R` | 1.0 | Scratch/Persistent novelty exponent, 0–100 (§7.1) |
| `--eta R` | 0.5 | Scratch/Persistent weight of virtual ant visits relative to real coverage in the novelty, 0–100 (§7.1) |
| `--tabu-tenure N` | 5 | Tabu recent-edge memory length per ant; 0 disables the memory, 0–1000000 (§7.1) |
| `--tabu-penalty R` | 0.15 | Tabu weight multiplier for a remembered non-aspiring input edge, 0–1; 0 is a hard ban, 1 switches the penalty off (§7.1) |
| `--ant-population N` | 10 | PACS/GACS elite walks; 1–10000 (§7.1) |
| `--gacs-candidates N` | 25 | GACS's candidate-list size at a branching marking; 0 disables it (§7.1) |
| `--gacs-stagnation N` | 15 | non-improving GACS iterations before smoothing (§7.1) |
| `--gacs-smoothing R` | 0.3 | GACS's smoothing fraction toward `tauMax`, 0–1 (§7.1) |
| `--lookahead N` | 0 (off) | steps of forward view per choice; 0–8 (§7.1) |
| `--unexplored-attraction N` | 1, or the model's `strategy.frontier_deposit` | the ants' deposit on an unexplored marking or an uncovered edge; 0–1000, higher values push the campaign toward the unresolved frontier (§7.1) |
| `--target-attraction N` | 2.0 | the ants' deposit when they reach a still-sought target; 0–1000, capped at `tauMax` like every deposit (§7.1, §12.1) |
| `--flat-catastrophe` | off | catastrophe deposits stay flat instead of growing with the way in |
| `--tsuffix N` | 0 (off) | the (marking, T-suffix) pair layer; list length 0..8; mutually exclusive with `--ptail` and `--suffix-kind property` (§7.2) |
| `--ptail N` | 3 when given | the (marking, P-tail) pair layer: learn under every suffix length 1..N; 1..8, mutually exclusive with `--tsuffix` and `--suffix-kind property`; the layer is off until either trace flag is given (§7.2.1) |
| `--restored-pheromones N` | 50 | percent of the earlier rounds' pheromone strength a continued campaign starts with (§7.3) |
| `--evaporate-restored-pheromones` | off | age the rebuilt teaching once between restored runs; deposits into matured targets and errors are spared (§7.3) |
| `--goal-priority P` | the model's `strategy.goals`, else balanced | `balanced` \| `targets` \| `coverage` — whether targets and milestones or fresh coverage should win (§8.5) |
| `--error-priority P` | the model's `strategy.errors`, else balanced | `balanced` \| `seek` \| `avoid` — how much risk on the way into an error is accepted and how hard a satisfied error is avoided (§8.5) |
| `--evaporation-attract R` | 0.10 | fraction of the attract channel lost per aging step, 0–1 (§7.4) |
| `--evaporation-repel R` | 0.02 | the same for the repel channel; lower keeps a lesson longer, and keeps a stale lesson longer (§7.4) |
| `--evaporate-between-runs` | off | the ants still walk at every suggestion, but the pheromone ages once per finished run instead of at every suggestion (§7.4) |
| `--merge-good-only` | off | a merge rebuilds only the good channel (milestones and sought targets), not the catastrophe repel (§7.3, §8.9) |
| `--merge-bad-only` | off | a merge rebuilds only the bad channel (the catastrophe repel), not the good channel (§7.3, §8.9) |
| `--erase-pheromone TRANSITION` | off | after `--log` or `--reuse-log` rebuilds the teaching, erase the transition's edge channels and pair entries; repeatable (§7.3, §8.9) |

Specification evolution (§8.9):

| option | meaning |
|--------|---------|
| `--previous OLD` | compare MODEL with the older specification OLD before testing, and print what changed |
| `--reuse-log FILE` | with `--previous`, replay the runs of FILE (recorded against OLD) and reuse their pheromone where a run still fits MODEL; coverage is not inherited; `--restored-pheromones` sets the carry-over strength |

Campaign record (§8.8):

| option | meaning |
|--------|---------|
| `--log-file FILE` | append a campaign-log entry per run and per campaign to FILE (JSON Lines); overrides the model's `log_file` |
| `--log-note TEXT` | add TEXT to the campaign-log header and campaign entry, and to the `notes` array of `--json`; repeatable |

Output:

| option | meaning |
|--------|---------|
| `--log FILE` | append every run to FILE; if it exists, continue from it and start a new attempt (§4). FILE may be a `mariadb://` URL (below) |
| `--json FILE` | write a machine-readable report |
| `--edge-channel-saturation-detection T...` | watch the incoming edges of the named transitions and report how many reached the attract cap, the repel cap, or both (§12.1) |
| `--coverage-elements` | add every known state and edge with its hit counts to `--json` (§10.5) |
| `--dump-pheromone FILE` | write the colony's pheromone — per edge and per pair (T-suffix/P-tail, or property residual tuple) — as JSON (§10.5) |
| `--require-complete` | exit 4 if coverage is not complete |
| `--quiet` | only the final report |
| `--no-color` | plain text |

A run log is a file or a **named log in a MariaDB database**. The same URL
works with `run --log`, `report --log`, `compare`, `--reuse-log`, and the
`logs` maintenance command:

    mariadb://[user[:password]@]host[:port]/database[/log][?socket=PATH]

The database is required; the log name defaults to `default`. `?socket=PATH`
selects a Unix socket instead of a TCP connection, which is how a private
server without a fixed port is reached. `run` and `campaign` create the tables
(`eggembt_logs`, `eggembt_sessions`, `eggembt_runs`, and
`eggembt_transitions`) and the named log on first use, and refuse a log
recorded for a different model, exactly as they refuse a file. Each run is one
row with its attempt, initial marking, outcome, detail, note, crash
attribution, crash kind, note-truncation flag, timestamp, and the full run
JSON, so the questions a project asks in SQL ("which runs crashed?", "which
spec version?", "which kind of crash?") are answerable without parsing the
JSON. The schema grows in place through a version ladder: the writer migrates
an older database forward with `ALTER TABLE ... ADD COLUMN IF NOT EXISTS` and
`CREATE TABLE IF NOT EXISTS`, then stamps every log with the version it has
just written. Version 1 covers the v0.1.5 split and crash-kind columns, the
v0.1.8 attempt and session table, and the v0.2.0 quiescence columns; version 2
adds `eggembt_runs.note_truncated`. The `eggembt_logs.schema_version` marker
names the layout this binary writes (currently 2). A reader accepts an older
version and falls back to the old shape; a database that records a larger
number was written by a newer eggembt and is refused before any statement
touches it, with the advice to upgrade eggembt; a table without the marker is
the pre-versioning layout (version 0) and is migrated by the next writer. No
migration drops data. A password is redacted from every message, and without
libmariadb the URL is refused with a clear message while files work
unchanged.

**Attempts in the run log.** Every invocation that opens a log starts a new
**attempt** — one campaign's span in the file — with a `session` line naming
the attempt, the time, the tool version, the quiescence timer, and the command
line. Every run names its attempt. The numbers are file-local and count from
1 in reading order; a run log written before the marker has no session line
and reads as attempt 1. A second header (a concatenated log) or a change of
the recorded number also starts a new attempt, so a combined log is a
supported input instead of a damaged one. `report` replays every attempt by
default; `--attempt N` replays only one and says so when the log has no such
attempt. In MariaDB the sessions are rows in `eggembt_sessions`, and
`eggembt_runs.attempt` carries the number; a database from before the table
reads as one attempt.

**Quiescence calibration.** The session line also keeps the campaign's
`--quiescence` timer (MariaDB: `eggembt_sessions.quiescence_ms`). `report`
finds each attempt's longest measured interval — end-to-end when the run
recorded it, otherwise the event-to-event upper bound of an older log — and
warns when it exceeds the timer:

    warning  attempt 1: 999 ms on 'serve_coffee' exceeds the 1 ms quiescence
             a silence longer than the timer can be a false quiescence

The JSON report carries the same data in `quiescence_checks`, one object per
checked attempt with `quiescence_ms`, `max_interval_ms`, the transition, the
interval kind, and `exceeds`. An attempt without a recorded timer, or one
without any measured interval, is left out, so old logs stay quiet.

**Transition statistics.** Every certainly credited transition visit is
recorded with three intervals. The first is the event interval that carried
it: the time between the previous event and the event that identified the
step. It includes transport, scheduling, and the timer grain, so it is an
upper bound on the firing time rather than a profiler sample. The second is
the **input-to-output** interval: from the agent's capture of the input's
acknowledgement to its capture of the output that identified the step, so it
excludes the tester-to-agent and agent-to-tester transport but keeps the
SUT's own time. The third is **end-to-end**: from the tester's send of the
input to its processing of the identifying event, so it includes both
transports and the scheduling around them. Each interval has its own
measured flag: the first needs two agent events, the second needs an
accepted input immediately before the output, and the third also needs the
tester's send time. A spontaneous output therefore has no split intervals,
and a replay has no end-to-end one. Visits that were credited without a
clock (the first event of a run, a settle, a replay) are stored with
`measured: false` and excluded from the averages. The run log keeps the
per-visit list in `timings`; the database aggregates it into one
`eggembt_transitions` row per run and transition with visits and the
count, total, minimum, and maximum of each interval. A weekly report is a
`GROUP BY` over that table; `eggembt logs URL --transitions` prints the same
sums without SQL (a log in the URL limits them to that log, a URL without
one sums every log in the database), and `eggembt report MODEL --log FILE
--transitions` does the same from a file log's `timings`, so no database is
needed. The console table keeps the upper bound as its first table and adds
the two split means in a second, "Timing split" table. A third table gives
the distribution of the same event-to-event intervals: the nearest-rank
`p50`, `p90`, and `p99`, with the number of timed visits. A mean can hide a
bimodal SUT — a fast path and a timeout path can average to the same number
as an evenly slow one — while the percentiles show the tail. Read p99 with
its sample count, because over five visits it is the maximum, not a tail
estimate. The file log computes the percentiles from its raw `timings`; the
MariaDB backend reads the stored run JSON for the same reason, since the
`eggembt_transitions` row keeps only one aggregate per run. `--json FILE`
writes the numbers for scripts.

**A window on the report.** `--since DATE` and `--until DATE` cut the
transition table to a stretch of campaigns, which is the weekly-report
question. A run record has no timestamp of its own; the window selects
whole attempts by the UTC start recorded on the session line. A date alone
names the whole day: `--since 2026-12-01` starts at 00:00:00 and
`--until 2026-12-07` ends at 23:59:59. The console prints a `Transition
window` line with the runs kept, outside the window, and undated; the JSON
adds `transition_window`. A log without a session line cannot be placed in a
window, so its runs are excluded and counted as undated, never silently
included.

**Maintenance without SQL.** `eggembt logs URL [--delete [--dry-run] |
--transitions] [--json FILE]` lists the named logs and keeps the client out of
the daily loop. Without a log in the URL it shows every log in the database
with its run count, creation time, and graph fingerprint; a log in the URL
narrows the listing to that one. `--delete` removes the log named in the URL
and, through the schema's `ON DELETE CASCADE`, every run and transition row
stored in it. The log must be named explicitly: a URL that merely omits the
log would mean `default`, and that is refused, so a typo cannot delete the
wrong log. `--delete --dry-run` prints what would be removed — the log, its
database, and its run count — and stops before the delete, so a script can
show the target to a person first; `--dry-run` without `--delete` is refused.
`--transitions` switches the view to the visit and duration statistics, and
`--since`/`--until` cut them to a session-start window (§10.5). `--json FILE`
writes the listing, the statistics, or the deleted name and its run count,
for scripts; a dry run writes `"dry_run":true` with `log` and `runs` instead
of `deleted`.

Inspection (`report` only; §10.5):

| option | meaning |
|--------|---------|
| `--attempt N` | replay only attempt N of the run log; N counts from the oldest (§8.3) |
| `--runs` | print every run's recorded steps (a long run keeps its last 20) |
| `--trace N` | print run N's recorded steps in full; N counts from 1 |
| `--trace-to-error` | print each run to its first error, else all steps |
| `--campaign-log FILE` | add the campaign-log view (§8.8) below the replay; with no `--log`, show only the diary |
| `--since DATE`, `--until DATE` | with `--transitions`, keep the attempts whose session line started in the window; DATE is `YYYY-MM-DD` or `YYYY-MM-DDTHH:MM:SS` in UTC (§10.5) |
| `--dot FILE` | write the reachability graph for Graphviz, coloured by the coverage reached |
| `--net-dot FILE` | write the Petri net itself for Graphviz, coloured by which places and transitions the campaign reached |
| `--net-coverage FILE` | write the same counts as JSON: every place with its visits and every transition with its hits (§10.5) |
| `--tsuffix N` | rebuild the trace pair store at the campaign's `--tsuffix`, so `--dump-pheromone` can show it |
| `--ptail N` | rebuild the trace pair store at the campaign's `--ptail` (default 3 when given) |
| `--suffix-kind K` | rebuild `property` pair rows instead of `trace` pairs; give the campaign's choice (§7.2.2) |
| `--ant-algorithm A` | rebuild the edge channels with the campaign's trail rule (`classic`, `mmas`, `pacs`, `gacs`, `scratch`, `persistent` or `tabu`) |
| `--mmas-tau-min-ratio R` | the MMAS floor used by that rebuild, 0–1 |
| `--property-coverage` | rebuild the colony with the campaign's residual-coverage switch (including `(edge, residual)` pair counts); recorded per-run coverage replays regardless (§6.13) |

`report` also accepts `--coverage-elements` and `--dump-pheromone` from the
output table above — the same switches, applied to the rebuilt campaign.

Simulator options (`--simulate` only): `--sim-seed N` (default 1), 
`--sim-weight ID=W` (weight of the SUT's own transition ID, 0 = never),
`--sim-ack-delay MS`, `--sim-step-delay MS` (default 1),
`--sim-deviate-after N` with `--sim-deviation-label L` (make the simulated
SUT misbehave — §6.4's sample used exactly this), `--sim-crash-after N`
(the simulated SUT dies after N events, wherever it is — a crash nobody
predicted, §6.11; predicted stimuli crash it as the model says),
`--sim-no-snapshot`, `--sim-no-crash`.

### 8.4 A workflow that works

1. **Check the model.** `eggembt check examples/drink-machine.json` — fix the
   warnings before testing (§3.2, §6.1).
2. **Declare the record.** Put `"spec_version"` and `"sut_version"` in the
   model, and `"log_file"` if the campaign log should live next to the
   specification (§2.3, §8.8). A result without them is hard to tie to a
   revision later.
3. **Prove it against the simulator.** `eggembt campaign
   examples/drink-machine.json --simulate --quiescence 40` — a model that
   cannot complete against its own simulation will not complete against the
   real SUT. Use `eggembt run` when one run is the question.
4. **Point at the real system.** Wrap it in an agent (or connect to one) and
   swap `--simulate` for `--agent`/`--connect`/`--listen`. Keep the same
   model.
5. **Keep a run log and a campaign log.** `--log runs.log` saves every run;
   the next invocation continues from it (merged and toned down, §7.3). The
   campaign log (`--log-file`, or the model's `log_file`) is the compact
   management record; `--log-note` attaches a phase or a decision (§8.8).
   Inspect the run log with `eggembt report`, and compare two logs' coverage
   with `eggembt compare` (Jaccard overlap, §10.6; `--csv` for plots).
6. **When the specification changes, compare before reusing.** `eggembt diff
   OLD NEW` shows what changed; `run NEW --previous OLD --reuse-log LOG`
   reuses only the old runs that still replay (§8.9). A label change is a
   semantic claim, not a structural one.
7. **Look at what happened.** `report --runs` lists every run's steps,
   `--trace N` one run in full, `--transitions` sums each transition's visits
   and firing intervals from the file log, `--dot` draws the graph coloured
   by the coverage, `--dump-pheromone` shows what the ants learned, and
   `--campaign-log` adds the diary (§10.5).

`eggembt report MODEL --log FILE` replays a log and shows coverage plus
**backtraces** (§10.3); `--transitions` adds the transition statistics
without a database (§8.3); `eggembt compare MODEL LOG_A LOG_B` shows how much
two campaigns covered the same things. `report MODEL --campaign-log FILE`
shows the diary alone; with both logs, it follows the replay without feeding
the rebuilt steps.

### 8.5 Declaring what matters: the strategy and the budget

A campaign is always a compromise: chase the still-sought error, or cover
the fresh edge next door? Re-test the crash (the report matters), or stay
away from it (the SUT is gone)? The model can state its preference, and the
command line can overrule it.

**The strategy in the model.** A root-level object, beside `"places"` and
`"markings"`:

```json
"strategy": {"goals": "targets", "errors": "seek", "frontier_deposit": 2.5}
```

All keys are optional; a missing key means `balanced`, or the built-in
frontier deposit. `check` prints the
model's values (`strategy: goals targets, errors seek`), the campaign's
`Guidance` block names the effective ones, and the JSON carries them (§10.2).

`goals` decides what the suggester treats as the goal, and what the ants
deposit for:

| value | what changes |
|-------|--------------|
| `balanced` | the historical weights: targets and fresh coverage close together |
| `targets` | targets and milestones matter more than fresh coverage: a fresh transition costs 2 extra steps, a fresh edge 4, an unexplored state 8; target and milestone deposits are 1.5 × louder |
| `coverage` | fresh behaviour before targets: a still-sought target costs 4 extra steps, while a fresh edge costs nothing extra and an unexplored state 1 |

`errors` decides how much risk on the way is accepted, and how hard an
already satisfied error is avoided:

| value | what changes |
|-------|--------------|
| `balanced` | the historical caution: risk weight 2, hazard weight 20 |
| `seek` | reach the error first; accept a less robust input (risk weight 1) and a known hazard (hazard weight 10) |
| `avoid` | demand robustness (risk weight 5) and punish a known way into a satisfied error much harder (hazard weight 40) |

The two halves are independent: `"goals": "coverage", "errors": "avoid"` is
"cover new behaviour, but do not get near a known error". The command line
overrides one half at a time, so on such a model `--error-priority seek`
changes the errors and keeps the coverage goal priority, while
`--goal-priority targets` changes the goals and keeps the avoidance. Both
can be given:

```
eggembt campaign model.json --simulate --goal-priority targets --error-priority seek
```

`frontier_deposit` is the third key: a number 0–1000 that becomes the default
for `--unexplored-attraction`, the ants' deposit on an unresolved frontier
(§7.1). It belongs to the model because the useful frontier pressure depends
on the model's shape; the command line still wins when both are given.

The strategy is advice about *how* to test, not a property of the SUT. It is
not part of the PNML standard; the export writes it into the annotation
block (§8.6).

**The phase veto.** Every target has two phases (§5): `seeking` until it
has been reached often enough, then `satisfied`. A satisfied target's states
are `forbidden` in the reachability graph: the suggester normally never
chooses a move into one, plans never pass through one, and a candidate that
leads there from only some of the possible states pays the `hazard` fraction
in its score. `--satisfied-target-policy` changes only that reaction:

| value | what the suggester does |
|-------|-------------------------|
| `veto` (default) | refuses every move whose every possible effect enters a satisfied target; plans route around them |
| `penalise` | allows the move and the plan, but still counts the entry as hazard (20 steps at `balanced`, 10 at `seek`, 40 at `avoid`) |
| `ignore` | allows the move and the plan, and does not count the hazard |

This is useful when a satisfied error marking blocks the only corridor to
behaviour that is still uncovered: `penalise` lets the campaign pay a run
for the passage instead of giving up on what lies behind it. The phase
transition itself is unchanged, and so are the outcomes: a run that reaches
a satisfied error marking still ends as `error_reached`, a run still ends in
`quiescence` at a model deadlock, and an intentional target still ends the
campaign. The
switch says whether the suggester may *choose* the move, not what happens
afterwards. The default is the historical, safest behaviour.

**The rare hunt.** Some SUT behaviour happens only rarely, and random
testing would need an unreasonable number of runs to see it. The model can
mark such a transition `"rare"` (§2.3), and `--hunt-rare` makes the campaign
spend itself on it:

```
eggembt campaign model.json --agent "..." --hunt-rare
```

The marker takes three numbers: `p` (reported, not used), `attempts` (the
campaign's attempt budget) and `wait-for` (milliseconds). `"rare": true` uses
0.001, 100, and 0; `"rare": false` is no marker; an object may set any subset.
A rare transition must be visible, so it cannot be an untraced internal
step.

With the switch on, an unseen rare transition with attempts left is a goal
above every other goal. The *enabling state* is the goal, not the edge: for a
move of the SUT the tester cannot take the edge, so being where the move is
enabled is what gives it a chance. When the suggester says `dwell`, the
campaign stays at that state for `wait-for` and leaves the SUT alone. Any
real event (`Observed` or `Died`) ends the dwell early because the state
moved on; a `Quiescent` report is not an event and does not end it. The idle
timeout is suspended during the dwell — the silence is deliberate — but the
wall-clock budget and a stop request still apply. A controllable rare input
is handled like any other input, except that it is sent only after the
`wait-for` has elapsed.

Every dwell is one attempt, even several dwells inside one run. A
controllable rare input sent without a dwell (`wait-for` 0) is one attempt
when it is sent. A rare move of the SUT with `wait-for` 0 produces a plain
wait — stay put and listen — which spends no attempt and is bounded by the
idle timeout and the run limits. The attempt budget is campaign-scoped and
is not written to the run log: a campaign continued from a log restores
which transitions were seen, but starts the attempt budget fresh.

Rare goals outrank coverage, so the campaign does not call itself complete
while a rare transition is unseen and still has attempts. The hard limits
remain hard: `--max-runs`, `--max-markings`, `--max-events`,
`--max-states`, and `--budget`. When a run, marking, or wall-clock cap cuts
the hunt short, the stop reason says so:

```
run limit reached; rare transitions still unseen
marking limit reached; rare transitions still unseen
time budget reached; rare transitions still unseen
```

When the attempt budget is spent and the transition is still unseen, the
hunt gives up as the model allowed and the campaign may end `coverage
complete`. `--require-complete` treats a still-pending rare transition as
incomplete. The console `Guidance` block and the JSON report show the
counts and whether hunting is on (§10.1, §10.2).

**The wall-clock budget.** `--budget DURATION` bounds the whole campaign in
wall-clock time, not per run:

```
eggembt campaign model.json --agent "..." --budget 10m
```

A bare number is seconds; `ms`, `s`, `m`, and `h` are accepted. The value must
be positive and at most 30 days. The deadline is checked between runs and at
every turn of a running run, so a long run stops soon after the deadline
rather than after its event budget. The run that meets the deadline ends as
an ordinary
`completed` run with the detail `campaign time budget reached` and
`"budget_reached": true` in the JSON; the campaign's `stop_reason` becomes
`time budget reached`.

A budget is planning, not a fault: the exit code stays the one the campaign
would otherwise have (in particular 0, unless `--require-complete` finds the
coverage incomplete). And a budget does not pretend the campaign finished:
`"complete"` stays false unless the campaign really covered everything. The
default is 0 — no limit — so a campaign still stops on `--max-runs`,
`--max-markings`, `--max-events`, or completeness.

**Usage caps.** `--max-runs`, `--max-markings`, `--max-events`,
`--max-states`, and `--budget` are the campaign's usage caps: they bound how
much of the experiment is run, not what the SUT can do. A run or campaign
that reaches one is shown as
`stopped`, with the cap as the explanation, and the outcome keeps its honest
value: an ordinary run stays `completed`, while a run that reached an error
marking at its last event stays `error_reached`. The console says it twice,
in the run line (which starts `run 1    stopped`) and in the closing line
(`Run stopped (usage cap: run limit reached)` for one run,
`Campaign stopped (usage cap: time budget reached)` for a campaign); the
`Runs` summary separates such runs from completed ones
(`N stopped (usage cap)`). The run JSON and the run log carry
`"termination":"usage-cap"`; the campaign JSON and the campaign log add
`termination_reason`, the short cap name.

A campaign stopped by `--max-runs`, `--max-markings` or `--budget` normally
ends `incomplete` with a stop reason that names the cap (`run limit
reached`, `marking limit reached`, `time budget reached`). `--max-markings`
counts the fresh markings this campaign credited and stops after the run
that crosses the cap, so the final count can exceed it by the run's last
new markings. It is not `--max-states`, which bounds the reachability graph
and therefore the markings the tool will create before it stops expanding;
a campaign whose coverage is complete over that truncated graph still says
`stopped (usage cap: state limit reached); coverage complete`, because its
completeness is a fact about the explored graph, not the whole model.
`--max-events` bounds one run and lets the campaign continue while runs
remain. A usage cap is a statement about the experiment's boundary, and the
stop reason belongs in the result beside the coverage.

**The polling interval.** `--poll MS` sets the longest time one turn of the
run loop waits for events when none are queued (default 20 ms). It is an
idle-wait cap, not a busy poll: the loop waits on a condition variable, and
an event pushed by the agent wakes it immediately. A smaller value therefore
does not spin; it makes the loop recheck its own timers more often, with more
timeout wake-ups while the SUT is silent. In the v0.1.6 measurement
`--poll 1` completed 13 % more runs in the same budget with an identical
per-run path. The default stays 20 ms as the compromise; lower it when the
loop's own timer checks, rather than the SUT, are what limits a fixed-time
comparison, and accept the extra timeout wake-ups while the SUT is silent.

### 8.6 Exporting to standard PNML

```
eggembt export MODEL [--output FILE] [--strict]
```

`export` converts a model to Petri Net Markup Language (ISO/IEC 15909-2), so
another Petri-net tool can draw, analyse, or simulate the net. Without
`--output` the document goes to standard output (warnings still go to
standard error); with it, the file is written and a one-line summary names
the place and transition counts. `--strict` turns loader warnings into
errors, as everywhere else.

What is standard PNML, and survives every reader:

- places, transitions, and their names;
- normal arcs and inhibitor arcs, with their weights;
- **one** initial marking — the model's *first* one. PNML has no way to say
  "one of several initial markings"; the others are annotations.

The eggembt conventions that are PNML extensions are written the way the
tool's own PNML loader reads them: a `<toolspecific tool="eggembt"
kind="..." label="..." rank="..."/>` on each transition keeps the kind, the
label and the milestone. A net exported by eggembt and imported again
therefore keeps its input/output/internal character, the wire labels, and the
milestones — the shipped `examples/coffee-pnml.pnml` survives that round
trip, and so does a model with weights and inhibitor arcs.

Everything PNML cannot express is carried as **annotations**, twice:

- as XML comments beside the elements, for a human reading the file
  (`<!-- transition "press": controllable, label "coin.insert" -->`,
  `<!-- place "busy": bound 3 -->`, a note that PNML keeps only the first
  initial marking);
- as one machine-readable block at the end,
  `<toolspecific tool="eggembt" version="..."><text>{...}</text></toolspecific>`,
  whose JSON holds the full name, the testing strategy, every initial,
  target and error marking with its policy and crash settings, the place
  bounds and the transition tags.

The annotations do **not** survive a PNML import: a PNML model has no target
markings, error markings, bounds or strategy by definition, and the tool's
loader ignores the eggembt block. The JSON model remains the complete
specification; the PNML file is the standard-format view of its net. The
export says so in its header comment.

One technical detail: PNML ids must be XML names. A model whose place or
transition id is not (say, `1 bad place`) is exported with a generated id
(`p0`, `t0`); the original id stays in `<name>` and in the annotation block,
so nothing is lost, but the imported net uses the generated id.

### 8.7 Importing a model for annotation

`eggembt import MODEL [--output FILE] [--strict]` is the annotation path. It
reads a model through the same validating loader as `check` and `run` — PNML
by content sniffing, or an eggembt JSON model — and writes the complete
eggembt JSON form. Without `--output` the document goes to standard output
(warnings still go to standard error); with it, a one-line summary names the
file and the place and transition counts.

The point is PNML. A PNML file describes the net, not the test: it has no
target markings, error markings, place bounds, testing strategy, or crash
predictions. `import` therefore produces a JSON model with the net intact —
places, transitions, kinds, labels, milestones, normal and inhibitor arcs with
their weights, and the initial marking — and with the testing annotations
simply absent. Add them to the JSON file, then `check` and `run` it. The
imported model is not a replacement for the PNML file; it is the editable
specification the PNML file cannot be.

An eggembt JSON model can be imported, too. That is a normalising round trip:
default-valued keys are omitted, key order is canonical, and the result is
pretty-printed for editing. The meaning is unchanged.

### 8.8 The campaign log and the specification versions

A campaign result is only as useful as the record that ties it to a
specification and a product revision. Two root-level strings name them:
`"spec_version": "1.4"` and `"sut_version": "build-4711"`.

Both are free-form and may be omitted; an empty string is refused because it
looks like a declaration but says nothing. A third key, `"log_file"`, names
the campaign log. A relative path is resolved against the model file's
directory, so a specification can keep its history next to itself.

`check` prints the versions beside the model name, and the campaign's
`Testing` line repeats them:

```
Model  logged (specification 1.4, SUT build-4711)
  2 places, 1 transitions (1 inputs, 0 outputs, 0 traced, and 0 silent internal)
  initial markings: start
  target markings:  done
  error markings:   none
  strategy: goals balanced, errors balanced
  campaign log: campaign.jsonl
```

The **campaign log** is a second log beside the run log. The run log is the
engine's replayable record of every step; the campaign log is a compact
management-facing diary. It is JSON Lines: a header, one entry per finished
run, and one entry per campaign. Every entry repeats the specification and
SUT versions, the command line, and the notes, so a line stays meaningful when
the file spans several revisions. A `mariadb://user:password@...` in the
command line is recorded with the password replaced by `***`; the password
never reaches the campaign log. The header and every entry also carry a
**campaign id**: the first open writes 1 and each later open the next number,
so a restarted campaign is visible as a new attempt and not only as a run
number that starts again. The run verdict is the manager's word:
`pass` (completed), `finding` (error reached), `crash` (SUT crashed),
`fail` (deviation, quiescence, or livelock), or `aborted`. The campaign verdict is
`complete` or `incomplete`; the entry also carries the stop reason, the run,
fault, and crash counts, the wall-clock and CPU time, and the coverage
figures. When `--max-markings` was set, it also carries the fresh markings
the campaign counted and the cap.

```
{"type":"header","format":"eggembt-log","version":1,"campaign":1,"tool":"v0.2.9","time":"2026-12-07T06:15:00Z","spec":"logged","spec_version":"1.4","sut_version":"build-4711","command":"eggembt run logged.json --simulate --quiescence 40 --max-runs 1 --no-color --log-note 'Test Manager: Phase 7 complete.'","notes":["Test Manager: Phase 7 complete."]}
{"type":"run","campaign":1,"time":"2026-12-07T06:15:00Z","spec":"logged","spec_version":"1.4","sut_version":"build-4711","run":1,"outcome":"completed","verdict":"pass","detail":"good target marking 'done': the campaign ends here","events":1,"inputs":1,"dumps":0,"new_states":2,"new_edges":1,"duration_ms":20.483062,"budget_reached":false,"coverage_done":false,"stuck":false,"errors_reached":[],"milestones_reached":[],"fixed_disproved":[],"good_target":"done","notes":[],"command":"eggembt run logged.json --simulate --quiescence 40 --max-runs 1 --no-color --log-note 'Test Manager: Phase 7 complete.'"}
{"type":"campaign","campaign":1,"time":"2026-12-07T06:15:00Z","spec":"logged","spec_version":"1.4","sut_version":"build-4711","complete":true,"verdict":"complete","stop_reason":"the good target marking 'done' was reached","runs":1,"faults":0,"crashes":0,"fixed_disproved_count":0,"wall_ms":20.624148,"coverage":{"states_known":2,"states_covered":2,"edges_known":1,"edges_covered":1,"transitions_total":1,"transitions_covered":1,"places_total":2,"places_covered":2},"warnings":[],"notes":["Test Manager: Phase 7 complete."],"command":"eggembt run logged.json --simulate --quiescence 40 --max-runs 1 --no-color --log-note 'Test Manager: Phase 7 complete.'"}
```

The location comes from `--log-file FILE`, which overrides the model's
`log_file`; `--log-note TEXT` may be repeated and lands in the header, the
campaign entry, and the `notes` array of the machine report, so the same
phase or decision is readable by a person and by a script. The log is opened
after the SUT is ready, so a failed
connection leaves no empty campaign behind. It is append-only and refuses to
append to a file whose first line is not an eggembt campaign-log header, so a
typo cannot quietly mix two formats.

`eggembt campaign-log FILE [--campaign N | --last N] [--runs]
[--json FILE]` reads the diary back.
The default view prints the header and one block per campaign: its verdict
and stop reason, the run, fault, and crash counts, the coverage, the
wall-clock and CPU time, the marking cap when one was set, the notes, and
the command line when it differs from the header's. `--campaign N` selects
one attempt and `--last N` the last few;
`--runs` adds every run entry of the selected attempts, oldest first, with its
verdict, outcome, event count, the states and edges it added, and its
duration. `--json FILE` writes the header, the runs, the campaigns, and the
warnings as one JSON object. `report MODEL --campaign-log FILE` prints the
same blocks as a read-only view, alone or below a run-log report, and carries
them as `campaign_log` in its own `--json`.

The reader validates the header and treats a malformed **last** line as a
warning — the truncated append of an interrupted writer — while any other
malformed line is an error. A file that is not a campaign log is refused with
`not an eggembt campaign log`, the same rule the writer applies before it
appends. Entries written before the campaign id existed get one **in memory**
in file order: the runs before a campaign entry belong to it, and the next run
opens the next attempt. The file on disk is never rewritten by the reader. The
writer, before its own append, drops a killed fragment the same way the run
log does, so the next entry does not glue itself onto half an object. The file
stays ordinary JSON Lines, so `jq` and scripts can still read it directly. The
campaign log is **not** the run log: it cannot be replayed, because the diary
has no steps; `report --campaign-log` shows it without replaying, `campaign-log`
is its standalone reader, and §10.7 collects both logs and what each one
yields.

### 8.9 Comparing specification versions and reusing pheromone

When the specification changes, the first question is what changed; the
second is whether the old pheromone is still meaningful. `eggembt diff OLD NEW
[--json FILE] [--strict] [--require-identical] [--strict-annotations]
[--no-color]` answers the first without running anything.

The comparison walks both nets by identifier, so declaration order is
irrelevant, and reports every added, removed, or changed place, transition,
arc, marking, strategy key, and metadata key. It also computes the graph
fingerprint: a hash of the places and bounds, the transitions and their
weighted normal and inhibitor arcs, and the named initial markings with their
tokens. Labels, kinds, target and error annotations, the strategy, and the
metadata are deliberately outside it.

```
Specification comparison
  old: atm
  new: atm
  reachability graph: unchanged (093b346aa8517e46); old pheromone is structurally compatible, subject to replay

2 difference(s):
  ~ transition card_read: label "card.read" -> "pin.accepted"
  ~ transition pin_ok: label "pin.accepted" -> "card.read"
```

Differences are a result, not a failure: the exit code is 0. `--json FILE`
writes the two sides, the fingerprints, `graph_compatible`, `identical`,
`semantic_review_required`, `annotations_consistent`, `annotation_issues`,
the list of changes and per-kind counts. Each
changed object also carries every compared aspect as a pair of fields beside
`detail`: `from_annotation` and `to_annotation`, `from_match` and
`to_match`, `from_label` and `to_label`, and so on. The field name is the
console's, with spaces replaced by underscores (`from_crash_prediction`,
`to_pheromone_role`). An addition or a removal has no two sides, so it
carries only `detail`; a crash/fixed swap still carries both sides.
`--strict` treats loader warnings as
errors, as everywhere else. `--require-identical` turns a difference into
exit code 1, which is what a CI job wants when an unreviewed specification
edit must not pass: a difference is then a rejected input, but not a failed
comparison. Identical files exit 0, and a load or write error stays 2 with or
without the switch, so the three outcomes remain distinguishable.
`--strict-annotations` is the other CI gate: it exits 1 when a change
declaration contradicts the comparison (below), while the comparison and
the rest of the output stay an ordinary result.

The change declarations of §2.3 are ordinary diff details, not structural
changes:

```
  ~ place s0: annotation none -> modified
  ~ transition go: annotation none -> added
  ~ arc go -> s1 (post): annotation none -> added
  ~ marking done: target; match exact -> incomplete
```

These lines report `"modified": true` and `"added": true` on the new
elements. The marking line reports the incomplete match mode; the graph hash
does not move for any of them, because none changes the token game. A
declaration on a newly added element is shown on its `+` line (`declared
added`), and a declaration that disappears is reported the same way. Arcs
accept the same two keys as the other elements.

When the new specification uses a declaration at all, the comparison checks
every place, transition, arc, and named marking against the structural
result: an unchanged element declared `modified`, a changed element with no
declaration, a new element declared `modified`, and an existing element
declared `added` are contradictions. A model with no declarations keeps the
old quiet behaviour, so an old specification is not nagged into adding
metadata. The console prints the contradictions under `Annotation check`:

```
Annotation check  1 declaration(s) do not match the comparison
  arc go -> s1 (post): declared modified but no change
```

The JSON sets `"annotations_consistent": false` and lists
`annotation_issues`, each `{element, message}`. `--strict-annotations` turns
this block into exit code 1; without it the diff still exits 0. That gate is
for a CI job that wants a reviewed declaration on every change, not for the
comparison itself.

A label, kind, or annotation change can be structurally compatible and still
change what the SUT means. The fingerprint hashes structure, not meaning, so
`diff` prints a caution when the graph is unchanged but an element's
annotation moved:

```
note labels, kinds or annotations changed; structural compatibility is not
  semantic compatibility. The replay checks what an old run observed, not what
  the labels mean in the SUT.
```

The JSON diff carries `"semantic_review_required": true`. It is a prompt to
read the change against the SUT, not a verdict; the replay guard notices only
the moved labels that an old run actually observed (§13.6).

One annotation change is not an ordinary edit. If a transition carries
`"crash"` in OLD and `"fixed"` in NEW, or the reverse, the comparison calls
it a **crash/fixed swap**. The graph fingerprint cannot see it — both keys
are outside the hash — but the two labels say opposite things about the same
bug. The comparison says so before the change list:

```
Crash/fixed swap: a transition changed between "crash" and "fixed".
  The two labels say opposite things about the same bug. Pheromone from the
  older campaign must not be merged across this change; --reuse-log refuses.
```

The JSON diff carries `"crash_fixed_swap": true`, and
`run NEW --previous OLD --reuse-log LOG` stops with exit code 2 instead of
merging. This is precisely why the comparison needs the previous
specification: the run log names the old crash site, but only OLD says that
the site used to be a crash prediction.

A campaign can take the old specification directly:
`eggembt campaign NEW --previous OLD --reuse-log OLD-RUNS.jsonl`.

`--previous OLD` prints the same comparison before testing. `--reuse-log`
then replays each old run against NEW. A run that still fits contributes its
pheromone (scaled by `--restored-pheromones`, default 50 %), but **not** its
coverage: the old campaign's states and edges do not leak into the new one.
A run that no longer fits is skipped with a warning and teaches nothing. The
summary names the count:

```
Reusing pheromones from atm-old.jsonl: 2 of 4 run(s) replayed, 2 skipped
```

With `--json FILE` the same outcome is machine-readable as
`"reuse": {"log": "atm-old.jsonl", "replayed": 2, "skipped": 2, "total": 4}`.
The object appears only when a reuse actually ran.

The fingerprint is a structural verdict, not a semantic one. The replay is a
second guard, and it is not a proof either. The ATM example shows both sides.
Swap the labels `card.read` and `pin.accepted` (the first comparison above).
The graph is unchanged, but the two runs that observed `card.read` at the
old marking no longer replay, because that label is not possible there in the
new specification: 2 of 4 replay. Now swap `withdraw.request` and
`card.return` instead. Both transitions are enabled in the marking `authed`,
so both labels remain possible there; the graph is unchanged and all 4 of 4
old runs replay. The second edit is semantically wrong — the withdrawal input
now returns the card and the return input requests a withdrawal — but the
tool cannot see it. This is the caveat of the whole feature: structural
compatibility is not semantic compatibility. The specification writer and
the programmer remain responsible for the meaning of every label.

The merge flags of §7.3 apply here too: `--merge-good-only` rebuilds only the
good channel, `--merge-bad-only` only the bad one. `--no-ants` still checks
the old runs but warns that no pheromone is reused. If the log's header was
recorded against a different specification, the tool warns and reuses only
the runs that still fit. A practical sequence is: bump `spec_version`, run
`diff`, reuse into a small campaign, read the replay count, and compare the
coverage and the campaign log before trusting a large merge.

---

## 9. Command hooks

A Petri net covers the concurrent/distributed aspect of computing. Sometimes
the test needs the rest — a data check, a collection, a side effect — and it
should happen *during* the run, when the model says the SUT is in a certain
situation. Egge's assignment, verbatim:

> Feature: Run a shell command synchronously or asynchronously when a transition fires. Once or always. (Okay it can be controlled by a certain place.) After all, a Petri net model only covers the concurrent/distributed aspect of computing. We may want invoke e.g. data oriented testing, during a run, too.

### 9.1 The `command` key

A command sits on a transition (§2.3):

```json
{"id": "coin.insert", "label": "coin.insert", "kind": "controllable",
 "command": "collect.sh"}
{"id": "coffee.served", "label": "coffee.served", "kind": "observable",
 "command": {"run": "verify.sh", "mode": "async", "times": 5, "when": "ready"}}
```

`mode` is `"sync"` (default: the run waits for the command) or `"async"`
(fire-and-forget); `times` caps the executions over the whole campaign
(`1` = once); `when` names a place — the guard (§9.3). The command must be
non-empty, and the transition's step must be *visible*: an untraced internal
transition cannot carry a command, because the tester never sees its step.

### 9.2 When the command runs

The command runs when a step of its transition is **certain** — one
execution per certainly fired step, in counting order. An ambiguous stretch
(a "maybe" step, §4) runs nothing; but when the stretch is later resolved
and a hooked transition was *ruled out* of it, the run notes that the
command did not run:

```
note the command of 'x2' did not run: its suspect step was ruled out
```

The `times` budget is the whole campaign's: run 1 may spend it, run 2 gets
nothing. A guard that fails, and a spent budget, run nothing and are not
failures — the campaign carries on silently.

A synchronous command that fails — a non-zero exit, a timeout, launch
trouble — is a note under the run line, and nothing else:

```
note the command of 'tb' failed (exit 3): the run continues
note the command of 'tb' timed out after 60 s: the run continues
note the command of 'tb' could not be launched: No such file or directory
```

### 9.3 The guard: `when`

Egge's answer: **"Certainly marked after."** The guard names a place, and
the command runs only when that place holds a token in **every** state the
tester believes possible **after** the certain step. The guard is read-only:
a condition on the believed marking, never a way for the command to steer.

### 9.4 Sync, async, and the bound

A **synchronous** command blocks the run while it runs — the SUT's own
events queue up meanwhile and nothing is lost. Its stdout+stderr is captured
into the run, cut at 4096 bytes. `--hook-timeout S` (1–3600, default 60)
kills a command that runs past its deadline; its record says `timeout`.

An **asynchronous** command is fire-and-forget: the tool does not wait for
it and never kills it. At eggembt's exit the children that already ended are
reaped; the ones still running keep running.

Every execution leaves one **hook record** in the run: transition, label,
sync or async, the status word (`ok`, `failed`, `timeout`, `launched`), the
exit code (unknown = −1) and the captured output. The records travel in the
run log and are adopted on a restore — **the commands are not run again**.

### 9.5 What a command can see

The command line runs through `sh -c` in eggembt's working directory, with the
inherited environment plus four variables (the model's data is never
interpolated into the command line itself):

| variable | value |
|----------|-------|
| `EGGEMBT_TRANSITION` | the transition's id |
| `EGGEMBT_TRANSITION_LABEL` | its label (may be empty) |
| `EGGEMBT_RUN` | the run's id within the campaign (0 for the first) |
| `EGGEMBT_LOG` | the open run log's path (`--log`); absent without one |

### 9.6 Where the hooks are reported

- The console prints a `Command hooks` table after the run lines (run, mode,
  status, transition, exit, first line of the output) whenever any run
  executed a hook (§10.1), and the Guidance block gains the line
  `commands: N transition(s), timeout S s`.
- The `--json` report always carries `hook_timeout` and `hook_runs` (§10.2).
- `eggembt report` over a run log shows the same table after a restore (§10.3).

---

## 10. Reading the output

### 10.1 The console report, line by line

A real campaign against `drink-machine`:

```
Testing drink-machine against the built-in simulated SUT
  run 1    completed       8 events, 6 inputs, 25.4 ms, +4 states +6 edges  coverage complete: every explored edge is covered and no target is left to seek

Campaign  coverage complete; 1 run(s) this session

Coverage
  transitions  6 of 6  (100%)
  places       4 of 4  (100%)
  states       4 of 4 known  (100%)
  edges        6 of 6 known  (100%)
  graph        complete: the percentages describe the full reachability graph

Runs  1 recorded  (1 completed)

Guidance  ant colony: 9 round(s), 180 ant walk(s)
  targets: deadlock once, livelock once; coverage threshold 1
  satisfied targets: veto
  post-mortems: on deviation none, on quiescence none, on livelock none
  catastrophes: priced by the way in; unpredictable transitions 0
  milestones: deposit 1.5 per rank; milestone transitions 0
  unexplored territory: deposit 1 per frontier arrival
  strategy: goals balanced, errors balanced
  evaporation: per suggestion
  evaporation rates: attract 0.1, repel 0.02 per aging step
  restored pheromones: 50%; merge evaporation: off; channels: good and bad

Time  campaign 25.5 ms, mean run 25.4 ms (longest 25.4 ms), 313.7 events/s
```

- The **Testing** line carries the model's metadata when it declares any
  (`Testing atm (specification 1.4, SUT build-4711) against ...`), and a
  `Campaign log  FILE` line follows it when the campaign log is open (§8.8).
- The **run lines** are the campaign's log: outcome name, event and input
  counts, how much the run grew the graph, and the run's own detail (§6
  showed the deviation and livelock forms).
- The **Campaign** line names the **stop reason**: "coverage complete", "run
  limit reached" (the `--max-runs` default 20 hit — §6.4's sample campaign
  ended this way), "the good target marking 'X' was reached" (an
  intentional target, §5), "too many aborted runs in a row" (§6.8), or an
  external stop request. When a usage cap ended it, the line starts with
  `stopped (usage cap: ...)` and names the short cap (§8.5); `eggembt run`
  prints the same form on a `Run` line.
- **Coverage** counts transitions/places exactly, and states/edges as
  *known* (the graph may still be growing, §3.3). Uncovered transitions are
  listed under "Transitions not definitely covered". The **graph** line
  says whether those percentages describe the full reachability graph or
  only its known part; a partial line counts open (not expanded) states,
  incomplete states, and bound violations, and warns that the percentages
  are of the known part (§3.3). With at least two runs, a **Coverage at
  equal run counts** table follows: the cumulative first visits at runs 1,
  10, 25, 50, 100, 250, 500, and 1000, plus the final run. It separates
  "more coverage per run" from "more runs per minute".
- **First errors** — a run may pass through an error marking or transition
  and continue. The block names every such run, its site, and the step
  where the first certain arrival happened; the outcome can be ordinary
  (`completed`) and still carry a found error (§6.2); `report --trace-to-error`
  cuts at those steps.
- **Specification findings** — after the runs, every deadlock and certain
  terminal cycle of the model is listed with the number of graph states,
  how many times the SUT definitely reached it, and its target phase
  (`seeking` or `satisfied`, with the required visits). A deadlock with 0
  hits is still a specification finding; the SUT has just not taken that
  path (§6.1, §6.12). A graph that was not analyzed or is incomplete says
  so here. A replayed report uses the current default target policies,
  because the run log records the runs, not the campaign's
  `--deadlock-policy` and `--livelock-policy`; the hit counts are recorded
  facts and do not depend on the policy.
- **Crashes by kind** groups the campaign's spontaneous SUT deaths by the
  structured `crash_kind` an agent reports (§6.7): one row per kind with its
  run count and first and last run. A death without a kind is
  `unclassified`; the table is absent when no run crashed.
- **Guidance** reports which steering ran and its switches — the colony's
  iterations and walks, the policies, the post-mortem modes, the catastrophe
  pricing, the milestones. The `restored pheromones` line ends with
  `channels: good and bad`, `good only (--merge-good-only)` or
  `bad only (--merge-bad-only)` (§7.3, §8.9). With the T-suffix, carry-over
  and merge switches on, the `--json` report carries them too (§10.2).
  With temporal properties and the ant monitor on, the colony line ends with
  `(temporal monitor: V violated, S satisfied)` and `, caps C` when a
  residual hit its growth cap (§6.13). With `--suggest-property-goals` on,
  a `property goals: accepting temporal product states
  (--suggest-property-goals)` line names the opt-in tier; it is omitted
  when the switch is off.
- **Rare transitions** — when the model marks any, a `rare:` line follows
  the other guidance lines: how many there are, how many have been seen, how
  many attempts the dwells have used, and whether `--hunt-rare` is on. It is
  printed whether hunting is on or off, so a model with markers and a
  campaign without the switch is visible at once (§8.5).
- **Crash predictions** — when the model declares crash predictions (or a
  death was attributed to an implicit entry), this table follows the run
  lines: per crash site its prediction, the status of its experiment, its
  attempts, crashes, and dumps (§6.11).
- **Temporal properties** — when the model declares temporal properties
  (§6.13), a **Temporal properties** table lists each property's name,
  kind, canonical formula, and counts of satisfied, violated, unfinished,
  and pending verdicts; when any run recorded `--property-coverage` facts
  it also shows `distinct` residuals, `vacuous`, and `antecedent`; a
  **Temporal property reports** block then lists
  every non-satisfied verdict with its run, status, property, step, and
  formula.
- **Fixed claims disproved** — when a spontaneous crash refuted a transition's
  `"fixed"` claim, this table names the run, the transition, the claim and
  the attribution; a run line repeats the shorter `fixed disproved` note
  (§6.7).
- **Command hooks** — when the model declares `command` hooks and a run
  executed one, a table of the executions follows the run lines (§9).
- **Traces** — with `report --runs`, `--trace N`, or `--trace-to-error`, the
  recorded steps follow the post-mortems: one `run N outcome start > step >
  step` line per run, oldest first; with `--trace N`, an event's note
  follows its run, and a full trace inserts `[error: ...]` at the first
  error. `--trace-to-error` cuts the chain there or prints the whole run
  when it reached none (§10.5).
- **Time** is the wall-clock goodness criterion: total, mean, longest run,
  events per second — this is what tells seeds apart. Every duration is shown
  in milliseconds, with precision growing as the value shrinks (`0.421 ms`,
  `25.4 ms`, `412 ms`); a fast run never reads `0.0 s`, and the JSON keeps the
  fractional `duration_ms` and `wall_ms`.

### 10.2 The JSON report

`--json FILE` writes the same campaign for machines. The top-level keys:
`model`, `spec_name`, `spec_version`, `sut_version`, `complete`,
`stop_reason`, `termination`, `termination_reason`, `runs`, `coverage`,
`warnings`, `seed`,
`ant_seed`, `ants`, `ant_walks`, `ant_iterations`, `ant_algorithm`,
`mmas_tau_min_ratio`, `ant_population`, `gacs_candidates`,
`gacs_stagnation`, `gacs_smoothing`, `lookahead`, `xi`, `a0`, `q0`, `kappa`,
`eta`, `tabu_tenure`, `tabu_penalty`, `population_replacements`,
`smoothing_events`, `lookahead_checks`, `local_updates`, `tabu_penalties`,
`tabu_aspirations`, `ant_temporal_monitor`, `ant_temporal_violations`,
`ant_temporal_satisfactions`, `ant_temporal_caps`, `new_markings`,
`max_markings`,
`catastrophe_time_pricing`, `coverage_threshold`, `deadlock_policy`,
`livelock_policy`, `satisfied_target_policy`, `dump_on_deviation`, `dump_on_quiescence`,
`dump_on_livelock`, `tsuffix`, `ptail`, `unexplored_attraction`, `restored_pheromones`,
`merge_channels`, `crash_level`, `crash_attempts`, `crash_predictions`,
`crash_kinds`, `coverage_curve`, `temporal_properties`,
`specification_findings`, `hook_timeout`,
`hook_runs`, `strategy`, `evaporate_between_runs`, `evaporation_attract`,
`evaporation_repel`, `evaporate_restored_pheromones`, `time_budget_ms`, `hunt_rare`,
`rare_transitions`, `transition_quiescence`, `overlap`, `time`, `notes`, and,
only after a successful `--reuse-log`, `reuse`.
The metadata keys are always present, empty when the model does not declare
them; `spec_name` repeats `model` so a reader needs no separate lookup. The
`notes` array carries the `--log-note` texts in order, together with the
campaign's own reuse and erasure notes, so a CI job can attach a build
identifier to the machine report as well as to the campaign log. With
`--transitions`, `transitions` carries the table, and a windowed report adds
`transition_window` with the normalized bounds and the kept, outside, and
undated run counts. The
`strategy` object names the effective priorities (`{"goals": "...",
"errors": "..."}`) and, when the model declares one, its `frontier_deposit`. `evaporate_between_runs` says where the pheromone aged,
and `evaporation_attract` and `evaporation_repel` say how much each step cost
(§7.4); `evaporate_restored_pheromones` says whether restored teaching aged
between the restored runs and spared matured targets (§7.3);
`merge_channels` is `good-and-bad`, `good-only`, or `bad-only` (§7.3, §8.9);
`time_budget_ms` is the configured budget (0 = none);
`satisfied_target_policy` names the phase policy (§8.5); and every run
carries `"budget_reached"` — true for the run the wall-clock budget cut
short (§8.5). `termination` is `"usage-cap"` when a usage cap ended the
campaign, with `termination_reason` naming it; both keys are absent
otherwise. A run cut by its own cap carries `"termination":"usage-cap"` and
keeps its `outcome` (normally `completed`) (§8.5). `new_markings` and
`max_markings` are the campaign's fresh markings and its cap (0 = none,
§8.5); the `ant_*`, `gacs_*`, `xi`, `a0`, `q0`, `kappa`, `eta`,
`tabu_tenure`, `tabu_penalty`, and `lookahead` keys name the rule and its
knobs (§7.1), and `population_replacements`, `smoothing_events`,
`lookahead_checks`, `local_updates`, `tabu_penalties`, and
`tabu_aspirations` say how often the chosen mechanism actually ran.
`ant_temporal_monitor` is the boolean switch of the ants' temporal predictor
and `ant_temporal_violations`, `ant_temporal_satisfactions`, and
`ant_temporal_caps` count its definite verdicts and residual caps (§6.13).
`suffix_kind` is present (`"property"`) only when `--suffix-kind property`
is on; it is absent for the default trace kind (§7.2.2).
`property_coverage` is present (`true`) only when `--property-coverage` is
on, and `suggest_property_goals` is present (`true`) only when
`--suggest-property-goals` is on; both are absent otherwise (§6.13).
The `time` object carries `wall_ms`, `mean_run_ms`, `events_per_s`, and
`cpu_ms`, the process's user plus system CPU time (§14.3). `hunt_rare` is
the boolean campaign switch and
`rare_transitions` is always present (possibly empty), one object per marked
transition: `{transition, label?, p, attempts, wait_for_ms, seen,
attempts_used}`. `seen` is definite transition coverage, so an ambiguous
"may have happened" does not count (§8.5). `transition_quiescence` is always
present too (possibly empty), one object per transition with a local wait:
`{transition, ms}` (§6.5). Every run also carries
`fixed_disproved`, an array (possibly empty) of the claims that run's
spontaneous crash refuted, each `{transition, label?, fixed, references}`
(§6.7). `crash_kinds` is always present (possibly empty), one object per
observed kind: `{kind, runs, first_run, last_run}`, with `unclassified` for
a death the agent did not classify. `coverage_curve` is always present too:
`{run, states, edges, transitions}` at the fixed checkpoints and at the
final run, with cumulative first visits. `reuse` is conditional: when
`--reuse-log` ran, it carries `{log, replayed, skipped, total}`, the same
counts as the console summary (§8.9), so a CI job needs neither the console
nor the campaign note.
The two guidance switches of the 17 November batch are always present,
e.g. `"tsuffix": 0, "ptail": 0, "restored_pheromones": 50`;
`unexplored_attraction` is
the ants' frontier deposit (§7.1); and so are the three crash keys
(§6.11): the credibility level, the implicit give-up budget, and per entry
its site, prediction, status, attempts, crashes, and dumps. The hooks keys (§9) are
always present too: the synchronous bound `hook_timeout`, and `hook_runs`
with, per run that executed one, its hook records. With
`--coverage-elements` the `coverage` object also carries `states[]` and
`edges[]`, one object per known element (§10.5).

The `coverage` object always carries `graph`, the shape of the reachability
graph behind the percentages: `{complete, states_open, states_incomplete,
bound_violations}` (§3.3, §10.1). `specification_findings` is always present
too: `analyzed`, `graph_complete`, `deadlocks` (`null`, or `{states, hits,
target, phase}`), and `livelocks`, an array of `{states, hits, target, phase,
marking}` (§6.1, §6.12). Every run object in a run or campaign JSON carries
`first_error`, either `null` or `{kind, name, step}`, with `kind` `marking`
or `transition`. A run-log line omits the key when there was none. The
`report --json` view of a replayed log additionally has a top-level
`first_errors` array of the same objects with a 1-based `run` field, so a
script can select the trace to cut (§6.2, §10.5). Every run also carries
`properties`, always present (possibly empty), an array of
`{name, kind, formula, status, step}` temporal verdicts with `status` one of
`satisfied`, `violated`, `unfinished`, or `pending`; the top-level
`temporal_properties` aggregates them per property as
`{name, kind, formula, satisfied, violated, unfinished, pending}` (§6.13),
and adds `{residuals_reached, distinct_residuals, vacuous,
antecedent_applicable, antecedent_triggered}` when at least one recorded
run carried `--property-coverage` facts for that property. A
`report --json` view of a replayed log carries `temporal_runs` instead of
a live run array, one `{run, properties[]}` object per run with verdicts.

### 10.3 Backtraces — the textual report

One of Egge's open items asked for:

> A command-line runner (model, run log, agent address) and a GUI for coverage and backtraces.

The runner, the run log, and the agent address all exist; the GUI half was
scratched by decision — the sentence, verbatim:

> Scratch the idea of a GUI. A textual report is fine.

So the coverage-and-backtraces view ships as text: `eggembt report` prints, per
definitely covered transition, the chain of moves that led into its first
definite visit, oldest first:

```
Backtraces  (the way into the first definite visit of each covered transition, oldest first)
  coin.insert     start > coin.insert
  button.coffee   start > coin.insert > button.coffee
  button.tea      start > coin.insert > button.coffee > coffee.served > coin.insert > button.tea
```

An ambiguous stretch — the run certainly went on, but the exact edge is not
certain (§4) — renders as `...` with a legend, instead of guessing a chain.

### 10.4 The outcome names, collected

| outcome | what ended the run | exit-code effect |
|---------|--------------------|------------------|
| `completed` | coverage complete, or nothing left to seek | — |
| `deviation` | the SUT did what the model does not know (§6.4) | 1 |
| `quiescence` | the SUT went silent where every possible model state is a dead end (§6.5) | 1 |
| `livelock` | busy without progress (§6.6) | 1 |
| `error_reached` | a declared error marking / error transition (§6.2, §6.3) | — (sought) |
| `sut_crashed` | the SUT died or was crashed for a post-mortem (§6.7) | — (a catastrophe to learn from) |
| `aborted` | infrastructure: timeouts, overflow, agent faults (§6.8) | 3 if the campaign stops for it |
| `property_violated` | a violated `require` or `forbid` temporal property (§6.13) | 1 |
| `open` | the run is still being written (internal/log state) | — |

### 10.5 Inspecting a campaign afterwards

The log is the record, so the inspection views read it: they never re-run the
SUT and never change the campaign. This is the **run log**, the engine's
step-by-step record; `--log` here accepts the same `mariadb://` URL as `run`
(§8.3), and the named database log is read like a file. The **campaign log**
of §8.8 is a separate management-facing diary; `report --campaign-log FILE`
shows it beside an inspection or alone, and `campaign-log` is its standalone
reader (§10.7).

**The traces.** `report --runs` prints every run's steps, oldest first:

```
Traces  (the recorded steps of every run, oldest first)
  run 1   sut_crashed   atm-lobby > card.insert > card.read > pin.enter > pin.accepted > withdraw.request > db.down
  run 2   sut_crashed   atm-drivein > card.insert > bank.stolen_report > card.confiscated
  run 3   completed     atm-branch > card.insert > card.read > ... > pin.accepted > card.return > card.ejected
```

A long run keeps its last 20 steps and says so (`... > pin.accepted ...
[N steps]`). `report --trace N` prints one run in full, with its detail in
parentheses. The steps come from the log, so an event run shows its events
instead of a path. Asking for a run the log does not have prints
`the log has 4 run(s), no run 99` and is not an error.

`report --trace-to-error` prints the chain up to and including each run's
first error, or the whole run when it reached none; with `--trace N` it
applies to that run alone. A full `--trace N` marks the same moment in the
chain as `[error: marking 'bad']`, so the reader sees both the site and the
continuation. The site comes from the log's `first_error`, which survives a
replay even when the run ended `completed` (§6.2, §10.7).

An event may carry a **note**, free text the agent attached to it. The gdb
agent puts the stdout and stderr of its breakpoint commands there (§8.2), so
the evidence behind an observation stays beside that observation in the run
log. `report --trace N` prints each non-empty note under its event, prefixed
`note` and indented; the console view keeps the first 1000 characters and
appends `[truncated]`. The stored form is bounded at 64 KiB per note: a
longer note is cut at a UTF-8 boundary and ends with
`[truncated: note was N bytes; the stored-note limit is 65536 bytes]`, and
the run entry carries `"notes_truncated":true` (MariaDB:
`eggembt_runs.note_truncated`). The tracker keeps the note in memory and
ignores it for tracking and replay; the file and MariaDB backends store the
same bounded form.

`report --json FILE` writes `runs_replayed`, `attempt`, `attempts`,
`quiescence_checks`, `coverage`, `crash_kinds`, `coverage_curve`,
`first_errors`, `specification_findings`, `fixed_disproved`,
`temporal_properties` and `temporal_runs`: the fixed claims the recorded
spontaneous crashes refuted, with each run, transition, claim, and
attribution (§6.7), and the temporal property summary and per-run verdicts
(§6.13). The console report rebuilt from a log prints the same crash-kind,
equal-run, first-error, specification-finding, and temporal views as a
live campaign.

**Coverage per element.** `run --coverage-elements --json FILE` or
`report --coverage-elements --json FILE` add two arrays to the report:

```
"coverage": {
  "states": [{"marking": "idle:1, cassette:2, tries:2", "definite": 2, "ambiguous": 0,
              "covered": true, "first_run": 1, "last_run": 4}],
  "edges":  [{"from": "idle:1, cassette:2, tries:2", "transition": "insert_card",
              "label": "card.insert", "to": "inserting:1, cassette:2, tries:2",
              "definite": 2, "ambiguous": 0, "covered": true,
              "first_run": 1, "last_run": 4}]
}
```

`covered` follows `--threshold`; `ambiguous` is the "may have visited" count
from an ambiguous stretch (§4); the run numbers are 1-based, matching
`--runs`. Leave the switch off for a compact report — a large graph makes
this big.

**Visualization.** `report --dot FILE` writes the reachability graph for
Graphviz, coloured by coverage: dark green and thick for covered (`definite >=
threshold`), light green for visited below the threshold, orange for possibly
visited only, grey for known but never visited. The visualization includes the
legend. `explore --dot` stays plain: it runs before any campaign.

**The Petri net itself.** `report --net-dot FILE` draws the specification,
not the reachability graph: places are circles (with their bound when one is
declared), transitions are boxes (dashed for observable, dotted for internal),
and every arc carries its weight; inhibitor arcs are dashed with the circle
arrowhead. With the campaign's coverage database the reached places and
fired transitions are dark green and the never visited ones grey, and the
reached arcs are green; the legend says so. `explore --net-dot FILE` writes
the same drawing before any campaign, with all nodes white. This answers
“which parts of the Petri net did the campaign touch, and which were never
visited?” without reading the state graph. The change declarations of §2.3
appear in the labels, so a reviewer can see them in the picture as well.

**The same counts as JSON.** `report --net-coverage FILE` writes the numbers
behind that colouring, so another tool can draw the picture and a test can
assert the counts without parsing DOT. The object has `model` and
`threshold`, then a `places` array of `{"id":"idle","visits":4}` and a
`transitions` array of
`{"id":"insert_coin","label":"coin.insert","kind":"input","hits":3}`. A
transition's `label` is present only when the model declares one; `kind` is
the same `input`/`output`/`internal` word as elsewhere. `visits` counts the
reached markings that place a token on the place; `hits` counts the
transition's definite steps, the same number the drawing colours by.

**The pheromone.** `--dump-pheromone FILE` (on `run`, or on `report`) writes
what steered the ants:

```
{"model": "atm", "algorithm": "classic", "tsuffix": 4, "ptail": 0,
 "tau_max": 10, "tau_min": 0, "iterations": 37, "ant_walks": 740,
 "edges": [{"from": "...", "transition": "insert_card", "label": "card.insert",
            "to": "...", "attract": 0, "repel": 0.5007, "region": 0}],
 "pairs": [{"state": "confiscated:1, cassette:1, tries:2", "length": 4,
            "tsuffix": [2597307718, 78764499, ...],
            "attract": 0, "repel": 2.6599}]}
```

`edges[]` is the per-edge layer (§7); `pairs[]` is the pair store, empty when
the pair layer is off. Under the trace layer a row carries `length` and the
T-suffix `tsuffix` list in full (§7.2, §7.2.1); under `--suffix-kind
property` a row instead carries `"kind": "property"` and `"residuals":
[{"property_index": I, "id": "..."}, ...]`, the normalized stable residual
tuple (§7.2.2). Rows are sorted by marking and key. Names replace ids on
purpose: edge ids only mean something inside the session that made them.
`algorithm` and `tau_min` name the trail rule; `tau_min` is 0 under the
classic rule and the MMAS floor otherwise (§7.1). The dump also carries the
Scratch/Persistent knobs, `tabu_tenure` and `tabu_penalty`,
`ant_temporal_monitor` (§6.13), `suffix_kind` only when it is `property`, and
`property_coverage` only when that switch is on.

`report` rebuilds the colony from the log, which records steps but not its
settings — so give it the campaign's `--tsuffix N` or `--ptail N`, or
`--suffix-kind property` for the property pair store, or the pair store comes
out empty. Give it `--property-coverage` to rebuild the real `(edge, residual)`
pair counts (§6.13), and for an MMAS campaign also its `--ant-algorithm mmas`
and `--mmas-tau-min-ratio R`. The rebuild is the documented approximation of
§7.3: the milestone and catastrophe deposits, toned down by
`--restored-pheromones` (default 50). Its `iterations` and `ant_walks` are 0
because the log does not record how many rounds ran; the channels show what
was learned, not how long it took.

### 10.6 The overlap index, Jaccard's, verbatim

`compare` and the campaign report's `Overlap` line measure **coverage
overlap** — not coverage. For two sets A and B of covered elements the
Jaccard index is

    J(A, B) = |A ∩ B| / |A ∪ B|

with `|X|` the number of elements of X: of all elements either side covered,
the fraction both covered. `1` means the same set, `0` means nothing in
common. It is computed **three times**, once per element kind — transitions,
states, edges — because a campaign can revisit a few transitions over a wide
state space, or the other way round; one number would hide that.

The sets are the ones a run *definitely* touched:

- **states** — every state the run definitely visited, the initial state
  included;
- **transitions** — every transition that certainly fired, including the
  credits of an ambiguous stretch (a transition seen to fire, even where the
  exact edge is not certain);
- **edges** — every edge the run definitely traversed.

A set counts **presence, not frequency**: visiting a state once or ten times
is one element, so the index does not drift with run length or with the
number of visits. A run that covered nothing contributes an empty set.

The conventions the tool pins (`src/engine/OverlapAnalysis.*`):

    J(A, A) = 1                      (every element is in both)
    J(∅, ∅) = 1                      (0/0 is not computable; nothing = nothing)
    J(∅, B) = 0  for non-empty B
    campaign set = union of its runs' sets; the campaign index is J of those unions
    mean_pairwise = arithmetic mean over the n(n-1)/2 unordered pairs,
                    0 when fewer than two runs

The union count is `|A ∪ B| = |A| + |B| − |A ∩ B|`, so the index needs only
the sizes and the common elements — which is why the matrices are cheap to
compute from a run log and why a replay reproduces the live numbers exactly.

**Worked example, transitions.** Run A covered `{insert_card, open_session,
connect_db, reader_check}`, run B `{insert_card, open_session, connect_db,
atm_fail}`. Then `|A ∩ B| = 3`, `|A ∪ B| = 5`, and `J = 3/5 = 0.60`: 60 %.

**A real one.** The ATM demo of §10.5, a four-run log against a six-run log
of the same model:

```
  campaigns as a whole: transitions 93%, states 80%, edges 80%
  within the four-run log: transitions 49%, states 8%, edges 6%
  within the six-run log:  transitions 49%, states 7%, edges 6%
  run against run (4 x 6 pairs), cross means: transitions 58%, states 23%, edges 22%
```

Reading it: within one campaign the runs share about half their transitions
but only a few percent of their states and edges — the steering spreads the
testing out instead of repeating the same path; across the two logs the
campaigns agree closely on transitions (93 %) but differ in which states and
edges they reached (80 %), which is what a different run count and steering
history does.

What the number is **not**:

- not a coverage measure — that is the `Coverage` block (how much of the
  model is tested); the index says only how much two coverages coincide;
- not the overlap coefficient `|A ∩ B| / min(|A|, |B|)`, which would call a
  small set inside a large one 100 % — Jaccard punishes the difference in
  size, which is what "how similar are these two campaigns?" needs;
- not frequency-aware and not order-aware (by design: it compares *what* was
  tested, not how often or in which order);
- printed rounded to whole percent; `--csv` and `--json` carry the exact
  values.

**Timing and provenance.** `compare` also prints a `Timing split` table with
one row per log: the mean of the event-to-event upper bound and the means of
the in-to-out and end-to-end intervals over the replayed runs, each with its
measured count (§8.3). The first column still includes the tester's
transport; the split does not, which is what makes two agents or two SUT
builds comparable. Each log's session lines are printed above it: the tool
version and the command line, so the reader sees which build and which
`--agent` produced the numbers. The `--json` side objects carry the same
data as `attempts` and `timing`. A `mariadb://user:password@...` in a
recorded command line appears with the password replaced by `***`.

### 10.7 The logs, and what can be extracted from them

The tool keeps two logs. Both are JSON Lines, append-only, and flushed per
entry; both refuse a file whose first line is not their own header. They
exist for different readers.

| | run log | campaign log |
|---|---|---|
| option | `--log FILE` or `mariadb://` | `--log-file FILE` or `log_file` |
| entries | one session per attempt, one per run | one per run and campaign |
| replayable | yes — `report` restores | no — no steps |
| reader | `report` (all attempts or `--attempt N`), `report --campaign-log`, `compare`, `logs` | `campaign-log` (all campaigns or `--campaign N`), `report --campaign-log`, `jq` |
| answers | what happened, how long | what it concluded, against what |

**The run log** is the engine's record. A `session` line opens each attempt
with its time, tool version, and command line, and every run names its
attempt; a file written before the marker reads as attempt 1, and a
concatenated file starts a new attempt at each header. A database password
inside a recorded command line is replaced by `***` on writing and on
reading, so neither an old nor a new log can leak one. A run is one entry with
its initial marking, outcome, detail, crash attribution and kind, timestamp,
event and input counts, the ordered steps and events, the per-visit timing,
`first_error` when the run reached an error, and `properties` when the model
declares temporal properties (§6.13). Because the steps are there,
the log can be replayed and the colony rebuilt. From it:

- `report MODEL --log FILE` prints the coverage, outcomes, crash
  predictions, fixed claims, hook records, and the timing table; with more
  than one attempt it names them all, and `--attempt N` replays only one.
- `report --runs` or `--trace N` prints the recorded steps of every run or
  of one run in full; an event's note travels with it, and
  `--trace-to-error` cuts at the first error.
- `report --json FILE` writes the same figures for scripts;
  `--coverage-elements` adds every covered state and edge with its hit
  counts, and `fixed_disproved` names the claims a crash refuted.
- `report --transitions` prints each transition's visits and the three
  firing intervals without a database; `--since`/`--until` keep only the
  attempts that started in the window.
- `report --dot FILE` and `--net-dot FILE` draw the reachability graph and
  the Petri net itself, coloured by what the campaign covered;
  `--net-coverage FILE` writes those per-element counts as JSON.
- `report --dump-pheromone FILE [--tsuffix N | --ptail N | --suffix-kind
  property] [--ant-algorithm A]` writes the rebuilt colony: the per-edge
  values and the pairs.
- `compare MODEL --log A --log B` gives the Jaccard overlap (§10.6).
- `--log FILE` on a new campaign continues from the recorded runs, and
  `--reuse-log OLD` replays old runs against a new specification.
- In MariaDB, `logs URL` lists or deletes named logs, `--transitions` sums
  visits and intervals, and every run is a row with its attempt and full run
  JSON, so SQL can ask which runs crashed, which specification version they
  saw, or which attempt they belonged to.
- The file is ordinary JSON Lines; `jq` reads it like the campaign log.

**The campaign log** is the management diary. It carries the header, one
entry per finished run, and one per campaign, each with the campaign id, the
command line, the specification and SUT versions, a verdict, and the
coverage; a run entry also carries its temporal `properties` verdicts when
the model declares any (§6.13). It has no steps, so it cannot be replayed and no pheromone can be
rebuilt from it; its value is the audit trail and the quick answer "how did
the campaign go?". From it:

- `campaign-log FILE` prints the header and one block per campaign: verdict,
  stop reason, run, fault, and crash counts, coverage, wall-clock time,
  notes, and a command line that differs from the header's. `--campaign N`
  selects one attempt and `--last N` the last few.
- `campaign-log FILE --runs` adds every run entry of the selected attempts,
  oldest first, with its verdict, outcome, event count, new states and
  edges, and duration; each line is prefixed with its campaign id.
- `campaign-log FILE --json FILE` writes the header, runs, campaigns, and
  warnings as one JSON object for a report generator.
- `report MODEL --campaign-log FILE` shows the same header, campaigns, and
  runs as a read-only view, alone or below a run-log report; `--json` puts
  them under `campaign_log`.
- `jq` reads the untouched file; the reader changes nothing on disk, and the
  writer drops a killed fragment before its next append.

**What is stored, and what is rebuilt.** The run log stores each run's
steps, events, and timing, not the reachability graph itself. `report`
replays the steps to rebuild the markings and edges, and
`--coverage-elements` writes them out; the campaign log stores aggregate
counts. MariaDB keeps the same run JSON plus the per-transition aggregates,
not a table of markings and edges. A changed specification therefore cannot
inherit the old coverage directly: `diff` names the structural changes, and
`--previous OLD --reuse-log LOG` replays the old runs that still fit and
reuses their pheromone only (§8.9). Storing every marking and edge would
duplicate the graph and would age as soon as the model changes; rebuilding
from the steps keeps the log portable.

**Pair-layer logs as baselines.** The pair store is not written as such; the
recorded steps are. A log recorded with `--tsuffix N`, `--ptail N`, or
`--suffix-kind property` replays into a vanilla campaign (`--tsuffix 0`):
the steps restore the coverage, and the pairs are simply not rebuilt. The
reverse also works: a vanilla log replayed with any of those settings
rebuilds the pairs from its steps — trace pairs from the step hashes, or
property pairs from the aligned residual context of the recorded steps. The
pairs follow the current campaign's setting, so the kinds of log are
interchangeable as baselines; the setting only decides how finely the
restored pheromone is consulted. With `--property-coverage`, the recorded
per-run residual coverage, vacuity and antecedent facts replay with the log
regardless; giving the campaign or `report` `--property-coverage` also
rebuilds the `(edge, residual)` pair counts from the same steps (§6.13).

Use the run log when you need the steps, the timing, or a continuation; use
the campaign log when you need the verdict and the revisions that produced
it. `report --log RUN --campaign-log DIARY` shows both in one inspection,
with the diary read-only and the replay untouched. The **JSON report**, the
**pheromone dump**, and the **Graphviz drawings** are extracts written at
the end of an inspection, not logs. A run-log extract can be regenerated at
any time; a campaign-log entry cannot, because the diary also carries
`--log-note` and the command line, which the run log never records.

---

## 11. Glossary

| term | meaning |
|------|---------|
| **SUT** | system under test — the thing being tested |
| **model** | the Petri-net description of the SUT's behaviour |
| **place / token** | a situation / a marker in it; which places hold how many tokens is the **marking** — the model's current situation |
| **transition** | an action that moves tokens; **controllable** (tester input), **observable** (SUT output), **internal** (model bookkeeping; silent unless traced) |
| **label** | the word exchanged with the SUT on the wire |
| **marking** | which places hold how many tokens; **initial**, **target** (§5), **error** (§6) are named kinds of it |
| **reachability graph** | every state the model can be in and every way to get there (§3) |
| **state / edge** | one reachable marking / one possible firing in that graph |
| **deadlock** | a state where nothing can fire — stuck by definition; the `quiescence` outcome needs the SUT to be silent at such an ordinary state (§6.5, §6.12) |
| **livelock** | a cycle without a legitimate exit — static (a terminal cycle) or run-time (busy without progress); the `livelock` outcome is the run-time heuristic (§6.6, §6.12) |
| **strongly connected component (SCC)** | a maximal set of graph states in which every state reaches every other; a terminal one has no edge leaving it (§6.12) |
| **trace** | the ordered steps of one run (§4) |
| **definite step** | a step the tool knows exactly (certain); ambiguous stretches are credited transition-wise only |
| **run / campaign / round** | one encounter with the SUT / all runs of one invocation / one invocation (§4) |
| **attempt (of a log)** | one campaign invocation's span in a run log, marked by a `session` line and named `campaign` in the campaign log; `report --attempt N` and `campaign-log --campaign N` select one (§8.3, §8.8, §10.7) |
| **run log** | the record every run is appended to — a file or a named log in a MariaDB database; a session line opens each attempt, continued runs replay, and `report`, `compare`, and `logs` read it (§4, §7.3, §8.3, §10.7) |
| **usage cap** | a campaign boundary (`--max-runs`, `--max-markings`, `--max-events`, `--max-states`, or `--budget`) that ends the experiment before coverage is complete; a capped run or campaign is shown as `stopped` with the cap as its explanation, and the JSON/log carry `termination` (§8.5) |
| **MariaDB run log** | the optional database backend: `mariadb://` URL, one `eggembt_logs` row per named log with the schema version, one `eggembt_sessions` row per attempt with its quiescence timer, one `eggembt_runs` row per run with its attempt, note-truncation flag, and full run JSON, and one `eggembt_transitions` row per run and transition for visit and duration statistics (§8.3) |
| **firing interval (upper bound)** | the event-to-event time that carried a visit; includes transport and timer grain, so it bounds the firing time rather than sampling it (§8.3) |
| **input-to-output interval** | the agent's capture of an input acknowledgement to its capture of the identifying output; excludes the transport to and from the tester (§8.3) |
| **end-to-end interval** | the tester's send of an input to its processing of the identifying event; includes both transports (§8.3) |
| **crash kind** | the machine-readable death category (`segfault`, `abort`, `normal-exit`, ...) beside the human-readable label (§8.2, §8.3) |
| **campaign log** | the management-facing JSON-lines diary beside the run log: header, run and campaign entries with campaign id, command line, versions, verdict, and coverage (§8.8) |
| **campaign-log reader** | `eggembt campaign-log FILE [--campaign N \| --last N] [--runs] [--json FILE]` validates the diary and prints its campaigns, runs, and warnings; `report --campaign-log` shows the same view beside a run-log report, and the diary is never replayed (§8.8, §10.5, §10.7) |
| **specification version / SUT version** | the free-form `spec_version` and `sut_version` strings that tie a model and a campaign to a revision (§2.3, §8.8) |
| **structural compatibility** | equal graph fingerprints: every place, arc, bound and initial marking is the same, so old pheromone is structurally reusable; labels and annotations may still differ, and replay decides whether a run fits (§8.9) |
| **coverage** | what has been tested so far, counted per transition/place/state/edge; complete after `--threshold` visits |
| **coverage overlap (Jaccard)** | how much two coverages coincide: `|A ∩ B| / |A ∪ B|` per transition, state, and edge set, presence only (§10.6) |
| **novelty** | the colony's "unexplored smells interesting": each edge's weight normally carries `1/(1 + hits)`, Scratch/Persistent replace it with `(1 + n_cov + eta*n_ant)^(-kappa)` and, with `--property-coverage` on and a non-empty residual tuple, use `(edge, residual)` pair counts; an ant at a state with an uncovered way out deposits 1.0 and ends its walk (§7.1, §6.13) |
| **target marking** | a situation the campaign seeks; **intentional** ones end the campaign successfully (§5) |
| **target phase** | `seeking` while a target is still a goal; `satisfied` (matured, meaning its "visited N times" criterion is reached) once its policy count is reached, after which its states are forbidden (§8.5) |
| **phase veto** | the suggester's default refusal to move into a satisfied target; `--satisfied-target-policy` relaxes it (§8.5) |
| **off-target region** | states from which no target marking is reachable — a repellent region (§5) |
| **error marking / error transition** | a declared forbidden situation / step (§6.2, §6.3) |
| **deviation** | an event the model cannot explain (§6.4) |
| **quiescence** | "nothing more will come" — reported after `--quiescence` ms of silence |
| **post-mortem** | a snapshot or a deliberate crash at an error, to examine the SUT's state |
| **debugger agent** | `gdb-agent`: an agent that runs an unmodified, possibly optimised SUT under gdb; breakpoints are the observations, and a signal stop is a real crash with a gdb stack and core file (§6.7, §8.2) |
| **aborted** | a run ended by infrastructure trouble, not by the SUT (§6.8) |
| **ant colony** | the steering heuristic: virtual ants walk the graph and lay pheromone (§7.1) |
| **pheromone** | attract/repel deposits on edges that steer later choices; evaporate; capped at `tauMax` |
| **pheromone dump** | the colony written as JSON (`--dump-pheromone`), keyed by markings, transition ids, and either T-suffix/P-tail elements or property residual tuples — never by session-local edge ids (§10.5) |
| **milestone** | a transition worth stepping on: deposits 1.5 × rank, never ends a run, does not legitimize a terminal cycle (§6.12) |
| **catastrophe** | the pheromone lesson of a found fault, priced by the way in (§6.10) |
| **T-suffix** | the list of truncated traces (mini-hashes of the recent trace) an arrival carries; the (marking, T-suffix) pairs are a finer pheromone basis (§7.2) |
| **P-tail** | the nested shortening of the T-suffix: deposit under every suffix length 1..N and look up the strongest match, so a partly different trace can still meet the lesson (§7.2.1) |
| **suffix cascade** | the recurrence the T-suffix elements follow — element k hashes the trace's last k steps (§7.2) |
| **property suffix** | the pair-store key `(marking, normalized tuple of (property_index, stable residual id))` selected by `--suffix-kind property` instead of the trace history; incompatible with `--tsuffix`/`--ptail`, and empty tuples collapse to marking-only keys (§7.2.2) |
| **property coverage** | the opt-in `--property-coverage` facts: per real run and aggregate, per property, the bounded set of stable residual ids reached, vacuity, response antecedent applicability/triggering, and the `(edge, residual tuple)` pair counts used by Scratch/Persistent novelty; ant visits stay virtual (§6.13) |
| **property goal** | an accepting temporal product state `(marking, residual)` that `--suggest-property-goals` lets the suggester target; bounded per query and ahead of ordinary coverage ties, never a predicted violation (§6.13) |
| **carry-over** | the pheromone teaching of earlier rounds, rebuilt merged and toned down into a continued campaign, optionally aged between the restored runs with matured findings spared (§7.3) |
| **merge channels** | the two independent halves of a rebuild: the good channel (attract: milestones and sought targets) and the bad channel (repel: catastrophe lessons); `--merge-good-only` and `--merge-bad-only` choose one (§7.3, §8.9) |
| **prelude / interlude** | a transition marked as setup before the actual work / as a passage inside it; it still covers, but it teaches no pheromone and does not price a catastrophe's way in (§2.3, §13.7) |
| **crash prediction** | a nondeterministic SUT crash declared in the model with its probable class; the campaign reproduces it until it is certain (§6.11) |
| **temporal property** | a finite-trace LTL formula over places with kind `require`, `forbid`, or `seek`; a satisfied property is a target bonus, a violated obligation ends the run `property_violated`, and an undecided formula is reported `unfinished` (§6.13) |
| **temporal residual** | what a temporal formula still owes after the markings observed so far, as a canonical bounded derivative with a process-independent stable id; each ant carries one per property and deposits only definite verdicts (§6.13, §7.2.2) |
| **fixed claim** | the model's `"fixed"` annotation that a known bug at a transition is repaired, optionally with bug-tracker references; metadata, not a target (§2.3) |
| **fixed disproved** | a spontaneous crash attributed to a transition whose `"fixed"` claim it refutes; reported per run and per report (§6.7) |
| **crash/fixed swap** | a transition that had `"crash"` in OLD and `"fixed"` in NEW (or the reverse); `diff` reports it and `--reuse-log` refuses the merge (§8.9, §13.6) |
| **attempt / crash (of the experiment)** | one definite visit of the predicted place while it seeks / one death attributed to it (§6.11) |
| **credibility level** | how certainly the experiment may conclude "deterministic" — `--crash-level`, 0.95 (§6.11) |
| **implicit crash** | a crash nobody predicted: an entry at the run's last credited step, the neutral class (§6.11) |
| **command hook** | a shell command attached to a transition (`"command"`); runs when its step is certainly fired, synchronously or asynchronously, once or always, optionally guarded by a place (§9) |
| **hook record** | the record of one hook execution (status, exit code, captured output); it travels in the run log, the command is not run again on a restore (§9) |
| **synchronized event** | a step of the SUT's own (`"sync": true`) at which the SUT is held until the tracker acknowledged the event; opt-in per transition and per campaign (`--sync-events`), capability-gated on the plug-in (§2.3) |
| **initial-marking capability** | the names a plug-in lists in its hello (`"initials"`) as the initial markings it can realise; the tracker rotates only over those, and an explicit `--initial` outside the list aborts the run (§8.2) |
| **ack** | the tracker's "handled, go on" for a synchronized event; it comes after the event's consequences, including a post-mortem, never for an ordinary event |
| **lifecycle input** | a controllable transition whose label is one of the reserved words `start`, `restart`, `stop`, `pause`, `resume`: the tester sends it, the SUT's own control does the work, and the engine supplies the landing or closes the gate (§2.3) |
| **lifecycle gate** | what the campaign may send next: **Running** (everything), **Paused** (`resume`, `stop`, `restart`), **Down** (`start`, `restart`); silence is expected while not Running (§2.3) |

---

## 12. The limits of the approach

The tool is a heuristic tester, and for every heuristic there is a certain kind problem
where the heuristic is not a good fit. This chapter collects the limits that were measured or
reasoned through while building it, so a user can recognise them instead of
blaming the model. The pheromone's failure modes are the first four; the
last ones concern the graph, the model's time, and the strategy.

### 12.1 The edge channel saturates, and a sought target outshouts it

The colony caps every edge channel at `tauMax` (10.0). A catastrophe's
deposit is 3.0 at the shortest way in and grows by 0.25 × 3.0 per input on
the way (up to 8 inputs), i.e. up to 9.0 per lesson; repeated lessons add
until the cap. A still-sought target deposits 2.0 by default, and every ant
that reaches it deposits again. The consequences
are sharper than "the target wins":

- **More walking is not more learning.** Once an edge is at the cap,
  further deposits change nothing; the channel cannot say "twice as bad".
- **A sought target and a catastrophe can both saturate the same edge.**
  While a crash prediction or an error is still to be produced, TargetBoard
  keeps it a goal, so its attract lands on the same edges as the
  catastrophe's repel. When both reach the cap, the *values* stop carrying
  information; only the choice rule's fixed weights decide. Raising or
  lowering the target's deposit changes how soon the cap arrives, not the
  saturated balance.

The fork benchmark (1008 states, 2010 edges; six runs of 200 events) shows
the first half. An edge-only colony is exactly as good as no colony:

```
no ants            crashes 5  long runs 1  covered 201
ants, no T-suffix  crashes 5  long runs 1  covered 201
ants, T-suffix 4   crashes 3  long runs 3  covered 586
```

Only the (marking, T-suffix) layer can say "the crash is the way in *via the
shortcut*, not via the safe route". The second half is the T2 sweep: with
the edge channel only, target attractions 0, 0.25, 0.5, 1, 2, 5 and 10 all
give five crashes, one long run, and 201 covered edges. The shared edge is
at the cap under both channels in every case; once that happens, the
suggester's fixed attract and repel weights decide and the deposit size no
longer matters. The answer to "can a weight change overcome it" is
therefore: only before saturation, and not on this model.

The readers-writers model makes the conflict visible and measurable. The
writer's grant edge leads to the sought `writer-active` marking and also to
the `writer-and-reader-overlap` error region. A six-run, 300-event campaign
against the built-in simulator, with the two grant transitions watched,
reports:

```
Edge-channel saturation
  writer_grant  20 edge(s), attract capped 19, repel capped 13, both 12;
                max attract 9, max repel 9.8
  reader_grant  18 edge(s), attract capped 18, repel capped 17, both 17;
                max attract 9, max repel 9.8
```

The `both` count is the number of edges on which the two lessons have
cancelled each other's information. That count, not the deposit weight, is
the diagnostic.

Scratch and Persistent change the novelty term, not this cap. Both replace
the `1/(1 + hits)` decay and its 0.01 floor with the count-based formula of
§7.1; the attractive channel still caps at `tauMax`, and a saturated edge
still loses its attraction during aging. A smoother exploration weight
therefore does not reopen a covered edge or resolve a target/catastrophe
collision; the saturation watch remains the first check, and the
Scratch/Persistent options remain experiments rather than a cure. Tabu
changes only the input-choice weight multiplier for remembered edges, so it
too leaves saturation, novelty, and the channel cap unchanged.

**Detecting it.** `--edge-channel-saturation-detection T...` takes one or
more transition ids. It watches every edge *into* those transitions (the
incoming edges, because that is where a deposit lands) and, at the end of
the campaign, reports per transition:

- how many watched edges exist;
- how many reached `tauMax` on the attract channel;
- how many reached it on the repel channel;
- how many reached it on both (the irreducible conflict);
- the largest attract and repel values seen.

The same block is in the JSON under `edge_channel_saturation`, with one
object per transition. It is a diagnostic, not a fix: it tells the test
engineer which lesson is being shouted down, so the next step can be a
T-suffix or P-tail (separate the routes), a modelling change (split the
transition or introduce a milestone), or an explicit decision to accept the
limit. The command is also accepted by `report`, which rebuilds the channels
from the log and then applies the same watch.

The unresolved frontier's deposit has the same ceiling. The ants' default
is 1.0; `--unexplored-attraction N` can raise it to 1000, but 64, 256, and
1000 produce identical campaigns through 308 runs on the long-running
pipeline, because the five-step back-propagation halo is already at
`tauMax` at every depth when N is 64. At 50, 100, and 200 equal runs,
values 4 and 16 stay within about 1 % of the default, and 64, 256, and
1000 within half a percent through 290 runs; 0 has 30 % fewer markings
and 28 % fewer edges at 100 runs, and 28 %/25 % fewer at 200. The default
is the setting to keep; an exceptional value is not a tuning win.

### 12.2 The pair layer matches exactly, so it is only as good as the repetition

The pair key is the marking plus the **complete** T-suffix list, element for
element. There is no similarity, no wildcard, no generalisation:

- Two arrivals whose last *j* steps agree but whose earlier steps differ are
  different pairs. A lesson at one does not transfer to the other.
- A short list (`--tsuffix 1` or 2) merges many routes and the crash lesson
  spills onto safe ones; a long list (7 or 8) fragments the arrivals so
  finely that the same route is rarely met twice and no lesson accumulates.
  The default off (0) means the layer does not exist; 4 is the useful
  middle.
- The store's size follows the number of distinct (marking, suffix)
  combinations actually visited. It is pruned only when both channels have
  evaporated below 1e-4, so a long campaign with a long suffix can carry a
  large store.

Consequently, pheromones do not help when **the same mistake is never
repeated along the same recent history** — a genuinely new route each time,
or an SUT whose step timing differs on every visit. There is nothing to
learn from; the campaign is then a random walk with coverage bookkeeping.
The exact cascade is also the reason a *near* repetition does not count:
the last step alone (`--tsuffix 1`) distinguishes less than the user might
expect, because the first element already erases everything before it.

### 12.3 Evaporation and long runs

Per suggestion, the attract loses 10 % and the repel 2 % by default; both
rates are switches (§7.4), so the schedule and the rate can be chosen
separately. The repel half-life is about 34 suggestions; after 200
suggestions, 1.8 % is left. So:

- **Within one long run**, a lesson from its beginning is essentially gone
  by its end unless `--evaporate-between-runs` is used. This is the stage at
  which evaporation ruins progress: not at the first suggestion, and not
  between short runs, but *inside a run that makes many suggestions*.
- **With boundary aging**, the opposite risk appears: one very long run
  ages nothing at all until it ends. A wrong lesson laid early can steer
  the whole run, and a lesson from the previous run survives at 98 % even
  if the SUT has changed in between. There is no adaptive rate.

The campaign repeats runs exactly because a run is short enough to be
recoverable; evaporation is the second line of defence, not the first.

The sweep behind the default (`journal.md` §31) moves the per-suggestion repel
rate from 0.005 to 0.10: every rate gives the same outcome on the benchmark
— 3 crashes, 3 productive runs, about 586 covered edges — even where the
nominal retention over a run falls to nothing. The reason is the timing:
the fork is reached about five suggestions after the run starts, so only a
short interval has to survive, and the pair repel plus the safe route's
attract protect it twice. Aging between runs is still visibly better (2
crashes, 4 productive runs, 777 edges), and the same rate × run length gives
the same profile.

The plateau was measured on the shallow fork, so v0.2.3 measured the deep
case directly. With a 200-step corridor, six runs of 500 events, and the
ring reduced to 200 positions, per-suggestion aging gives 5 crashes, 1 long
run, and 500 covered edges; boundary aging gives 2 crashes, 2 long runs, and
605 edges. A four-times slower per-suggestion rate
(`--evaporation-repel 0.005`) gives 2 crashes, 2 long runs, and 605 edges —
the boundary result. So a very long run does
argue for a lower per-suggestion rate: the default is tuned for intervals of
tens of suggestions, not hundreds. Boundary aging needs no such adjustment,
because its retention is one rate step per run whatever the run length; its
risk is the opposite one, a stale lesson steering a whole run. The
long-running campaigns price that risk: at 100 equal runs, boundary aging was
about 10 % behind vanilla on the repair-heavy pipeline; at 800 runs the gap
had narrowed to 1–2 %, and it used about 15 % less CPU. Neither schedule is
uniformly better; the interval and the staleness decide.

The bounded-trail variant of §7.1 does not change this picture on the
measured models: with MMAS the fork and the 200-step deep corridor have the
same crashes and productive runs as with the classic rule, and the
readers-writers means differ by less than one standard error. A floor keeps
a trail from being forgotten, but the decisions here are dominated by the
pair layer and by the deposits themselves, so a floor alone is not a
retention mechanism.

### 12.4 When the target and the catastrophe are indistinguishable

Even the pair layer cannot separate two routes whose recent histories are
identical. If the crash and the safe continuation are enabled from the same
state and the model offers no observable difference before the choice, then
"arrive at the choice via route A" and "via route B" are the same pair. The
campaign can only alternate at random, and no amount of pheromone makes it
certain. The same holds if the crash happens on the *first* step after an
unmodelled initial action: with no prefix to hash, there is no pair at all.

The practical answer is model design, not more pheromone: make the
difference observable (a place set by an earlier output, a milestone, a
sync event), or accept that this crash is only reachable by repetition.

### 12.5 The graph is finite, and the pheromone only knows the graph

`--max-states` (default 1,000,000) and the lazy expansion budgets (500
states ahead per suggestion, 200 per ant iteration) bound what the tool
knows. Pheromone, distances, and targets all live *inside* the explored
graph:

- A target or error beyond the truncation is invisible: the suggester can
  report `Stuck` (goals exist but none is reachable from here) although the
  SUT could reach them. The run then ends and a new run restarts; the
  campaign may still never get there.
- The frontier tier is the only signal toward unknown territory (an ant
  deposits 1.0 and ends its walk there). That is a weak signal compared to a
  target's 2.0, and it disappears once the expansion budget is exhausted.
- A model whose state space is genuinely huge will spend its budget on the
  graph before it tests, or will test only the explored part. `explore`
  reports the truncation; the campaign JSON and the console say when states
  were cut off.

### 12.6 Human and timing unpredictability

A transition marked `"unpredictable": true` is stepped by a human operator.
Two things follow: the model cannot say *when*, and the tool cannot price
the wall-clock way in (the delay measured a human, not the SUT), so
catastrophe deposits stay flat. The ants' plans assume the environment moves
by the model's rules; a human action that is not pinned by an observable
output can move the SUT to a marking the pair layer did not predict, and
the learned suffix then belongs to the wrong situation. Run-time livelock
detection (`--livelock-timeout`) and the idle timeout are wall-clock
judgements too: a slow but honest SUT can be declared stuck. §6.12 separates
that run-time judgement from the static terminal-cycle finding.

### 12.7 The model must be right, and the strategy is a trade

Everything above assumes the model describes the SUT. A wrong model is the
worst case for a pheromone-driven tester: the colony learns confidently
about a system that does not exist, the suggester vetoes inputs that lead to
"forbidden" states the real SUT would not enter, and a deviation is
reported late. `check` and `explore` are the cheap cures; a first
`--simulate` campaign is the second.

The strategy options are deliberately a trade, not a free lunch.
`--goal-priority targets` can starve coverage of fresh behaviour (the fresh
edge keeps losing to the target); `--goal-priority coverage` can postpone a
sought error indefinitely on a large model; `--error-priority seek` accepts
crashes and dumps, which will cost wall-clock time, and `--error-priority avoid`
may keep the campaign away from the very error it was asked to reproduce.
The wall-clock budget then truncates the campaign wherever it happens to
be — before the target, if the target was late. None of these is a bug;
they are the reason the strategy is declared per model and overridable per
campaign.

### 12.8 The phase veto is a hard rule only at its default

`--satisfied-target-policy penalise` and `ignore` remove the suggester's
only absolute rule. The hazard term is a penalty in *steps*, so a goal that
is close enough behind a satisfied target can still win: at `balanced`, a
certain entry costs 20 steps, which is a lot but not infinite; `ignore`
removes even that. The run that enters the target still ends with the
target's outcome — `error_reached`, `quiescence`, or a completed campaign for
an intentional target — so the price is paid in whole runs, not just in
suggestion steps. On a model where the satisfied target is the only
corridor, that is the point; on a model where it is a shortcut to a place
you can reach safely another way, the runs are simply lost. `veto` remains
the default for that reason.

### 12.9 The rare hunt spends coverage by design

`--hunt-rare` does exactly what it says: the rare transitions outrank
everything else, including fresh coverage, and the campaign refuses to call
itself complete while one is still unseen and still has attempts. That is
the point of the switch, but it is also a real cost:

- **`p` is not a measurement.** It is reported in `check`, the console and
  the JSON, but the engine cannot verify the SUT's real odds and does not
  use it. Marking a common move as rare spends the campaign on it.
- **An attempt is a dwell, not a trigger.** The budget bounds how often the
  campaign waits. `{"attempts": 100, "wait-for": 60000}` can mean a hundred
  minutes of deliberate silence, each one a suggestion not spent on fresh
  coverage. A `wait-for` that is too short can miss a slow SUT; one that is
  too long can eat the budget.
- **A rare move of the SUT with `wait-for: 0` spends no attempt.** It
  produces the ordinary stay-put-and-listen wait, bounded by the idle
  timeout and the run limits instead.
- **An unreachable rare transition keeps the campaign alive.** If its
  enabling place never holds a token in the explored graph, no dwell can
  happen and no attempt can be spent, but the transition stays pending; the
  campaign runs to `--max-runs`, `--max-markings`, `--max-events`,
  `--max-states` or `--budget`, and the stop reason names the rare hunt.
- **The idle timeout is suspended during a dwell.** A SUT that hangs inside
  one is noticed only when the dwell ends; a stop request and the budget are
  still honoured.
- **Attempt budgets do not survive a run log.** A continued campaign starts
  the budget fresh; only definite transition hits are restored. A rare
  transition can therefore be hunted again after every restart of the tool.
- **The hunt cannot outrun a wrong model.** A rare move that the SUT makes
  only under conditions the model does not describe cannot be hunted by
  waiting at a state the model believes in; that is a modelling problem,
  like the indistinguishable target and catastrophe of §12.4.

`--require-complete` treats a still-pending rare transition as incomplete,
which is consistent with the hunt's own notion of completeness: the campaign
has not done what it was asked to do yet.

### 12.10 How long a run should be

`--max-events` bounds one run, not the campaign. A run that reaches it keeps
the outcome `completed`, is shown as `stopped`, and carries
`"termination":"usage-cap"`; it is not an abort (§8.5). A campaign with a
`--budget` can therefore spend the same time on many short runs or on a few
long ones, and every run starts again at the model's initial marking while
the coverage and the pheromone stay with the campaign. The natural question
is which shape buys more coverage. The benchmark in `tests/tst_comm10k.cpp`
was built to answer it: four communicating machines over a ring of four
binary channels, 24 places, 36 transitions, exactly 10,000 states and
64,000 edges, four goals, and four error states, run for ten minutes at 50,
200, 800, and 3200 events per run on three seeds (`journal.md` §32). A copy
of that model with two `seek` goals, a `require` safety property, and a
`forbid` property is used for the fixed-seed comparison of non-temporal
(`--no-ant-monitor`) and temporal ants: `tst_comm10k` asserts deterministic
state, edge, residual, verdict, and ant-prediction counts and prints the wall
times without treating their ratio as a failure condition (journal §82).

The answer is that run size is a weak lever: neither many tiny runs nor a
few huge ones is better. On the mean of the three seeds:

```
events per run   edges covered   edge per event
     50             12,198           0.918
    200             12,527           0.960
    800             13,254           0.966
   3200             11,798           0.972
```

The best-to-worst mean spread is 12 %, and the seed-to-seed spread within
one size reaches 41 % (200 events: 9,851 to 13,955), so there is no sharp
optimum. Two trends are reliable. First, a shorter run re-tests its initial
region on every restart: per event it covered 4-6 % fewer new edges than a
run of 200 or more. Second, both extremes were weak on the mean; four runs
of 3200 events per campaign was the weakest, and 50 events per run was not
better than the middle. The 800-event middle was best on average, but it won
only two of the three seeds.

The practical reading:

- The default `--max-events 10000` is a safety cap, not a recommendation.
  It protects the campaign from one runaway run; it does not make coverage
  better or worse by itself.
- Choose `--max-events` for what the run boundary really controls: how much
  of a bad run has to be repeated, how often the SUT's setup is paid, and
  how deep one run goes before the campaign restarts. A long run can reach
  behaviour near the end of a deep path; a short run restarts from the
  initial marking more often.
- If coverage is the only goal, start in the middle (a few hundred to a few
  thousand events) rather than at either extreme, and measure your own
  model: the comparison is cheap to repeat with `--budget` and two values of
  `--max-events`.
- Run length is the one lever that changes the *memory*, not only the setup
  cost: with per-suggestion aging, a run of thousands of suggestions needs a
  lower repellent rate, or `--evaporate-between-runs`, to keep a lesson
  across the run (§12.3).

---

## 13. Test strategy considerations

The tool can explore, steer, record, and compare; it cannot decide what the
system is supposed to do. This chapter collects the decisions that remain
with the test architect. The mechanics are in §8.8 (the record) and §8.9
(comparing versions); the measured limits are in chapter 12.

### 13.1 The model is the oracle

A net is used as an oracle: a step the model cannot explain is a deviation, a
marking the model declares erroneous is a finding, and the part of the
reachability graph that no run has visited is untested. The state space, the
target phases and the off-target region are all derived from the model. If
the model is wrong, they are wrong in the same way. A wrong model is the
worst case for a pheromone-driven tester: the colony learns confidently about
a system that does not exist.

`check`, `explore`, and a first `--simulate` campaign are the cheap cures. They
do not prove that the model matches the SUT, but they catch the ordinary
mistakes — an unreachable target, a place bound that makes a branch
impossible, a terminal cycle, a transition that can never fire — before the
campaign spends its budget.

### 13.2 Coverage is not correctness

Coverage is a property of the reachability graph, not a proof about the SUT.
A campaign can cover every modelled transition, place, state, and edge and
still test the wrong system, because the model itself is the oracle. An
erroneous specification can be covered completely. "Complete" in the report
means "everything the model declares has been visited and every target is
satisfied or deliberately avoided"; it does not mean "the SUT is correct".

The practical consequence is that a green campaign is evidence about the
model's coverage, not about the product's quality. The model, the targets and
the labels need their own review, exactly like test code.

### 13.3 Targets, errors, and the off-target region

A campaign is complete relative to the declared targets, not relative to the
SUT. Choose targets that are reachable, make a target intentional only when
reaching it should end the campaign, and choose the error policy (`once`,
`until_covered` or `avoid`) to match the test question. An error marking with
`until_covered` and a hit budget asks the campaign to reproduce the error a
fixed number of times; `once` asks for one observation; `avoid` treats it as
a catastrophe from the start.

The off-target region is the set of markings from which no target marking is
reachable. It is computed from the graph and the target set, so changing a
target changes the region. The colony repels the entrances to that region;
that is the static part of the steering. A target that is unreachable for
another reason — a missing arc, an impossible bound, a guard that never
opens — is not in the region but still cannot be reached; the campaign stays
incomplete and says so.

The strategy keys `goals` and `errors` change the weights and deposits, not
the state space. They are advice about how to test, not properties of the
SUT. The phase veto is the only hard rule at its default: a satisfied
target's markings are forbidden to the suggester. `--satisfied-target-policy
penalise` and `ignore` trade that safety for reachability, and the price is
paid in whole runs, not only in suggestion steps (§8.5, §12.8).

**Full coverage is possible, but the SUT decides what it can reach.** The
readers-writers model has 50 reachable states and 148 edges; twelve states
lie in the `writer-and-reader-overlap` error region, the other 38 are safe.
The original target, `critical-section-empty`, describes only the idle
state, so the two active situations had no goal of their own. The model now
declares `writer-active` and `three-readers-active` as non-intentional
targets: a writer in its critical section, and three readers in theirs.
Both are safe; the error marking needs a writer and a reader at the same
time. A non-intentional target neither ends a run nor legitimizes a terminal
cycle; it only enters the target board and the ants' deposit.

The effect is measurable. A 300-run campaign with the buggy mode of the
agent covers all 50 states (all 38 safe and all 12 error) and 134 of 148
edges. The erroneous SUT enters the overlap region even when the suggester
avoids it. The `once` target is marked satisfied after the first run, and
the phase veto then keeps the *planner* out of the region, but it cannot
stop the buggy SUT from failing on its own; the first six runs cover all
twelve error states. The fixed mode, which never overlaps, covers 37 of
50 states and 70 edges: it reaches 37 of the 38 safe states, including
`three-readers-active` in the first run, but it cannot reach the twelve
error states because its behaviour is correct. The one safe state the
fixed mode misses, `writer_queuing:2, reader_idle:3`, is an ordering state
that the built-in
simulator covers; with `--satisfied-target-policy ignore`, the simulator
covers all 50 states and 147 edges. Every safe state is therefore reachable
by some SUT, and the error states are reachable by a faulty one.

The lesson is not to weaken the error target. If the test question needs
the error region, use a SUT (or a fault injection) that can actually enter
it; if the product is fixed, the twelve error states are unreachable by
design and the fixed mode's 37/50 is the honest result.
`--satisfied-target-policy ignore` or `penalise` is for a model whose only
route to coverage passes a satisfied target, not a substitute for a faulty
SUT.

### 13.4 Evolving a specification: structure and meaning

When the specification changes, keep two questions apart:

1. **Is the underlying graph the same?** The graph fingerprint hashes the
   places and bounds, the transitions and their weighted normal and inhibitor
   arcs, and the named initial markings with their tokens. If it is unchanged,
   every old edge and initial marking still exists. Labels, kinds, target and
   error annotations, the strategy, and the metadata may still differ.
2. **Does a recorded run still fit?** `--reuse-log` replays each old run
   against the new net. A run whose initial marking or recorded observations
   no longer fit is skipped and teaches nothing. A run that fits contributes
   its pheromone, scaled by `--restored-pheromones`, but not its coverage.

The first is necessary for wholesale reuse, not sufficient for semantic
correctness. The second is a guard, not a proof. A label change is caught only
where an old run observed the moved label and only when the label is no longer
possible in that marking. Two labels that are possible in the same marking
can be swapped without the replay noticing. The next section shows both
cases on the ATM.

The practical sequence is: bump `spec_version` (and `sut_version` if the
product changed), run `eggembt diff OLD NEW`, read the comparison, reuse into
a small campaign, and inspect the replay count before trusting a large merge.
The old pheromone is second-hand; the default 50 % carry-over and
`--evaporate-restored-pheromones` exist for that reason. A merge is a
convenience, not an oracle.

### 13.5 The erroneous-edit experiment

The ATM model makes the boundary concrete. It has 22 places, 22 transitions
and three initial markings. A four-run log is recorded against the original
model at simulator seed 5. Then two erroneous label swaps are tried.

**A sequential swap.** Swap `card.read` and `pin.accepted`. The reachability
graph is unchanged; the comparison reports two transition changes. On reuse,
the runs that observed `card.read` at the old marking no longer fit, because
that label is not possible there in the new specification:

```
Reusing pheromones from atm-old.jsonl: 2 of 4 run(s) replayed, 2 skipped
```

The event replay caught part of the semantic error, but only the part the old
runs actually exercised.

**A concurrent swap.** Swap `withdraw.request` and `card.return` instead.
Both transitions are enabled in the marking `authed`, so both labels remain
possible there. The graph is unchanged and every old run fits:

```
Reusing pheromones from atm-old.jsonl: 4 of 4 run(s) replayed
```

The second edit is semantically wrong — the withdrawal input now returns the
card and the return input requests a withdrawal — but the tool cannot see
it. The SUT accepted the change in the sense that the simulator follows the
model; the point is not that the SUT rejected it. The point is that the
pheromone was reused wholesale on a specification whose meaning had changed.
Structural compatibility is not semantic compatibility. The specification
writer and the programmer, not the colony, are responsible for the meaning of
every label and for the order of events.

### 13.6 What to merge, and what not to

The rebuilt teaching has two independent channels: the good one (attract:
milestones and sought targets) and the bad one (repel: catastrophe lessons).
`--merge-good-only` and `--merge-bad-only` choose one; the flags are mutually
exclusive and apply to both `--log` continuation and `--reuse-log` (§7.3,
§8.9).

The choice is a strategy decision, not a correctness switch. After a SUT fix,
the old bad channel may describe crashes that no longer exist, so
`--merge-good-only` keeps the goals but drops the stale fears. After a noisy
goal history, `--merge-bad-only` keeps the crash lessons but drops the old
goals. A crash that is still `seeking` normally deposits attract on the way
back to its site; with `--merge-bad-only` that attract is left out, so the
same run falls through to the catastrophe repel and the bad channel still
learns to avoid the site. Neither channel is validated by the merge: the
flags decide what is remembered, not what is true.

When the merge itself is still wanted, the erasure switch is the surgical
answer to a fixed bug: `--erase-pheromone TRANSITION` keeps the coverage and
the rest of the teaching but drops the named transitions' edge channels and
pair contexts after the merge (§7.3, §8.3). Erase the repaired transition
and the trace that led to it; a whole-channel flag is for a suspect channel,
not for one repaired site.

There is one edit the merge flags do not rescue: a crash/fixed swap. If OLD
predicts a crash at a transition and NEW claims the same bug fixed (or the
reverse), the old pheromone teaches the opposite of the new claim. The
comparison reports the swap and `--reuse-log` refuses to merge, whatever the
merge channels say (§8.9). The correct response is to test NEW from its own
knowledge, or to record a fresh campaign, not to tone the old teaching down.

### 13.7 Prelude and interlude are claims

`"prelude": true` and `"interlude": true` keep a step out of the pheromone
history. The step still fires, still counts as coverage, and still reports a
milestone, but it deposits no edge or pair pheromone and does not price a
catastrophe's way in (§2.3, §7.3). The two keys are mutually exclusive.

This is a modelling claim: the step is not part of the behaviour the campaign
should learn. Marking a productive step as a prelude removes its teaching;
marking a setup step as normal lets the colony learn the setup. The marker
changes neither the state space nor the oracle, and it does not make a wrong
model right. Use it when the setup or the passage is genuinely boilerplate,
not when the pheromone is inconvenient.

The marker does not weaken the pair layer on the four-run fork benchmark
(200 events per run, seeds 1–3). Marking the five-step corridor as a prelude
gives the same two crashes, two long runs, and 394 covered edges as the
corridor normal. A run's trace starts empty, so the corridor contributes no
prefix to the pair key, and the deciding step itself — `mine` or `safe2` —
still separates the two routes. The marker changes what the colony learns
from the setup, not whether it can distinguish the routes. An earlier
measurement collapsed to 201 edges because the trace survived across run
boundaries, so the catastrophe pair was deposited under a key the next run
never looked up; the per-run reset removes that fault (`tst_pheromone`,
`preludeCorridorOnTheForkBenchmark`). Used together, T-suffix 4 keeps the
deciding step in the pair key and the prelude keeps the boilerplate out;
that is the combination the benchmark supports. Mark a prelude when the step
is boilerplate to the decision, not to hide inconvenient pheromone.

### 13.8 A frontier target behind a large explored region

When most of the reachability graph is already known and the next question
is at its edge, the campaign can spend all its effort on the large old part.
The recipe is to make one frontier marking an intentional **target**, label
the trace to it as **milestones**, and mark the setup before the trace as a
**prelude**; `--goal-priority targets` then puts the target and the
milestones ahead of fresh coverage.

The unit test `frontierTargetRecipe` builds the smallest version: 600 old
branches at a hub, a 20-step prelude from the initial marking to the hub,
and a 50-step unexplored corridor whose first marking is the target. Four
runs of 200 events, seeds 1 and 2:

```
                         runs  target hit  covered  milestone  prelude
plain (no target)           4       no          740       -         -
intentional target          1       yes          21       no        no
target + milestone+prelude  1       yes          21       yes       0.00
```

Three findings:

1. **The priority target is the decisive lever.** Without it the suggester
   spends every run on the old branches and never enters the corridor. With
   it, the first run ends at the frontier before the old region is touched.
   The milestone and prelude do not change that first reach on this
   one-step frontier.
2. **The modelling claims hold.** The frontier step is reported in the run's
   `milestones_reached`, and the prelude edges carry exactly zero attract
   pheromone after the campaign while the frontier edge carries the target's
   and the milestone's deposit (2.25 in the test). A prelude is not a
   shortcut around coverage: the steps still count, they only teach nothing
   (§13.7).
3. **Distance is the limit.** A target 50 steps beyond the hub is not
   reached before the old region when the old branches are still fresh: the
   suggester's step cost grows with the distance, and a one-step pheromone
   bonus cannot outweigh a 50-step detour. The recipe works when the
   approach is *already explored* (the target is at the edge of the known
   graph) or when the corridor's milestones are the only fresh thing left.
   It is not a way to teleport across an unexplored region.

To use it: declare the frontier marking with `"intentional": true` in the
model's target list, give the trace transitions `"milestone": true` (a rank
if the deeper steps deserve a louder deposit), give the setup transitions
`"prelude": true`, and run with `--goal-priority targets`. Inspect the first
run's `milestones_reached` and the pheromone dump; if the target is not
reached, check the graph distance and the
`--edge-channel-saturation-detection` report before raising any deposit.

### 13.9 The record and the budget

A result is only as useful as the record that ties it to a specification and
a product revision. Declare `spec_version` and `sut_version` in the model,
and use the campaign log (`--log-file`, or the model's `log_file`) for the
management record: command line, versions, verdict, coverage, and notes. The
run log remains the engine's replayable record; the campaign log is the
compact diary beside it (§8.8). `--log-note` attaches a phase or a decision
to the header, the campaign entry, and the machine report's `notes` array.

The campaign limits are part of the strategy. `--max-runs` and
`--max-events` bound the effort, `--budget` bounds the wall clock, and the
seed fixes the tie-breaks and the ants. Two campaigns with different seeds
are not a controlled comparison; the run-length experiment of §12.10 shows a
seed-to-seed spread larger than the spread between run sizes on the mean. Run
length is a weak coverage lever, not a tuning constant. The rare hunt spends
coverage by design: its probability is descriptive, its attempt budget is the
real control, and an unreachable rare transition keeps the campaign alive
until a hard limit. A wall-clock budget truncates the campaign wherever it
happens to be; the stop reason and the campaign log record that it did.

**A daily long-term campaign.** A campaign too large for one sitting can be
split by a wall-clock or run cap and continued the next day from the log.
The setup used for the long-running pipeline is:

    ./build/eggembt campaign contrib/long-running.json \
      --agent "./build/long-running-agent both-fixed" \
      --quiescence 40 --goal-priority coverage \
      --budget 300s --max-runs 180 \
      --log contrib/long-running.runs.jsonl \
      --log-file contrib/long-running.campaign.jsonl \
      --log-note "L1 daily campaign, 15 December 2026, day 1: about 5000 new markings"

Day 1 stopped on the run limit after 180 runs and 91.8 seconds, at 5,032 of
32,252 markings and 5,568 of 43,002 edges. Day 2 kept the same model, agent,
priority, and quiescence, raised the run cap to 240, and added the marking
cap:

    ./build/eggembt campaign contrib/long-running.json \
      --agent "./build/long-running-agent both-fixed" \
      --quiescence 40 --goal-priority coverage \
      --budget 300s --max-runs 240 --max-markings 5000 \
      --log contrib/long-running.runs.jsonl \
      --log-file contrib/long-running.campaign.jsonl \
      --log-note "L1 daily campaign, 15 December 2026, day 2: about 5000 new markings"

It added 240 runs, 3,864 markings, and 4,584 edges, in 111.9 seconds and
103.5 seconds of CPU, reaching 8,896 of 32,252 markings (28%) and 10,152 of
43,002 edges (24%), with all 138 transitions again. The run limit stopped
it, not the marking cap, so the cap is headroom rather than the control.
`--log` replays the old runs, restores their coverage and their pheromone
(50 % carry-over by default), and starts a new attempt; the campaign log is
the day's management record. The easy frontier is consumed first, so the
marginal yield per run fell from 28.0 to 16.1 new markings as the series
continued.

Day 3 used the same command with the day 3 note:

    ./build/eggembt campaign contrib/long-running.json \
      --agent "./build/long-running-agent both-fixed" \
      --quiescence 40 --goal-priority coverage \
      --budget 300s --max-runs 240 --max-markings 5000 \
      --log contrib/long-running.runs.jsonl \
      --log-file contrib/long-running.campaign.jsonl \
      --log-note "L1 daily campaign, 17 December 2026, day 3: about 5000 new markings"

It added 240 runs, 2,718 markings, and 3,291 edges, in 97.7 seconds and
88.4 seconds of CPU, reaching 11,614 of 32,252 markings (36%) and 13,443 of
43,002 edges (31%), with all 138 transitions again. The run limit stopped
it again; the 5,000-marking cap is still headroom. The marginal yield fell
from 16.1 to 11.3 new markings per run, and the daily additions have more
than halved since day 1 (5,032, 3,864, 2,718).

Day 4 used the same command with the day 4 note:

    ./build/eggembt campaign contrib/long-running.json \
      --agent "./build/long-running-agent both-fixed" \
      --quiescence 40 --goal-priority coverage \
      --budget 300s --max-runs 240 --max-markings 5000 \
      --log contrib/long-running.runs.jsonl \
      --log-file contrib/long-running.campaign.jsonl \
      --log-note "L1 daily campaign, 18 December 2026, day 4: about 5000 new markings"

The note says 18 December 2026, but the campaign entry is timestamped
2026-12-19T06:49:10Z with runs from 06:47:56Z to 06:49:10Z, so day 4 ran on
19 December 2026; the append-only record keeps the note verbatim. It added
240 runs, 2,265 markings, and 2,745 edges in 75.0 seconds and 67.6 seconds
of CPU, reaching 13,879 of 32,252 markings (43%) and 16,188 of 43,002 edges
(38%), with all 138 transitions and 137 places again. The run limit stopped
it, not the 5,000-marking cap or the 300-second budget (mean run 311.9 ms,
127.9 events/s). The marginal yield fell from 11.3 to 9.4 new markings per
run; the daily additions are now 5,032, 3,864, 2,718, and 2,265 over 900
runs.

Day 5 used the same command with the day 5 note:

    ./build/eggembt campaign contrib/long-running.json \
      --agent "./build/long-running-agent both-fixed" \
      --quiescence 40 --goal-priority coverage \
      --budget 300s --max-runs 240 --max-markings 5000 \
      --log contrib/long-running.runs.jsonl \
      --log-file contrib/long-running.campaign.jsonl \
      --log-note "L1 daily campaign, 20 December 2026, day 5: about 5000 new markings"

Campaign entry 37 is timestamped 2026-12-20T03:20:26Z with runs from
03:19:21Z to 03:20:26Z, so day 5 ran on 20 December 2026 as its note says.
It added 240 runs, 1,859 markings, and 2,339 edges in 65.1 seconds and 56.3
seconds of CPU, reaching 15,738 of 32,252 markings (49%) and 18,527 of
43,002 edges (43%), with all 138 transitions and 137 places again. The run
limit stopped it, not the 5,000-marking cap or the 300-second budget (mean
run 270.8 ms, longest 708.8 ms, 145.8 events/s). The marginal yield fell
from 9.4 to 7.7 new markings per run; the daily additions are now 5,032,
3,864, 2,718, 2,265, and 1,859 over 1,140 runs.

Day 6 used the same command with the day 6 note:

    ./build/eggembt campaign contrib/long-running.json \
      --agent "./build/long-running-agent both-fixed" \
      --quiescence 40 --goal-priority coverage \
      --budget 300s --max-runs 240 --max-markings 5000 \
      --log contrib/long-running.runs.jsonl \
      --log-file contrib/long-running.campaign.jsonl \
      --log-note "L1 daily campaign, 21 December 2026, day 6: about 5000 new markings"

Campaign entry 38 is timestamped 2026-12-21T04:59:42Z with runs from
04:58:20Z to 04:59:42Z, and the note date agrees. It added 240 runs, 1,578
markings, and 2,058 edges in 82.5 seconds and 73.2 seconds of CPU, reaching
17,316 of 32,252 markings (54%) and 20,585 of 43,002 edges (48%), with all
138 transitions and 137 places again. The run limit stopped it, not the
5,000-marking cap or the 300-second budget (mean run 343.1 ms, longest
695.7 ms). The marginal yield fell from 7.7 to 6.6 new markings per run;
the daily additions are now 5,032, 3,864, 2,718, 2,265, 1,859, and 1,578
over 1,380 runs. The series is reported in `journal.md` §69--72, §74,
§80, §82, and §84 and continued daily.

Day 7 used the same command with the day 7 note:

    ./build/eggembt campaign contrib/long-running.json \
      --agent "./build/long-running-agent both-fixed" \
      --quiescence 40 --goal-priority coverage \
      --budget 300s --max-runs 240 --max-markings 5000 \
      --log contrib/long-running.runs.jsonl \
      --log-file contrib/long-running.campaign.jsonl \
      --log-note "L1 daily campaign, 30 December 2026, day 7: about 5000 new markings"

Campaign entry 39 is timestamped 2026-12-30T06:27:40Z with runs from
06:26:28Z to 06:27:40Z, and the note date agrees. It added 240 runs, 1,448
markings, and 1,928 edges in 72.5 seconds and 65.1 seconds of CPU, reaching
18,764 of 32,252 markings (58%) and 22,513 of 43,002 edges (52%), with all
138 transitions and 137 places again. The run limit stopped it, not the
5,000-marking cap or the 300-second budget (mean run 301.8 ms, longest
390.5 ms). The marginal yield fell from 6.6 to 6.0 new markings per run;
the daily additions are now 5,032, 3,864, 2,718, 2,265, 1,859, 1,578, and
1,448 over 1,620 runs.

Day 8 used the same command with the day 8 note:

    ./build/eggembt campaign contrib/long-running.json \
      --agent "./build/long-running-agent both-fixed" \
      --quiescence 40 --goal-priority coverage \
      --budget 300s --max-runs 240 --max-markings 5000 \
      --log contrib/long-running.runs.jsonl \
      --log-file contrib/long-running.campaign.jsonl \
      --log-note "L1 daily campaign, 31 December 2026, day 8: about 5000 new markings"

Campaign entry 40 is timestamped 2026-12-31T06:52:12Z with runs from
06:51:09Z to 06:52:12Z, and the note date agrees. It added 240 runs, 1,295
markings, and 1,775 edges in 62.7 seconds and 55.6 seconds of CPU, reaching
20,059 of 32,252 markings (62%) and 24,288 of 43,002 edges (56%), with all
138 transitions and 137 places again. The run limit stopped it, not the
5,000-marking cap or the 300-second budget (mean run 261.1 ms, longest
348.6 ms). The marginal yield fell from 6.0 to 5.4 new markings per run;
the daily additions are now 5,032, 3,864, 2,718, 2,265, 1,859, 1,578, 1,448,
and 1,295 over 1,860 runs.

Day 9 used the same command with the day 9 note:

    ./build/eggembt campaign contrib/long-running.json \
      --agent "./build/long-running-agent both-fixed" \
      --quiescence 40 --goal-priority coverage \
      --budget 300s --max-runs 240 --max-markings 5000 \
      --log contrib/long-running.runs.jsonl \
      --log-file contrib/long-running.campaign.jsonl \
      --log-note "L1 daily campaign, 1 January 2027, day 9: about 5000 new markings"

Campaign entry 41 is timestamped 2027-01-01T06:09:05Z with runs from
06:06:16Z to 06:09:05Z, and the note date agrees. It added 240 runs, 1,169
markings, and 1,598 edges, reaching 21,228 of 32,252 markings (66%) and
25,886 of 43,002 edges (60%), with all 138 transitions and 137 places
again. The run limit stopped it, not the 5,000-marking cap or the
300-second budget. The marginal yield fell from 5.4 to 4.9 new markings
per run. Wall time was 169.4 seconds and mean run 705.0 ms (longest
1,716.1 ms; CPU 68.6 seconds) because L3 day 4 ran alongside, so the timing
is not comparable with the quiet days; the machine record still gives both.
The daily additions are now 5,032, 3,864, 2,718, 2,265, 1,859, 1,578, 1,448,
1,295, 1,169, and 786 over 2,340 runs.

Day 10 used the same command with the day 10 note:

    ./build/eggembt campaign contrib/long-running.json \
      --agent "./build/long-running-agent both-fixed" \
      --quiescence 40 --goal-priority coverage \
      --budget 300s --max-runs 240 --max-markings 5000 \
      --log contrib/long-running.runs.jsonl \
      --log-file contrib/long-running.campaign.jsonl \
      --log-note "L1 daily campaign, 2 January 2027, day 10: about 5000 new markings"

Campaign entry 42 is timestamped 2027-01-02T06:52:37Z with runs from
06:51:08Z to 06:52:37Z, and the note date agrees. It added 240 runs, 786
markings, and 1,026 edges, reaching 22,014 of 32,252 markings (68%) and
26,912 of 43,002 edges (63%), with all 138 transitions and 137 places
again. The run limit stopped it, not the 5,000-marking cap or the
300-second budget. The marginal yield fell from 4.9 to 3.3 new markings
per run. Wall time was 89.5 seconds and mean run 372.2 ms (longest
989.9 ms; CPU 31.6 seconds) while L3 day 5 ran alongside, so timing is not
comparable with the quiet days; the machine record still gives both. The
daily additions are now 5,032, 3,864, 2,718, 2,265, 1,859, 1,578, 1,448,
1,295, 1,169, and 786 over 2,340 runs.

**The L3 daily suite.** A second daily series was restarted on 21 December
2026 alongside L1. It runs all five alternative trail rules plus Tabu
(`--ant-algorithm mmas`, `pacs`, `gacs`, `scratch`, `persistent`, `tabu`),
each with `--ptail 3`, with `--tsuffix 4`, and without a pair layer, plus
classic (`--ant-algorithm classic`) and a no-ants control (`--no-ants`):
twenty campaigns in all. Each variant has its own tracked campaign diary
and replay run log under `contrib/long-running-l3/`, named
`<variant>.campaign.jsonl` and `<variant>.runs.jsonl` (for example
`mmas-ptail3`, `mmas-tsuffix4`, `mmas-nopair`, `classic`, `no-ants`). The
wrapper is:

    ./contrib/long-running-l3.sh 5 "2 January 2027" 4

The arguments are the day number, the date text used in `--log-note`,
and the number of concurrent campaigns (default 4). The suite uses the
same model, agent, quiescence, priority, 300-second budget, 240-run
limit, and 5,000-marking cap as L1, plus `--ant-algorithm` and the chosen
pair flag, or `--no-ants` for the control. All twenty restarted day 1
campaigns on 21 December 2026 finished cleanly and stopped either on the
5,000-marking cap (nineteen, all covering 138 transitions and 137 places) or
on the 240-run limit (no-ants, 4,415 markings, 5,131 edges, 120 transitions,
128 places, 89.6 s CPU).
Classic recorded 179 runs, 5,009 markings, 5,542 edges, and 77.0 s CPU.
Tabu used 74.8--75.5 s CPU and PACS 74.3--75.1 s in 179 runs with the same
5,009/5,542; MMAS used 77.2--78.3 s, Scratch 78.0--78.2 s, and Persistent
78.8--79.4 s in 179--188 runs; GACS needed 236 runs and 99.3--100.6 s CPU
but found the most edges, 5,704--5,715. The pair layers often changed
nothing on day 1: PACS and Tabu gave identical counts in all three modes,
Scratch likewise, MMAS without a pair layer used four more runs and found
12 more markings and 24 more edges, Persistent without a pair layer or
with T-suffix 4 used one more run and found three more edges than P-tail 3,
and GACS with P-tail 3 found 11 more markings and 11 more edges than the
other two modes. An earlier twelve-campaign L3 pilot on 20 December 2026
was superseded by this restart; its record is kept in
`docs/long-running-history.md` together with the day-by-day tables and
short analysis for L1 days 1--10 and restarted L3. On day 2 (30 December
2026) all twenty campaigns stopped on the 240-run limit, covering all 138
transitions and 137 places except no-ants (126 transitions, 131 places).
Classic added 3,860 markings and 4,580 edges in 114.9 s CPU; the ant
variants added 3,183--3,900 markings and the no-ants control 2,975, and
CPU was 98.9--117.9 s. On day 3 (31 December 2026) all twenty stopped on the
240-run limit; classic added 2,743 markings and 3,317 edges in 99.6 s CPU,
the ant variants added 2,439--2,759 markings (GACS least, Tabu with P-tail 3
most), and the no-ants control added 2,463 markings and 2,976 edges in 76.9 s
CPU and covered 130 transitions and 133 places. Ant CPU was 94.5--106.2 s.
On day 4 (1 January 2027) all twenty again stopped on the 240-run limit;
classic added 2,173 markings and 2,653 edges in 83.5 s CPU, the ant variants
added 1,793--2,270 markings (GACS least, PACS with P-tail 3 most), ant CPU
was 78.7--92.1 s, and the no-ants control added 1,537 markings and 2,017
edges in 70.1 s CPU, still with 130 transitions and 133 places. On day 5
(2 January 2027) all twenty again stopped on the 240-run limit; classic
added 1,861 markings and 2,341 edges in 88.5 s CPU, the eighteen
alternative-rule variants added 1,807--2,014 markings (Scratch least, GACS
most), ant CPU was 86.9--97.1 s, and the no-ants control added 2,301
markings and 2,781 edges in 76.1 s CPU, reaching 134 transitions and
135 places. The pair-layer differences remain small and show no consistent
ordering. The question of whether P-tail and T-suffix diverge later stays
open and both series continue daily.

### 13.10 A checklist

1. Run `check` and `explore`; read the warnings, the deadlocks, the livelocks,
   and the off-target region before testing.
2. Prove the model against the simulator with a short campaign.
3. Declare the targets, the errors, and the strategy; make every target
   reachable and every match as wide as the test question allows.
4. Declare `spec_version`, `sut_version` and, when a management record is
   wanted, `log_file`.
5. Choose a seed, a run limit and a budget for the question, and record the
   phase in the campaign log.
6. Before reusing pheromone, run `diff` and read both the fingerprint verdict
   and the replay count.
7. Treat coverage as necessary, not sufficient. Every label change is a
   semantic claim; the specification writer and the programmer, not the
   colony, are responsible for it.

## 14. Tweaking the parameters

Every number in §7 and §8.3 has a default, and every default came from a
benchmark, a measurement, or a deliberate failure mode (§12). Changing one
is a hypothesis about *this* model and *this* campaign, not a setting to
copy from somewhere else. This chapter is about the consequences: what a
change buys, what it costs, and which campaign boundary conditions decide
whether the comparison means anything.

### 14.1 The levers, and what they are coupled to

The parameters are not independent. The evaporation rate and the aging
schedule decide how long a lesson survives; the T-suffix, P-tail, property
suffix and prelude/interlude markers decide what counts as the context of a
lesson; the goal and error priorities decide which lesson is worth laying;
and the run budget decides how often any of it is used. The main levers:

| lever | what it changes | the risk |
|-------|-----------------|----------|
| `--evaporation-attract R`, `--evaporation-repel R` | how much of each channel is lost per aging step (§7.4) | a low rate keeps a stale or wrong lesson as faithfully as a good one |
| `--evaporate-between-runs` | when the aging happens, not whether the ants walk (§7.4) | a wrong lesson laid early steers a whole long run |
| `--tsuffix N`, `--ptail N` | the trace pair context, exact T-suffix or nested P-tail (§7.2, §7.2.1) | a longer suffix is more exact, so it repeats less; more memory; the two are mutually exclusive |
| `--suffix-kind property` | key the pair store on the normalized stable residual tuple instead of the trace (§7.2.2) | no gain when every residual is constant or memoryless (e.g. `G NOT q`); incompatible with `--tsuffix`/`--ptail` |
| `--property-coverage` | record residual coverage, vacuity, antecedents and `(edge, residual)` pair counts (§6.13) | more per-run data and two 65,536-entry pair maps; ant visits still are not real coverage |
| `--suggest-property-goals` | let the suggester target accepting temporal product states (§6.13) | bounded at 4096 product states per query and falls back to marking-only; accepting is not the same as tested |
| `--no-ant-monitor` | switch off the ants' predictive deposits (the control) (§6.13) | loses the ants' early lessons; independent of the suffix and coverage switches |
| `--unexplored-attraction N` | the ants' deposit on the unresolved frontier; the model's `strategy.frontier_deposit` is the default (§7.1, §8.5) | too high a value starves targets and errors |
| `--goal-priority P`, `--error-priority P` | which goal wins, and how much risk is accepted (§8.5) | coverage bought with crashes, or targets bought with coverage |
| `--crash-level L`, `--crash-attempts N` | when a crash prediction is settled (§6.11) | certainties cost runs; an early verdict can be wrong |
| `--max-runs N`, `--max-events N`, `--budget D` | how much campaign there is | "complete" means less when the budget is small |
| `--poll MS` | the longest idle wait for events per loop; an arriving event wakes it at once (§8.5) | lower values recheck the loop's timers sooner, at the cost of more timeout wake-ups |
| `--transition-quiescence T=MS` | how long one slow step may stay silent (§6.5) | too long hides a real hang behind a declared wait |
| `--seed N`, `--ant-seed N` | the tie-breaks and the ants' walks | a different seed is a different campaign, not a rerun |

Two consequences follow. First, change one lever at a time: a rate change
and a schedule change together cannot be attributed to either. Second, a
lever that helps one model can hurt another, because the model's shape is
what the lever interacts with — the distance from a deposit to the next
decision, the repetition of a trace prefix, the cost of a wrong lesson.

### 14.2 Retention is not learning

Lowering an evaporation rate makes the colony forget more slowly. It does
not make the colony know more. The difference matters when the lesson is
wrong: after a specification edit, a changed SUT, or a mislabelled
transition, the same low rate that preserves a hard-won catastrophe also
preserves a false one. The arithmetic is simple: the retention over `n`
aging steps is `(1 - R)^n`, so at the default 2 % repel rate a lesson keeps
half its strength for about 34 suggestions and 1.8 % after 200.

The measurements behind §7.4 show both sides. On the shallow fork the
per-suggestion rate has a plateau from 0.005 to 0.10: the decision comes
about five suggestions after the deposit, so even a fast decay keeps
enough. On the 200-step corridor the default loses the lesson and five
crashes follow; `--evaporation-repel 0.005`, four times slower, recovers the
boundary result exactly (two crashes, two long runs, 605 edges). Boundary
aging needs no rate change for retention, because one run costs one step,
but it keeps a wrong lesson for the whole run, and at 100 equal runs it was
about 10 % behind vanilla on the repair-heavy long-running model; at 800
runs the gap was 1–2 %, with about 15 % less CPU.

So tune retention against the interval between the deposit and the
decision, and tune staleness against the chance that the lesson is wrong.
If you cannot estimate either, keep the default and use the T-suffix and
the prelude markers to say what the lesson is about. When pheromone is
restored from an older campaign, bound its life explicitly:
`--restored-pheromones`, `--evaporate-restored-pheromones`, and
`--merge-good-only` or `--merge-bad-only` (§7.3, §8.9). The `diff` command
tells you whether the old graph is still compatible; it does not tell you
whether the old lesson is still true.

A merge also keeps the way to a repaired site, which is often the one lesson
the fix invalidates. `--erase-pheromone TRANSITION` (repeatable) is the
surgical form: after the restore has rebuilt the teaching, it zeroes that
transition's edge channels and drops its pair contexts, leaving the graph and
the coverage intact (§7.3). Erase the fixed transition and the trace that led
to it. It removes a lesson, not a test result, so it is no substitute for a
smoke run against the new SUT.

Structural compatibility is not semantic compatibility. When the graph is
unchanged but a label, kind, or annotation moved, `diff` prints a
semantic-review caution and the JSON carries `semantic_review_required`
(§8.9). Read the flag before a merge: the replay guard sees only the moved
labels an old run actually observed, and the fingerprint cannot judge what a
label means.

### 14.3 Campaign boundary conditions: wall time and CPU

A campaign is an experiment with a boundary. `--budget` stops it wherever
the clock says, `--max-runs`, `--max-markings`, and `--max-events` stop it
at a count, and `--max-states` stops the graph from growing past a limit.
The stop reason is part of the result: "run limit reached" and "time budget
reached" are not the same campaign as "coverage complete", even when the
printed coverage numbers look similar.

Wall time is the least portable boundary. The same budget buys fewer runs
on a loaded machine, and the campaign's per-run rate depends on the SUT,
the agent, the transport, and the scheduler. A coverage comparison across
machines at equal wall time is therefore not a comparison of the tools; it
is a comparison of the machines. Compare at equal runs, or record the
budget, the load, and the stop reason with every result.

CPU time is the portable companion. The campaign report adds the process's
user and system CPU time in `time.cpu_ms`, and the console prints it after
the wall time (`campaign 480 s, ..., CPU 392 s`). It is the work the tester
did, so it does not grow merely because the machine was busy; a loaded run
does fewer runs, but each run costs about the same CPU. It still includes
the cost of the trail rule: GACS's forward view and candidate list do more
work per choice than the classic rule, and that difference should appear in
the CPU column rather than be hidden in a wall-time average.

One numerical detail belongs here. The classic rule lets an unattended
trail decay toward zero; after enough iterations a float reaches the
denormal range, where arithmetic is much slower. The colony flushes a trail
below `1e-30` to zero. That value is negligible beside the weight's `+0.1`
base, so no choice changes, but the CPU time does: on a 100-run probe the
flush cut classic's CPU by 13% with an identical coverage curve. MMAS never
sees the artifact because its floor is `tauMin = 0.5`.

CPU availability also changes what `--poll` means. The wait is event-driven,
so an arriving event is not delayed by the timeout; lowering the timeout
shortens the silent stretches between the loop's own timer checks. A lower
value buys runs by spending timeout wake-ups, not by making a run better:
the extra runs follow the same per-run path. That is a throughput trade, not
a better test, and the lower value costs timeout wake-ups, not a busy loop.
A test machine that is also doing something else may prefer the default and
a larger budget.

Two boundaries are not performance knobs at all. `--quiescence`,
`--ack-timeout`, and `--idle-timeout` decide when the oracle calls the SUT
silent or stuck. Lowering them to make a run finish converts a slow answer
into a false one. The same holds for `--livelock-timeout`: it defines the
window in which a repeated output is a livelock. Calibrate these against
the real SUT (§8.5) before trusting any campaign that ends on them.

The global timer is not the only wait. A model can declare
`"quiescence_ms"` on a transition, or the command line can set
`--transition-quiescence TRANSITION=MS`, repeatable. While that transition is
enabled in some believed state, the Session holds the SUT's quiescence report
until the local wait has passed since the last event; a real event cancels
the held report. This is calibration for a known-slow step, not a way to
finish a run: it delays the oracle only where the model says silence is
plausible. The `Guidance` block lists the waits and the JSON carries
`transition_quiescence` (§6.5, §10.2).

### 14.4 Reading the timings

A mean interval is a summary; a distribution is a shape. `report
--transitions` gives the median (`p50`), the 90th and the 99th percentile of
each transition's certainly credited event-to-event intervals, by nearest
rank, with the number of timed visits. A fast path and a timeout path can
average to the same number as an evenly slow one; p50/p90/p99 separate them.
Read a percentile with its sample count: a p99 over five visits is the
maximum, not a tail estimate. The file log computes the percentiles from the
raw per-visit records; the MariaDB backend reads the stored run JSON, because
the aggregate row keeps only one value per run. `--since`/`--until` cut the
table to a session-start window, so a weekly report can compare campaigns
without a SQL query; an undated log is counted as excluded. A long tail can
be a scheduler artifact, and a stable p50 can still hide a rare hang, so
treat the numbers as calibration evidence, not as a verdict.

### 14.5 The software process decides the tuning

The right parameters depend on what the campaign is for. A quick
exploratory run and a standing regression suite are different experiments,
even against the same model.

- **A quickie test.** The goal is discovery per minute: a short campaign,
  a coverage or frontier priority, a short run length, one seed, and no
  claim beyond "this ran and found (or did not find) something now". It is
  legitimate to be aggressive here, and it is wrong to archive the result
  as a baseline.
- **Regular integration tests.** The goal is comparability: fixed seeds,
  fixed rates, a budget generous enough to finish, a stable model, and a
  campaign log that names the specification and SUT versions. Do not
  retune per build, or a coverage trend stops meaning anything. A
  `diff --require-identical` gate before reusing pheromone keeps an
  unreviewed specification edit from passing silently.
- **Nightly or weekly campaigns.** The goal is depth: a larger budget,
  longer runs, and — if the model has long intervals between a lesson and
  its use — boundary aging or a lower per-suggestion rate. Compare at
  equal runs across nights, and watch for staleness after a SUT change.
- **Release evidence.** The goal is the record: `spec_version`,
  `sut_version`, the command line, the seeds, the stop reason, the
  campaign log. The parameters are part of the result because a different
  rate or schedule is a different experiment.

The process also decides how much a difference is worth. In a quickie, a
single crash is a lead; in a release gate, a single crash is a failure that
needs a stated cause. Tuning can move the boundary between those readings
only by changing what was tested, not by changing what a crash means.

### 14.6 The state space is large or infinite

The frame for all of this is the size of the real system:

> We should keep in mind that in a real world case, the state space of the
> system is most often very large or infinite. Therefore we can only expect
> to cover a small part of the state space in testing.

The model's reachability graph is finite because the model abstracts: it
has the places, bounds, and initial markings the specification writer
declared, and the campaign explores it lazily up to `--max-states`. The
SUT's state space need not be finite, and the model is not the SUT. So a
campaign is always a sample. "Coverage complete" means every explored
edge is covered and no declared target is left to seek over that graph; it
does not mean the SUT has been exhaustively tested. A parameter can change
which small part is visited — the frontier, the risky branch, the rare
transition, the long corridor — but no parameter can turn the sample into a
proof.

This is why the useful question is not "how do I maximise coverage?" but
"which part of the state space does this decision need, and what would make
me change my mind?". A crash found is a fact about this run. A crash not
found is not a proof of absence. The campaign's job is to make the first
kind of fact likely and the second kind honest.

### 14.7 A tuning procedure

1. State the test question and the decision it informs. Write down what a
   finding would change.
2. Fix the model, and run `check` and `explore` before tuning anything
   (§8.4). A parameter cannot repair a wrong model.
3. Record the baseline: seeds, rates, schedule, budget, run length, tool
   version, and stop reason. Run it twice with the same seeds to see the
   timing noise.
4. Change one lever. Keep both seeds. Compare at equal runs, or at equal
   budget with the load and the stop reason written down.
5. Read the mechanism, not only the totals: crashes, long runs, which
   edges, the pair layer, the prelude history. A coverage gain bought by
   crashing more is not the same result.
6. Keep the change only if it survives the seeds and serves the decision;
   otherwise revert it. A parameter set that is merely different is not an
   improvement.
7. Before reusing pheromone, run `diff` and read the fingerprint, the
   semantic-review flag, and the replay count (§8.9). In a pipeline, add
   `--require-identical` when an unreviewed specification edit must be
   rejected.
8. Put the final parameters in the campaign log with the versions. A
   result without them is an anecdote.

### 14.8 What not to tune

- **Do not tune a finding away.** A deviation, a quiescence, or a crash is
  the oracle speaking; changing a rate until it disappears changes what was being
  tested.
- **Do not lower the oracle timeouts for speed.** A false quiescence is a
  false pass (§6.5, §8.5).
- **Do not declare a long local wait to hide a hang.**
  `--transition-quiescence` is for a step the SUT is known to take longer at;
  it postpones the oracle, it does not make a stuck SUT answer (§6.5).
- **Do not mark a prelude to hide inconvenient pheromone.** The marker is a
  claim about the behaviour, and it can remove the history the pair layer
  needs (§13.7).
- **Do not compare across rates, seeds, or budgets as if one thing
  changed.** That is a different campaign, not a controlled comparison.
- **Do not treat `--require-complete` as proof.** It is completeness over
  the explored graph, under the declared coverage criterion.
- **Do not use a single quickie run as a regression baseline.** The
  seed-to-seed spread can exceed the effect you are trying to measure
  (§12.10).

## 15. Model-based testing figures

https://remix-eggembt-model-based-testing-figures-9155.ai.studio

The page draws the mechanisms of §7 as one worked snapshot, split into four
stages. Section 7 of the publication uses the same four figures; these are
the values they show and how each one follows from the equations.

- **Stage 01 — Before Crash Resolution.** The crash on `mine` is still
  unresolved, so the board classifies its enabling and crash markings as
  `Seeking`, not `Forbidden` (§6.11). An ant that arrives deposits the
  target attraction `c_tgt = 2.0` into `a(e)`; back-propagation carries it
  inward with the depth decay `gamma = 0.7`. The snapshot shows
  `class(s_crash) = Seeking` and `a(e3c) = 2.00`, one full deposit.
- **Stage 02 — SUT Crash Detected.** The SUT dies on entering `s_crash`
  after `k = 4` stimuli. The `once` policy has now seen the required visit,
  so `s_crash` turns `Forbidden`. The real-run catastrophe is
  `A_cat = 3.0(1 + 0.25*min(4,8)) = 6.0`, back-propagated to depth `D = 5`
  with `gamma = 0.7`. RefreshRegion marks the off-target region
  `R = {s3, s_crash}` and sets the static repel `g(e) = rho = 1.0` on its
  entrances, so the way in now carries both learned and static repel.
- **Stage 03 — ACO Colony Steering.** The next iteration sends 20 ants for
  at most 40 steps from the belief `B = {s2}`. With the default exponents,
  an edge's weight is `w(e) = (a + a+ + 0.1) * nu * exp(-(r + g + r+))`.
  The repel and off-target channels make `mine` expensive, while novelty
  and target attraction favour the safe branch, `s_tgt`, and the frontier.
  An ant still entering `s_crash` deposits `c_cat = 3.0` into `r(e)` and
  dies; an ant reaching `s_tgt` or a frontier marking deposits into `a(e)`.
- **Stage 04 — Suggester Choice eff(t).** At `B = {s2}` the suggester
  ranks the candidate inputs by
  `eff(t) = best + rho_risk*(1-rob) + h_haz*haz + w_rep*((r+g+r+)/tau_max) - w_att*((a+a+)/tau_max)`.
  The input `mine` carries the hazard and repel terms and can be vetoed
  when every target is `Forbidden`; the safe input scores lowest and goes to
  the SUT. The T-suffix layer changes `r+` and `a+`, not the rule.
