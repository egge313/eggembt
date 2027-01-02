<!-- DeepSeek V4.1 Flash: installation guide (journal.md section 23). -->
# Installing eggembt

`eggembt` — *Egge's Model-Based Tester* — is a command-line program built from
source. The core needs no third-party library; libmariadb adds the optional
database run log, and gdb adds the debugger agent. There is no daemon, no
configuration file, and no state outside the files you name. A run log is an
ordinary file you give (`--log`), or a named log in a MariaDB database;
reports are files you give; nothing is read from `$HOME`.

## What you need

| need | why |
|------|-----|
| **CMake ≥ 3.16** | the only build tool; any generator works |
| **a C++17 compiler** | the code is C++17, built with `-Wall -Wextra` |
| **a thread library** | the transports and the event queue use `std::thread`; CMake's `find_package(Threads)` finds it |
| **Ninja** *(optional)* | faster; the examples below use `-G Ninja`, omit it without Ninja |
| **libmariadb + pkg-config** *(optional)* | the MariaDB run-log backend (`--log mariadb://...`); found automatically, and without it the URL is refused with a clear message while files work unchanged |
| **gdb** *(optional)* | the debugger agent (`gdb-agent`) at run time; the agent is built on POSIX whether or not gdb is installed |
| **a POSIX shell** *(optional)* | only the end-to-end suites `cli_test.sh` and `tests/mariadb_test.sh` need `sh` |
| **a POSIX system** *(recommended)* | Linux, macOS and the BSDs get the full feature set: `--agent`, `--connect`, `--listen`, pipes, TCP, and `gdb-agent`. Elsewhere only the stream transport is compiled, so `--simulate` and `--stdio` work and the agent options are refused with a message saying why (`src/io/Transports.h`, `MBT_POSIX_IO`) |

Nothing has to be installed system-wide beyond a compiler and CMake. The two
optional pieces are detected at configure time and are never required to
build, test, or use the file-based tool.

## Build

    cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
    cmake --build build -j

`cmake -S . -B build` only *configures*; `cmake --build build` compiles. Both
steps are needed. `Release` is the recommendation — a campaign is CPU-bound
(the reachability graph and the ant colony) — but every build type compiles
and passes the tests.

The build produces the two product programs, the debugger agent on POSIX, and
the test executables:

| path | what |
|------|------|
| `build/eggembt` | the tester (the product) |
| `build/ref-agent` | the reference agent shim: a hand-written SUT in the plug-in protocol, for trying `--agent` without writing a wrapper |
| `build/gdb-agent` | the debugger agent (POSIX): breakpoints as observations, and real crash post-mortems of an optimised, uninstrumented SUT (`examples/gdb`) |
| `build/gdb-demo-sut` | the optimised demo SUT the debugger scenario drives (POSIX; a test fixture, not installed) |
| `build/tst_*` | the unit test suites, one executable each, sources in `tests/`; plain programs that take no arguments |

The internal static libraries (`mbt_engine`, `mbt_core`, `mbt_agent`) stay in
the build tree; nothing outside links against them.

## Test before you install

    ctest --test-dir build

That is the whole suite: **23 entries** when a MariaDB server and client are
installed, **22** otherwise — 20 unit suites with 432 tests, `cli_test.sh`,
which spawns the real binary against the examples over pipes and sockets,
`publication/build.sh --check`, which builds the publication in a temporary
directory and checks its version and layout, and `tests/mariadb_test.sh`,
which starts a private `mariadbd` in a temporary directory and exercises the
database run log. It takes about a minute on a
laptop (the pheromone benchmark is the slow one, about half a minute on its
own; the MariaDB test is about three seconds).

Run the end-to-end suite on its own if `ctest` is not at hand (or to see each
scenario's name):

    EGGEMBT=$PWD/build/eggembt EXAMPLES=$PWD/examples \
        REF_AGENT=$PWD/build/ref-agent sh cli_test.sh

It ends with `86 tests, 0 failure(s)`; without `REF_AGENT` set, the
reference-agent scenario is skipped and announced as such, and without
`GDB_AGENT` and `GDB_DEMO_SUT` the debugger scenarios are skipped the same
way.
Both invocations assume the source tree is the working directory, because the
tests read `examples/`.

## Use it from the build tree

Installing is optional — the binary does not look for data files beside
itself, so it already works where it was built:

    ./build/eggembt version
    ./build/eggembt check examples/elevator-door.json
    ./build/eggembt campaign examples/drink-machine.json --simulate --quiescence 40

The campaign above should end `coverage complete`; `--simulate` needs no SUT
at all. `eggembt run` is the same machinery stopped after exactly one run.

## Install

    cmake --install build --prefix "$HOME/.local"

or system-wide:

    sudo cmake --install build --prefix /usr/local

This installs two programs everywhere and a third on POSIX:

    $PREFIX/bin/eggembt      the tester
    $PREFIX/bin/ref-agent    the reference agent shim
    $PREFIX/bin/gdb-agent    the debugger agent (POSIX only)

`$PREFIX` defaults to `/usr/local`. Put `$PREFIX/bin` on your `PATH` — for a
user-local install, add this to `~/.profile` or `~/.bashrc`:

    export PATH="$HOME/.local/bin:$PATH"

Then check the version:

    eggembt version            # eggembt v0.4.9

The version follows the git branch and lives in `src/Version.h` only; there is
no configure-time version to pass. Nothing else is installed — no libraries,
headers, manual page, shell completion, or data files. The examples stay in
the source tree, which is also where the tests read them.

## Verify the installation

Without leaving the source tree (so `examples/` is at hand):

    eggembt version
    eggembt check examples/drink-machine.json
    eggembt campaign examples/drink-machine.json --simulate --quiescence 40
    eggembt help

The run should print `coverage complete` and six of six transitions. To check
the process boundary as well — an agent started as a child process, speaking
the protocol over pipes — use the installed reference agent:

    eggembt campaign examples/agents/coffee.json --agent ref-agent --quiescence 40

Expected: `Testing coffee-agent against agent "ref-agent" (eggembt-ref-agent;
...)`, one `completed` run and `coverage complete`.

On POSIX with gdb installed, the debugger agent is exercised the same way,
against the optimised demo SUT (run from the source tree, so `examples/` is at
hand):

    eggembt run examples/gdb/coffee-crash.json \
        --agent "gdb-agent --program ./build/gdb-demo-sut \
                 --observe coffee.served=brew_coffee \
                 --input coin=coin --input brew=brew --input crash=crash" \
        --quiescence 400

The run ends `sut_crashed`, and the report names the signal and the SUT source
line; the death's label is the signal and gdb's meaning, for example
`SIGSEGV (Segmentation fault)`, and the event's note keeps the full stop
record. `gdb-agent --help` lists the mappings (`--observe`, `--command`,
`--input`, `--dump-dir`). Both `--observe` and `--command` are repeatable;
`--observe` may name several locations for one label, and every
`--command LABEL=GDB-CMD` runs at that label's breakpoint and records its
output in the event's note in the run log.

To inspect the named logs of a MariaDB database without an SQL client,
`eggembt logs URL` lists them, `eggembt logs URL/LOG --transitions` sums the
transition visits and firing intervals, and `eggembt logs URL/LOG --delete`
removes one together with its runs and statistics. The log must be named
explicitly for deletion; a URL without a log means `default`, and that
implicit target is refused.

## Where files are written

There is no configuration and no hidden state. Everything is a path you give:

- **run log** — `--log FILE`, appended; `report` and `compare` read it back.
  The log carries its own format version (`1`); an older or newer format is
  refused with `unsupported run log version` rather than misread. `FILE` may
  instead be a `mariadb://` URL, in which case the runs are rows in the named
  log of a MariaDB database (`userdoc.md` §4, §8.3).
- **reports** — `--json FILE`, `--dot FILE`, `--dump-pheromone FILE`, `--csv
  FILE` (see `userdoc.md` §8.3, §10).
- **post-mortem dumps** — not written by the tester: the plug-in reports the
  names of the files it produced (`files` in the post-mortem reply). The
  built-in simulator only reports `dump-N.core` / `dump-N.snapshot` without
  creating anything; a real agent wrapper decides where its dumps go.
  `gdb-agent --dump-dir DIR` writes its real core and stack files there.
- **nothing in `$HOME`**, no registry, no cache, no daemon.

The only environment variables the tool sets are the ones a `command` hook
sees for the length of that command: `EGGEMBT_TRANSITION`,
`EGGEMBT_TRANSITION_LABEL`, `EGGEMBT_RUN`, `EGGEMBT_LOG` (`userdoc.md` §9).
They are not read from your environment. A password in a `mariadb://` URL is
redacted from every message, including the `EGGEMBT_LOG` a hook sees.

## Upgrading and removing

- **Upgrade** — pull, rebuild, reinstall:

      cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
      cmake --build build -j
      ctest --test-dir build
      cmake --install build --prefix "$HOME/.local"

  Existing models and run logs keep working as long as the model text (its
  fingerprint) and the log format version are unchanged; a log recorded for a
  different model is refused by `report`/`compare`.

- **Remove** — delete the installed files:

      rm "$HOME/.local/bin/eggembt" "$HOME/.local/bin/ref-agent"
      rm -f "$HOME/.local/bin/gdb-agent"   # POSIX only

  (Nothing else was installed.)

## Troubleshooting

- **`cmake: command not found`** — install CMake ≥ 3.16 from your package
  manager, or unpack the official tarball.
- **`-G Ninja` fails** — Ninja is not installed; drop the flag and let CMake
  pick its default generator.
- **`ctest` says no tests** — the configure step did not run in that build
  directory; reconfigure with `cmake -S . -B build`.
- **`cli_test.sh` reports missing examples** — run it from the source tree and
  pass `EXAMPLES=$PWD/examples` (see above).
- **`--agent` / `--connect` / `--listen` are refused** — this build has no
  POSIX transports (non-POSIX platform); use `--simulate` or `--stdio`.
- **`mariadb://` is refused** — either this build found no libmariadb (the
  message says so; files work unchanged), the server is unreachable, or the
  URL is malformed. `--log` accepts
  `mariadb://[user[:password]@]host[:port]/database[/log][?socket=PATH]`.
- **`debugger-agent` is skipped** — gdb is not installed, or the build is not
  POSIX. The rest of the suite does not depend on it.
- **A campaign is slow** — build with `-DCMAKE_BUILD_TYPE=Release`; the
  default build type is unoptimized.
