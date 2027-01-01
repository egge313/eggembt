# Egge's Model-Based Tester (eggembt)

`eggembt` tests a system against a **Petri-net specification** of its
behaviour.  The model says what inputs may be sent, what outputs must come
back, and what constitutes an error; the tool then drives the system (or a
simulation of it) through test campaigns and checks every event against the
model.  A step the net cannot explain is a candidate bug.

The source, the engineering record, and the publication are at
<https://github.com/egge313/eggembt>.  This file is a short introduction;
`userdoc.md` is the manual, `INSTALL.md` covers build and installation, and
`publication/` contains the formal account.

## Quick start

Requires CMake 3.16 or newer and a C++17 compiler; libmariadb adds the
optional database run log, and gdb adds the debugger agent.

    cmake -S . -B build -G Ninja
    cmake --build build -j
    ctest --test-dir build

The built tool needs no data files beside it:

    ./build/eggembt check examples/elevator-door.json
    ./build/eggembt campaign examples/drink-machine.json --simulate \
        --quiescence 40 --log /tmp/drink.jsonl
    ./build/eggembt report examples/drink-machine.json \
        --log /tmp/drink.jsonl

`campaign` should end with `coverage complete`; the report replays the saved
run log and shows what was covered.  `--simulate` needs no system under test.
Test a real system through an agent process, a TCP connection, or the tool's
own standard streams; the protocol is in `docs/PLUGIN_PROTOCOL.md`.

## Commands

    eggembt check MODEL      validate a model; show deadlocks and livelocks
    eggembt explore MODEL    explore the reachability graph (--dot: Graphviz)
    eggembt run MODEL        one run against a system or --simulate
    eggembt campaign MODEL   runs until covered or a limit is hit
    eggembt report MODEL     replay a run log, or one attempt; show coverage
    eggembt logs URL         named MariaDB run logs and their statistics
    eggembt campaign-log FILE  read the --log-file campaign diary
    eggembt diff OLD NEW     compare two specification versions
    eggembt compare MODEL    mutual overlap of two run logs' coverage
    eggembt export MODEL     write the model as standard PNML
    eggembt import MODEL     convert PNML or JSON for annotation
    eggembt agent-sim MODEL  serve the built-in simulated SUT as an agent
    eggembt version | credits | help [COMMAND]

Every command has its full option list under `eggembt help COMMAND`.  Exit
codes separate usage errors, faults, infrastructure failures, and incomplete
coverage; `eggembt help` lists them.

## How it works

- **The model** is a Petri net with controllable inputs, observable outputs,
  internal steps, and optional command hooks.  Initial, target, and error
  markings make it a test model rather than only a description.
- **Static analysis** builds the reachability graph and reports deadlocks,
  livelocks, unreachable targets, and other findings before any test runs.
- **A run** sends enabled inputs and watches the events.  The belief tracker
  keeps every model state the system can still be in; an event the net cannot
  explain is a deviation, and silence where output was owed is a quiescence
  failure.
- **A campaign** repeats runs, records coverage, and stops when the model is
  covered, a target is reached, or a budget is spent. Findings, traces, and
  every covered state and edge are saved in a JSON-lines run log and can be
  replayed or merged with an earlier campaign. A new invocation marks its
  span as an attempt, so a continued log and a concatenated log are supported
  and `report --attempt N` can replay one attempt alone.
- **The ant colony** guides the choice of the next input.  It deposits
  attract and repel pheromone from targets, milestones, and catastrophes and
  can key its memory by the recent trace (the T-suffix/P-tail) or by the
  normalized tuple of stable temporal residual ids (`--suffix-kind
  property`).  It also predicts definite temporal-property verdicts along
  its virtual walks (`--no-ant-monitor` turns that off), optionally counts
  per-property residual coverage and `(edge, residual)` pair novelty
  (`--property-coverage`), and can treat accepting temporal product states
  as goals (`--suggest-property-goals`).  `--no-ants` turns the guidance
  off.
- **Evidence**: the campaign log, run log, JSON report, Graphviz drawings,
  transition statistics, and pheromone dump make a result reproducible and
  reviewable without re-running the system.

## Files and directories

**Source**

- `src/model/` — the Petri net, its programmatic builder, its fingerprint,
  and the comparison of two specification versions.
- `src/engine/` — semantics and reachability, coverage database, belief
  tracker, target board, suggester, ant colony, temporal monitor, T-suffix
  and property-residual memory, crash credibility, event queue, session, run
  log, plugin protocol, agent server, simulated SUT, and the overlap and
  livelock analyses.
- `src/io/` — the JSON and PNML loaders and writers, the JSON-lines run log
  and its optional MariaDB backend, the campaign log, and the line
  transports (standard streams, pipes, child processes, TCP).
- `src/cli/` — argument parsing, console formatting, and the report views
  used by the commands in `src/main.cpp`.
- `src/Version.h` — the product version, in one place.

**Tests and examples**

- `tests/` — one unit suite per layer, plus shared helpers such as
  `ElevatorModel.h` and `FakeSut.h`.  `tst_pheromone.cpp` is the fork
  benchmark that shows the T-suffix benefit.
- `examples/` — sample models (elevator door, drink machine, ATM, heartbeat
  livelock, POTS, and PNML input).  `examples/agents/` holds C++ systems
  under test, and `examples/gdb/` the debugger demo.
- `contrib/` — contributed models and agents: the file-server locks, the
  32,252-state long-running pipeline with its campaign log, its L3 daily
  suite (`long-running-l3.sh` and the diaries under `long-running-l3/`),
  the readers-writers lock with its buggy/fixed agent, and the runnable
  T-suffix fork benchmark
  (`t-suffix-fork.json` and its agent).  That
  benchmark is the runnable, 208-place reduction of the 1,008-state
  benchmark in `tests/tst_pheromone.cpp`; its 410 edges are fewer than the
  paper table's 2,010, so compare the qualitative result, not the absolute
  edge counts.  At seeds 1–10, `--tsuffix 4` covers all 410 edges in eight
  seeds, 389 in one, and 201 in the remaining one, while the edge-only
  campaign stays at 200–201 in nine seeds and collapses to 6 in one.
- `cli_test.sh` — end-to-end tests of the real binary over processes, pipes,
  and sockets.  `tests/mariadb_test.sh` covers the database run log.
- `CMakeLists.txt` — build, test, and install targets.

**Documents**

- `userdoc.md` — the manual: concepts, model annotations, all commands and
  options, log formats, the ant colony, reading the output, and strategy.
- `INSTALL.md` — prerequisites, build, test, installation, and
  troubleshooting.
- `docs/PLUGIN_PROTOCOL.md` — the JSON-lines protocol between the tester and
  an agent.
- `docs/long-running-history.md` — the day-by-day tables and analysis for
  the long-term campaigns on the pipeline model.
- `docs/temporal-logic-and-aco.md` and `docs/eggembt_temporal_logic_plan.md`
  — the original temporal-ACO question and reply with the shipped state, and
  the implementation plan with its phase status and limits.
- `publication/` — the LaTeX article, its bibliography and figures, the
  built PDF, and notes on rebuilding it.
- `journal.md` — the append-only engineering record: decisions, experiments,
  failures, and the history that the README no longer repeats.
- `TODO.md` and `TODO-suggestions-by-AI.md` — Egge's current work list and
  the AIs' follow-up suggestions.
- `discussions/kimi.md` — the contribution notes that led to the
  file-server model and agent.
- `SIGNATURE-AND-TIMESTAMP.md` and `timestamp/` — the signed archive and the
  qualified timestamp that prove when this work existed.
- `title-suggestions.txt` — alternative names for the project.

## Build, test, install

The three commands under Quick start are enough for a working build.
`cmake --install build --prefix "$HOME/.local"` installs `eggembt`,
`ref-agent`, and, on POSIX, `gdb-agent`; `INSTALL.md` has the details,
including the optional MariaDB and gdb dependencies.  The product version is
`v0.4.8`.

## Documentation map

Start with `userdoc.md` for the concepts and a worked workflow.  Use
`INSTALL.md` to build or install, `docs/PLUGIN_PROTOCOL.md` to wrap a system,
and `publication/` for the mathematical definitions and the measured
campaigns.  Read `journal.md` for why a decision was made; read `TODO.md` for
what is being changed now.
