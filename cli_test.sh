#!/bin/sh
# End-to-end tests of the eggembt tool: real processes, pipes and sockets.
#   EGGEMBT=/path/to/eggembt EXAMPLES=/path/to/examples sh tests/cli_test.sh
EGGEMBT=${EGGEMBT:?set EGGEMBT to the eggembt binary}
EXAMPLES=${EXAMPLES:?set EXAMPLES to the examples directory}
ELEVATOR=$EXAMPLES/elevator-door.json
DRINKS=$EXAMPLES/drink-machine.json
HEARTBEAT=$EXAMPLES/heartbeat-livelock.json
# DeepSeek V4.1 Flash: the model of the inspection scenario (doku section 21); its
# campaign leaves both a definite path and an ambiguous stretch behind.
ATM=$EXAMPLES/atm.json
# GLM-5.3-Flash: the PNML import example and the reference agent shim
# (doku section 12, items 6 and 7). REF_AGENT is set by the CMake test
# invocation; manual runs without it skip the reference-agent scenario.
# DeepSeek V4.1 Flash: FILE_SERVER_AGENT is set the same way for the
# contributed lock model below.
PNML=$EXAMPLES/coffee-pnml.pnml
AGENTMODEL=$EXAMPLES/agents/coffee.json
# DeepSeek V4.1 Flash: the four-process POTS specification (TODO.md item 2)
# and the contributed lock-contention model (TODO.md item 3).
POTS=$EXAMPLES/pots.json
FILE_SERVER=$EXAMPLES/../contrib/file-server-locks.json
# DeepSeek V4.1 Flash: the long-running contributed pipeline (TODO.md item 6).
LONG_RUNNING=$EXAMPLES/../contrib/long-running.json
# DeepSeek V4.1 Flash: the T-suffix fork contribution (v0.1.7 item 5).
T_SUFFIX_FORK=$EXAMPLES/../contrib/t-suffix-fork.json
# DeepSeek V4.1 Flash: the readers-writers contribution (v0.2.6, TODO item 11).
RW_READERS_WRITERS=$EXAMPLES/../contrib/rw-readers-writers.json
# DeepSeek V4.1 Flash: the debugger demo (v0.1.2 item 2): an optimised,
# uninstrumented SUT driven under gdb.
GDB_MODEL=$EXAMPLES/gdb/coffee-crash.json

TMP=$(mktemp -d "${TMPDIR:-/tmp}/eggembt-cli-test.XXXXXX") || exit 99
BG_PIDS=""
cleanup() {
    for p in $BG_PIDS; do kill "$p" 2>/dev/null; done
    rm -rf "$TMP"
}
trap cleanup EXIT
trap 'exit 130' INT TERM

TESTS=0
FAILS=0
CURRENT=""

begin() { CURRENT=$1; TESTS=$((TESTS + 1)); }
fail() { FAILS=$((FAILS + 1)); echo "FAIL: $CURRENT: $*"; }

# run <expected exit code> <command...>   (stdout+stderr in $TMP/out)
run() {
    expected=$1; shift
    "$@" >"$TMP/out" 2>&1
    code=$?
    [ "$code" -eq "$expected" ] || { fail "expected exit $expected, got $code from: $*"; sed 's/^/    | /' "$TMP/out" | head -15; return 1; }
}
has() { grep -q -- "$1" "$TMP/out" || { fail "output lacks \"$1\""; sed 's/^/    | /' "$TMP/out" | head -15; return 1; }; }
hasnt() { ! grep -q -- "$1" "$TMP/out" || fail "output unexpectedly has \"$1\""; }

begin version
# DeepSeek V4.1 Flash: the version follows the git branch (doku section 20).
run 0 "$EGGEMBT" version && has "^eggembt v0[.]4[.]9$"

# GLM-5.3-Flash: the credits, byte for byte as Egge asked for them.
begin credits
run 0 "$EGGEMBT" credits && has "^Egge's Model-Based Tester$" \
    && has "^    Designer: Esa Kettunen$" \
    && has "^    Copyright (c) Esa Kettunen 2026$" \
    && has "^    Software written by artificial intelligence: Claude Sonnet 5.5 Medium$" \
    && has "^    Software written by artificial intelligence: DeepSeek V4.1 Flash$" \
    && has "^    Software written by artificial intelligence: DeepSeek V4[.]1 Flash$"
run 0 "$EGGEMBT" --credits && has "Designer: Esa Kettunen"

begin help
run 0 "$EGGEMBT" help && has "Commands:" && has "agent-sim" && has "export"
run 0 "$EGGEMBT" help run && has "eggembt run MODEL" && has "--simulate" && has "--budget"
run 0 "$EGGEMBT" help export && has "standard PNML"
run 0 "$EGGEMBT" help import && has "eggembt JSON"  # DeepSeek V4.1 Flash
run 0 "$EGGEMBT" run --help && has "--livelock-timeout"

begin help-width
# DeepSeek V4.1 Flash: the 79-column promise is a regression guard (v0.1.5
# item 1). The bare listing names the commands, so a command added later is
# covered without editing this list. The wrapper is easy to break with a long
# option; the offending command and line are named.
run 0 "$EGGEMBT" help
cp "$TMP/out" "$TMP/help-main.txt"
for cmd in help $(sed -n 's/^  \([a-z][a-z-]*\) .*/\1/p' "$TMP/help-main.txt"); do
    run 0 "$EGGEMBT" help "$cmd" || continue
    if ! awk 'length($0) > 79 {
                  printf "line %d has %d columns: %s\n", NR, length($0), $0;
                  bad = 1
              }
              END { exit bad }' "$TMP/out"; then
        fail "help $cmd exceeds 79 columns"
    fi
done

begin tty-width
# The same promise for ordinary terminal output, where the hard-wrap guard
# runs only on a TTY. script(1) supplies the pty; the test skips cleanly on a
# system without it. The carriage returns script adds are stripped first.
if command -v script >/dev/null 2>&1; then
    for spec in "check $ELEVATOR" "run $DRINKS --simulate --quiescence 40" \
                "run $DRINKS --simulate --quiescence 40 --transition-quiescence serve_coffee=120"; do
        # shellcheck disable=SC2086
        script -qec "$EGGEMBT $spec --no-color" /dev/null >"$TMP/tty.out" 2>&1
        tr -d '\r' <"$TMP/tty.out" >"$TMP/tty-clean.out"
        if ! awk 'length($0) > 79 {
                      printf "line %d has %d columns: %s\n", NR, length($0), $0;
                      bad = 1
                  }
                  END { exit bad }' "$TMP/tty-clean.out"; then
            fail "TTY output of '$spec' exceeds 79 columns"
        fi
    done
else
    echo "skipped: script(1) not available"
fi

begin usage-errors
run 2 "$EGGEMBT" && has "Usage:"
run 2 "$EGGEMBT" frobnicate && has "unknown command"
run 2 "$EGGEMBT" check && has "expected exactly one model file"
run 2 "$EGGEMBT" check "$ELEVATOR" --no-such-option && has "unknown option"
run 2 "$EGGEMBT" run "$DRINKS" && has "choose exactly one of"
run 2 "$EGGEMBT" run "$DRINKS" --simulate --max-runs banana && has "whole number"
run 2 "$EGGEMBT" run "$DRINKS" --simulate --dump-on-deviation sometimes && has "none, snapshot or crash"
run 2 "$EGGEMBT" run "$DRINKS" --simulate --sim-weight nonsense=1 && has "no transition"

begin check
run 0 "$EGGEMBT" check "$ELEVATOR" && has "elevator-door" && has "7 transitions" && has "deadlocks: 0"
run 0 "$EGGEMBT" check "$ELEVATOR" --no-explore && hasnt "Reachability graph"
run 0 "$EGGEMBT" check "$HEARTBEAT" && has "livelocks): 1" && has "initial marking lies inside"
run 2 "$EGGEMBT" check "$HEARTBEAT" --strict && has "--strict"
run 2 "$EGGEMBT" check "$TMP/does-not-exist.json" && has "cannot open"

begin pots
# DeepSeek V4.1 Flash: TODO.md item 2 -- the Plain Old Telephone System. Four
# asynchronous processes (SSI, CCI, SSO, CCO), their local states and the
# messages between them; both subscriber outcomes and both timeout errors are
# reachable, and the one transition marked fixed carries a bug reference.
run 0 "$EGGEMBT" check "$POTS" --no-color \
    && has "34 places" && has "22 transitions" && has "deadlocks: 0" \
    && has "talking, busy" && has "pots_error (covers), pots_no_answer (covers)"
run 0 "$EGGEMBT" campaign "$POTS" --simulate --sim-seed 5 --max-runs 80 --quiescence 40 --no-color \
    && has "coverage complete" && has "transitions  22 of 22" \
    && has "pots_error" && has "pots_no_answer"
# The fixed claim is metadata: it does not change the reachability graph, and
# a clean simulated campaign must not pretend to disprove it.
run 0 "$EGGEMBT" campaign "$POTS" --simulate --sim-seed 5 --max-runs 80 --quiescence 40 --quiet \
    --json "$TMP/pots.json"
grep -qF '"fixed_disproved":[]' "$TMP/pots.json" \
    || fail "a clean POTS campaign should report no disproved claim"

# GLM-5.3-Flash: PNML import (doku section 12, item 6). The tool recognises
# the file by its first byte, imports the eggembt toolspecific conventions and
# warns that PNML cannot declare target markings (so the switch-off deadlock
# is the model's one target).
begin pnml-model
run 0 "$EGGEMBT" check "$PNML" && has "coffee-pnml" && has "5 transitions" && has "deadlocks: 1"
run 0 "$EGGEMBT" check "$PNML" --strict && has "coffee-pnml"
run 0 "$EGGEMBT" campaign "$PNML" --simulate --quiescence 40 --no-color \
    && has "coverage complete" && has "transitions  5 of 5" && has "milestone transitions 1"

begin export
# DeepSeek V4.1 Flash: PNML export (doku section 27). Without --output the
# document is the only thing on standard output; with it, a summary names the
# file. The standard part re-imports; the eggembt extras travel as comments
# and one machine-readable toolspecific block.
run 0 "$EGGEMBT" export "$DRINKS" && has "<pnml" && has "eggembt annotations" \
    && has "<toolspecific tool=\"eggembt\" version="
run 0 "$EGGEMBT" export "$DRINKS" --output "$TMP/drinks.pnml" && has "PNML written to"
grep -q '<place id="idle">' "$TMP/drinks.pnml" || fail "the exported PNML lacks a place"
grep -q '<arc id="a1" source="idle" target="insert_coin">' "$TMP/drinks.pnml" \
    || fail "the exported PNML has a wrong arc direction"
grep -qF '&quot;target&quot;' "$TMP/drinks.pnml" || fail "the exported PNML lacks the target annotation"
run 0 "$EGGEMBT" check "$TMP/drinks.pnml" --no-explore && has "drink-machine" && has "6 transitions"
run 0 "$EGGEMBT" export "$DRINKS" --strict --output "$TMP/strict.pnml" && has "PNML written"
run 2 "$EGGEMBT" export && has "expected exactly one model file"
run 2 "$EGGEMBT" export "$TMP/does-not-exist.json" && has "cannot open"
run 2 "$EGGEMBT" export "$DRINKS" --output && has "needs a value"

begin import
# DeepSeek V4.1 Flash: PNML (or JSON) -> the eggembt JSON model (doku section
# 40). The result is complete enough to run 'check' and ready to annotate;
# without --output the document is the only thing on standard output.
run 0 "$EGGEMBT" import "$PNML" --output "$TMP/imported.json" && has "JSON model written to"
grep -q '"markings"' "$TMP/imported.json" || fail "the imported model lacks markings"
grep -q '"kind": "observable"' "$TMP/imported.json" || fail "the imported model lacks a kind"
run 0 "$EGGEMBT" check "$TMP/imported.json" --no-explore \
    && has "coffee-pnml" && has "5 transitions" && has "target markings:  none"
run 0 "$EGGEMBT" import "$DRINKS" && has '"version": 1' && has '"target"'
run 0 "$EGGEMBT" import "$DRINKS" --strict --output "$TMP/strict.json" && has "JSON model written"
run 2 "$EGGEMBT" import && has "expected exactly one model file"
run 2 "$EGGEMBT" import "$TMP/does-not-exist.json" && has "cannot open"
run 2 "$EGGEMBT" import "$DRINKS" --output && has "needs a value"

begin check-reports-every-model-error
cat >"$TMP/broken.json" <<'EOF'
{"places":[{"id":"p"}],
 "transitions":[{"id":"t","kind":"observable"}],
 "arcs":[{"from":"p","to":"nowhere"},{"from":"t","to":"p","type":"inhibitor"}],
 "markings":{"initial":[{"name":"s","tokens":{"zzz":1}}]}}
EOF
run 2 "$EGGEMBT" check "$TMP/broken.json"
has '\$\.transitions\[0\]' && has '\$\.arcs\[0\]\.to' && has '\$\.arcs\[1\]\.type' && has 'unknown place'
echo '{"places": [,]}' >"$TMP/syntax.json"
run 2 "$EGGEMBT" check "$TMP/syntax.json" && has "line 1, column"

# GLM-5.3-Flash: the "traced" key is checked: only labeled internal
# transitions may carry it.
cat >"$TMP/traced-bad.json" <<'EOF'
{"places":[{"id":"p"}],
 "transitions":[{"id":"u","kind":"internal","traced":true},
                {"id":"v","kind":"internal","label":"work","traced":false},
                {"id":"w","label":"go","kind":"observable","traced":false}],
 "arcs":[{"from":"p","to":"u"},{"from":"u","to":"p"},
         {"from":"p","to":"v"},{"from":"v","to":"p"},
         {"from":"w","to":"p"}],
 "markings":{"initial":[{"name":"s","tokens":{"p":1}}]}}
EOF
run 2 "$EGGEMBT" check "$TMP/traced-bad.json" \
    && has 'transitions\[0\]\.traced' && has 'transitions\[2\]\.traced' \
    && hasnt 'transitions\[1\]'
# GLM-5.3-Flash: a named but silent internal step changes the kind counts.
cat >"$TMP/traced-good.json" <<'EOF'
{"version":1,"name":"traced-good",
 "places":[{"id":"p"}],
 "transitions":[{"id":"u","kind":"internal","label":"work","traced":false},
                {"id":"v","kind":"internal","label":"busy"}],
 "arcs":[{"from":"p","to":"u"},{"from":"u","to":"p"},{"from":"v","to":"p"}],
 "markings":{"initial":[{"name":"s","tokens":{"p":1}}],"target":[{"name":"f","tokens":{"p":1}}]}}
EOF
run 0 "$EGGEMBT" check "$TMP/traced-good.json" && has "1 traced and 1 silent internal"

begin explore
run 0 "$EGGEMBT" explore "$ELEVATOR" --dot "$TMP/e.dot" && has "6 states, 7 edges" && has "Deadlocks  none"
grep -q "^digraph" "$TMP/e.dot" && grep -q "open_cmd" "$TMP/e.dot" || fail "dot file is wrong"
# DeepSeek V4.1 Flash: the Petri net itself, not the reachability graph (doku
# section 50). Without a campaign it is uncoloured.
run 0 "$EGGEMBT" explore "$ELEVATOR" --net-dot "$TMP/e-net.dot" \
    && has "Petri net written to"
grep -q "^digraph" "$TMP/e-net.dot" && grep -q 'shape=circle' "$TMP/e-net.dot" \
    || fail "the net drawing has no places"
grep -q 'fillcolor=white' "$TMP/e-net.dot" || fail "the uncoloured net drawing is coloured"
grep -q 'color="#455a64"' "$TMP/e-net.dot" || fail "the net drawing has no arcs"
run 0 "$EGGEMBT" explore "$ELEVATOR" --internal-cycles && has "internal cycle"
run 0 "$EGGEMBT" explore "$HEARTBEAT" && has "terminal cycle" && has "tick:1"
run 2 "$EGGEMBT" explore "$ELEVATOR" --list x && has "whole number"

begin simulated-campaign
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 --no-color && has "coverage complete" && has "transitions  6 of 6"
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 --quiet --json "$TMP/r.json" && hasnt "run 1"
grep -q '"complete":true' "$TMP/r.json" && grep -q '"model":"drink-machine"' "$TMP/r.json" || fail "json report is wrong"

begin no-ants
# GLM-5.3-Flash: the ant colony can be switched off, and the report says which guidance ran.
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 --no-ants --no-color && has "coverage complete" && has "the ant colony is switched off"
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 --no-color && has "ant colony:"
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 --no-ants --quiet --json "$TMP/noants.json" && has "Guidance"
grep -q '"ants":false' "$TMP/noants.json" && grep -q '"ant_iterations":0' "$TMP/noants.json" || fail "json does not report the switched-off colony"
grep -q '"ants":true' "$TMP/r.json" && grep -q '"ant_iterations":[1-9]' "$TMP/r.json" || fail "the default campaign json does not report the ant colony"

begin guidance-in-report
# GLM-5.3-Flash: the remaining guidance switches are reported on the console
# and in the --json file, both when set and when left at their defaults.
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 --no-color --deadlock-policy until_covered \
    --livelock-policy until_covered --dump-on-livelock snapshot --threshold 2 --json "$TMP/guid.json" \
    && has "targets: deadlock until_covered" && has "on livelock snapshot" && has "coverage threshold 2"
grep -q '"deadlock_policy":"until_covered"' "$TMP/guid.json" \
    && grep -q '"livelock_policy":"until_covered"' "$TMP/guid.json" \
    && grep -q '"dump_on_livelock":"snapshot"' "$TMP/guid.json" \
    && grep -q '"coverage_threshold":2' "$TMP/guid.json" \
    || fail "json does not report the non-default guidance switches"
grep -q '"deadlock_policy":"once"' "$TMP/r.json" && grep -q '"dump_on_deviation":"none"' "$TMP/r.json" \
    && grep -q '"coverage_threshold":1' "$TMP/r.json" \
    || fail "json does not report the default guidance switches"

begin tsuffix-and-carryover
# GLM-5.3-Flash: the T-suffix layer (doku section 16) and the carry-over factor
# of the inherited pheromones are guidance switches too, reported the same
# way. --tsuffix N turns the (marking, T-suffix) pairs on, --restored-pheromones
# N sets how much of the earlier rounds' pheromone teaching a continued
# campaign starts with (default 50).
grep -q '"tsuffix":0' "$TMP/r.json" && grep -q '"restored_pheromones":50' "$TMP/r.json" \
    || fail "json does not report the default tsuffix and carry-over switches"
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 --tsuffix 4 --restored-pheromones 25 --no-color \
    && has "coverage complete" && has "transitions  6 of 6"
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 --tsuffix 4 --restored-pheromones 25 --quiet \
    --json "$TMP/tl.json" && has "Guidance"
grep -q '"tsuffix":4' "$TMP/tl.json" && grep -q '"restored_pheromones":25' "$TMP/tl.json" \
    || fail "json does not report the tsuffix and carry-over switches"
run 2 "$EGGEMBT" run "$DRINKS" --simulate --tsuffix 9 && has "whole number"
run 2 "$EGGEMBT" run "$DRINKS" --simulate --tsuffix && has "needs a value"
run 2 "$EGGEMBT" run "$DRINKS" --simulate --restored-pheromones 101 && has "whole number"

# DeepSeek V4.1 Flash: v0.2.7 (TODO.md item 10) -- a T-suffix log and a
# vanilla log are interchangeable baselines because the pair store is rebuilt
# from the recorded steps under the current campaign's --tsuffix.
rm -f "$TMP/mixed-ts.jsonl"
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 --tsuffix 4 \
    --log "$TMP/mixed-ts.jsonl" --quiet
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 \
    --log "$TMP/mixed-ts.jsonl" --quiet
run 0 "$EGGEMBT" report "$DRINKS" --log "$TMP/mixed-ts.jsonl" \
    --json "$TMP/mixed-ts.json" --no-color
grep -q '"runs_replayed":2' "$TMP/mixed-ts.json" \
    || fail "a vanilla run did not continue a T-suffix log"
rm -f "$TMP/mixed-vanilla.jsonl"
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 \
    --log "$TMP/mixed-vanilla.jsonl" --quiet
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 --tsuffix 4 \
    --log "$TMP/mixed-vanilla.jsonl" --quiet
run 0 "$EGGEMBT" report "$DRINKS" --log "$TMP/mixed-vanilla.jsonl" \
    --json "$TMP/mixed-vanilla.json" --no-color
grep -q '"runs_replayed":2' "$TMP/mixed-vanilla.json" \
    || fail "a T-suffix run did not continue a vanilla log"

# GLM-5.3-Flash: the catastrophe-pheromone pricing is a guidance switch too,
# reported the same way; --flat-catastrophe turns it off.
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 --flat-catastrophe --no-color \
    && has "catastrophes: flat (--flat-catastrophe)" && has "unpredictable transitions 0"
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 --flat-catastrophe --quiet --json "$TMP/flat.json"
grep -q '"catastrophe_time_pricing":false' "$TMP/flat.json" \
    || fail "json does not report the switched-off catastrophe pricing"
grep -q '"catastrophe_time_pricing":true' "$TMP/r.json" \
    || fail "json does not report the default catastrophe pricing"

begin ptail
# DeepSeek V4.1 Flash (T3, v0.3.1): the P-tail stores and matches every suffix
# length 1..N.  `--ptail` alone is the default 3; the pair store and the
# report's rebuild must both carry that length.  The file-server model has
# milestones, so a campaign fills the pair store.
run 0 "$EGGEMBT" campaign "$FILE_SERVER" --simulate --max-runs 4 --max-events 300 \
    --seed 1 --ant-seed 1 --ptail --log "$TMP/ptail.log" --quiet --no-color \
    --json "$TMP/ptail.json" --dump-pheromone "$TMP/ptail-pheromone.json" \
    && has "Pheromone written to"
grep -q '"ptail":3' "$TMP/ptail.json" || fail "the campaign JSON lacks the default P-tail 3"
grep -q '"tsuffix":0' "$TMP/ptail.json" || fail "the P-tail campaign also reports a T-suffix"
grep -q '"length":1' "$TMP/ptail-pheromone.json" \
    || fail "the P-tail store has no one-step suffix"
grep -q '"length":2' "$TMP/ptail-pheromone.json" \
    || fail "the P-tail store has no two-step suffix"
grep -q '"length":3' "$TMP/ptail-pheromone.json" \
    || fail "the P-tail store has no three-step suffix"
run 0 "$EGGEMBT" report "$FILE_SERVER" --log "$TMP/ptail.log" --ptail \
    --dump-pheromone "$TMP/ptail-rebuilt.json" --quiet --no-color \
    && has "Pheromone written to"
grep -q '"ptail":3' "$TMP/ptail-rebuilt.json" \
    || fail "the report rebuild lost the default P-tail length"
grep -q '"length":3' "$TMP/ptail-rebuilt.json" \
    || fail "the report rebuild lost the three-step suffix"
run 2 "$EGGEMBT" campaign "$FILE_SERVER" --simulate --max-runs 1 --tsuffix 3 --ptail 3 \
    && has "mutually exclusive"
run 2 "$EGGEMBT" campaign "$FILE_SERVER" --simulate --max-runs 1 --ptail 9 \
    && has "whole number"

begin unexplored-attraction
# DeepSeek V4.1 Flash: the ants' deposit on the unresolved coverage frontier
# (v0.2.3) is a guidance switch with a default of 1.0; it appears beside the
# milestone deposit on the console and as unexplored_attraction in the JSON.
grep -q '"unexplored_attraction":1' "$TMP/r.json" \
    || fail "json does not report the default unexplored attraction"
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 --unexplored-attraction 7.5 --no-color \
    && has "unexplored territory: deposit 7.5 per frontier arrival"
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 --unexplored-attraction 7.5 --quiet \
    --json "$TMP/ua.json"
grep -q '"unexplored_attraction":7.5' "$TMP/ua.json" \
    || fail "json does not report the unexplored attraction"
run 2 "$EGGEMBT" run "$DRINKS" --simulate --unexplored-attraction -1 \
    && has "unexplored-attraction needs a number from 0 to 1000"
run 2 "$EGGEMBT" run "$DRINKS" --simulate --unexplored-attraction 1001 \
    && has "unexplored-attraction needs a number from 0 to 1000"

begin strategy
# DeepSeek V4.1 Flash: the testing strategy (doku section 27). The model
# declares it, `check` and the campaign report name it, the JSON carries it,
# and each half can be overridden on the command line.
cat >"$TMP/strategy.json" <<'EOF'
{"version":1,"name":"strategy",
 "places":[{"id":"s0"},{"id":"s1"}],
 "transitions":[{"id":"go","kind":"controllable","label":"go"},
                {"id":"back","kind":"controllable","label":"back"}],
 "arcs":[{"from":"s0","to":"go"},{"from":"go","to":"s1"},
         {"from":"s1","to":"back"},{"from":"back","to":"s0"}],
 "markings":{"initial":[{"name":"start","tokens":{"s0":1}}],
             "target":[{"name":"done","tokens":{"s1":1}}]},
 "strategy":{"goals":"coverage","errors":"avoid"}}
EOF
run 0 "$EGGEMBT" check "$TMP/strategy.json" --no-explore \
    && has "strategy: goals coverage, errors avoid"
run 0 "$EGGEMBT" campaign "$TMP/strategy.json" --simulate --quiescence 40 --max-runs 2 --no-color \
    && has "strategy: goals coverage, errors avoid" && has "evaporation: per suggestion"
run 0 "$EGGEMBT" campaign "$TMP/strategy.json" --simulate --quiescence 40 --max-runs 2 --quiet \
    --json "$TMP/strategy.json.out"
grep -qF '"strategy":{"goals":"coverage","errors":"avoid"}' "$TMP/strategy.json.out" \
    || fail "json does not report the model's strategy"
run 0 "$EGGEMBT" campaign "$TMP/strategy.json" --simulate --quiescence 40 --max-runs 2 --quiet \
    --goal-priority targets --error-priority seek --json "$TMP/strategy-cli.json"
grep -qF '"strategy":{"goals":"targets","errors":"seek"}' "$TMP/strategy-cli.json" \
    || fail "the command line does not override both strategy halves"
grep -qF '"evaporate_between_runs":false' "$TMP/strategy-cli.json" \
    || fail "json does not report the default evaporation boundary"
grep -qF '"time_budget_ms":0' "$TMP/strategy-cli.json" \
    || fail "json does not report the default (unlimited) budget"
run 2 "$EGGEMBT" run "$TMP/strategy.json" --simulate --goal-priority fast \
    && has "balanced, targets or coverage"
run 2 "$EGGEMBT" run "$TMP/strategy.json" --simulate --error-priority ignore \
    && has "balanced, seek or avoid"

begin satisfied-target-policy
# DeepSeek V4.1 Flash: the Seeking -> Forbidden veto is optional (doku
# section 28). The default stays veto; the report and JSON name the policy.
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 --no-color \
    && has "satisfied targets: veto"
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 --satisfied-target-policy penalise --no-color \
    && has "satisfied targets: penalise"
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 --satisfied-target-policy ignore --quiet \
    --json "$TMP/satisfied.json"
grep -qF '"satisfied_target_policy":"ignore"' "$TMP/satisfied.json" \
    || fail "json does not report the satisfied-target policy"
run 2 "$EGGEMBT" run "$DRINKS" --simulate --satisfied-target-policy maybe \
    && has "veto, penalise or ignore"

begin budget
# DeepSeek V4.1 Flash: the wall-clock budget (doku section 27). A tiny budget
# stops the campaign at a normal run boundary; the exit code stays 0 and the
# report says why. A generous one changes nothing. Bad durations are usage
# errors.
run 0 "$EGGEMBT" campaign "$DRINKS" --simulate --quiescence 40 --max-runs 50 --budget 1ms --no-color \
    && has "stopped (usage cap: time budget reached)"
run 0 "$EGGEMBT" campaign "$DRINKS" --simulate --quiescence 40 --max-runs 50 --budget 1ms --quiet \
    --json "$TMP/budget.json"
grep -qF '"stop_reason":"time budget reached"' "$TMP/budget.json" \
    || fail "json does not report the budget stop"
grep -qF '"termination":"usage-cap"' "$TMP/budget.json" \
    || fail "json does not report the usage-cap termination"
grep -qF '"time_budget_ms":1' "$TMP/budget.json" || fail "json does not report the budget"
grep -qF '"budget_reached":' "$TMP/budget.json" || fail "json lacks per-run budget_reached"
run 0 "$EGGEMBT" campaign "$DRINKS" --simulate --quiescence 40 --max-runs 2 --budget 5s --no-color \
    && has "coverage complete" && hasnt "time budget reached"
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 --max-runs 1 --budget 1500ms --quiet
run 2 "$EGGEMBT" run "$DRINKS" --simulate --budget 0 && has "positive duration"
run 2 "$EGGEMBT" run "$DRINKS" --simulate --budget banana && has "positive duration"
run 2 "$EGGEMBT" run "$DRINKS" --simulate --budget 2d && has "positive duration"

begin usage-cap
# DeepSeek V4.1 Flash: v0.2.8 TODO.md item 11 -- a run cut by its event cap is
# shown as stopped, with the cap as the explanation, and the JSON/log carry
# the same termination class while the outcome stays completed.
rm -f "$TMP/usage-cap.jsonl" "$TMP/usage-cap-runs.jsonl"
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 --max-events 1 \
    --log "$TMP/usage-cap-runs.jsonl" --log-file "$TMP/usage-cap.jsonl" \
    --json "$TMP/usage-cap.json" --no-color \
    && has "run 1    stopped" && has "run length limit"
grep -qF '"outcome":"completed"' "$TMP/usage-cap.json" \
    || fail "a capped run is no longer completed"
grep -qF '"termination":"usage-cap"' "$TMP/usage-cap.json" \
    || fail "the report lacks the usage-cap termination"
grep -qF '"verdict":"stopped"' "$TMP/usage-cap.jsonl" \
    || fail "the campaign log does not call a capped run stopped"
grep -qF '"termination":"usage-cap"' "$TMP/usage-cap.jsonl" \
    || fail "the campaign log lacks the usage-cap termination"
grep -qF '"termination":"usage-cap"' "$TMP/usage-cap-runs.jsonl" \
    || fail "the run log lacks the usage-cap termination"
run 0 "$EGGEMBT" campaign-log "$TMP/usage-cap.jsonl" --runs --no-color \
    && has "incomplete, stopped" && has "usage cap" && has "run length limit"
# The replay path keeps the class too: the record in the run log says stopped.
run 0 "$EGGEMBT" report "$DRINKS" --log "$TMP/usage-cap-runs.jsonl" --no-color \
    && has "1 stopped (usage cap)"

begin evaporation-between-runs
# DeepSeek V4.1 Flash: aging at run boundaries instead of every suggestion
# (doku section 27). The ants still walk; the console and the JSON name the
# boundary. The measured effect is pinned in tst_pheromone.
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 --evaporate-between-runs --no-color \
    && has "evaporation: between runs (--evaporate-between-runs)" && has "coverage complete"
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 --evaporate-between-runs --quiet \
    --json "$TMP/evaporation.json"
grep -qF '"evaporate_between_runs":true' "$TMP/evaporation.json" \
    || fail "json does not report the run-boundary aging"

begin evaporation-rates
# DeepSeek V4.1 Flash: the per-aging-step loss of each channel is a switch, not
# a constant (v0.2.4; doku section 27). The defaults stay at the historical
# 10% and 2%; the console and the JSON name the effective values, and a value
# outside 0..1 is a usage error.
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 --no-color \
    && has "evaporation rates: attract 0.1, repel 0.02 per aging step"
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 --quiet \
    --json "$TMP/evaporation-rates.json"
grep -qF '"evaporation_attract":0.1,' "$TMP/evaporation-rates.json" \
    || fail "json does not report the default attract rate"
grep -qF '"evaporation_repel":0.02,' "$TMP/evaporation-rates.json" \
    || fail "json does not report the default repel rate"
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 \
    --evaporation-attract 0.05 --evaporation-repel 0.5 --no-color \
    && has "evaporation rates: attract 0.05, repel 0.5 per aging step" \
    && has "coverage complete"
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 --quiet \
    --evaporation-attract 0.05 --evaporation-repel 0.5 \
    --json "$TMP/evaporation-custom.json"
grep -qF '"evaporation_attract":0.05,' "$TMP/evaporation-custom.json" \
    || fail "json does not report the configured attract rate"
grep -qF '"evaporation_repel":0.5,' "$TMP/evaporation-custom.json" \
    || fail "json does not report the configured repel rate"
run 2 "$EGGEMBT" run "$DRINKS" --simulate --evaporation-attract -0.1 \
    && has "needs a number from 0 to 1"
run 2 "$EGGEMBT" run "$DRINKS" --simulate --evaporation-repel 1.1 \
    && has "needs a number from 0 to 1"

begin ant-algorithm
# CoPilot (T0, v0.3.0): the classic colony stays the default; MMAS is the
# bounded-trail variant. The console and the JSON name the rule, the
# pheromone dump carries it, and an unknown name is a usage error.
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 --no-color \
    && has ", classic" && has "coverage complete"
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 --quiet \
    --json "$TMP/ant-default.json"
grep -qF '"ant_algorithm":"classic"' "$TMP/ant-default.json" \
    || fail "json does not report the default classic colony"
grep -qF '"mmas_tau_min_ratio":0.05' "$TMP/ant-default.json" \
    || fail "json does not report the default MMAS floor"
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 \
    --ant-algorithm mmas --mmas-tau-min-ratio 0.1 --no-color \
    && has ", mmas (attract floor 1)" && has "coverage complete"
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 \
    --ant-algorithm classic --no-color && has ", classic"
run 0 "$EGGEMBT" campaign "$DRINKS" --simulate --quiescence 40 \
    --max-runs 2 --max-events 40 --ant-algorithm mmas \
    --mmas-tau-min-ratio 0.1 --quiet --json "$TMP/ant-campaign.json"
grep -qF '"ant_algorithm":"mmas"' "$TMP/ant-campaign.json" \
    || fail "the campaign json does not report the MMAS colony"
grep -qF '"mmas_tau_min_ratio":0.1' "$TMP/ant-campaign.json" \
    || fail "the campaign json does not report the MMAS floor"
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 --quiet \
    --ant-algorithm mmas --mmas-tau-min-ratio 0.1 \
    --json "$TMP/ant-mmas.json" --dump-pheromone "$TMP/ant-mmas-pheromone.json"
grep -qF '"ant_algorithm":"mmas"' "$TMP/ant-mmas.json" \
    || fail "json does not report the MMAS colony"
grep -qF '"mmas_tau_min_ratio":0.1' "$TMP/ant-mmas.json" \
    || fail "json does not report the MMAS floor"
grep -qF '"algorithm":"mmas"' "$TMP/ant-mmas-pheromone.json" \
    || fail "the pheromone dump does not name the MMAS colony"
grep -qF '"tau_min":1' "$TMP/ant-mmas-pheromone.json" \
    || fail "the pheromone dump does not report the MMAS floor"
run 2 "$EGGEMBT" run "$DRINKS" --simulate --ant-algorithm nonsense \
    && has "needs classic, mmas, pacs, gacs, scratch, persistent or tabu"
# DeepSeek V4.1 Flash (T1, v0.3.3): the old development name is gone.
run 2 "$EGGEMBT" run "$DRINKS" --simulate --ant-algorithm primitive \
    && has "needs classic, mmas, pacs, gacs, scratch, persistent or tabu"
run 2 "$EGGEMBT" run "$DRINKS" --simulate --mmas-tau-min-ratio 1.1 \
    && has "needs a number from 0 to 1"

begin aco-variants
# DeepSeek V4.1 Flash (T2, v0.3.3): PACS and GACS are selectable rules. The
# console and JSON name them; the population and GACS knobs are carried; the
# forward view reports how many look-ahead checks it made.
run 0 "$EGGEMBT" campaign "$FILE_SERVER" --simulate --max-runs 4 --max-events 300 \
    --seed 1 --ant-seed 1 --ant-algorithm pacs --ant-population 4 \
    --quiet --json "$TMP/pacs.json"
grep -qF '"ant_algorithm":"pacs"' "$TMP/pacs.json" \
    || fail "the campaign json does not report the PACS colony"
grep -qE '"ant_population":4[,}]' "$TMP/pacs.json" \
    || fail "the campaign json does not report the PACS population"
grep -qE '"population_replacements":[1-9]' "$TMP/pacs.json" \
    || fail "the PACS population remembered no walk"
run 0 "$EGGEMBT" campaign "$FILE_SERVER" --simulate --max-runs 4 --max-events 300 \
    --seed 1 --ant-seed 1 --ant-algorithm gacs --gacs-candidates 1 \
    --gacs-stagnation 1 --gacs-smoothing 0.2 --quiet --json "$TMP/gacs.json"
grep -qF '"ant_algorithm":"gacs"' "$TMP/gacs.json" \
    || fail "the campaign json does not report the GACS colony"
grep -qE '"gacs_candidates":1[,}]' "$TMP/gacs.json" \
    && grep -qE '"gacs_stagnation":1[,}]' "$TMP/gacs.json" \
    && grep -qF '"gacs_smoothing":0.2' "$TMP/gacs.json" \
    || fail "the campaign json does not carry the GACS knobs"
run 0 "$EGGEMBT" campaign "$FILE_SERVER" --simulate --max-runs 4 --max-events 300 \
    --seed 1 --ant-seed 1 --lookahead 2 --quiet --json "$TMP/lookahead.json"
grep -qE '"lookahead":2[,}]' "$TMP/lookahead.json" \
    && grep -qE '"lookahead_checks":[1-9]' "$TMP/lookahead.json" \
    || fail "the campaign json does not report the forward-view checks"
run 2 "$EGGEMBT" campaign "$FILE_SERVER" --simulate --lookahead 9 \
    && has "needs a whole number from 0 to 8"

begin scratch-persistent
# DeepSeek V4.1 Flash (T12, v0.3.4): Scratch and Persistent follow the
# count-based novelty and local update of docs/question-egge-claude.md. The
# console and JSON name them and their knobs; invalid ranges are usage errors.
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 \
    --ant-algorithm scratch --no-color \
    && has ", scratch (xi 0.1, a0 0, q0 0.3, kappa 1, eta 0.5, local updates "
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 \
    --ant-algorithm persistent --xi 0.2 --a0 1.5 --q0 0 --kappa 2 --eta 1.2 \
    --no-color \
    && has ", persistent (xi 0.2, a0 1.5, q0 0, kappa 2, eta 1.2, local updates "
run 0 "$EGGEMBT" campaign "$FILE_SERVER" --simulate --max-runs 4 --max-events 300 \
    --seed 1 --ant-seed 1 --ant-algorithm scratch --xi 0.2 --a0 1.5 \
    --q0 0 --kappa 2 --eta 1.2 --quiet --json "$TMP/scratch.json"
grep -qF '"ant_algorithm":"scratch"' "$TMP/scratch.json" \
    || fail "the campaign json does not report the Scratch colony"
grep -qE '"xi":0.2[,}]' "$TMP/scratch.json" \
    && grep -qE '"a0":1.5[,}]' "$TMP/scratch.json" \
    && grep -qE '"q0":0[,}]' "$TMP/scratch.json" \
    && grep -qE '"kappa":2[,}]' "$TMP/scratch.json" \
    && grep -qE '"eta":1.2[,}]' "$TMP/scratch.json" \
    || fail "the campaign json does not carry the Scratch knobs"
grep -qE '"local_updates":[1-9]' "$TMP/scratch.json" \
    || fail "the campaign json reports no Scratch local updates"
run 0 "$EGGEMBT" campaign "$FILE_SERVER" --simulate --max-runs 4 --max-events 300 \
    --seed 1 --ant-seed 1 --ant-algorithm persistent --quiet \
    --json "$TMP/persistent.json" \
    --dump-pheromone "$TMP/persistent-pheromone.json"
grep -qF '"ant_algorithm":"persistent"' "$TMP/persistent.json" \
    || fail "the campaign json does not report the Persistent colony"
grep -qF '"algorithm":"persistent"' "$TMP/persistent-pheromone.json" \
    || fail "the pheromone dump does not name the Persistent colony"
grep -qE '"local_updates":[1-9]' "$TMP/persistent.json" \
    || fail "the campaign json reports no Persistent local updates"
run 2 "$EGGEMBT" run "$DRINKS" --simulate --xi 1.1 \
    && has "needs a number from 0 to 1"
run 2 "$EGGEMBT" run "$DRINKS" --simulate --q0 1.1 \
    && has "needs a number from 0 to 1"
run 2 "$EGGEMBT" run "$DRINKS" --simulate --eta -1 \
    && has "needs a number from 0 to 100"
run 2 "$EGGEMBT" run "$DRINKS" --simulate --kappa -1 \
    && has "needs a number from 0 to 100"

begin tabu
# DeepSeek V4.1 Flash (T9, v0.3.5): Tabu is a selectable trail rule. It adds a
# within-walk recent-edge memory and aspiration to input choices only; the
# console, JSON report, and pheromone dump name its knobs and activity, and
# invalid ranges are usage errors.
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 \
    --ant-algorithm tabu --no-color \
    && has ", tabu (tabu tenure 5, penalty 0.15, penalties "
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 \
    --ant-algorithm tabu --tabu-tenure 3 --tabu-penalty 0.5 --no-color \
    --json "$TMP/tabu.json" --dump-pheromone "$TMP/tabu-pheromone.json" \
    && has ", tabu (tabu tenure 3, penalty 0.5, penalties "
grep -qF '"ant_algorithm":"tabu"' "$TMP/tabu.json" \
    || fail "the run json does not report the Tabu colony"
grep -qE '"tabu_tenure":3[,}]' "$TMP/tabu.json" \
    && grep -qE '"tabu_penalty":0.5[,}]' "$TMP/tabu.json" \
    || fail "the run json does not carry the Tabu knobs"
grep -qE '"tabu_penalties":[1-9][0-9]*' "$TMP/tabu.json" \
    || fail "the run json reports no Tabu penalties"
grep -qF '"algorithm":"tabu"' "$TMP/tabu-pheromone.json" \
    && grep -qE '"tabu_tenure":3[,}]' "$TMP/tabu-pheromone.json" \
    && grep -qE '"tabu_penalty":0.5[,}]' "$TMP/tabu-pheromone.json" \
    || fail "the pheromone dump does not carry the Tabu rule and knobs"
run 0 "$EGGEMBT" campaign "$FILE_SERVER" --simulate --max-runs 4 --max-events 300 \
    --seed 1 --ant-seed 1 --ant-algorithm tabu --quiet \
    --json "$TMP/tabu-campaign.json"
grep -qF '"ant_algorithm":"tabu"' "$TMP/tabu-campaign.json" \
    || fail "the campaign json does not report the Tabu colony"
run 2 "$EGGEMBT" run "$DRINKS" --simulate --tabu-tenure -1 \
    && has "needs a whole number from 0 to 1000000"
run 2 "$EGGEMBT" run "$DRINKS" --simulate --tabu-penalty 1.1 \
    && has "needs a number from 0 to 1"
# T15's expansionist mode is out of scope for v0.3.5 and was not kept.
run 2 "$EGGEMBT" run "$DRINKS" --simulate --expansionist 4 \
    && has "unknown option --expansionist"

begin marking-cap
# DeepSeek V4.1 Flash (T4, v0.3.3): --max-markings stops on fresh markings,
# not on the graph size (--max-states). The run that crosses the cap is kept;
# the stop reason and the JSON say both the cap and the count.
run 0 "$EGGEMBT" campaign "$RW_READERS_WRITERS" --simulate --max-runs 20 \
    --max-events 300 --max-markings 5 --seed 1 --ant-seed 1 --quiet \
    --json "$TMP/marking-cap.json"
grep -qF '"stop_reason":"marking limit reached"' "$TMP/marking-cap.json" \
    || fail "the campaign did not stop on the marking cap"
grep -qF '"termination":"usage-cap"' "$TMP/marking-cap.json" \
    && grep -qF '"termination_reason":"marking limit reached"' "$TMP/marking-cap.json" \
    || fail "the marking cap is not reported as a usage cap"
grep -qE '"new_markings":[1-9][0-9]*' "$TMP/marking-cap.json" \
    && grep -qE '"max_markings":5[,}]' "$TMP/marking-cap.json" \
    || fail "the campaign json does not report the marking cap and count"
run 2 "$EGGEMBT" campaign "$RW_READERS_WRITERS" --simulate --max-markings -1 \
    && has "needs a whole number from 0 to 100000000"

begin evaporate-restored-pheromones
# DeepSeek V4.1 Flash: the merge-time aging of restored teaching (doku
# section 34). The switch is opt-in, the console names it, and the JSON
# carries it; the exact sparing of matured targets is pinned in tst_ants and
# tst_session.
rm -f "$TMP/merge-evaporation.jsonl"
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 --log "$TMP/merge-evaporation.jsonl" --quiet
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 --log "$TMP/merge-evaporation.jsonl" \
    --evaporate-restored-pheromones --no-color \
    && has "merge evaporation: between restored runs, matured targets spared" \
    && has "coverage complete"
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 --log "$TMP/merge-evaporation.jsonl" \
    --evaporate-restored-pheromones --quiet --json "$TMP/merge-evaporation.json"
grep -qF '"evaporate_restored_pheromones":true' "$TMP/merge-evaporation.json" \
    || fail "json does not report the merge-time evaporation"
grep -qF '"evaporate_restored_pheromones":false' "$TMP/r.json" \
    || fail "json does not report the default merge-time evaporation"

begin local-quiescence-and-erasure
# DeepSeek V4.1 Flash: a per-transition local wait (v0.2.5) is held at the
# Session level: the SUT's global timer fires, but an enabled slow transition
# gets its declared time before the silence counts. The model key and the
# command line set the same field; the command line is the stronger statement.
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 --no-color \
    --transition-quiescence serve_coffee=120 --json "$TMP/local-wait.json" \
    && has "local quiescence waits: serve_coffee=120 ms" && has "coverage complete"
grep -qF '"transition_quiescence":[{"transition":"serve_coffee","ms":120}]' "$TMP/local-wait.json" \
    || fail "json does not report the local quiescence wait"
run 2 "$EGGEMBT" run "$DRINKS" --simulate --transition-quiescence serve_coffee \
    && has "needs TRANSITION=MS"
run 2 "$EGGEMBT" run "$DRINKS" --simulate --transition-quiescence serve_coffee=0 \
    && has "whole number of ms from 1 to 3600000"
run 2 "$EGGEMBT" run "$DRINKS" --simulate --transition-quiescence nope=50 \
    && has "no transition \"nope\""

# The model's strategy.frontier_deposit is the default deposit (v0.2.5); an
# explicit --unexplored-attraction is the stronger statement.
cat >"$TMP/frontier.json" <<'EOF'
{"version":1,"name":"frontier","strategy":{"frontier_deposit":2.5},
 "places":[{"id":"s0"},{"id":"s1"}],
 "transitions":[{"id":"go","kind":"controllable","label":"go"}],
 "arcs":[{"from":"s0","to":"go"},{"from":"go","to":"s1"}],
 "markings":{"initial":[{"name":"start","tokens":{"s0":1}}],
             "target":[{"name":"done","tokens":{"s1":1},"intentional":true}]}}
EOF
run 0 "$EGGEMBT" run "$TMP/frontier.json" --simulate --quiescence 40 --quiet \
    --json "$TMP/frontier-model.json"
grep -qF '"unexplored_attraction":2.5' "$TMP/frontier-model.json" \
    || fail "the model's frontier deposit is not the default"
grep -qF '"frontier_deposit":2.5' "$TMP/frontier-model.json" \
    || fail "the report does not name the model's frontier deposit"
run 0 "$EGGEMBT" run "$TMP/frontier.json" --simulate --quiescence 40 --quiet \
    --unexplored-attraction 0.5 --json "$TMP/frontier-option.json"
grep -qF '"unexplored_attraction":0.5' "$TMP/frontier-option.json" \
    || fail "the command line does not override the model's frontier deposit"
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 --quiet --json "$TMP/frontier-default.json"
grep -qF '"unexplored_attraction":1' "$TMP/frontier-default.json" \
    || fail "the built-in default frontier deposit changed"

# The post-fix erasure (v0.2.5): after the old log has rebuilt its pheromone,
# the named transitions lose their edge channels and pair teaching. The
# coverage stays; only the lesson is dropped.
rm -f "$TMP/erase.jsonl" "$TMP/erase-campaign.jsonl"
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 --log "$TMP/erase.jsonl" --quiet
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 --log "$TMP/erase.jsonl" \
    --erase-pheromone serve_coffee --erase-pheromone serve_tea \
    --log-file "$TMP/erase-campaign.jsonl" --no-color \
    && has "Erased pheromone on serve_coffee, serve_tea:" && has "coverage complete"
grep -q 'erased pheromone on serve_coffee, serve_tea' "$TMP/erase-campaign.jsonl" \
    || fail "the campaign log lacks the erasure note"
# Without a merge source there is no teaching to erase; the option says so
# instead of passing as a silent no-op, and it is not an error.
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 \
    --erase-pheromone serve_coffee --no-color \
    && has "no merged pheromone to erase"
run 2 "$EGGEMBT" run "$DRINKS" --simulate --erase-pheromone nope \
    && has "no transition \"nope\""

begin good-target
# GLM-5.3-Flash: an intentional target marking is a good target state: a normal
# target whose certain reach ends the campaign. The report names it per run.
cat >"$TMP/goodtarget.json" <<'EOF'
{"version":1,"name":"good-target",
 "places":[{"id":"s0"},{"id":"s1"}],
 "transitions":[{"id":"go","kind":"controllable","label":"go"},
                {"id":"back","kind":"controllable","label":"back"}],
 "arcs":[{"from":"s0","to":"go"},{"from":"go","to":"s1"},
         {"from":"s1","to":"back"},{"from":"back","to":"s0"}],
 "markings":{"initial":[{"name":"start","tokens":{"s0":1}}],
             "target":[{"name":"reached","tokens":{"s1":1},"intentional":true}]}}
EOF
run 0 "$EGGEMBT" run "$TMP/goodtarget.json" --simulate --quiescence 40 --no-color --json "$TMP/gf.json" \
    && has "the good target marking 'reached' was reached"
grep -q '"good_target":"reached"' "$TMP/gf.json" \
    && grep -q "the good target marking 'reached' was reached" "$TMP/gf.json" \
    || fail "json does not report the good target state"

begin crash-predictions
# GLM-5.3-Flash: the crash predictions (doku section 17). The model predicts a
# nondeterministic crash at a stimulus; the simulated SUT is seeded to die
# there with the prediction's prior mean (--sim-seed reproduces it). The
# experiment seeks the crash until it is certainly deterministic, then the way
# in is marked as repellent and the campaign completes. In the --json file the
# two knobs and every entry's experiment state are reported.
cat >"$TMP/crashy.json" <<'EOF'
{"version":1,"name":"crashy",
 "places":[{"id":"ready"},{"id":"over"}],
 "transitions":[{"id":"strike","label":"strike","kind":"controllable",
                 "crash":{"class":"always","crash_dump":"snapshot","max_dumps":1}},
                {"id":"stop","label":"stop","kind":"controllable"}],
 "arcs":[{"from":"ready","to":"strike"},{"from":"strike","to":"ready"},
         {"from":"ready","to":"stop"},{"from":"stop","to":"over"}],
 "markings":{"initial":[{"name":"start","tokens":{"ready":1}}],
             "target":[{"name":"idle","tokens":{"ready":1}}]}}
EOF
run 0 "$EGGEMBT" campaign "$TMP/crashy.json" --simulate --seed 7 --sim-seed 3 --max-runs 12 --no-color \
    && has "the crash was attributed to t:strike (deterministic: 1 attempt(s), 1 crash(es))" \
    && has "Crash predictions" && has "t:strike    always      deterministic  1         1        0 / 1" \
    && has "Crashes by kind" && has "unclassified  1     1          1"
run 0 "$EGGEMBT" campaign "$TMP/crashy.json" --simulate --seed 7 --sim-seed 3 --max-runs 12 --quiet --json "$TMP/cr.json"
grep -q '"crash_level":0.95' "$TMP/cr.json" && grep -q '"crash_attempts":6' "$TMP/cr.json" \
    && grep -q '"prediction":"always"' "$TMP/cr.json" && grep -q '"status":"deterministic"' "$TMP/cr.json" \
    && grep -q '"crash_kinds":\[{"kind":"unclassified","runs":1,"first_run":1,"last_run":1}\]' "$TMP/cr.json" \
    || fail "json does not report the crash experiment or the crash kinds"

# GLM-5.3-Flash: a death nobody predicted gets an implicit entry at the last
# credited step. --sim-crash-after N kills the simulated SUT mid-run wherever
# it is; the experiment counts one attempt per run and gives up at its budget.
cat >"$TMP/plain.json" <<'EOF'
{"version":1,"name":"plain",
 "places":[{"id":"a"},{"id":"b"}],
 "transitions":[{"id":"go","label":"go","kind":"controllable"},
                {"id":"back","label":"back","kind":"controllable"}],
 "arcs":[{"from":"a","to":"go"},{"from":"go","to":"b"},
         {"from":"b","to":"back"},{"from":"back","to":"a"}],
 "markings":{"initial":[{"name":"start","tokens":{"a":1}}],
             "target":[{"name":"visited","tokens":{"b":1}}]}}
EOF
run 0 "$EGGEMBT" campaign "$TMP/plain.json" --simulate --sim-seed 5 --sim-crash-after 2 --max-runs 8 --no-color \
    && has "the crash was attributed to t:back (exhausted: 6 attempt(s), 5 crash(es))" \
    && has "the ant colony marked the crash site as repellent" \
    && has "t:back      implicit    exhausted  6         5        -"

begin fixed-claim-disproof
# DeepSeek V4.1 Flash: TODO.md item 1 -- a spontaneous crash at a transition
# whose bug is claimed fixed disproves the claim. The finding appears in the
# campaign, in the run JSON and in a report rebuilt from the run log.
cat >"$TMP/fixed.json" <<'EOF'
{"version":1,"name":"fixed-disproof",
 "places":[{"id":"a"},{"id":"b"}],
 "transitions":[{"id":"go","label":"go","kind":"controllable","fixed":"#bug-1"},
                {"id":"done","label":"done","kind":"controllable"}],
 "arcs":[{"from":"a","to":"go"},{"from":"go","to":"b"},
         {"from":"b","to":"done"},{"from":"done","to":"a"}],
 "markings":{"initial":[{"name":"start","tokens":{"a":1}}],
             "target":[{"name":"visited","tokens":{"b":1}}]}}
EOF
rm -f "$TMP/fixed.jsonl"
run 0 "$EGGEMBT" campaign "$TMP/fixed.json" --simulate --sim-seed 5 --sim-crash-after 1 \
    --max-runs 2 --quiescence 40 --log "$TMP/fixed.jsonl" \
    --json "$TMP/fixed-out.json" --no-color \
    && has "fixed disproved go (go): fixed #bug-1" \
    && has "Fixed claims disproved" \
    && has "the crash disproves the fixed claim on 'go' (#bug-1)"
grep -qF '"fixed_disproved":[{"transition":"go","label":"go","fixed":false,"references":["#bug-1"]}]' \
    "$TMP/fixed-out.json" || fail "run json lacks the disproved fixed claim"
run 0 "$EGGEMBT" report "$TMP/fixed.json" --log "$TMP/fixed.jsonl" --no-color \
    && has "Fixed claims disproved" \
    && has "transition 'go' (go)  fixed #bug-1  attributed to t:go"

begin command-hooks
# GLM-5.3-Flash: the command hooks (doku section 18). A synchronous hook's
# output is captured into the run record, an asynchronous one is launched and
# left alone, the guidance line names the model's hooks and their bound, and
# the executions travel in the run log (the report shows them after a restore;
# the commands are not run again).
cat >"$TMP/hooky.json" <<'EOF'
{"version":1,"name":"hooky",
 "places":[{"id":"a"},{"id":"b"}],
 "transitions":[{"id":"go","label":"go","kind":"controllable",
                 "command":"printf 'hooked %s\\n' \"$EGGEMBT_TRANSITION\""},
                {"id":"back","label":"back","kind":"controllable",
                 "command":{"run":"true","mode":"async"}}],
 "arcs":[{"from":"a","to":"go"},{"from":"go","to":"b"},
         {"from":"b","to":"back"},{"from":"back","to":"a"}],
 "markings":{"initial":[{"name":"start","tokens":{"a":1}}],
             "target":[{"name":"visited","tokens":{"b":1}}]}}
EOF
run 0 "$EGGEMBT" run "$TMP/hooky.json" --simulate --quiescence 40 --no-color \
    && has "Command hooks" && has "hooked go" && has "launched" \
    && has "commands: 2 transition(s), timeout 60 s"
run 0 "$EGGEMBT" run "$TMP/hooky.json" --simulate --quiescence 40 --quiet --json "$TMP/hooks.json"
grep -q '"hook_timeout":60' "$TMP/hooks.json" && grep -q '"hook_runs":\[' "$TMP/hooks.json" \
    && grep -q '"status":"ok"' "$TMP/hooks.json" && grep -q '"status":"launched"' "$TMP/hooks.json" \
    || fail "json does not report the hook runs"
run 2 "$EGGEMBT" run "$TMP/hooky.json" --simulate --hook-timeout 0 && has "needs a whole number from 1 to 3600"
run 0 "$EGGEMBT" run "$TMP/hooky.json" --simulate --quiescence 40 --hook-timeout 2 --no-color --log "$TMP/h.log" \
    && has "commands: 2 transition(s), timeout 2 s"
run 0 "$EGGEMBT" report "$TMP/hooky.json" --log "$TMP/h.log" --no-color \
    && has "Command hooks" && has "hooked go" && has "launched"

begin atm-visit
# GLM-5.3-Flash: the worked ATM example exercises the whole feature set on one
# model: three initial markings (several ATMs, differing cash cassettes, so
# the round-robin rotation is visible in the run log), an error TRANSITION per
# failing component (session, database, ATM -- each caught with a crash-dump
# post-mortem), a stolen-card branch announced by a traced internal, a
# swallowed card as an error MARKING target, an unpredictable human-typed PIN
# step, and an intentional good target that needs a real withdrawal and ends
# the campaign. With --sim-seed 5 the story is deterministic: 37 runs.
run 0 "$EGGEMBT" check "$EXAMPLES/atm.json" && has "atm" && has "initial markings: atm-lobby, atm-drivein, atm-branch" \
    && has "target markings:  visit-done (covers), visit-aborted (covers)" \
    && has "error markings:   card-swallowed (covers)"
rm -f "$TMP/atm.jsonl"
run 0 "$EGGEMBT" campaign "$EXAMPLES/atm.json" --simulate --sim-seed 5 --max-runs 45 --quiescence 40 \
    --log "$TMP/atm.jsonl" --quiet --json "$TMP/atm.json" \
    && has "the good target marking 'visit-done' was reached"
grep -q '"stop_reason":"the good target marking '"'"'visit-done'"'"' was reached"' "$TMP/atm.json" \
    || fail "json does not name the good-target stop reason"
grep -q '"good_target":"visit-done"' "$TMP/atm.json" || fail "json does not name the reached good target"
for t in confiscate session_fail db_fail atm_fail; do
    grep -q "\"id\":\"$t\"" "$TMP/atm.json" || fail "json does not report error transition $t"
done
grep -q '"name":"card-swallowed".*"satisfied":true' "$TMP/atm.json" \
    && grep -q '"dumps":1' "$TMP/atm.json" \
    || fail "the swallowed-card error marking was not hit and dumped"
grep -q '"catastrophe_time_pricing":true' "$TMP/atm.json" || fail "json does not report the catastrophe pricing"
# the rotation over the three ATMs is visible in the run log
for a in atm-lobby atm-drivein atm-branch; do
    grep -q "\"initial\":\"$a\"" "$TMP/atm.jsonl" || fail "the run log never started at $a"
done
# and the crash post-mortems are on the console
run 0 "$EGGEMBT" campaign "$EXAMPLES/atm.json" --simulate --sim-seed 5 --max-runs 45 --quiescence 40 --no-color \
    && has "Post-mortems" && has "dump-" && has "unpredictable transitions 1" \
    && has "priced by the way in"

begin state-limit
# GLM-5.3-Flash: a graph cut off by --max-states is announced, never mistaken
# for a deadlock, and the campaign still covers everything it can reach.
cat >"$TMP/counter.json" <<'EOF'
{"version":1,"name":"counter",
 "places":[{"id":"tokens","bound":20}],
 "transitions":[{"id":"add","kind":"controllable","label":"add"}],
 "arcs":[{"from":"tokens","to":"add"},{"from":"add","to":"tokens","weight":2}],
 "markings":{"initial":[{"name":"start","tokens":{"tokens":1}}]}}
EOF
run 0 "$EGGEMBT" explore "$TMP/counter.json" --max-states 4 && has "4 states, 3 edges" && has "incomplete: state limit"
run 0 "$EGGEMBT" run "$TMP/counter.json" --simulate --quiescence 40 --max-states 4 --no-color \
    && has "not explored completely" && has "coverage complete"

begin seed
# GLM-5.3-Flash: --seed steers the tie-breaks of the input choice. A bad seed
# is a usage error; the same seed reproduces a campaign byte for byte in the
# JSON report; the report names both seeds (selection and ants). The byte
# compare uses the counter model, whose single input and lack of autonomous
# SUT moves make the report deterministic (the drink machine's simulated
# outputs race the poller, which may legitimately change the campaign).
run 2 "$EGGEMBT" run "$DRINKS" --simulate --seed banana && has "whole number"
# GLM-5.3-Flash: the report now also carries wall-clock times, which may
# (legitimately) differ between two identical campaigns; the reproducibility
# claim is about the SELECTION, so the comparison strips the time fields.
norm() { sed -E 's/"(duration_ms|wall_ms|cpu_ms|mean_run_ms|events_per_s)":[0-9.]+/"\1":0/g' "$1"; }
run 0 "$EGGEMBT" run "$TMP/counter.json" --simulate --quiescence 40 --seed 7 --quiet --json "$TMP/seed-a.json" >/dev/null
run 0 "$EGGEMBT" run "$TMP/counter.json" --simulate --quiescence 40 --seed 7 --quiet --json "$TMP/seed-b.json" >/dev/null
norm "$TMP/seed-a.json" >"$TMP/seed-a.norm" && norm "$TMP/seed-b.json" >"$TMP/seed-b.norm"
cmp -s "$TMP/seed-a.norm" "$TMP/seed-b.norm" || fail "the same seed produced different reports"
grep -q '"seed":7' "$TMP/seed-a.json" || fail "json does not report the selection seed"
grep -q '"ant_seed":1' "$TMP/seed-a.json" || fail "json does not report the ant seed"

begin time-and-overlap
# GLM-5.3-Flash: testing time next to coverage, and how much the runs of a
# campaign overlap.
run 0 "$EGGEMBT" campaign "$ELEVATOR" --simulate --quiescence 40 --max-runs 3 --no-color \
    && has "Time  campaign" && has "events/s" && has "mean pairwise Jaccard" \
    && has "Coverage at equal run counts" && has "cumulative first visits"
run 0 "$EGGEMBT" campaign "$ELEVATOR" --simulate --quiescence 40 --max-runs 3 --quiet --json "$TMP/time.json"
grep -q '"duration_ms":[0-9]' "$TMP/time.json" && grep -q '"wall_ms":[0-9]' "$TMP/time.json" \
    && grep -q '"cpu_ms":[0-9]' "$TMP/time.json" \
    && grep -q '"events_per_s":[0-9]' "$TMP/time.json" && grep -q '"mean_pairwise"' "$TMP/time.json" \
    && grep -q '"coverage_curve":\[{"run":1,"states":[0-9]*,"edges":[0-9]*,"transitions":[0-9]*},' "$TMP/time.json" \
    && grep -q '{"run":3,' "$TMP/time.json" \
    || fail "json lacks the time, overlap, or equal-run curve"

begin compare
# GLM-5.3-Flash: the mutual overlap of two campaigns' coverage (Jaccard
# index): the same log against itself is 100%, two logs compare per run pair,
# and --csv writes every pair for plots.
run 0 "$EGGEMBT" campaign "$ELEVATOR" --simulate --quiescence 40 --max-runs 3 --seed 1 --quiet --log "$TMP/cmp-a.jsonl" >/dev/null
run 0 "$EGGEMBT" compare "$ELEVATOR" "$TMP/cmp-a.jsonl" "$TMP/cmp-a.jsonl" --no-color \
    && has "campaigns as a whole: transitions 100%"
run 0 "$EGGEMBT" campaign "$ELEVATOR" --simulate --quiescence 40 --max-runs 3 --seed 2 --quiet --log "$TMP/cmp-b.jsonl" >/dev/null
run 0 "$EGGEMBT" compare "$ELEVATOR" "$TMP/cmp-a.jsonl" "$TMP/cmp-b.jsonl" --no-color --csv "$TMP/ov.csv" \
    --json "$TMP/cmp.json" \
    && has "Overlap" && has "run against run" && has "transition overlap" \
    && has "Timing split" && has "in-out" && has "e2e" \
    && has "tool v0.4.9" && has "command eggembt campaign"
grep -q '^group,i,j,transitions,states,edges' "$TMP/ov.csv" || fail "csv lacks its header"
grep -q '^cross,0,0,' "$TMP/ov.csv" || fail "csv lacks cross rows"
grep -q '^within-a,0,1,' "$TMP/ov.csv" || fail "csv lacks within rows"
grep -q '"tool":"v0.4.9","command":"eggembt campaign' "$TMP/cmp.json" \
    || fail "compare json lacks the session metadata"
grep -q '"timing":{"upper":{"measured":[1-9]' "$TMP/cmp.json" \
    || fail "compare json lacks the timing split"
grep -q '"e2e":{"measured":[1-9]' "$TMP/cmp.json" \
    || fail "compare json lacks the end-to-end count"

begin require-complete
run 4 "$EGGEMBT" run "$ELEVATOR" --simulate --quiescence 40 --max-runs 1 --require-complete --sim-weight jam=0 --sim-weight obstruct=0 --sim-weight clear=0 && has "transitions not definitely covered\|Transitions not definitely covered"

begin deviation-is-a-failure
run 1 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 --sim-deviate-after 2 --max-runs 1 && has "deviation" && has "Findings"

begin snapshot-dump-of-a-jam
run 0 "$EGGEMBT" campaign "$ELEVATOR" --simulate --quiescence 40 --max-runs 2 --sim-weight obstruct=0 --sim-weight clear=0 --sim-weight closed_ev=0 && has "post-mortem" && has "Post-mortems" && has "dump-1.snapshot"
run 0 "$EGGEMBT" run "$ELEVATOR" --simulate --quiescence 40 --max-runs 1 --sim-weight obstruct=0 --sim-weight clear=0 --sim-weight closed_ev=0 --sim-no-snapshot && has "cannot snapshot"

begin run-log-continues-and-reports
rm -f "$TMP/runs.jsonl"
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 --log "$TMP/runs.jsonl" && has "coverage complete"
[ -s "$TMP/runs.jsonl" ] || fail "no run log was written"
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 --log "$TMP/runs.jsonl" && has "earlier run(s) restored" && has "coverage complete"
# GLM-5.3-Flash: the report also traces each covered transition back to its
# first definite visit (doku section 12, item 2 -- the GUI half of the item
# was closed as a textual report: coverage and backtraces, no GUI).
run 0 "$EGGEMBT" report "$DRINKS" --log "$TMP/runs.jsonl" \
    && has "2 of 2 runs replayed" && has "transitions  6 of 6" \
    && has "Backtraces" && has "start > coin.insert"
# DeepSeek V4.1 Flash: two sessions in one file are two attempts (v0.1.8
# item 1). The default replays both; --attempt selects one, and a number the
# log does not have is a usage error.
run 0 "$EGGEMBT" report "$DRINKS" --log "$TMP/runs.jsonl" --no-color \
    && has "Attempts  2 in the log" && has "attempt 1   1 run(s)" \
    && has "attempt 2   1 run(s)"
run 0 "$EGGEMBT" report "$DRINKS" --log "$TMP/runs.jsonl" --attempt 1 --no-color \
    && has "1 of 1 runs replayed  (attempt 1 of 2)"
run 0 "$EGGEMBT" report "$DRINKS" --log "$TMP/runs.jsonl" --attempt 2 \
    --json "$TMP/attempt.json" --no-color
grep -q '"attempt":2' "$TMP/attempt.json" || fail "the report JSON lacks the selected attempt"
grep -q '"attempts":\[' "$TMP/attempt.json" || fail "the report JSON lacks the attempt list"
run 2 "$EGGEMBT" report "$DRINKS" --log "$TMP/runs.jsonl" --attempt 9 --no-color \
    && has "no attempt 9"
# A concatenated log is supported: the second header starts a new attempt,
# so the copied runs of another file are not merged into the first.
rm -f "$TMP/other.jsonl" "$TMP/combined.jsonl"
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 --log "$TMP/other.jsonl" --quiet
cat "$TMP/runs.jsonl" "$TMP/other.jsonl" >"$TMP/combined.jsonl"
run 0 "$EGGEMBT" report "$DRINKS" --log "$TMP/combined.jsonl" --no-color \
    && has "Attempts  3 in the log" && has "3 of 3 runs replayed"
run 0 "$EGGEMBT" report "$DRINKS" --log "$TMP/combined.jsonl" --attempt 3 --no-color \
    && has "1 of 1 runs replayed  (attempt 3 of 3)"
run 2 "$EGGEMBT" run "$ELEVATOR" --simulate --log "$TMP/runs.jsonl" && has "different model"
run 2 "$EGGEMBT" report "$ELEVATOR" --log "$TMP/runs.jsonl" && has "different model"
run 2 "$EGGEMBT" report "$DRINKS" --log "$TMP/missing.jsonl" && has "cannot open"
# DeepSeek V4.1 Flash: the file log's own transition statistics, no database
# (v0.1.5 item 1). The simulated SUT gives both split intervals, and the JSON
# carries the same aggregates as the table.
run 0 "$EGGEMBT" report "$DRINKS" --log "$TMP/runs.jsonl" --transitions \
    --json "$TMP/runs-transitions.json" \
    && has "Transition statistics" && has "Timing split" && has "coin.insert"
grep -q '"in_out_measured":[1-9]' "$TMP/runs-transitions.json" \
    || fail "the file-log statistics lack the input-to-output count"
grep -q '"e2e_measured":[1-9]' "$TMP/runs-transitions.json" \
    || fail "the file-log statistics lack the end-to-end count"
# DeepSeek V4.1 Flash: the distribution beside the mean (v0.2.5). The JSON
# carries nearest-rank percentiles of the raw per-visit timings.
grep -q '"p50_ms":' "$TMP/runs-transitions.json" \
    && grep -q '"p90_ms":' "$TMP/runs-transitions.json" \
    && grep -q '"p99_ms":' "$TMP/runs-transitions.json" \
    || fail "the transition statistics lack the percentiles"
run 0 "$EGGEMBT" report "$DRINKS" --log "$TMP/runs.jsonl" --transitions --no-color \
    && has "Distribution" && has "p50" && has "p99"
# DeepSeek V4.1 Flash: the session line records the timer, and report warns
# when a measured interval exceeds it (v0.2.0). The rewritten log pretends
# that a 999 ms silence was accepted under a 1 ms timer.
rm -f "$TMP/quiet.jsonl"
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 --log "$TMP/quiet.jsonl" --quiet
grep -q '"quiescence_ms":40' "$TMP/quiet.jsonl" \
    || fail "the session line does not record the quiescence timer"
grep -q '"e2e_ms":' "$TMP/quiet.jsonl" || fail "the run log has no end-to-end interval"
sed -e 's/"quiescence_ms":40/"quiescence_ms":1/' \
    -e 's/"e2e_ms":[0-9][0-9]*/"e2e_ms":999/' \
    "$TMP/quiet.jsonl" >"$TMP/quiet-slow.jsonl"
run 0 "$EGGEMBT" report "$DRINKS" --log "$TMP/quiet-slow.jsonl" \
    --json "$TMP/quiet-slow.json" --no-color
has "exceeds the 1 ms quiescence" && has "can be a false quiescence"
grep -q '"quiescence_checks":\[' "$TMP/quiet-slow.json" \
    || fail "the report JSON lacks the quiescence checks"
grep -q '"exceeds":true' "$TMP/quiet-slow.json" \
    || fail "the report JSON does not mark the exceeded timer"

begin agent-as-child-process
run 0 "$EGGEMBT" run "$DRINKS" --agent "$EGGEMBT agent-sim $DRINKS" --quiescence 40 && has "eggembt-agent-sim" && has "coverage complete" && has "transitions  6 of 6"

# GLM-5.3-Flash: the reference agent shim (doku section 12, item 7): a
# hand-written C++ SUT wrapped in ISutPlugin + AgentServer, spawned by
# 'run --agent'. Skipped when the binary was not built (manual runs).
begin reference-agent
if [ -n "$REF_AGENT" ] && [ -x "$REF_AGENT" ]; then
    run 0 "$EGGEMBT" run "$AGENTMODEL" --agent "$REF_AGENT" --quiescence 40 \
        && has "eggembt-ref-agent" && has "coverage complete" && has "transitions  6 of 6"
else
    echo "skipped: REF_AGENT not set"
fi

begin file-server-locks
# DeepSeek V4.1 Flash: TODO.md item 3 -- the contributed lock-contention
# model and its C++ SUT agent are exercised by the standard test. The model
# has an intentional deadlock (fs-hung) and the agent's run must reach the
# good target 'all-done'. Skipped only when the agent was not built.
run 0 "$EGGEMBT" check "$FILE_SERVER" --no-color \
    && has "13 places" && has "12 transitions" && has "deadlocks: 1" \
    && has "target markings:  all-done" && has "error markings:   fs-hung"
if [ -n "$FILE_SERVER_AGENT" ] && [ -x "$FILE_SERVER_AGENT" ]; then
    run 0 "$EGGEMBT" campaign "$FILE_SERVER" --agent "$FILE_SERVER_AGENT" \
        --quiescence 40 --max-runs 20 --log-file "$TMP/file-server.jsonl" --no-color \
        && has "the good target marking 'all-done' was reached"
else
    echo "skipped: FILE_SERVER_AGENT not set"
fi

begin long-running-contribution
# DeepSeek V4.1 Flash: TODO.md item 6 -- the contributed long-running pipeline
# (13 stages plus two crash-gated sweeps, 32,252 states) and its SUT agent.
# The repaired model has every audit-trail place the arcs name.
run 0 "$EGGEMBT" check "$LONG_RUNNING" --no-color \
    && has "137 places, 138 transitions" \
    && has "32252 states, 43002 edges" \
    && has "deadlocks: 0" \
    && has "terminal cycles without a target marking (livelocks): 0"
run 0 "$EGGEMBT" explore "$LONG_RUNNING" --max-states 1 --net-dot "$TMP/long-running-net.dot" \
    && has "Petri net written to"
[ "$(grep -c 'shape=circle' "$TMP/long-running-net.dot")" -eq 137 ] \
    || fail "the long-running net drawing does not have 137 places"
[ "$(grep -c 'shape=box' "$TMP/long-running-net.dot")" -eq 138 ] \
    || fail "the long-running net drawing does not have 138 transitions"
if [ -n "$LONG_RUNNING_AGENT" ] && [ -x "$LONG_RUNNING_AGENT" ]; then
    run 0 "$EGGEMBT" run "$LONG_RUNNING" --agent "$LONG_RUNNING_AGENT both-fixed" \
        --quiescence 40 --max-runs 1 --log-file "$TMP/long-both-fixed.jsonl" --no-color \
        && has "run 1    completed" && hasnt "sut_crashed"
    run 0 "$EGGEMBT" run "$LONG_RUNNING" --agent "$LONG_RUNNING_AGENT both-crashes" \
        --quiescence 40 --max-runs 1 --log-file "$TMP/long-both-crashes.jsonl" --no-color \
        && has "run 1    sut_crashed" && has "the SUT died: v2 crash" \
        && has "attributed to t:enter_v2"
    run 0 "$EGGEMBT" run "$LONG_RUNNING" --agent "$LONG_RUNNING_AGENT v1-fixed" \
        --quiescence 40 --max-runs 1 --log-file "$TMP/long-v1-fixed.jsonl" --no-color \
        && has "run 1    completed" && hasnt "sut_crashed"
else
    echo "skipped: LONG_RUNNING_AGENT not set"
fi

begin t-suffix-fork
# DeepSeek V4.1 Flash: v0.1.7 item 5 -- the T-suffix attempt in contrib is now
# the fork benchmark of tests/tst_pheromone.cpp as a JSON model and a real
# agent.  Without the pair layer the campaign keeps its one long run and walks
# into the crashing shortcut in every following run; with --tsuffix 4 the
# catastrophe pair survives the sought crash's attract, and the region is
# covered completely.  The two campaigns are deterministic at these seeds.
run 0 "$EGGEMBT" check "$T_SUFFIX_FORK" --no-color \
    && has "208 places, 410 transitions" \
    && has "208 states, 410 edges" \
    && has "deadlocks: 0"
if [ -n "$T_SUFFIX_FORK_AGENT" ] && [ -x "$T_SUFFIX_FORK_AGENT" ]; then
    run 0 "$EGGEMBT" campaign "$T_SUFFIX_FORK" --agent "$T_SUFFIX_FORK_AGENT" \
        --quiescence 40 --poll 1 --max-runs 6 --max-events 200 \
        --goal-priority coverage --crash-attempts 2 --tsuffix 0 \
        --seed 1 --ant-seed 1 --quiet --no-color \
        && has "edges        201 of 410 known" && has "5 sut_crashed"
    run 0 "$EGGEMBT" campaign "$T_SUFFIX_FORK" --agent "$T_SUFFIX_FORK_AGENT" \
        --quiescence 40 --poll 1 --max-runs 6 --max-events 200 \
        --goal-priority coverage --crash-attempts 2 --tsuffix 4 \
        --seed 1 --ant-seed 1 --quiet --no-color \
        && has "coverage complete" && has "edges        410 of 410 known" \
        && has "3 sut_crashed"
else
    echo "skipped: T_SUFFIX_FORK_AGENT not set"
fi

begin readers-writers
# DeepSeek V4.1 Flash: v0.2.6 TODO.md item 11 -- a compact lock-contention
# model.  Its grant transition is allowed to overlap, and the reachable error
# marking declares the overlap.  The agent's buggy mode takes the overlap;
# the fixed mode checks readerActive_ == 0 and never reaches it.
# DeepSeek V4.1 Flash (T5, v0.3.1): the two active-state targets give the
# campaign legitimate safe destinations besides the all-idle marking.
run 0 "$EGGEMBT" check "$RW_READERS_WRITERS" --no-color \
    && has "8 places, 6 transitions" \
    && has "50 states, 148 edges" \
    && has "target markings:  critical-section-empty, writer-active, three-readers-active" \
    && has "writer-and-reader-overlap"
# DeepSeek V4.1 Flash (T2, v0.3.1): the watched edge channels and the
# attract/repel conflict on the grant transitions.
run 0 "$EGGEMBT" campaign "$RW_READERS_WRITERS" --simulate --max-runs 6 \
    --max-events 300 --seed 1 --ant-seed 1 --quiet --no-color \
    --edge-channel-saturation-detection writer_grant reader_grant \
    --json "$TMP/rw-saturation.json" \
    && has "Edge-channel saturation" && has "writer_grant" && has "reader_grant"
grep -q '"transition":"writer_grant"' "$TMP/rw-saturation.json" \
    || fail "the saturation JSON lacks the watched writer grant"
grep -q '"both_capped":' "$TMP/rw-saturation.json" \
    || fail "the saturation JSON lacks the both-channels count"
grep -q '"edge_channel_saturation":\[\]' "$TMP/rw-saturation.json" \
    && fail "an un-watched campaign still reports saturation rows"
run 2 "$EGGEMBT" campaign "$RW_READERS_WRITERS" --simulate --max-runs 1 \
    --edge-channel-saturation-detection no_such_transition \
    && has "the model has no transition"
if [ -n "$RW_READERS_WRITERS_AGENT" ] && [ -x "$RW_READERS_WRITERS_AGENT" ]; then
    run 0 "$EGGEMBT" campaign "$RW_READERS_WRITERS" \
        --agent "$RW_READERS_WRITERS_AGENT buggy" \
        --quiescence 20 --poll 1 --max-runs 12 --max-events 100 \
        --goal-priority coverage --seed 1 --ant-seed 1 --quiet --no-color \
        && has "First errors" && has "writer-and-reader-overlap  [1-9][0-9]* / 1"
    run 0 "$EGGEMBT" campaign "$RW_READERS_WRITERS" \
        --agent "$RW_READERS_WRITERS_AGENT fixed" \
        --quiescence 20 --poll 1 --max-runs 12 --max-events 100 \
        --goal-priority coverage --seed 1 --ant-seed 1 --quiet --no-color \
        && has "writer-and-reader-overlap  0 / 1" && has "12 stopped (usage cap)"
else
    echo "skipped: RW_READERS_WRITERS_AGENT not set"
fi

begin debugger-agent
# DeepSeek V4.1 Flash: v0.1.2 item 2 -- the gdb agent observes an optimised,
# uninstrumented SUT through breakpoints, detects SIGSEGV as a real death, and
# takes a crash post-mortem (backtrace plus a gcore file). The scenario needs
# gdb and the two built programs; a manual run without them skips it.
if [ -n "$GDB_AGENT" ] && [ -x "$GDB_AGENT" ] && [ -n "$GDB_DEMO_SUT" ] && [ -x "$GDB_DEMO_SUT" ]; then
    mkdir -p "$TMP/cores"
    GDB_AGENT_CMD="$GDB_AGENT --program $GDB_DEMO_SUT --dump-dir $TMP/cores --observe coffee.served=brew_coffee --input coin=coin --input brew=brew --input crash=crash"
    run 0 "$EGGEMBT" campaign "$GDB_MODEL" --agent "$GDB_AGENT_CMD" --quiescence 400 \
        --seed 3 --max-runs 2 --log "$TMP/gdb.jsonl" --json "$TMP/gdb.json" --no-color \
        && has "run 1    sut_crashed" && has "the SUT died: SIGSEGV" \
        && has "the crash was attributed to t:crash" \
        && has "1 post-mortem(s)" && has "Post-mortems" && has "dump-1.core" \
        && has "Crashes by kind" && has "segfault"
    grep -q '"crash_kinds":\[{"kind":"segfault","runs":[1-9]' "$TMP/gdb.json" \
        || fail "the campaign json does not group the SIGSEGV as segfault"
    # The run log carries the breakpoint observation, the death, the
    # attribution and the post-mortem stack.
    grep -q '"label":"coffee.served"' "$TMP/gdb.jsonl" \
        || fail "the run log has no breakpoint observation of coffee.served"
    # DeepSeek V4.1 Flash: the death names its signal and gdb's meaning, and
    # the note keeps the full stop record (v0.1.4 item 4).
    grep -q '"kind":"died","label":"SIGSEGV' "$TMP/gdb.jsonl" \
        || fail "the run log has no SIGSEGV death"
    grep -q 'Segmentation fault' "$TMP/gdb.jsonl" \
        || fail "the SIGSEGV death does not carry gdb's signal meaning"
    grep -q '"crash_attribution":"t:crash"' "$TMP/gdb.jsonl" \
        || fail "the crash was not attributed to t:crash in the run log"
    grep -q '"stack":"#0' "$TMP/gdb.jsonl" \
        || fail "the post-mortem has no stack text"
    CORE=$(sed -n 's/.*"files":\["\([^"]*\.core\)"\].*/\1/p' "$TMP/gdb.jsonl" | head -1)
    if [ -z "$CORE" ] || [ ! -s "$CORE" ]; then
        fail "the crash post-mortem wrote no core file"
    elif [ -n "$GDB_EXECUTABLE" ] && [ -x "$GDB_EXECUTABLE" ]; then
        "$GDB_EXECUTABLE" -batch -nx -ex bt "$GDB_DEMO_SUT" "$CORE" >"$TMP/core.out" 2>&1
        grep -q "Program terminated with signal SIGSEGV" "$TMP/core.out" \
            || fail "gdb cannot read the core file as a SIGSEGV"
        grep -q "coffee-machine.cpp" "$TMP/core.out" \
            || fail "the core backtrace does not name the SUT source"
    fi
else
    echo "skipped: GDB_AGENT or GDB_DEMO_SUT not set"
fi

begin debugger-agent-commands
# DeepSeek V4.1 Flash: v0.1.3 -- several --observe locations may name one
# label, a failed candidate is a warning when another one resolved, and a
# --command sequence runs at the breakpoint with its output recorded in the
# Observed event's note. The second print proves that set var changed the SUT.
if [ -n "$GDB_AGENT" ] && [ -x "$GDB_AGENT" ] && [ -n "$GDB_DEMO_SUT" ] && [ -x "$GDB_DEMO_SUT" ]; then
    mkdir -p "$TMP/cores-cmd"
    GDB_CMDS="$GDB_AGENT --program $GDB_DEMO_SUT --dump-dir $TMP/cores-cmd"
    GDB_CMDS="$GDB_CMDS --observe coffee.served=no_such_function"
    GDB_CMDS="$GDB_CMDS --observe coffee.served=brew_coffee"
    GDB_CMDS="$GDB_CMDS --command coffee.served=print\ credit"
    GDB_CMDS="$GDB_CMDS --command coffee.served=set\ var\ credit=42"
    GDB_CMDS="$GDB_CMDS --command coffee.served=print\ credit"
    GDB_CMDS="$GDB_CMDS --input coin=coin --input brew=brew --input crash=crash"
    run 0 "$EGGEMBT" run "$GDB_MODEL" --agent "$GDB_CMDS" --quiescence 400 \
        --seed 3 --max-runs 1 --log "$TMP/gdb-cmd.jsonl" --no-color \
        && has "gdb-agent: warning: breakpoint for \"coffee.served\" at no_such_function not set" \
        && has "run 1    sut_crashed"
    grep '"label":"coffee.served"' "$TMP/gdb-cmd.jsonl" | grep -qF '$1 = 1' \
        || fail "the breakpoint command output is not in the run log"
    grep '"label":"coffee.served"' "$TMP/gdb-cmd.jsonl" | grep -qF '$2 = 42' \
        || fail "the second breakpoint command did not see the modified value"
    # DeepSeek V4.1 Flash: v0.2.6 TODO.md item 2 -- the trace view now prints
    # the agent's recorded note beside the event that produced it, so the
    # breakpoint evidence is readable without opening the JSON.
    run 0 "$EGGEMBT" report "$GDB_MODEL" --log "$TMP/gdb-cmd.jsonl" --trace 1 \
        && has "note coffee.served:" && has "\$2 = 42" \
        && has "note SIGSEGV (Segmentation fault):"
    run 2 "$GDB_AGENT" --program "$GDB_DEMO_SUT" --command "coffee.served=print credit" \
        && has "no --observe names that label"
else
    echo "skipped: GDB_AGENT or GDB_DEMO_SUT not set"
fi

begin agent-that-cannot-be-started
run 3 "$EGGEMBT" run "$DRINKS" --agent "/no/such/agent" && has "cannot run"

begin agent-that-says-nothing
run 3 "$EGGEMBT" run "$DRINKS" --agent "sleep 30" --hello-timeout 300 && has "did not say hello"

begin agent-that-dies-mid-run
# says hello, accepts the start, then exits: the run must abort, not hang
cat >"$TMP/dying-agent.sh" <<'EOF'
#!/bin/sh
echo '{"type":"hello","protocol":1,"name":"dying","snapshot":false,"crash":false,"restart_ms":0}'
read line
echo '{"type":"run_started","ok":true}'
exit 0
EOF
run 3 "$EGGEMBT" campaign "$DRINKS" --agent "sh $TMP/dying-agent.sh" --max-runs 3 --poll 5 --idle-timeout 3000 && has "connection to the agent" && has "aborted"

begin tcp-tool-listens-agent-connects
"$EGGEMBT" run "$DRINKS" --listen 127.0.0.1:0 --quiescence 40 --accept-timeout 20 >"$TMP/listen.out" 2>&1 &
LISTEN_PID=$!
BG_PIDS="$BG_PIDS $LISTEN_PID"
PORT=""
i=0
while [ -z "$PORT" ] && [ $i -lt 100 ]; do
    PORT=$(sed -n 's/.*Waiting for an agent on 127.0.0.1:\([0-9][0-9]*\).*/\1/p' "$TMP/listen.out" | head -1)
    [ -z "$PORT" ] && sleep 0.1
    i=$((i + 1))
done
if [ -z "$PORT" ]; then fail "the tool never reported its port"; else
    "$EGGEMBT" agent-sim "$DRINKS" --connect "127.0.0.1:$PORT" 2>"$TMP/agent.err" &
    AGENT_PID=$!
    BG_PIDS="$BG_PIDS $AGENT_PID"
    wait "$LISTEN_PID"; code=$?
    [ "$code" -eq 0 ] || { fail "run --listen exited with $code"; sed 's/^/    | /' "$TMP/listen.out" | head; }
    grep -q "coverage complete" "$TMP/listen.out" || fail "run --listen did not complete"
    wait "$AGENT_PID" 2>/dev/null
fi

begin tcp-agent-listens-tool-connects
"$EGGEMBT" agent-sim "$DRINKS" --listen 127.0.0.1:0 --accept-timeout 20 2>"$TMP/agent2.err" &
AGENT_PID=$!
BG_PIDS="$BG_PIDS $AGENT_PID"
PORT=""
i=0
while [ -z "$PORT" ] && [ $i -lt 100 ]; do
    PORT=$(sed -n 's/.*listening on 127.0.0.1:\([0-9][0-9]*\).*/\1/p' "$TMP/agent2.err" | head -1)
    [ -z "$PORT" ] && sleep 0.1
    i=$((i + 1))
done
if [ -z "$PORT" ]; then fail "the agent never reported its port"; else
    run 0 "$EGGEMBT" run "$DRINKS" --connect "127.0.0.1:$PORT" --quiescence 40 && has "coverage complete"
    wait "$AGENT_PID" 2>/dev/null
fi
run 3 "$EGGEMBT" run "$DRINKS" --connect "127.0.0.1:1" && has "cannot connect"

begin stdio-protocol-over-named-pipes
mkfifo "$TMP/to-agent" "$TMP/from-agent" 2>/dev/null
if [ -p "$TMP/to-agent" ]; then
    # Opening a named pipe blocks until the other end is opened: the two sides must open them in opposite
    # orders (the agent its output first, the tool its input first), or both wait forever.
    "$EGGEMBT" agent-sim "$DRINKS" >"$TMP/from-agent" <"$TMP/to-agent" 2>/dev/null &
    BG_PIDS="$BG_PIDS $!"
    "$EGGEMBT" run "$DRINKS" --stdio --quiescence 40 --no-color <"$TMP/from-agent" >"$TMP/to-agent" 2>"$TMP/stdio.out"
    code=$?
    [ "$code" -eq 0 ] || { fail "run --stdio exited with $code"; sed 's/^/    | /' "$TMP/stdio.out" | head; }
    grep -q "coverage complete" "$TMP/stdio.out" || fail "run --stdio did not complete"
else
    echo "skipped: no named pipes"
fi

begin sync-events
# DeepSeek V4.1 Flash: synchronized events (doku section 19): the SUT is held at the
# model's "sync" event until the tracker acknowledged it. The simulated SUT
# can hold itself; without --sync-events the same model runs unheld.
cat >"$TMP/sync.json" <<'EOF'
{
  "places": [{"id":"idle","bound":1},{"id":"busy"},{"id":"done","bound":1}],
  "transitions": [
    {"id":"go","label":"go","kind":"controllable"},
    {"id":"out","label":"out","kind":"observable","sync":true}
  ],
  "arcs": [
    {"from":"idle","to":"go"},{"from":"go","to":"busy"},
    {"from":"busy","to":"out"},{"from":"out","to":"done"}
  ],
  "markings": {"initial":[{"name":"start","tokens":{"idle":1}}],
               "target":[{"name":"finished","tokens":{"done":1}}]}
}
EOF
run 0 "$EGGEMBT" run "$TMP/sync.json" --simulate --quiescence 40 --sync-events \
    && has "sync: 1 transition(s), held until acknowledged (--sync-events)" \
    && has "coverage complete"
run 0 "$EGGEMBT" run "$TMP/sync.json" --simulate --quiescence 40 \
    && has "sync: 1 transition(s), not held (no --sync-events)"
run 0 "$EGGEMBT" run "$TMP/sync.json" --agent "$EGGEMBT agent-sim $TMP/sync.json" --quiescence 40 --sync-events \
    && has "eggembt-agent-sim" && has "coverage complete"
run 0 "$EGGEMBT" run "$TMP/sync.json" --simulate --quiescence 40 --sync-events --json "$TMP/sync-report.json" \
    && has "coverage complete"
grep -q '"sync_events":true' "$TMP/sync-report.json" || fail "the --json report lacks sync_events"
grep -q '"sync_transitions":1' "$TMP/sync-report.json" || fail "the --json report lacks the sync transition count"

begin rare
# DeepSeek V4.1 Flash: rare transitions and the hunt (doku section 30). The
# marker is a model property; --hunt-rare makes the campaign dwell at the
# enabling state, spend its attempt and report both on the console and in JSON.
cat >"$TMP/rare.json" <<'EOF'
{"version":1,"name":"rare",
 "places":[{"id":"s0"},{"id":"s1"}],
 "transitions":[{"id":"go","kind":"controllable","label":"go"},
                {"id":"rare_go","kind":"controllable","label":"rare.go",
                 "rare":{"p":0.001,"attempts":2,"wait-for":30}},
                {"id":"back","kind":"controllable","label":"back"}],
 "arcs":[{"from":"s0","to":"go"},{"from":"go","to":"s1"},
         {"from":"s0","to":"rare_go"},{"from":"rare_go","to":"s1"},
         {"from":"s1","to":"back"},{"from":"back","to":"s0"}],
 "markings":{"initial":[{"name":"start","tokens":{"s0":1}}],
             "target":[{"name":"idle","tokens":{"s0":1}}]}}
EOF
run 0 "$EGGEMBT" help run && has "--hunt-rare"
run 0 "$EGGEMBT" check "$TMP/rare.json" --no-explore \
    && has "rare transitions: 1 (rare_go: p 0.001, 2 attempts, wait 30 ms)"
run 0 "$EGGEMBT" run "$TMP/rare.json" --simulate --quiescence 40 --hunt-rare --no-color \
    --json "$TMP/rare-report.json" \
    && has "rare: 1 transition(s), 1 seen, 1 attempt(s) used; hunting (--hunt-rare)" \
    && has "coverage complete"
grep -q '"hunt_rare":true' "$TMP/rare-report.json" || fail "the --json report lacks hunt_rare"
grep -q '"transition":"rare_go"' "$TMP/rare-report.json" || fail "the --json report lacks the rare transition"
grep -q '"attempts_used":1' "$TMP/rare-report.json" || fail "the --json report lacks the rare attempt"
grep -q '"seen":true' "$TMP/rare-report.json" || fail "the --json rare summary does not say seen"
# Without the switch the marker is inert: the input is still sent as ordinary
# coverage, but no dwell and no attempt.
run 0 "$EGGEMBT" run "$TMP/rare.json" --simulate --quiescence 40 --no-color \
    --json "$TMP/rare-off.json" \
    && has "rare: 1 transition(s), 1 seen, 0 attempt(s) used; not hunted (add --hunt-rare)" \
    && has "coverage complete"
grep -q '"hunt_rare":false' "$TMP/rare-off.json" || fail "the --json report does not say hunting is off"
grep -q '"attempts_used":0' "$TMP/rare-off.json" || fail "the inert marker still spent an attempt"

begin inspection
# DeepSeek V4.1 Flash: post-campaign inspection (doku section 21). The views read
# the recording -- the traces and the coverage from the log's own steps, the
# pheromone rebuilt from it -- so inspecting never changes the campaign.
run 0 "$EGGEMBT" campaign "$ATM" --simulate --max-runs 4 --tsuffix 4 --log "$TMP/inspect.log" \
    --json "$TMP/inspect.json" --coverage-elements --dump-pheromone "$TMP/inspect-pheromone.json" \
    && has "Pheromone written to"
grep -q '"states":\[' "$TMP/inspect.json" || fail "--coverage-elements lacks the states"
grep -q '"covered":true' "$TMP/inspect.json" || fail "--coverage-elements lacks the covered flag"
grep -q '"edges":\[' "$TMP/inspect.json" || fail "--coverage-elements lacks the edges"
grep -q '"transition":"' "$TMP/inspect.json" || fail "--coverage-elements lacks the transitions"
grep -q '"tsuffix":[1-9]' "$TMP/inspect-pheromone.json" || fail "the pheromone dump lacks the T-suffix length"
grep -q '"pairs":\[{' "$TMP/inspect-pheromone.json" || fail "the pheromone dump lacks the pair store"
grep -q '"attract":' "$TMP/inspect-pheromone.json" || fail "the pheromone dump lacks the channels"
grep -q 'GLM-5' "$TMP/inspect-pheromone.json" && fail "the pheromone dump leaks the signature"
# The traces come from the log, not from a re-simulation. The backtrace table
# widens its name column to the longest label, so a long one keeps a space
# before its chain (the ATM's bank.stolen_report is longer than the old 16).
run 0 "$EGGEMBT" report "$ATM" --log "$TMP/inspect.log" --runs \
    && has "the recorded steps of every run" && has "  run 1 " \
    && has "bank.stolen_report atm-drivein > card.insert"
run 0 "$EGGEMBT" report "$ATM" --log "$TMP/inspect.log" --trace 1 \
    && has "run 1, oldest first" && has "card.insert"
run 0 "$EGGEMBT" report "$ATM" --log "$TMP/inspect.log" --trace 99 && has "no run 99"
run 2 "$EGGEMBT" report "$ATM" --log "$TMP/inspect.log" --trace 0 && has "whole number"
run 2 "$EGGEMBT" report "$ATM" --log "$TMP/inspect.log" --trace banana && has "whole number"
# DeepSeek V4.1 Flash: v0.2.6 TODO.md item 2 -- the transition table can be
# cut to a start-time window, which is the weekly-report question. A run has
# no stamp of its own, so the window filters the session lines; an old log
# without one is counted as undated, never silently included.
run 0 "$EGGEMBT" report "$ATM" --log "$TMP/inspect.log" --transitions \
    --since 2020-01-01 --until 2099-12-31 --json "$TMP/inspect-window.json" \
    && has "Transition window" && has "4 of 4 runs"
grep -q '"transition_window":' "$TMP/inspect-window.json" \
    || fail "the transition JSON lacks its window"
grep -q '"since":"2020-01-01T00:00:00"' "$TMP/inspect-window.json" \
    || fail "the transition window lost its normalized since"
run 0 "$EGGEMBT" report "$ATM" --log "$TMP/inspect.log" --transitions \
    --until 2020-01-01 \
    && has "0 of 4 runs" && has "4 outside"
run 2 "$EGGEMBT" report "$ATM" --log "$TMP/inspect.log" --transitions \
    --since 2020-02-31 && has "invalid date"
run 2 "$EGGEMBT" report "$ATM" --log "$TMP/inspect.log" --transitions \
    --since 2020-01-02 --until 2020-01-01 && has "after"
run 2 "$EGGEMBT" report "$ATM" --log "$TMP/inspect.log" --since 2020-01-01 \
    && has "need --transitions"
# The same log drawn and dumped again: the graph coloured by the coverage and
# the pair store rebuilt at the campaign's --tsuffix.
run 0 "$EGGEMBT" report "$ATM" --log "$TMP/inspect.log" --dot "$TMP/inspect.dot" \
    --net-dot "$TMP/inspect-net.dot" --net-coverage "$TMP/inspect-net-coverage.json" \
    --coverage-elements --tsuffix 4 --ant-algorithm mmas --mmas-tau-min-ratio 0.1 \
    --dump-pheromone "$TMP/inspect-pheromone2.json" \
    --json "$TMP/inspect-report.json" \
    && has "Graph written" && has "Petri net written" && has "Net coverage written" \
    && has "Pheromone written"
grep -q '"algorithm":"mmas"' "$TMP/inspect-pheromone2.json" \
    || fail "the rebuilt pheromone dump does not name the MMAS colony"
grep -q '"tau_min":1' "$TMP/inspect-pheromone2.json" \
    || fail "the rebuilt pheromone dump does not report the MMAS floor"
run 2 "$EGGEMBT" report "$ATM" --log "$TMP/inspect.log" --ant-algorithm nonsense \
    && has "needs classic, mmas, pacs, gacs, scratch, persistent or tabu"
grep -q 'penwidth=3' "$TMP/inspect.dot" || fail "the coverage drawing has no threshold-reached element"
grep -q 'color="#2e7d32"' "$TMP/inspect.dot" || fail "the coverage drawing has no green element"
grep -q 'coverage: green = visited' "$TMP/inspect.dot" || fail "the coverage drawing lacks its legend"
# DeepSeek V4.1 Flash: the Petri net drawn with its places and transitions
# coloured by coverage (doku section 50): reached = green, never visited = grey.
grep -q 'model coverage: green = reached' "$TMP/inspect-net.dot" \
    || fail "the net coverage drawing lacks its legend"
grep -q 'fillcolor="#2e7d32"' "$TMP/inspect-net.dot" \
    || fail "the net coverage drawing has no reached element"
grep -q 'fillcolor="#9e9e9e"' "$TMP/inspect-net.dot" \
    || fail "the net coverage drawing has no never-visited element"
grep -q '"states":\[' "$TMP/inspect-report.json" || fail "report --coverage-elements lacks the states"
grep -q '"places":\[{"id":"idle","visits":' "$TMP/inspect-net-coverage.json" \
    || fail "the net-coverage JSON lacks the place visits"
grep -q '"transitions":\[{"id":"' "$TMP/inspect-net-coverage.json" \
    || fail "the net-coverage JSON lacks the transition hits"
grep -q '"hits":' "$TMP/inspect-net-coverage.json" \
    || fail "the net-coverage JSON lacks a hit count"
grep -q '"pairs":\[{' "$TMP/inspect-pheromone2.json" || fail "the rebuilt pair store is empty"

begin specification-metadata
# DeepSeek V4.1 Flash: the specification/SUT metadata (doku section 42). The
# check and run headings carry it, the JSON report repeats it, and the
# campaign log stores it on every entry.
mkdir -p "$TMP/specs"
cat >"$TMP/specs/meta.json" <<'EOF'
{"version":1,"name":"meta","spec_version":"2.0.0","sut_version":"sut-7",
 "places":[{"id":"s0"},{"id":"s1"}],
 "transitions":[{"id":"go","kind":"controllable","label":"go"}],
 "arcs":[{"from":"s0","to":"go"},{"from":"go","to":"s1"}],
 "markings":{"initial":[{"name":"start","tokens":{"s0":1}}],
             "target":[{"name":"done","tokens":{"s1":1},"intentional":true}]}}
EOF
run 0 "$EGGEMBT" check "$TMP/specs/meta.json" --no-explore \
    && has "Model  meta (specification 2.0.0, SUT sut-7)"
run 0 "$EGGEMBT" run "$TMP/specs/meta.json" --simulate --quiescence 40 --quiet \
    --json "$TMP/meta.json"
grep -qF '"spec_name":"meta"' "$TMP/meta.json" || fail "json lacks spec_name"
grep -qF '"spec_version":"2.0.0"' "$TMP/meta.json" || fail "json lacks spec_version"
grep -qF '"sut_version":"sut-7"' "$TMP/meta.json" || fail "json lacks sut_version"

begin campaign-log
# DeepSeek V4.1 Flash: the management-facing campaign log (doku section 42):
# a self-describing JSON-lines header, one line per run and one per campaign.
rm -f "$TMP/specs/campaign.jsonl"
run 0 "$EGGEMBT" run "$TMP/specs/meta.json" --simulate --quiescence 40 --no-color \
    --log-file "$TMP/specs/campaign.jsonl" --log-note "Test Manager: Phase 7 complete" \
    --json "$TMP/specs/campaign.json" \
    && has "Campaign log" && has "good target marking 'done'"
grep -qF '"notes":["Test Manager: Phase 7 complete"]' "$TMP/specs/campaign.json" \
    || fail "the campaign json lacks the --log-note text"
[ -s "$TMP/specs/campaign.jsonl" ] || fail "the campaign log was not written"
grep -q '"format":"eggembt-log"' "$TMP/specs/campaign.jsonl" || fail "the campaign log lacks its header"
grep -q '"type":"run"' "$TMP/specs/campaign.jsonl" || fail "the campaign log lacks a run entry"
grep -q '"verdict":"pass"' "$TMP/specs/campaign.jsonl" || fail "the campaign log lacks the pass verdict"
grep -q '"type":"campaign"' "$TMP/specs/campaign.jsonl" || fail "the campaign log lacks a campaign entry"
grep -q '"verdict":"complete"' "$TMP/specs/campaign.jsonl" || fail "the campaign log lacks the complete verdict"
grep -q '"spec_version":"2.0.0"' "$TMP/specs/campaign.jsonl" || fail "the campaign log lacks the spec version"
grep -q '"sut_version":"sut-7"' "$TMP/specs/campaign.jsonl" || fail "the campaign log lacks the SUT version"
# DeepSeek V4.1 Flash (T4/T5, v0.3.3): the campaign entry carries CPU time
# and the marking cap's count, even when the cap is off (max_markings 0).
grep -q '"cpu_ms":' "$TMP/specs/campaign.jsonl" || fail "the campaign log lacks the CPU time"
grep -q '"new_markings":' "$TMP/specs/campaign.jsonl" || fail "the campaign log lacks the marking count"
grep -q '"max_markings":' "$TMP/specs/campaign.jsonl" || fail "the campaign log lacks the marking cap"
grep -q 'Test Manager: Phase 7 complete' "$TMP/specs/campaign.jsonl" || fail "the campaign log lacks the note"
# Appending keeps one header.
run 0 "$EGGEMBT" run "$TMP/specs/meta.json" --simulate --quiescence 40 --quiet \
    --log-file "$TMP/specs/campaign.jsonl" --log-note "second round"
[ "$(grep -c '"type":"header"' "$TMP/specs/campaign.jsonl")" -eq 1 ] || fail "the campaign log gained a second header"
grep -q 'second round' "$TMP/specs/campaign.jsonl" || fail "the appended note is missing"

# The location may also come from the model's "log_file", relative to the
# model file.
cat >"$TMP/specs/logged.json" <<'EOF'
{"version":1,"name":"logged","spec_version":"1","sut_version":"sut-1",
 "log_file":"campaign.jsonl",
 "places":[{"id":"s0"},{"id":"s1"}],
 "transitions":[{"id":"go","kind":"controllable","label":"go"}],
 "arcs":[{"from":"s0","to":"go"},{"from":"go","to":"s1"}],
 "markings":{"initial":[{"name":"start","tokens":{"s0":1}}],
             "target":[{"name":"done","tokens":{"s1":1},"intentional":true}]}}
EOF
rm -f "$TMP/specs/campaign.jsonl"
run 0 "$EGGEMBT" run "$TMP/specs/logged.json" --simulate --quiescence 40 --quiet
[ -s "$TMP/specs/campaign.jsonl" ] || fail "the model's log_file did not create the campaign log"
grep -q '"spec":"logged"' "$TMP/specs/campaign.jsonl" || fail "the model-relative log names another specification"
printf 'hello\n' >"$TMP/specs/foreign.jsonl"
run 2 "$EGGEMBT" run "$TMP/specs/meta.json" --simulate --log-file "$TMP/specs/foreign.jsonl" --quiet \
    && has "not an eggembt campaign log"

begin campaign-log-reader
# DeepSeek V4.1 Flash: v0.1.7 item 3 -- the diary is now readable by the tool,
# not only by jq.  The default view is the header and the campaign; --runs
# adds the per-run entries, --json writes one object for scripts, and a
# truncated last line is a warning instead of an error.
run 0 "$EGGEMBT" campaign-log "$TMP/specs/campaign.jsonl" --no-color \
    && has "format eggembt-log" && has "spec logged specification 1, SUT sut-1" \
    && has "entries 1 campaign(s), 1 run(s)" && has "coverage  states 2/2" \
    && has "CPU" && hasnt "run 1   pass"
run 0 "$EGGEMBT" campaign-log "$TMP/specs/campaign.jsonl" --runs --no-color \
    && has "run 1   pass" && has "completed"
run 0 "$EGGEMBT" campaign-log "$TMP/specs/campaign.jsonl" \
    --json "$TMP/specs/campaign-read.json" --no-color
grep -q '"campaigns":\[' "$TMP/specs/campaign-read.json" \
    || fail "the campaign-log JSON lacks the campaigns"
grep -q '"type":"run"' "$TMP/specs/campaign-read.json" \
    || fail "the campaign-log JSON lacks the runs"
# DeepSeek V4.1 Flash: the campaign id marks the attempt (v0.1.8 item 2).
# A second open continues at 2, and --campaign / --last select one attempt.
grep -q '"campaign":1' "$TMP/specs/campaign.jsonl" \
    || fail "the campaign log lacks campaign id 1"
run 0 "$EGGEMBT" campaign-log "$TMP/specs/campaign.jsonl" --campaign 1 --runs --no-color \
    && has "entries 1 campaign(s), 1 run(s)  (campaign 1 of 1)" && has "c1 run 1"
run 2 "$EGGEMBT" campaign-log "$TMP/specs/campaign.jsonl" --campaign 2 --no-color \
    && has "no campaign 2"
run 0 "$EGGEMBT" run "$TMP/specs/logged.json" --simulate --quiescence 40 --quiet
grep -q '"campaign":2' "$TMP/specs/campaign.jsonl" \
    || fail "the second campaign did not get id 2"
run 0 "$EGGEMBT" campaign-log "$TMP/specs/campaign.jsonl" --campaign 2 --runs --no-color \
    && has "campaign 2 of 2" && has "c2 run 1"
run 0 "$EGGEMBT" campaign-log "$TMP/specs/campaign.jsonl" --last 1 --runs --no-color \
    && has "last 1 of 2" && has "campaign 2" && hasnt "campaign 1"
run 2 "$EGGEMBT" campaign-log "$TMP/specs/campaign.jsonl" \
    --campaign 1 --last 1 --no-color \
    && has "one or the other"
cp "$TMP/specs/campaign.jsonl" "$TMP/specs/truncated.jsonl"
printf '{"type":"run","run":' >>"$TMP/specs/truncated.jsonl"
run 0 "$EGGEMBT" campaign-log "$TMP/specs/truncated.jsonl" --runs --no-color \
    && has "ignored a truncated last line"
# The next writer drops the killed fragment before appending, so the file
# stays valid JSON Lines and the new attempt is still campaign 3.
cp "$TMP/specs/campaign.jsonl" "$TMP/specs/killed.jsonl"
printf '{"type":"run","run":' >>"$TMP/specs/killed.jsonl"
run 0 "$EGGEMBT" run "$TMP/specs/logged.json" --simulate --quiescence 40 --quiet \
    --log-file "$TMP/specs/killed.jsonl"
run 0 "$EGGEMBT" campaign-log "$TMP/specs/killed.jsonl" --last 1 --runs --no-color \
    && hasnt "truncated" && has "campaign 3" && has "c3 run 1"
run 2 "$EGGEMBT" campaign-log "$TMP/specs/foreign.jsonl" --no-color \
    && has "not an eggembt campaign log"

begin report-campaign-log-view
# DeepSeek V4.1 Flash: v0.2.7 (TODO.md item 6) -- report can show the
# management diary beside its replay, or alone, without replaying it.
rm -f "$TMP/specs/report-runs.jsonl" "$TMP/specs/report-campaign.jsonl"
run 0 "$EGGEMBT" run "$TMP/specs/meta.json" --simulate --quiescence 40 --quiet \
    --log "$TMP/specs/report-runs.jsonl" --log-file "$TMP/specs/report-campaign.jsonl"
run 0 "$EGGEMBT" report "$TMP/specs/meta.json" --log "$TMP/specs/report-runs.jsonl" \
    --campaign-log "$TMP/specs/report-campaign.jsonl" --json "$TMP/specs/report-both.json" \
    --no-color \
    && has "Run log" && has "Campaign log" && has "campaign 1" && has "c1 run 1"
grep -q '"campaign_log"' "$TMP/specs/report-both.json" \
    || fail "the report JSON lacks the campaign log"
grep -q '"header"' "$TMP/specs/report-both.json" \
    || fail "the report JSON lacks the campaign-log header"
run 0 "$EGGEMBT" report "$TMP/specs/meta.json" \
    --campaign-log "$TMP/specs/report-campaign.jsonl" --no-color \
    && has "Campaign log" && has "entries 1 campaign(s), 1 run(s)" \
    && has "c1 run 1" && hasnt "Run log"
run 2 "$EGGEMBT" report "$TMP/specs/meta.json" \
    --campaign-log "$TMP/specs/report-campaign.jsonl" --trace 1 --no-color \
    && has "needs --log"
run 2 "$EGGEMBT" report "$TMP/specs/meta.json" --no-color \
    && has "--log FILE or --campaign-log FILE"

begin diff-and-reuse
# DeepSeek V4.1 Flash: comparing specification versions and reusing the old
# pheromone where the runs still fit (doku section 43). A label-only change
# keeps the reachability graph; a structural change does not.
cat >"$TMP/specs/old.json" <<'EOF'
{"version":1,"name":"evolving","spec_version":"1.0","sut_version":"sut-1",
 "places":[{"id":"s0"},{"id":"s1"}],
 "transitions":[{"id":"go","kind":"controllable","label":"go"}],
 "arcs":[{"from":"s0","to":"go"},{"from":"go","to":"s1"}],
 "markings":{"initial":[{"name":"start","tokens":{"s0":1}}],
             "target":[{"name":"done","tokens":{"s1":1},"intentional":true}]}}
EOF
cat >"$TMP/specs/new.json" <<'EOF'
{"version":1,"name":"evolving","spec_version":"2.0","sut_version":"sut-2",
 "places":[{"id":"s0"},{"id":"s1"}],
 "transitions":[{"id":"go","kind":"controllable","label":"go-renamed"}],
 "arcs":[{"from":"s0","to":"go"},{"from":"go","to":"s1"}],
 "markings":{"initial":[{"name":"start","tokens":{"s0":1}}],
             "target":[{"name":"done","tokens":{"s1":1},"intentional":true}]}}
EOF
run 0 "$EGGEMBT" diff "$TMP/specs/old.json" "$TMP/specs/new.json" --no-color \
    && has "Specification comparison" && has "old: evolving (specification 1.0, SUT sut-1)" \
    && has "new: evolving (specification 2.0, SUT sut-2)" \
    && has "reachability graph: unchanged" && has "transition go: label" && has "go-renamed" \
    && has "semantic compatibility"
run 0 "$EGGEMBT" diff "$TMP/specs/old.json" "$TMP/specs/new.json" --json "$TMP/specs/diff.json" --quiet
# DeepSeek V4.1 Flash: a difference is a result, but a CI job can ask for a
# non-zero exit instead (v0.2.4). Identical files stay at 0; a load error is
# still 2, whichever switch is present.
run 0 "$EGGEMBT" diff "$TMP/specs/old.json" "$TMP/specs/old.json" \
    --require-identical --no-color && has "The specifications are identical."
run 1 "$EGGEMBT" diff "$TMP/specs/old.json" "$TMP/specs/new.json" \
    --require-identical --no-color && has "difference(s)"
run 0 "$EGGEMBT" diff "$TMP/specs/old.json" "$TMP/specs/new.json" --no-color \
    && has "difference(s)"
run 1 "$EGGEMBT" diff "$TMP/specs/old.json" "$TMP/specs/new.json" \
    --require-identical --json "$TMP/specs/diff-strict.json" --quiet
run 2 "$EGGEMBT" diff "$TMP/specs/old.json" "$TMP/specs/missing.json" \
    --require-identical --no-color
grep -qF '"graph_compatible":true' "$TMP/specs/diff.json" || fail "diff json does not say graph compatible"
grep -qF '"kind":"transition_changed"' "$TMP/specs/diff.json" || fail "diff json lacks the change"
grep -qF '"spec_version":"1.0"' "$TMP/specs/diff.json" || fail "diff json lacks the old spec version"
grep -qF '"semantic_review_required":true' "$TMP/specs/diff.json" \
    || fail "diff json does not ask for the semantic review"

rm -f "$TMP/specs/old-runs.jsonl"
run 0 "$EGGEMBT" run "$TMP/specs/old.json" --simulate --quiescence 40 --log "$TMP/specs/old-runs.jsonl" --quiet
run 0 "$EGGEMBT" run "$TMP/specs/new.json" --simulate --quiescence 40 \
    --previous "$TMP/specs/old.json" --reuse-log "$TMP/specs/old-runs.jsonl" --no-color \
    --json "$TMP/specs/reuse.json" \
    && has "reachability graph: unchanged" && has "Reusing pheromones" && has "replayed" \
    && has "good target marking 'done'"
# DeepSeek V4.1 Flash: the same counts are machine-readable (v0.2.3).
grep -q '"reuse":{"log":"[^"]*","replayed":1,"skipped":0,"total":1}' "$TMP/specs/reuse.json" \
    || fail "json does not report the reuse outcome"
# DeepSeek V4.1 Flash: the same declared version on both sides is a warning,
# not an error (v0.2.3; TODO-suggestions-by-AI item 7).
run 0 "$EGGEMBT" run "$TMP/specs/new.json" --simulate --quiescence 40 \
    --previous "$TMP/specs/new.json" --no-color \
    && has "warning" && has "the specification version did not change" \
    && has "both say \"2.0\""
# A structural change still runs; the old run is skipped, not trusted.
cat >"$TMP/specs/structural.json" <<'EOF'
{"version":1,"name":"evolving","spec_version":"3.0","sut_version":"sut-3",
 "places":[{"id":"s0"},{"id":"s1"},{"id":"s2"}],
 "transitions":[{"id":"go","kind":"controllable","label":"go"},
                {"id":"more","kind":"controllable","label":"more"}],
 "arcs":[{"from":"s0","to":"go"},{"from":"go","to":"s1"},
         {"from":"s1","to":"more"},{"from":"more","to":"s2"}],
 "markings":{"initial":[{"name":"start","tokens":{"s0":1}}],
             "target":[{"name":"done","tokens":{"s2":1},"intentional":true}]}}
EOF
run 0 "$EGGEMBT" diff "$TMP/specs/old.json" "$TMP/specs/structural.json" --no-color \
    && has "reachability graph: changed" && has "+ place s2" && has "+ transition more"
run 2 "$EGGEMBT" run "$TMP/specs/new.json" --simulate --reuse-log "$TMP/specs/old-runs.jsonl" \
    && has "--reuse-log needs --previous"

begin change-annotations
# DeepSeek V4.1 Flash: TODO.md items 1 and 2 (doku section 49). The
# "added"/"modified" declarations are metadata for the specification versions,
# and "match": "incomplete" fixes only the named places.
cat >"$TMP/specs/marks-old.json" <<'EOF'
{"version":1,"name":"marks","places":[{"id":"s0"},{"id":"s1"}],
 "transitions":[{"id":"go","kind":"controllable","label":"go"}],
 "arcs":[{"from":"s0","to":"go"},{"from":"go","to":"s1"}],
 "markings":{"initial":[{"name":"start","tokens":{"s0":1}}],
             "target":[{"name":"done","tokens":{"s1":1}}]}}
EOF
cat >"$TMP/specs/marks-new.json" <<'EOF'
{"version":1,"name":"marks","places":[{"id":"s0","modified":true},{"id":"s1","added":true},{"id":"s2"}],
 "transitions":[{"id":"go","kind":"controllable","label":"go","modified":true},
                {"id":"halt","kind":"controllable","label":"halt","added":true}],
 "arcs":[{"from":"s0","to":"go"},{"from":"go","to":"s1"},
         {"from":"s1","to":"halt"},{"from":"halt","to":"s2"}],
 "markings":{"initial":[{"name":"start","tokens":{"s0":1},"modified":true}],
             "target":[{"name":"done","tokens":{"s1":1},"match":"incomplete"}]}}
EOF
run 0 "$EGGEMBT" diff "$TMP/specs/marks-old.json" "$TMP/specs/marks-new.json" --no-color \
    && has "~ place s0: annotation none -> modified" \
    && has "~ place s1: annotation none -> added" \
    && has "~ transition go: annotation none -> modified" \
    && has "declared added" \
    && has "~ marking start: initial; annotation none -> modified" \
    && has "~ marking done: target; match exact -> incomplete"
# DeepSeek V4.1 Flash: the same differences as structured JSON fields, so a
# review tool does not parse the prose (v0.2.8, TODO.md item 12).
run 0 "$EGGEMBT" diff "$TMP/specs/marks-old.json" "$TMP/specs/marks-new.json" \
    --json "$TMP/specs/marks-diff.json" --quiet
grep -qF '"from_annotation":"none"' "$TMP/specs/marks-diff.json" \
    || fail "the diff JSON lacks the structured annotation side"
grep -qF '"to_annotation":"modified"' "$TMP/specs/marks-diff.json" \
    || fail "the diff JSON lacks the changed annotation"
grep -qF '"from_match":"exact","to_match":"incomplete"' "$TMP/specs/marks-diff.json" \
    || fail "the diff JSON lacks the structured match mode"
# An incomplete target matches although the spare place still holds a token.
cat >"$TMP/specs/incomplete.json" <<'EOF'
{"version":1,"name":"incomplete","places":[{"id":"s0"},{"id":"s1"},{"id":"spare"}],
 "transitions":[{"id":"move","kind":"controllable","label":"move"}],
 "arcs":[{"from":"s0","to":"move"},{"from":"move","to":"s1"}],
 "markings":{"initial":[{"name":"start","tokens":{"s0":1,"spare":1}}],
             "target":[{"name":"done","tokens":{"s1":1},"match":"incomplete"}]}}
EOF
run 0 "$EGGEMBT" explore "$TMP/specs/incomplete.json" --no-color \
    && has "1 target, 0 error states" && has "target markings: done (incomplete)"
run 0 "$EGGEMBT" check "$TMP/specs/incomplete.json" --no-explore --no-color \
    && has "target markings:  done (incomplete)"
# The two declarations contradict each other on one element.
cat >"$TMP/specs/marks-both.json" <<'EOF'
{"version":1,"name":"both","places":[{"id":"s0","added":true,"modified":true}],
 "transitions":[],"arcs":[],
 "markings":{"initial":[{"name":"start","tokens":{"s0":1}}]}}
EOF
run 2 "$EGGEMBT" check "$TMP/specs/marks-both.json" --no-color && has "mutually exclusive"

begin crash-fixed-swap
# DeepSeek V4.1 Flash: TODO.md item 1 -- the normal case is a bug that was
# predicted to crash in the previous specification and is claimed fixed in the
# new one. The two labels say opposite things, so the comparison reports the
# swap prominently and refuses to merge the older pheromone.
cat >"$TMP/specs/swap-old.json" <<'EOF'
{"version":1,"name":"swap","spec_version":"1.0","sut_version":"sut-1",
 "places":[{"id":"ready"},{"id":"over"}],
 "transitions":[{"id":"go","label":"go","kind":"controllable",
                 "crash":{"class":"always","crash_dump":"snapshot","max_dumps":1}},
                {"id":"finish","label":"finish","kind":"controllable"}],
 "arcs":[{"from":"ready","to":"go"},{"from":"go","to":"ready"},
         {"from":"ready","to":"finish"},{"from":"finish","to":"over"}],
 "markings":{"initial":[{"name":"start","tokens":{"ready":1}}],
             "target":[{"name":"done","tokens":{"over":1}}]}}
EOF
cat >"$TMP/specs/swap-new.json" <<'EOF'
{"version":1,"name":"swap","spec_version":"2.0","sut_version":"sut-2",
 "places":[{"id":"ready"},{"id":"over"}],
 "transitions":[{"id":"go","label":"go","kind":"controllable","fixed":"#swap-1"},
                {"id":"finish","label":"finish","kind":"controllable"}],
 "arcs":[{"from":"ready","to":"go"},{"from":"go","to":"ready"},
         {"from":"ready","to":"finish"},{"from":"finish","to":"over"}],
 "markings":{"initial":[{"name":"start","tokens":{"ready":1}}],
             "target":[{"name":"done","tokens":{"over":1}}]}}
EOF
run 0 "$EGGEMBT" diff "$TMP/specs/swap-old.json" "$TMP/specs/swap-new.json" --no-color \
    && has "Crash/fixed swap" && has "--reuse-log refuses" \
    && has 'crash/fixed swap go: crash "class always, dump snapshot, max dumps 1" -> fixed "#swap-1"'
run 0 "$EGGEMBT" diff "$TMP/specs/swap-old.json" "$TMP/specs/swap-new.json" \
    --json "$TMP/specs/swap.json" --quiet
grep -qF '"crash_fixed_swap":true' "$TMP/specs/swap.json" \
    || fail "diff json lacks the crash/fixed swap flag"
rm -f "$TMP/specs/swap-runs.jsonl"
run 0 "$EGGEMBT" campaign "$TMP/specs/swap-old.json" --simulate --seed 7 --sim-seed 3 \
    --max-runs 2 --quiescence 40 --log "$TMP/specs/swap-runs.jsonl" --quiet
run 2 "$EGGEMBT" run "$TMP/specs/swap-new.json" --simulate \
    --previous "$TMP/specs/swap-old.json" --reuse-log "$TMP/specs/swap-runs.jsonl" \
    --no-color && has "--reuse-log refused" && has "must not be merged"

begin merge-channels
# DeepSeek V4.1 Flash: merge only the good or only the bad pheromone channel
# (doku section 44). The flags are exclusive, the console names the choice and
# the JSON records it.
run 0 "$EGGEMBT" help run && has "--merge-good-only" && has "--merge-bad-only"
run 2 "$EGGEMBT" run "$TMP/specs/new.json" --simulate \
    --merge-good-only --merge-bad-only && has "mutually exclusive"
rm -f "$TMP/specs/merge-runs.jsonl"
run 0 "$EGGEMBT" run "$TMP/specs/new.json" --simulate --quiescence 40 \
    --log "$TMP/specs/merge-runs.jsonl" --quiet
run 0 "$EGGEMBT" run "$TMP/specs/new.json" --simulate --quiescence 40 \
    --log "$TMP/specs/merge-runs.jsonl" --merge-good-only --no-color \
    && has "channels: good only (--merge-good-only)" && has "coverage complete"
run 0 "$EGGEMBT" run "$TMP/specs/new.json" --simulate --quiescence 40 \
    --log "$TMP/specs/merge-runs.jsonl" --merge-bad-only --quiet \
    --json "$TMP/specs/merge.json"
grep -qF '"merge_channels":"bad-only"' "$TMP/specs/merge.json" || fail "json lacks the merge channel"
run 0 "$EGGEMBT" run "$TMP/specs/new.json" --simulate --quiescence 40 \
    --previous "$TMP/specs/old.json" --reuse-log "$TMP/specs/old-runs.jsonl" \
    --merge-good-only --no-color && has "channels: good only" && has "Reusing pheromones"

begin prelude-and-interlude
# DeepSeek V4.1 Flash: the prelude/interlude marker (doku section 45). A
# marked step is still covered and a milestone is still reported, but it
# teaches no pheromone; the keys are exclusive.
cat >"$TMP/specs/prelude.json" <<'EOF'
{"version":1,"name":"prelude","spec_version":"1","sut_version":"sut-1",
 "places":[{"id":"s0"},{"id":"s1"}],
 "transitions":[{"id":"go","kind":"controllable","label":"go","milestone":1,"prelude":true}],
 "arcs":[{"from":"s0","to":"go"},{"from":"go","to":"s1"}],
 "markings":{"initial":[{"name":"start","tokens":{"s0":1}}],
             "target":[{"name":"done","tokens":{"s1":1},"intentional":true}]}}
EOF
run 0 "$EGGEMBT" run "$TMP/specs/prelude.json" --simulate --quiescence 40 --no-color \
    --json "$TMP/specs/prelude.json.out" && has "milestones: deposit" \
    && has "good target marking 'done'"
grep -qF '"milestones_reached":["go"]' "$TMP/specs/prelude.json.out" \
    || fail "a prelude milestone is no longer reported"
cat >"$TMP/specs/interlude.json" <<'EOF'
{"version":1,"name":"interlude","spec_version":"1","sut_version":"sut-1",
 "places":[{"id":"s0"},{"id":"s1"}],
 "transitions":[{"id":"go","kind":"controllable","label":"go","interlude":true}],
 "arcs":[{"from":"s0","to":"go"},{"from":"go","to":"s1"}],
 "markings":{"initial":[{"name":"start","tokens":{"s0":1}}],
             "target":[{"name":"done","tokens":{"s1":1},"intentional":true}]}}
EOF
run 0 "$EGGEMBT" check "$TMP/specs/interlude.json" --no-explore && has "1 transitions"
cat >"$TMP/specs/both-roles.json" <<'EOF'
{"version":1,"name":"both-roles",
 "places":[{"id":"s0"},{"id":"s1"}],
 "transitions":[{"id":"go","kind":"controllable","label":"go","prelude":true,"interlude":true}],
 "arcs":[{"from":"s0","to":"go"},{"from":"go","to":"s1"}],
 "markings":{"initial":[{"name":"start","tokens":{"s0":1}}]}}
EOF
run 2 "$EGGEMBT" check "$TMP/specs/both-roles.json" && has "mutually exclusive"
run 0 "$EGGEMBT" diff "$TMP/specs/interlude.json" "$TMP/specs/prelude.json" --no-color \
    && has "reachability graph: unchanged" && has "pheromone role"

begin erroneous-edit
# DeepSeek V4.1 Flash: TODO.md item 8 -- an erroneous edit whose reachability
# graph is unchanged. The comparison judges structure; what a label means is
# the specification writer's responsibility. Two swaps show both sides.
cp "$ATM" "$TMP/specs/atm-original.json"
sed -e 's/"label": "card.read"/"label": "__SWAP__"/' \
    -e 's/"label": "pin.accepted"/"label": "card.read"/' \
    -e 's/"label": "__SWAP__"/"label": "pin.accepted"/' \
    "$TMP/specs/atm-original.json" >"$TMP/specs/atm-seq-swap.json"
run 0 "$EGGEMBT" diff "$TMP/specs/atm-original.json" "$TMP/specs/atm-seq-swap.json" --no-color \
    && has "reachability graph: unchanged" \
    && has 'transition card_read: label "card.read" -> "pin.accepted"' \
    && has 'transition pin_ok: label "pin.accepted" -> "card.read"'
rm -f "$TMP/specs/atm-old.jsonl"
run 0 "$EGGEMBT" campaign "$TMP/specs/atm-original.json" --simulate --sim-seed 5 --max-runs 4 \
    --quiescence 40 --log "$TMP/specs/atm-old.jsonl" --quiet
# Swapping sequential labels: the old runs that observed a moved label no
# longer replay, so the event record still guards part of the semantics.
run 0 "$EGGEMBT" run "$TMP/specs/atm-seq-swap.json" --simulate --sim-seed 5 --max-runs 1 \
    --quiescence 40 --previous "$TMP/specs/atm-original.json" \
    --reuse-log "$TMP/specs/atm-old.jsonl" --no-color \
    && has "reachability graph: unchanged" && has "Reusing pheromones" \
    && has "2 of 4 run(s) replayed" && has "no longer fits"
# Swapping two labels that are possible in the same marking is invisible to
# the replay: every old run fits and the whole pheromone is reused, although
# the new specification maps the two actions to the wrong labels.
sed -e 's/"label": "withdraw.request"/"label": "__SWAP__"/' \
    -e 's/"label": "card.return"/"label": "withdraw.request"/' \
    -e 's/"label": "__SWAP__"/"label": "card.return"/' \
    "$TMP/specs/atm-original.json" >"$TMP/specs/atm-concurrent-swap.json"
run 0 "$EGGEMBT" diff "$TMP/specs/atm-original.json" "$TMP/specs/atm-concurrent-swap.json" --no-color \
    && has "reachability graph: unchanged" \
    && has 'transition request_withdrawal: label "withdraw.request" -> "card.return"' \
    && has 'transition return_card: label "card.return" -> "withdraw.request"'
run 0 "$EGGEMBT" run "$TMP/specs/atm-concurrent-swap.json" --simulate --sim-seed 5 --max-runs 1 \
    --quiescence 40 --previous "$TMP/specs/atm-original.json" \
    --reuse-log "$TMP/specs/atm-old.jsonl" --no-color \
    && has "Reusing pheromones" && has "4 of 4 run(s) replayed" && hasnt "no longer fits"

begin first-error-trace
# DeepSeek V4.1 Flash: TODO.md item 7 (doku section 6.2). A run may pass
# through an error and continue; the first site is recorded and the trace can
# be cut there afterwards. The run log and both JSON reports keep the site.
mkdir -p "$TMP/specs"
cat >"$TMP/specs/first-error.json" <<'EOF'
{"version":1,"name":"first-error",
 "places":[{"id":"s0"},{"id":"e"},{"id":"s1"}],
 "transitions":[{"id":"a","kind":"controllable","label":"a"},
                {"id":"b","kind":"controllable","label":"b"}],
 "arcs":[{"from":"s0","to":"a"},{"from":"a","to":"e"},
         {"from":"e","to":"b"},{"from":"b","to":"s1"}],
 "markings":{"initial":[{"name":"start","tokens":{"s0":1}}],
             "target":[{"name":"done","tokens":{"s1":1}}],
             "error":[{"name":"bad","tokens":{"e":1},"crash_dump":"none",
                       "policy":"once"}]}}
EOF
rm -f "$TMP/specs/first-error.log"
run 0 "$EGGEMBT" run "$TMP/specs/first-error.json" --simulate --quiescence 40 \
    --log "$TMP/specs/first-error.log" --json "$TMP/specs/first-error.json.out" --no-color \
    && has "First errors  the run may have continued afterwards" \
    && has "run 1   marking 'bad' at step 1" \
    && has "graph        complete: the percentages describe the full reachability graph"
grep -qF '"first_error":{"kind":"marking","name":"bad","step":1}' "$TMP/specs/first-error.log" \
    || fail "the run log lacks the first-error site"
grep -qF '"first_error":{"kind":"marking","name":"bad","step":1}' "$TMP/specs/first-error.json.out" \
    || fail "the run JSON lacks the first-error site"
# The full trace marks the moment between the steps; the trace-to-error view
# cuts the chain there. The chain still ends with a in both forms.
run 0 "$EGGEMBT" report "$TMP/specs/first-error.json" --log "$TMP/specs/first-error.log" \
    --trace 1 --no-color && has "start > a > \[error: marking 'bad'\] > b"
run 0 "$EGGEMBT" report "$TMP/specs/first-error.json" --log "$TMP/specs/first-error.log" \
    --trace-to-error --no-color \
    && has "Traces to first error" \
    && has "start > a > \[error: marking 'bad'\]  (coverage complete"
run 0 "$EGGEMBT" report "$TMP/specs/first-error.json" --log "$TMP/specs/first-error.log" \
    --json "$TMP/specs/first-report.json" --quiet
grep -qF '"first_errors":[{"run":1,"kind":"marking","name":"bad","step":1}]' "$TMP/specs/first-report.json" \
    || fail "the report JSON lacks the first-error list"

begin coverage-graph-shape
# DeepSeek V4.1 Flash: TODO.md item 8 (doku section 3.3). The coverage block
# says whether its percentages describe a complete graph or only its known
# part, and how many states are open or cut by the limits.
run 0 "$EGGEMBT" run "$DRINKS" --simulate --quiescence 40 --no-color \
    --json "$TMP/specs/graph-complete.json" \
    && has "graph        complete: the percentages describe the full reachability graph" \
    && hasnt "graph        partial:"
grep -qF '"graph":{"complete":true,"states_open":0,"states_incomplete":0,"bound_violations":0}' \
    "$TMP/specs/graph-complete.json" || fail "the JSON graph summary is not complete"
cat >"$TMP/specs/graph-counter.json" <<'EOF'
{"version":1,"name":"graph-counter",
 "places":[{"id":"tokens","bound":20}],
 "transitions":[{"id":"add","kind":"controllable","label":"add"}],
 "arcs":[{"from":"tokens","to":"add"},{"from":"add","to":"tokens","weight":2}],
 "markings":{"initial":[{"name":"start","tokens":{"tokens":1}}]}}
EOF
run 0 "$EGGEMBT" run "$TMP/specs/graph-counter.json" --simulate --quiescence 40 \
    --max-states 4 --no-color --json "$TMP/specs/graph-partial.json" \
    && has "graph        partial: the percentages describe the known part only" \
    && has "0 of 4 known state(s) open (not expanded)" \
    && has "1 incomplete, 0 bound violation(s)"
grep -qF '"graph":{"complete":false,"states_open":0,"states_incomplete":1,"bound_violations":0}' \
    "$TMP/specs/graph-partial.json" || fail "the JSON graph summary is not partial"

begin specification-findings
# DeepSeek V4.1 Flash: TODO.md item 9 (doku section 6.1). A deadlock that the
# SUT never reached is still a specification finding, and its board status
# says so: 0 hits, still seeking. A certain terminal cycle is reported the
# same way, here after the heartbeat campaign ran through it.
cat >"$TMP/specs/deadlock-other.json" <<'EOF'
{"version":1,"name":"deadlock-other",
 "places":[{"id":"s0"},{"id":"s1"},{"id":"d"}],
 "transitions":[{"id":"go","kind":"controllable","label":"go"}],
 "arcs":[{"from":"s0","to":"go"},{"from":"go","to":"s1"}],
 "markings":{"initial":[{"name":"start","tokens":{"s0":1}},
                         {"name":"other","tokens":{"d":1}}],
             "target":[{"name":"done","tokens":{"s1":1},"intentional":true}]}}
EOF
run 0 "$EGGEMBT" run "$TMP/specs/deadlock-other.json" --simulate --quiescence 40 \
    --initial start --json "$TMP/specs/deadlock-other.json.out" --no-color \
    && has "Specification findings  deadlocks and certain terminal cycles" \
    && has "deadlocks      1 state(s), SUT reached 0 time(s); seeking (target 1)" \
    && has "livelocks      no certain terminal cycle in the specification"
grep -qF '"deadlocks":{"states":1,"hits":0,"target":1,"phase":"seeking"}' \
    "$TMP/specs/deadlock-other.json.out" || fail "the JSON deadlock finding is wrong"
rm -f "$TMP/specs/heartbeat.log"
run 0 "$EGGEMBT" run "$HEARTBEAT" --simulate --max-events 20 --quiescence 40 \
    --log "$TMP/specs/heartbeat.log" --json "$TMP/specs/heartbeat.json" --no-color \
    && has "livelock 1     2 state(s), SUT reached " && has "satisfied (target 1)"
grep -qF '"phase":"satisfied"' "$TMP/specs/heartbeat.json" \
    || fail "the JSON livelock finding is not satisfied"
run 0 "$EGGEMBT" report "$HEARTBEAT" --log "$TMP/specs/heartbeat.log" --no-color \
    && has "Specification findings" && has "livelock 1"
run 0 "$EGGEMBT" report "$HEARTBEAT" --log "$TMP/specs/heartbeat.log" \
    --json "$TMP/specs/heartbeat-report.json" --quiet
grep -qF '"specification_findings":{"analyzed":true,"graph_complete":true' \
    "$TMP/specs/heartbeat-report.json" || fail "the report JSON lacks the findings"

begin annotation-check
# DeepSeek V4.1 Flash: v0.2.9, TODO.md item 11 -- arcs accept the same review
# declarations as the other elements, and diff checks every declaration
# against the structural comparison. --strict-annotations makes a
# contradiction a CI failure; the comparison itself still exits 0.
cat >"$TMP/specs/arc-old.json" <<'EOF'
{"version":1,"name":"arcs","places":[{"id":"s0"},{"id":"s1"}],
 "transitions":[{"id":"go","kind":"controllable","label":"go"}],
 "arcs":[{"from":"s0","to":"go"},{"from":"go","to":"s1"}],
 "markings":{"initial":[{"name":"start","tokens":{"s0":1}}],
             "target":[{"name":"done","tokens":{"s1":1}}]}}
EOF
cat >"$TMP/specs/arc-ok.json" <<'EOF'
{"version":1,"name":"arcs","places":[{"id":"s0"},{"id":"s1"}],
 "transitions":[{"id":"go","kind":"controllable","label":"go","modified":true}],
 "arcs":[{"from":"s0","to":"go"},{"from":"go","to":"s1"},
         {"from":"s1","to":"go","added":true}],
 "markings":{"initial":[{"name":"start","tokens":{"s0":1}}],
             "target":[{"name":"done","tokens":{"s1":1}}]}}
EOF
run 0 "$EGGEMBT" diff "$TMP/specs/arc-old.json" "$TMP/specs/arc-ok.json" \
    --strict-annotations --no-color && hasnt "Annotation check"
cat >"$TMP/specs/arc-bad.json" <<'EOF'
{"version":1,"name":"arcs","places":[{"id":"s0"},{"id":"s1"}],
 "transitions":[{"id":"go","kind":"controllable","label":"go","modified":true}],
 "arcs":[{"from":"s0","to":"go"},{"from":"go","to":"s1","modified":true},
         {"from":"s1","to":"go","added":true}],
 "markings":{"initial":[{"name":"start","tokens":{"s0":1}}],
             "target":[{"name":"done","tokens":{"s1":1}}]}}
EOF
run 0 "$EGGEMBT" diff "$TMP/specs/arc-old.json" "$TMP/specs/arc-bad.json" --no-color \
    && has "Annotation check" \
    && has "arc go -> s1 (post): declared modified but no change"
run 1 "$EGGEMBT" diff "$TMP/specs/arc-old.json" "$TMP/specs/arc-bad.json" \
    --strict-annotations --no-color && has "arc go -> s1 (post)"
run 0 "$EGGEMBT" diff "$TMP/specs/arc-old.json" "$TMP/specs/arc-bad.json" \
    --json "$TMP/specs/arc-bad.json.out" --quiet
grep -qF '"annotations_consistent":false' "$TMP/specs/arc-bad.json.out" \
    || fail "the diff JSON says the declarations are consistent"
grep -qF '"element":"arc go -> s1 (post)"' "$TMP/specs/arc-bad.json.out" \
    || fail "the diff JSON lacks the arc issue"

begin temporal-properties
# DeepSeek V4.1 Flash: TODO.md item T17 -- temporal properties in a model are
# checked over each finite run trace. A satisfied equation is a bonus, a
# violated one fails the run as property_violated, an undecided seek is
# reported as unfinished. The verdicts reach the JSON report, the campaign
# log and a report rebuilt from the run log.
cat >"$TMP/specs/temporal-ok.json" <<'EOF'
{"version":1,"name":"temporal-ok","spec_version":"1.0","sut_version":"sut-t",
 "places":[{"id":"s0"},{"id":"s1"},{"id":"q"}],
 "transitions":[{"id":"go","kind":"controllable","label":"go"}],
 "arcs":[{"from":"s0","to":"go"},{"from":"go","to":"s1"}],
 "markings":{"initial":[{"name":"start","tokens":{"s0":1}}],
             "target":[{"name":"done","tokens":{"s1":1},"intentional":true}]},
 "properties":[{"name":"safe","kind":"require","formula":"G NOT q"},
               {"name":"goal","kind":"seek","formula":"F s1"},
               {"name":"unfinished-idle","kind":"seek","formula":"F q"}]}
EOF
cat >"$TMP/specs/temporal-bad.json" <<'EOF'
{"version":1,"name":"temporal-bad","spec_version":"1.0","sut_version":"sut-t",
 "places":[{"id":"s0"},{"id":"s1"},{"id":"q"}],
 "transitions":[{"id":"go","kind":"controllable","label":"go"}],
 "arcs":[{"from":"s0","to":"go"},{"from":"go","to":"s1"}],
 "markings":{"initial":[{"name":"start","tokens":{"s0":1}}],
             "target":[{"name":"done","tokens":{"s1":1},"intentional":true}]},
 "properties":[{"name":"must-visit","kind":"require","formula":"F q"},
               {"name":"goal","kind":"seek","formula":"F s1"}]}
EOF
rm -f "$TMP/specs/temporal-ok.log" "$TMP/specs/temporal-ok.campaign.jsonl" \
    "$TMP/specs/temporal-bad.log" "$TMP/specs/temporal-bad.campaign.jsonl" \
    "$TMP/specs/temporal-campaign.jsonl"
run 0 "$EGGEMBT" run "$TMP/specs/temporal-ok.json" --simulate --quiescence 40 --no-color \
    --log "$TMP/specs/temporal-ok.log" \
    --log-file "$TMP/specs/temporal-ok.campaign.jsonl" \
    --json "$TMP/specs/temporal-ok.report.json" \
    && has "Temporal properties" && has "G NOT q" && has "unfinished-idle" \
    && has "Temporal property reports  (non-satisfied verdicts)" \
    && has "unfinished unfinished-idle at step 1: F q"
grep -qF '"properties":[{"name":"safe","kind":"require","formula":"G NOT q","status":"satisfied","step":1},{"name":"goal","kind":"seek","formula":"F s1","status":"satisfied","step":1},{"name":"unfinished-idle","kind":"seek","formula":"F q","status":"unfinished","step":1}]' \
    "$TMP/specs/temporal-ok.report.json" || fail "the run JSON lacks the temporal verdicts"
grep -qF '"temporal_properties":[{"name":"safe","kind":"require","formula":"G NOT q","satisfied":1,"violated":0,"unfinished":0,"pending":0},{"name":"goal","kind":"seek","formula":"F s1","satisfied":1,"violated":0,"unfinished":0,"pending":0},{"name":"unfinished-idle","kind":"seek","formula":"F q","satisfied":0,"violated":0,"unfinished":1,"pending":0}]' \
    "$TMP/specs/temporal-ok.report.json" || fail "the run JSON lacks the temporal summary"
grep -qF '"verdict":"pass"' "$TMP/specs/temporal-ok.campaign.jsonl" \
    || fail "the campaign log does not say pass"
grep -qF '"status":"unfinished"' "$TMP/specs/temporal-ok.campaign.jsonl" \
    || fail "the campaign log lacks the unfinished verdict"

run 1 "$EGGEMBT" run "$TMP/specs/temporal-bad.json" --simulate --quiescence 40 --no-color \
    --log "$TMP/specs/temporal-bad.log" \
    --log-file "$TMP/specs/temporal-bad.campaign.jsonl" \
    --json "$TMP/specs/temporal-bad.report.json" \
    && has "property_violated" && has "Findings" \
    && has "temporal property 'must-visit' violated: F q" \
    && has "violated   must-visit at step 1: F q"
grep -qF '"outcome":"property_violated"' "$TMP/specs/temporal-bad.report.json" \
    || fail "the run JSON lacks the property_violated outcome"
grep -qF '"temporal_properties":[{"name":"must-visit","kind":"require","formula":"F q","satisfied":0,"violated":1,"unfinished":0,"pending":0}' \
    "$TMP/specs/temporal-bad.report.json" || fail "the run JSON lacks the violated count"
grep -qF '"outcome":"property_violated"' "$TMP/specs/temporal-bad.campaign.jsonl" \
    || fail "the campaign log lacks the property_violated outcome"
grep -qF '"verdict":"fail"' "$TMP/specs/temporal-bad.campaign.jsonl" \
    || fail "the campaign log does not call a violation a fail"
grep -qF '"faults":1' "$TMP/specs/temporal-bad.campaign.jsonl" \
    || fail "the campaign log does not count the violation as a fault"

# A report rebuilt from the run log carries the same verdicts and findings.
run 0 "$EGGEMBT" report "$TMP/specs/temporal-bad.json" \
    --log "$TMP/specs/temporal-bad.log" --no-color \
    --json "$TMP/specs/temporal-bad.replay.json" \
    && has "property_violated" && has "Temporal properties" \
    && has "violated   must-visit at step 1: F q"
grep -qF '"temporal_runs":[{"run":1,"properties":[{"name":"must-visit","kind":"require","formula":"F q","status":"violated","step":1}' \
    "$TMP/specs/temporal-bad.replay.json" \
    || fail "the replayed report JSON lacks the temporal run verdicts"
grep -qF '"temporal_properties":[{"name":"must-visit","kind":"require","formula":"F q","satisfied":0,"violated":1,"unfinished":0,"pending":0}' \
    "$TMP/specs/temporal-bad.replay.json" \
    || fail "the replayed report JSON lacks the temporal summary"

run 0 "$EGGEMBT" campaign-log "$TMP/specs/temporal-bad.campaign.jsonl" --runs \
    --json "$TMP/specs/temporal-bad.campaign.json" --no-color \
    && has "c1 run 1" && has "property_violated"
grep -qF '"verdict":"fail"' "$TMP/specs/temporal-bad.campaign.json" \
    || fail "the campaign-log JSON lacks the fail verdict"

# The campaign command applies the same failure rule to its exit code.
run 1 "$EGGEMBT" campaign "$TMP/specs/temporal-bad.json" --simulate --quiescence 40 \
    --max-runs 1 --no-color --log "$TMP/specs/temporal-bad-campaign.log" \
    --log-file "$TMP/specs/temporal-campaign.jsonl" \
    --json "$TMP/specs/temporal-campaign.json" \
    && has "property_violated" && has "Temporal properties"
grep -qF '"properties":[{"name":"must-visit","kind":"require","formula":"F q","status":"violated","step":1}' \
    "$TMP/specs/temporal-campaign.json" \
    || fail "the campaign JSON lacks the temporal run verdicts"
grep -qF '"temporal_properties":[{"name":"must-visit","kind":"require","formula":"F q","satisfied":0,"violated":1,"unfinished":0,"pending":0}' \
    "$TMP/specs/temporal-campaign.json" \
    || fail "the campaign JSON lacks the temporal summary"

begin property-coverage
# DeepSeek V4.1 Flash (T24 C.a): --property-coverage records per-run residual
# coverage, vacuity and response antecedents in the run log, campaign log and
# per-run report JSON. The switch is echoed only when on; default output stays
# at the historical shape.
run 0 "$EGGEMBT" help run && has "--property-coverage" \
    && has "record per-property residual coverage on real"
run 0 "$EGGEMBT" help campaign && has "--property-coverage"
run 0 "$EGGEMBT" help report && has "--property-coverage" \
    && has "per-property residual coverage"
cat >"$TMP/specs/property-coverage.json" <<'EOF'
{"version":1,"name":"property-coverage","spec_version":"1.0","sut_version":"sut-t",
 "places":[{"id":"s0"},{"id":"s1"},{"id":"q"}],
 "transitions":[{"id":"go","kind":"controllable","label":"go"}],
 "arcs":[{"from":"s0","to":"go"},{"from":"go","to":"s1"}],
 "markings":{"initial":[{"name":"start","tokens":{"s0":1}}],
             "target":[{"name":"done","tokens":{"s1":1},"intentional":true}]},
 "properties":[{"name":"respond","kind":"require","formula":"G (s0 IMPLIES F s1)"},
               {"name":"vacuous-safety","kind":"require","formula":"G NOT q"},
               {"name":"unfinished","kind":"seek","formula":"F q"}]}
EOF
rm -f "$TMP/specs/pcov.log" "$TMP/specs/pcov.campaign.jsonl" \
    "$TMP/specs/pcov.report.json" "$TMP/specs/pcov.pheromone.json" \
    "$TMP/specs/pcov.replay.json" "$TMP/specs/pcov-off.log" \
    "$TMP/specs/pcov-off.report.json" "$TMP/specs/pcov-off.pheromone.json" \
    "$TMP/specs/pcov-campaign.report.json" "$TMP/specs/pcov-campaign.jsonl"
run 0 "$EGGEMBT" run "$TMP/specs/property-coverage.json" --simulate --quiescence 40 \
    --no-color --property-coverage --log "$TMP/specs/pcov.log" \
    --log-file "$TMP/specs/pcov.campaign.jsonl" \
    --json "$TMP/specs/pcov.report.json" \
    --dump-pheromone "$TMP/specs/pcov.pheromone.json" \
    && has "Temporal properties" && has "G (s0 IMPLIES F s1)"
grep -qF '"property_coverage":true' "$TMP/specs/pcov.report.json" \
    || fail "the coverage run JSON does not echo the switch"
grep -qE '"name":"respond"[^}]*"vacuous":false,"antecedent_applicable":true,"antecedent_triggered":true' \
    "$TMP/specs/pcov.report.json" \
    || fail "the covered response property lacks its vacuity/antecedent facts"
grep -qE '"name":"vacuous-safety"[^}]*"vacuous":true,"antecedent_applicable":false,"antecedent_triggered":false' \
    "$TMP/specs/pcov.report.json" \
    || fail "the vacuous safety property lacks its coverage facts"
grep -qF '"residuals_reached":["r1:' "$TMP/specs/pcov.report.json" \
    || fail "the coverage run JSON lacks stable residual ids"
grep -qF '"distinct_residuals":2' "$TMP/specs/pcov.report.json" \
    || fail "the coverage run JSON lacks the distinct residual count"
grep -qF '"residuals_reached"' "$TMP/specs/pcov.log" \
    || fail "the run log lacks the coverage fields"
grep -qF '"vacuous":true' "$TMP/specs/pcov.campaign.jsonl" \
    || fail "the campaign log lacks the per-run coverage fields"
grep -qF '"property_coverage":true' "$TMP/specs/pcov.pheromone.json" \
    || fail "the pheromone dump does not echo the coverage switch"

# A report rebuilt from the run log adopts the recorded coverage unchanged.
run 0 "$EGGEMBT" report "$TMP/specs/property-coverage.json" \
    --log "$TMP/specs/pcov.log" --no-color --json "$TMP/specs/pcov.replay.json" \
    && has "Temporal properties" && has "unfinished"
grep -qE '"name":"respond"[^}]*"vacuous":false,"antecedent_applicable":true,"antecedent_triggered":true' \
    "$TMP/specs/pcov.replay.json" \
    || fail "the replayed report lost the response coverage facts"
grep -qE '"name":"vacuous-safety"[^}]*"vacuous":true' \
    "$TMP/specs/pcov.replay.json" \
    || fail "the replayed report lost the vacuous safety facts"
grep -qF '"distinct_residuals":2' "$TMP/specs/pcov.replay.json" \
    || fail "the replayed report lost the distinct residual count"

# report accepts the switch for its rebuilt configuration and pheromone dump.
run 0 "$EGGEMBT" report "$TMP/specs/property-coverage.json" \
    --log "$TMP/specs/pcov.log" --no-color --property-coverage \
    --dump-pheromone "$TMP/specs/pcov.report-pheromone.json"
grep -qF '"property_coverage":true' "$TMP/specs/pcov.report-pheromone.json" \
    || fail "the report pheromone dump does not echo the coverage switch"
run 2 "$EGGEMBT" report "$TMP/specs/property-coverage.json" \
    --campaign-log "$TMP/specs/pcov.campaign.jsonl" --property-coverage --no-color \
    && has "--property-coverage needs --log"

# With the flag off every new key is absent from report, log and dump.
run 0 "$EGGEMBT" run "$TMP/specs/property-coverage.json" --simulate --quiescence 40 \
    --no-color --log "$TMP/specs/pcov-off.log" \
    --json "$TMP/specs/pcov-off.report.json" \
    --dump-pheromone "$TMP/specs/pcov-off.pheromone.json" \
    && has "Temporal properties" && hasnt "distinct  vacuous  antecedent"
if grep -qE '"residuals_reached"|"distinct_residuals"|"vacuous"|"antecedent_applicable"|"antecedent_triggered"|"property_coverage"' \
    "$TMP/specs/pcov-off.report.json"; then
    fail "the default-off report carries coverage fields"
fi
if grep -qE '"residuals_reached"|"distinct_residuals"|"vacuous"|"antecedent_applicable"|"antecedent_triggered"' \
    "$TMP/specs/pcov-off.log"; then
    fail "the default-off run log carries coverage fields"
fi
if grep -qF '"property_coverage"' "$TMP/specs/pcov-off.pheromone.json"; then
    fail "the default-off pheromone dump echoes the coverage switch"
fi

# The campaign command accepts the same opt-in switch and log fields.
run 0 "$EGGEMBT" campaign "$TMP/specs/property-coverage.json" --simulate --quiescence 40 \
    --max-runs 1 --no-color --property-coverage \
    --log-file "$TMP/specs/pcov-campaign.jsonl" \
    --json "$TMP/specs/pcov-campaign.report.json" \
    && has "Temporal properties"
grep -qF '"property_coverage":true' "$TMP/specs/pcov-campaign.report.json" \
    || fail "the coverage campaign JSON does not echo the switch"
grep -qF '"residuals_reached"' "$TMP/specs/pcov-campaign.report.json" \
    || fail "the coverage campaign JSON lacks the residual ids"
grep -qF '"residuals_reached"' "$TMP/specs/pcov-campaign.jsonl" \
    || fail "the coverage campaign log lacks the residual ids"
grep -qE '"temporal_properties":\[\{"name":"respond".*"distinct_residuals":2,"vacuous":false,"antecedent_applicable":true,"antecedent_triggered":true\}' \
    "$TMP/specs/pcov-campaign.report.json" \
    || fail "the coverage campaign JSON lacks the aggregate coverage fields"

begin property-coverage-campaign
# DeepSeek V4.1 Flash (T26 C.b): a campaign aggregates the recorded real-run
# coverage per property -- sorted union of residuals, vacuous only when no
# recorded run left the initial residual, and ORed response antecedent
# applicability/triggering -- in the console table and temporal_properties.
# Live and replayed reports agree, unrecorded properties/runs are ignored, and
# output without any recorded coverage stays at the historical shape.
rm -f "$TMP/specs/pcov-cb.live.log" "$TMP/specs/pcov-cb.live.json" \
    "$TMP/specs/pcov-cb.replay.json" "$TMP/specs/pcov-synth.log" \
    "$TMP/specs/pcov-synth.json" "$TMP/specs/pcov-mixed.log" \
    "$TMP/specs/pcov-mixed.json" "$TMP/specs/pcov-legacy.json"
run 0 "$EGGEMBT" run "$TMP/specs/property-coverage.json" --simulate --quiescence 40 \
    --no-color --property-coverage --log "$TMP/specs/pcov-cb.live.log" \
    --json "$TMP/specs/pcov-cb.live.json" \
    && cp "$TMP/out" "$TMP/specs/pcov-cb.live.txt" \
    && has "distinct  vacuous  antecedent" && has "2         no       triggered" \
    && has "1         yes      -"
run 0 "$EGGEMBT" report "$TMP/specs/property-coverage.json" \
    --log "$TMP/specs/pcov-cb.live.log" --no-color \
    --json "$TMP/specs/pcov-cb.replay.json" \
    && cp "$TMP/out" "$TMP/specs/pcov-cb.replay.txt"
sed -n '/^Temporal properties$/,/^$/p' "$TMP/specs/pcov-cb.live.txt" \
    >"$TMP/specs/pcov-cb.live.table"
sed -n '/^Temporal properties$/,/^$/p' "$TMP/specs/pcov-cb.replay.txt" \
    >"$TMP/specs/pcov-cb.replay.table"
cmp -s "$TMP/specs/pcov-cb.live.table" "$TMP/specs/pcov-cb.replay.table" \
    || fail "the replayed Temporal properties table differs from the live run"
live_agg=$(sed -n 's/.*\("temporal_properties":\[.*\]\),"crash_kinds":.*/\1/p' \
    "$TMP/specs/pcov-cb.live.json")
replay_agg=$(sed -n 's/.*\("temporal_properties":\[.*\]\),"temporal_runs":.*/\1/p' \
    "$TMP/specs/pcov-cb.replay.json")
[ -n "$live_agg" ] || fail "the live report JSON lacks temporal_properties"
[ "$live_agg" = "$replay_agg" ] \
    || fail "the replayed temporal_properties differs from the live report"

# Two recorded runs: the union is sorted and deduplicated, vacuous is true
# only when every recorded run stayed vacuous, and antecedent triggering is
# ORed across runs.
head -1 "$TMP/specs/pcov-cb.live.log" >"$TMP/specs/pcov-synth.log"
cat >>"$TMP/specs/pcov-synth.log" <<'EOF'
{"type":"run","initial":"start","steps":[],"outcome":"completed","properties":[{"name":"respond","kind":"require","formula":"G (s0 IMPLIES F s1)","status":"satisfied","step":1,"residuals_reached":["r1:B","r1:A"],"vacuous":false,"antecedent_applicable":true,"antecedent_triggered":true},{"name":"vacuous-safety","kind":"require","formula":"G NOT q","status":"satisfied","step":1,"residuals_reached":["r1:V"],"vacuous":true,"antecedent_applicable":false,"antecedent_triggered":false},{"name":"unfinished","kind":"seek","formula":"F q","status":"unfinished","step":1,"residuals_reached":["r1:U"],"vacuous":true,"antecedent_applicable":false,"antecedent_triggered":false}]}
{"type":"run","initial":"start","steps":[],"outcome":"completed","properties":[{"name":"respond","kind":"require","formula":"G (s0 IMPLIES F s1)","status":"satisfied","step":1,"residuals_reached":["r1:B","r1:C"],"vacuous":false,"antecedent_applicable":true,"antecedent_triggered":false},{"name":"vacuous-safety","kind":"require","formula":"G NOT q","status":"satisfied","step":1,"residuals_reached":["r1:V","r1:W"],"vacuous":false,"antecedent_applicable":false,"antecedent_triggered":false},{"name":"unfinished","kind":"seek","formula":"F q","status":"unfinished","step":1,"residuals_reached":["r1:U"],"vacuous":true,"antecedent_applicable":false,"antecedent_triggered":false}]}
EOF
run 0 "$EGGEMBT" report "$TMP/specs/property-coverage.json" \
    --log "$TMP/specs/pcov-synth.log" --no-color \
    --json "$TMP/specs/pcov-synth.json" \
    && has "distinct  vacuous  antecedent" && has "3         no       triggered"
grep -qF '"temporal_properties":[{"name":"respond","kind":"require","formula":"G (s0 IMPLIES F s1)","satisfied":2,"violated":0,"unfinished":0,"pending":0,"residuals_reached":["r1:A","r1:B","r1:C"],"distinct_residuals":3,"vacuous":false,"antecedent_applicable":true,"antecedent_triggered":true},{"name":"vacuous-safety","kind":"require","formula":"G NOT q","satisfied":2,"violated":0,"unfinished":0,"pending":0,"residuals_reached":["r1:V","r1:W"],"distinct_residuals":2,"vacuous":false,"antecedent_applicable":false,"antecedent_triggered":false},{"name":"unfinished","kind":"seek","formula":"F q","satisfied":0,"violated":0,"unfinished":2,"pending":0,"residuals_reached":["r1:U"],"distinct_residuals":1,"vacuous":true,"antecedent_applicable":false,"antecedent_triggered":false}]' \
    "$TMP/specs/pcov-synth.json" \
    || fail "the aggregate coverage facts do not match the recorded runs"

# Mixed runs: a legacy run without coverage is ignored, a property with no
# recorded coverage keeps no additive JSON fields, and an applicable response
# antecedent that never fired stays false in both console and JSON.
head -1 "$TMP/specs/pcov-cb.live.log" >"$TMP/specs/pcov-mixed.log"
cat >>"$TMP/specs/pcov-mixed.log" <<'EOF'
{"type":"run","initial":"start","steps":[],"outcome":"completed","properties":[{"name":"respond","kind":"require","formula":"G (s0 IMPLIES F s1)","status":"satisfied","step":1,"residuals_reached":["r1:A"],"vacuous":true,"antecedent_applicable":true,"antecedent_triggered":false},{"name":"vacuous-safety","kind":"require","formula":"G NOT q","status":"satisfied","step":1},{"name":"unfinished","kind":"seek","formula":"F q","status":"unfinished","step":1,"residuals_reached":["r1:U2","r1:U1"],"vacuous":false,"antecedent_applicable":false,"antecedent_triggered":false}]}
{"type":"run","initial":"start","steps":[],"outcome":"completed","properties":[{"name":"respond","kind":"require","formula":"G (s0 IMPLIES F s1)","status":"satisfied","step":1},{"name":"vacuous-safety","kind":"require","formula":"G NOT q","status":"satisfied","step":1},{"name":"unfinished","kind":"seek","formula":"F q","status":"unfinished","step":1}]}
EOF
run 0 "$EGGEMBT" report "$TMP/specs/property-coverage.json" \
    --log "$TMP/specs/pcov-mixed.log" --no-color \
    --json "$TMP/specs/pcov-mixed.json" \
    && has "distinct  vacuous  antecedent" && has "not triggered"
grep -qF '"temporal_properties":[{"name":"respond","kind":"require","formula":"G (s0 IMPLIES F s1)","satisfied":2,"violated":0,"unfinished":0,"pending":0,"residuals_reached":["r1:A"],"distinct_residuals":1,"vacuous":true,"antecedent_applicable":true,"antecedent_triggered":false},{"name":"vacuous-safety","kind":"require","formula":"G NOT q","satisfied":2,"violated":0,"unfinished":0,"pending":0},{"name":"unfinished","kind":"seek","formula":"F q","satisfied":0,"violated":0,"unfinished":2,"pending":0,"residuals_reached":["r1:U1","r1:U2"],"distinct_residuals":2,"vacuous":false,"antecedent_applicable":false,"antecedent_triggered":false}]' \
    "$TMP/specs/pcov-mixed.json" \
    || fail "the mixed-run aggregate coverage facts are wrong"

# A log without any recorded coverage keeps the historical table and JSON.
run 0 "$EGGEMBT" report "$TMP/specs/temporal-ok.json" \
    --log "$TMP/specs/temporal-ok.log" --no-color \
    --json "$TMP/specs/pcov-legacy.json" \
    && has "Temporal properties" && hasnt "distinct  vacuous  antecedent"
if grep -qE '"residuals_reached"|"distinct_residuals"|"vacuous"|"antecedent_applicable"|"antecedent_triggered"' \
    "$TMP/specs/pcov-legacy.json"; then
    fail "the legacy report carries aggregate coverage fields"
fi

begin ant-temporal-monitor
# DeepSeek V4.1 Flash: T19 (v0.3.8) -- each ant carries the property residuals
# and deposits definite predictions. The console line, the run report and the
# pheromone dump name the switch and the verdict counters; --no-ant-monitor is
# the ants-without-monitor control and zeroes the activity.
run 0 "$EGGEMBT" help run && has "--no-ant-monitor"
run 0 "$EGGEMBT" run "$TMP/specs/temporal-ok.json" --simulate --quiescence 40 --no-color \
    --json "$TMP/specs/ant-monitor.json" \
    --dump-pheromone "$TMP/specs/ant-monitor.pheromone.json" \
    && has "temporal monitor:" && has "0 violated" && has "20 satisfied"
grep -qF '"ant_temporal_monitor":true' "$TMP/specs/ant-monitor.json" \
    || fail "the run JSON does not say the ant temporal monitor is on"
grep -q '"ant_temporal_violations":0' "$TMP/specs/ant-monitor.json" \
    && grep -q '"ant_temporal_satisfactions":[1-9]' "$TMP/specs/ant-monitor.json" \
    && grep -q '"ant_temporal_caps":0' "$TMP/specs/ant-monitor.json" \
    || fail "the run JSON lacks the ant temporal verdict counters"
grep -qF '"ant_temporal_monitor":true' "$TMP/specs/ant-monitor.pheromone.json" \
    || fail "the pheromone dump does not say the ant temporal monitor is on"
run 0 "$EGGEMBT" run "$TMP/specs/temporal-ok.json" --simulate --quiescence 40 --no-color \
    --no-ant-monitor --json "$TMP/specs/ant-monitor-off.json" \
    --dump-pheromone "$TMP/specs/ant-monitor-off.pheromone.json" \
    && hasnt "temporal monitor:"
grep -qF '"ant_temporal_monitor":false' "$TMP/specs/ant-monitor-off.json" \
    && grep -qF '"ant_temporal_violations":0' "$TMP/specs/ant-monitor-off.json" \
    && grep -qF '"ant_temporal_satisfactions":0' "$TMP/specs/ant-monitor-off.json" \
    && grep -qF '"ant_temporal_caps":0' "$TMP/specs/ant-monitor-off.json" \
    || fail "the control JSON lacks the switched-off ant temporal counters"
grep -qF '"ant_temporal_monitor":false' "$TMP/specs/ant-monitor-off.pheromone.json" \
    || fail "the control pheromone dump does not say the ant temporal monitor is off"

begin suffix-kind-property
# DeepSeek V4.1 Flash (T23): --suffix-kind property keys the pair store on
# normalized stable residual tuples instead of trace history. The default
# stays trace (and omits the non-default key); combining property with the
# trace lengths is rejected; a live milestone leaves a property pair whose
# residual tuple and key are rebuilt from the run log.
run 0 "$EGGEMBT" help run && has "--suffix-kind K" && has "trace (default" \
    && has "or property (normalized" && has "stable temporal residual ids"
run 0 "$EGGEMBT" help report && has "--suffix-kind K"
run 2 "$EGGEMBT" run "$TMP/specs/temporal-ok.json" --simulate --suffix-kind bogus --no-color \
    && has '--suffix-kind needs trace or property, not "bogus"'
run 2 "$EGGEMBT" run "$TMP/specs/temporal-ok.json" --simulate --suffix-kind property --tsuffix 4 --no-color \
    && has "--suffix-kind property cannot be combined with --tsuffix or --ptail"
run 2 "$EGGEMBT" campaign "$TMP/specs/temporal-ok.json" --simulate --suffix-kind property --ptail 3 --no-color \
    && has "--suffix-kind property cannot be combined with --tsuffix or --ptail"
run 2 "$EGGEMBT" report "$TMP/specs/temporal-ok.json" --log "$TMP/specs/temporal-ok.log" \
    --suffix-kind property --tsuffix 2 --no-color \
    && has "--suffix-kind property cannot be combined with --tsuffix or --ptail"
run 2 "$EGGEMBT" report "$TMP/specs/temporal-ok.json" --log "$TMP/specs/temporal-ok.log" \
    --suffix-kind bogus --no-color \
    && has '--suffix-kind needs trace or property, not "bogus"'

cat >"$TMP/specs/suffix-property.json" <<'EOF'
{"version":1,"name":"suffix-property","spec_version":"1.0","sut_version":"sut-t",
 "places":[{"id":"s0"},{"id":"s1"},{"id":"q"}],
 "transitions":[{"id":"go","kind":"controllable","label":"go","milestone":2}],
 "arcs":[{"from":"s0","to":"go"},{"from":"go","to":"s1"}],
 "markings":{"initial":[{"name":"start","tokens":{"s0":1}}],
             "target":[{"name":"done","tokens":{"s1":1},"intentional":true}]},
 "properties":[{"name":"goal","kind":"seek","formula":"F s1"},
               {"name":"unfinished-idle","kind":"seek","formula":"F q"}]}
EOF
rm -f "$TMP/specs/suffix-default.log" "$TMP/specs/suffix-default.json" \
    "$TMP/specs/suffix-default.pher.json" "$TMP/specs/suffix-trace.json" \
    "$TMP/specs/suffix-property.log" "$TMP/specs/suffix-property.json.out" \
    "$TMP/specs/suffix-property.pher.json" "$TMP/specs/suffix-campaign.log" \
    "$TMP/specs/suffix-campaign.jsonl" "$TMP/specs/suffix-campaign.json" \
    "$TMP/specs/suffix-campaign.pher.json" "$TMP/specs/suffix-property.replay.pher.json"
# Default trace run: neither report nor dump carries the non-default key.
run 0 "$EGGEMBT" run "$TMP/specs/suffix-property.json" --simulate --quiescence 40 --seed 7 \
    --no-color --log "$TMP/specs/suffix-default.log" \
    --json "$TMP/specs/suffix-default.json" \
    --dump-pheromone "$TMP/specs/suffix-default.pher.json"
if grep -q '"suffix_kind"' "$TMP/specs/suffix-default.json" "$TMP/specs/suffix-default.pher.json"; then
    fail "the default trace output carries suffix_kind"
fi
run 0 "$EGGEMBT" run "$TMP/specs/suffix-property.json" --simulate --quiescence 40 --seed 7 \
    --no-color --suffix-kind trace --json "$TMP/specs/suffix-trace.json"
if grep -q '"suffix_kind"' "$TMP/specs/suffix-trace.json"; then
    fail "explicit --suffix-kind trace emitted the non-default key"
fi

# Property suffix live run: the milestone attract lands under the pending
# residual tuple (F q at property index 1; F s1 was decided, hence dropped).
run 0 "$EGGEMBT" run "$TMP/specs/suffix-property.json" --simulate --quiescence 40 --seed 7 \
    --no-color --suffix-kind property --log "$TMP/specs/suffix-property.log" \
    --json "$TMP/specs/suffix-property.json.out" \
    --dump-pheromone "$TMP/specs/suffix-property.pher.json"
grep -qF '"suffix_kind":"property"' "$TMP/specs/suffix-property.json.out" \
    || fail "the property run JSON lacks suffix_kind"
grep -qF '"suffix_kind":"property"' "$TMP/specs/suffix-property.pher.json" \
    || fail "the property pheromone dump lacks suffix_kind"
grep -qF '"pairs":[{"state":"s1:1","kind":"property","residuals":[{"property_index":1,"id":"r1:F(ATOM(1:q:1))"}],"attract":3,"repel":0}]' \
    "$TMP/specs/suffix-property.pher.json" \
    || fail "the property pheromone dump lacks the residual-keyed pair row"

# A campaign with the property suffix records the key choice and the pair row.
run 0 "$EGGEMBT" campaign "$TMP/specs/suffix-property.json" --simulate --quiescence 40 --seed 7 \
    --max-runs 1 --no-color --suffix-kind property \
    --log "$TMP/specs/suffix-campaign.log" \
    --log-file "$TMP/specs/suffix-campaign.jsonl" \
    --json "$TMP/specs/suffix-campaign.json" \
    --dump-pheromone "$TMP/specs/suffix-campaign.pher.json"
grep -qF '"suffix_kind":"property"' "$TMP/specs/suffix-campaign.json" \
    || fail "the property campaign JSON lacks suffix_kind"
grep -qF '"pairs":[{"state":"s1:1","kind":"property","residuals":[{"property_index":1,"id":"r1:F(ATOM(1:q:1))"}],"attract":3,"repel":0}]' \
    "$TMP/specs/suffix-campaign.pher.json" \
    || fail "the property campaign dump lacks the residual-keyed pair row"

# The report rebuilds the same property pair key from the recorded run log
# (with the default 50 percent carry-over factor).
run 0 "$EGGEMBT" report "$TMP/specs/suffix-property.json" \
    --log "$TMP/specs/suffix-property.log" --suffix-kind property --no-color \
    --dump-pheromone "$TMP/specs/suffix-property.replay.pher.json"
grep -qF '"suffix_kind":"property"' "$TMP/specs/suffix-property.replay.pher.json" \
    || fail "the replayed property dump lacks suffix_kind"
grep -qF '"pairs":[{"state":"s1:1","kind":"property","residuals":[{"property_index":1,"id":"r1:F(ATOM(1:q:1))"}],"attract":1.5,"repel":0}]' \
    "$TMP/specs/suffix-property.replay.pher.json" \
    || fail "the replayed property dump lacks the rebuilt residual-keyed pair row"

begin suggest-property-goals
# DeepSeek V4.1 Flash (T28): --suggest-property-goals adds accepting temporal
# product states as a suggester goal tier. Off is byte-identical to the
# historical output; on, the product goal wins the one-step tie and echoes
# only in the opt-in fields (guidance line and JSON switch).
run 0 "$EGGEMBT" help run && has "--suggest-property-goals" \
    && has "accepting temporal"
run 0 "$EGGEMBT" help campaign && has "--suggest-property-goals"
cat >"$TMP/specs/property-goals.json" <<'EOF'
{"version":1,"name":"property-goal-cli","spec_version":"1.0","sut_version":"sut-t",
 "places":[{"id":"s0"},{"id":"s1"},{"id":"s2"}],
 "transitions":[{"id":"a","kind":"controllable","label":"a"},
                {"id":"b","kind":"controllable","label":"b"},
                {"id":"oa","kind":"observable","label":"oa"},
                {"id":"ob","kind":"observable","label":"ob"}],
 "arcs":[{"from":"s0","to":"a"},{"from":"a","to":"s1"},
         {"from":"s0","to":"b"},{"from":"b","to":"s2"},
         {"from":"s1","to":"oa"},{"from":"oa","to":"s0"},
         {"from":"s2","to":"ob"},{"from":"ob","to":"s0"}],
 "markings":{"initial":[{"name":"start","tokens":{"s0":1}}],
             "target":[{"name":"idle","tokens":{"s0":1}}]},
 "properties":[{"name":"find-s2","kind":"seek","formula":"F s2"}]}
EOF
rm -f "$TMP/specs/pgoal-off.log" "$TMP/specs/pgoal-off.json" \
    "$TMP/specs/pgoal-on.log" "$TMP/specs/pgoal-on.json" \
    "$TMP/specs/pgoal-campaign.json"
run 0 "$EGGEMBT" run "$TMP/specs/property-goals.json" --simulate --quiescence 40 \
    --no-ants --seed 0 --no-color --log "$TMP/specs/pgoal-off.log" \
    --json "$TMP/specs/pgoal-off.json"
if grep -q 'suggest_property_goals' "$TMP/specs/pgoal-off.json"; then
    fail "the default-off report carries suggest_property_goals"
fi
if grep -q 'property goals:' "$TMP/out"; then
    fail "the default-off guidance mentions property goals"
fi
run 0 "$EGGEMBT" run "$TMP/specs/property-goals.json" --simulate --quiescence 40 \
    --no-ants --seed 0 --no-color --suggest-property-goals \
    --log "$TMP/specs/pgoal-on.log" --json "$TMP/specs/pgoal-on.json" \
    && has "property goals: accepting temporal product states"
grep -qF '"suggest_property_goals":true' "$TMP/specs/pgoal-on.json" \
    || fail "the opt-in report does not echo suggest_property_goals"
# Off takes the lower transition index a first; on, the accepting arrival of
# b (F s2) wins the tie against the still-uncovered ordinary edge.
run 0 "$EGGEMBT" report "$TMP/specs/property-goals.json" \
    --log "$TMP/specs/pgoal-off.log" --trace 1 --no-color \
    && has "start > a > oa > b > ob"
run 0 "$EGGEMBT" report "$TMP/specs/property-goals.json" \
    --log "$TMP/specs/pgoal-on.log" --trace 1 --no-color \
    && has "start > b > ob > a > oa"
run 0 "$EGGEMBT" campaign "$TMP/specs/property-goals.json" --simulate --quiescence 40 \
    --no-ants --seed 0 --max-runs 1 --no-color --suggest-property-goals \
    --json "$TMP/specs/pgoal-campaign.json" \
    && has "property goals: accepting temporal product states"
grep -qF '"suggest_property_goals":true' "$TMP/specs/pgoal-campaign.json" \
    || fail "the campaign report does not echo suggest_property_goals"

begin temporal-stable-ids-across-processes
# DeepSeek V4.1 Flash (T33, task F): stable residual ids are content-derived,
# so two independent eggembt processes on the same model and seed record the
# exact same residual arrays; replay rebuilds them unchanged. The plain id
# below is an exact golden value, not an in-process index.
rm -f "$TMP/specs/xproc-a.json" "$TMP/specs/xproc-b.json" \
    "$TMP/specs/xproc-a.log" "$TMP/specs/xproc-b.log" \
    "$TMP/specs/xproc-a.ids" "$TMP/specs/xproc-b.ids" \
    "$TMP/specs/xproc-log.ids" "$TMP/specs/xproc-replay.json" \
    "$TMP/specs/xproc-replay.ids"
run 0 "$EGGEMBT" run "$TMP/specs/property-coverage.json" --simulate --quiescence 40 \
    --seed 7 --ant-seed 7 --no-color --property-coverage \
    --log "$TMP/specs/xproc-a.log" --json "$TMP/specs/xproc-a.json"
run 0 "$EGGEMBT" run "$TMP/specs/property-coverage.json" --simulate --quiescence 40 \
    --seed 7 --ant-seed 7 --no-color --property-coverage \
    --log "$TMP/specs/xproc-b.log" --json "$TMP/specs/xproc-b.json"
grep -o '"residuals_reached":\[[^]]*\]' "$TMP/specs/xproc-a.json" | sort -u >"$TMP/specs/xproc-a.ids"
grep -o '"residuals_reached":\[[^]]*\]' "$TMP/specs/xproc-b.json" | sort -u >"$TMP/specs/xproc-b.ids"
grep -o '"residuals_reached":\[[^]]*\]' "$TMP/specs/xproc-a.log" | sort -u >"$TMP/specs/xproc-log.ids"
[ -s "$TMP/specs/xproc-a.ids" ] || fail "the property-coverage run recorded no residual ids"
grep -qF '"r1:F(ATOM(1:q:1))"' "$TMP/specs/xproc-a.ids" \
    || fail "the stable residual id is not the canonical content id"
cmp -s "$TMP/specs/xproc-a.ids" "$TMP/specs/xproc-b.ids" \
    || fail "two fresh processes recorded different residual ids"
cmp -s "$TMP/specs/xproc-a.ids" "$TMP/specs/xproc-log.ids" \
    || fail "the run log residual ids differ from the live report"
run 0 "$EGGEMBT" report "$TMP/specs/property-coverage.json" \
    --log "$TMP/specs/xproc-a.log" --no-color --json "$TMP/specs/xproc-replay.json"
grep -o '"residuals_reached":\[[^]]*\]' "$TMP/specs/xproc-replay.json" | sort -u >"$TMP/specs/xproc-replay.ids"
cmp -s "$TMP/specs/xproc-a.ids" "$TMP/specs/xproc-replay.ids" \
    || fail "the replayed residual ids differ from the live run"

begin temporal-prediction-separation
# DeepSeek V4.1 Flash (T33, task F): a predicted ant violation is a separate
# counter, never a real verdict. The first ant (ant-seed 2) walks the risky
# branch to q and predicts a violation of G NOT q; the real SUT takes the safe
# branch to the target, so the command exits 0, has no faults, and reports
# the property satisfied. The campaign-log fault count and verdict stay clean.
cat >"$TMP/specs/predicted-vs-real.json" <<'EOF'
{"version":1,"name":"predicted-vs-real","spec_version":"1.0","sut_version":"sut-t",
 "places":[{"id":"s0"},{"id":"s1"},{"id":"q"}],
 "transitions":[{"id":"safe","kind":"controllable","label":"safe"},
                {"id":"risk","kind":"controllable","label":"risk"}],
 "arcs":[{"from":"s0","to":"safe"},{"from":"safe","to":"s1"},
         {"from":"s0","to":"risk"},{"from":"risk","to":"q"}],
 "markings":{"initial":[{"name":"start","tokens":{"s0":1}}],
             "target":[{"name":"done","tokens":{"s1":1},"intentional":true}]},
 "properties":[{"name":"never-q","kind":"require","formula":"G NOT q"}]}
EOF
rm -f "$TMP/specs/pred-real.json" "$TMP/specs/pred-real.log"
run 0 "$EGGEMBT" run "$TMP/specs/predicted-vs-real.json" --simulate --quiescence 40 \
    --seed 0 --ant-seed 2 --no-color --json "$TMP/specs/pred-real.json" \
    --log-file "$TMP/specs/pred-real.log"
grep -qF '"outcome":"completed"' "$TMP/specs/pred-real.json" \
    || fail "an ant prediction changed the real run outcome"
grep -qE '"ant_temporal_violations":[1-9]' "$TMP/specs/pred-real.json" \
    || fail "the ants did not record their predicted violation"
grep -qF '"ant_temporal_monitor":true' "$TMP/specs/pred-real.json" \
    || fail "the default ant temporal monitor is not on"
grep -qE '"name":"never-q"[^}]*"status":"satisfied"' "$TMP/specs/pred-real.json" \
    || fail "an ant prediction changed the real property verdict"
if grep -qF '"status":"violated"' "$TMP/specs/pred-real.json"; then
    fail "the real properties carry the ants' predicted violation"
fi
grep -qF '"verdict":"pass"' "$TMP/specs/pred-real.log" \
    || fail "an ant prediction changed the campaign-log verdict"
grep -qF '"faults":0' "$TMP/specs/pred-real.log" \
    || fail "an ant prediction was counted as a real fault"

begin temporal-default-off
# DeepSeek V4.1 Flash (T33, task F): with all three new opt-in flags off,
# the run, run log and pheromone dump keep the historical output shape:
# no coverage facts, no property suffix key, no property-goal guidance and
# no property pair rows, while the model's temporal verdicts still appear.
rm -f "$TMP/specs/def-off.json" "$TMP/specs/def-off.log" \
    "$TMP/specs/def-off.pher.json" "$TMP/specs/def-off-campaign.json" \
    "$TMP/specs/def-off-campaign.log"
run 0 "$EGGEMBT" run "$TMP/specs/property-coverage.json" --simulate --quiescence 40 \
    --seed 7 --ant-seed 7 --no-color --log "$TMP/specs/def-off.log" \
    --json "$TMP/specs/def-off.json" \
    --dump-pheromone "$TMP/specs/def-off.pher.json" \
    && has "Temporal properties" && has "temporal monitor:" \
    && hasnt "distinct  vacuous  antecedent" && hasnt "property goals:"
if grep -qE '"property_coverage"|"suffix_kind"|"suggest_property_goals"|"residuals_reached"|"distinct_residuals"|"vacuous"|"antecedent_applicable"|"antecedent_triggered"' \
    "$TMP/specs/def-off.json"; then
    fail "the default run JSON carries opt-in fields"
fi
if grep -qE '"residuals_reached"|"distinct_residuals"|"vacuous"|"antecedent_applicable"|"antecedent_triggered"' \
    "$TMP/specs/def-off.log"; then
    fail "the default run log carries coverage fields"
fi
if grep -qE '"property_coverage"|"suffix_kind"|"suggest_property_goals"|"kind":"property"' \
    "$TMP/specs/def-off.pher.json"; then
    fail "the default pheromone dump carries opt-in fields or property pairs"
fi
run 0 "$EGGEMBT" campaign "$TMP/specs/property-coverage.json" --simulate --quiescence 40 \
    --max-runs 1 --no-color --log-file "$TMP/specs/def-off-campaign.log" \
    --json "$TMP/specs/def-off-campaign.json" \
    && has "Temporal properties" && hasnt "distinct  vacuous  antecedent"
if grep -qE '"property_coverage"|"suffix_kind"|"suggest_property_goals"|"residuals_reached"|"distinct_residuals"|"vacuous"|"antecedent_applicable"|"antecedent_triggered"' \
    "$TMP/specs/def-off-campaign.json" "$TMP/specs/def-off-campaign.log"; then
    fail "the default campaign output carries opt-in fields"
fi

begin livelock-detection-at-run-time
# the SUT can only tick and tock; with a short livelock timeout the run must end as a livelock
run 1 "$EGGEMBT" run "$HEARTBEAT" --simulate --quiescence 100 --livelock-timeout 150 --max-runs 1 --sim-step-delay 20 && has "livelock"

echo
echo "$TESTS tests, $FAILS failure(s)"
[ "$FAILS" -eq 0 ]
