#!/bin/sh
# DeepSeek V4.1 Flash: the MariaDB run-log backend (v0.1.2 item 3).
#
# Starts a private server in a temporary directory, so the test needs no
# system-wide database and leaves nothing behind. It runs only when CMake found
# libmariadb and the server tools; otherwise it is not registered with CTest.
#
#   EGGEMBT=... EXAMPLES=... MARIADBD=... MARIADB_INSTALL_DB=... \
#   MARIADB_CLIENT=... sh tests/mariadb_test.sh
EGGEMBT=${EGGEMBT:?set EGGEMBT to the eggembt binary}
EXAMPLES=${EXAMPLES:?set EXAMPLES to the examples directory}
MARIADBD=${MARIADBD:?set MARIADBD to the mariadbd binary}
MARIADB_INSTALL_DB=${MARIADB_INSTALL_DB:?set MARIADB_INSTALL_DB to mariadb-install-db}
MARIADB_CLIENT=${MARIADB_CLIENT:?set MARIADB_CLIENT to the mariadb client}

MODEL=$EXAMPLES/drink-machine.json
OTHER_MODEL=$EXAMPLES/elevator-door.json

TMP=$(mktemp -d "${TMPDIR:-/tmp}/eggembt-mariadb-test.XXXXXX") || exit 99
SOCK=$TMP/mariadb.sock
SERVER=""
cleanup() {
    if [ -n "$SERVER" ]; then
        kill "$SERVER" 2>/dev/null
        wait "$SERVER" 2>/dev/null
    fi
    rm -rf "$TMP"
}
trap cleanup EXIT
trap 'exit 130' INT TERM

TESTS=0
FAILS=0
CURRENT=""
begin() { CURRENT=$1; TESTS=$((TESTS + 1)); }
fail() { FAILS=$((FAILS + 1)); echo "FAIL: $CURRENT: $*"; }
run() {
    expected=$1; shift
    "$@" >"$TMP/out" 2>&1
    code=$?
    [ "$code" -eq "$expected" ] || { fail "expected exit $expected, got $code from: $*"; sed 's/^/    | /' "$TMP/out" | head -15; return 1; }
}
has() { grep -q -- "$1" "$TMP/out" || { fail "output lacks \"$1\""; sed 's/^/    | /' "$TMP/out" | head -15; return 1; }; }
hasnt() { ! grep -q -- "$1" "$TMP/out" || fail "output unexpectedly has \"$1\""; }
sql() { "$MARIADB_CLIENT" --socket="$SOCK" --batch --skip-column-names -e "$1"; }

echo "MariaDB run-log backend: installing a private server in $TMP"
"$MARIADB_INSTALL_DB" --datadir="$TMP/data" --auth-root-authentication-method=normal \
    --skip-test-db >"$TMP/install.log" 2>&1 || {
    echo "FAIL: mariadb-install-db failed"; sed 's/^/    | /' "$TMP/install.log" | head -20; exit 1;
}
"$MARIADBD" --datadir="$TMP/data" --socket="$SOCK" --skip-networking --skip-grant-tables \
    --pid-file="$TMP/mariadb.pid" --log-error="$TMP/mariadb.err" >"$TMP/mariadb.out" 2>&1 &
SERVER=$!
ready=0
i=0
while [ "$i" -lt 150 ]; do
    if sql 'SELECT 1' >/dev/null 2>&1; then ready=1; break; fi
    sleep 0.1
    i=$((i + 1))
done
if [ "$ready" -ne 1 ]; then
    echo "FAIL: the private MariaDB server did not start"
    sed 's/^/    | /' "$TMP/mariadb.err" 2>/dev/null | head -20
    exit 1
fi
sql 'CREATE DATABASE eggembt_test' || { echo "FAIL: cannot create the test database"; exit 1; }
sql 'CREATE DATABASE eggembt_fresh' || { echo "FAIL: cannot create the fresh database"; exit 1; }

BASE="mariadb://root@localhost/eggembt_test"
URL1="$BASE/runs?socket=$SOCK"
URL2="$BASE/runs-two?socket=$SOCK"
SECRET="mariadb://eggembt:s3cret@localhost/eggembt_test/secret?socket=$SOCK"

begin database-run
run 0 "$EGGEMBT" campaign "$MODEL" --simulate --seed 3 --quiescence 40 --max-runs 3 \
    --log "$URL1" --no-color
has "Campaign  coverage complete" && has "Runs  1 recorded"

begin database-schema-and-rows
# The row is queryable: the log header, the run's columns and the full JSON.
[ "$(sql "SELECT format FROM eggembt_test.eggembt_logs WHERE name='runs'")" = "eggembt-runlog" ] \
    || fail "the log header was not stored"
[ "$(sql "SELECT format_version FROM eggembt_test.eggembt_logs WHERE name='runs'")" = "1" ] \
    || fail "the format version was not stored"
[ "$(sql "SELECT schema_version FROM eggembt_test.eggembt_logs WHERE name='runs'")" = "2" ] \
    || fail "the schema version was not stored"
[ "$(sql "SELECT note_truncated FROM eggembt_test.eggembt_runs WHERE log_name='runs' LIMIT 1")" = "0" ] \
    || fail "a run without a truncated note is marked truncated"
[ "$(sql "SELECT COUNT(*) FROM eggembt_test.eggembt_runs WHERE log_name='runs'")" -ge 1 ] \
    || fail "no run row was stored"
[ "$(sql "SELECT DISTINCT outcome FROM eggembt_test.eggembt_runs WHERE log_name='runs'")" = "completed" ] \
    || fail "the outcome column is not queryable"
[ "$(sql "SELECT initial_marking FROM eggembt_test.eggembt_runs WHERE log_name='runs' LIMIT 1")" = "start" ] \
    || fail "the initial marking column is not queryable"
[ "$(sql "SELECT JSON_VALID(run_json) FROM eggembt_test.eggembt_runs WHERE log_name='runs' LIMIT 1")" = "1" ] \
    || fail "the stored run JSON is not valid"
# DeepSeek V4.1 Flash: the attempt and its session row (v0.1.8 item 1). The
# command is the redacted campaign line, like the campaign log's.
[ "$(sql "SELECT COUNT(*) FROM eggembt_test.eggembt_sessions WHERE log_name='runs'")" = "1" ] \
    || fail "no session row was stored"
[ "$(sql "SELECT DISTINCT attempt FROM eggembt_test.eggembt_runs WHERE log_name='runs'")" = "1" ] \
    || fail "the first run was not stored as attempt 1"
[ -n "$(sql "SELECT started FROM eggembt_test.eggembt_sessions WHERE log_name='runs'")" ] \
    || fail "the session row has no start time"
[ -n "$(sql "SELECT tool FROM eggembt_test.eggembt_sessions WHERE log_name='runs'")" ] \
    || fail "the session row has no tool version"
[ "$(sql "SELECT command LIKE '%eggembt campaign%' FROM eggembt_test.eggembt_sessions WHERE log_name='runs'")" = "1" ] \
    || fail "the session row does not keep the command line"
# DeepSeek V4.1 Flash: the timer is stored with the attempt (v0.2.0).
[ "$(sql "SELECT quiescence_ms FROM eggembt_test.eggembt_sessions WHERE log_name='runs'")" = "40" ] \
    || fail "the session row does not keep the quiescence timer"

begin database-stored-note-limit
# DeepSeek V4.1 Flash: v0.2.7 (TODO.md item 7) -- the database stores the same
# bounded event note as the file backend, and the run row says it was cut.
cat >"$TMP/note-agent.sh" <<'EOF'
#!/bin/sh
echo '{"type":"hello","protocol":1,"name":"note-agent","snapshot":false,"crash":false,"restart_ms":0}'
BIG=$(head -c 100000 /dev/zero | tr '\0' x)
while IFS= read -r line; do
    case "$line" in
        *'"type":"start_run"'*) echo '{"type":"run_started","ok":true}' ;;
        *'"type":"stimulate"'*button.coffee*)
            printf '%s\n' '{"type":"event","kind":"stimulated","label":"button.coffee","t":1}'
            printf '%s\n' '{"type":"event","kind":"observed","label":"coffee.served","t":2,"note":"'"$BIG"'"}'
            ;;
        *'"type":"stimulate"'*button.tea*)
            printf '%s\n' '{"type":"event","kind":"stimulated","label":"button.tea","t":1}'
            printf '%s\n' '{"type":"event","kind":"observed","label":"tea.served","t":2}'
            ;;
        *'"type":"stimulate"'*)
            label=$(printf '%s' "$line" | sed -n 's/.*"label":"\([^"]*\)".*/\1/p')
            printf '{"type":"event","kind":"stimulated","label":"%s","t":1}\n' "$label"
            ;;
        *'"type":"shutdown"'*) exit 0 ;;
    esac
done
EOF
NOTEURL="mariadb://root@localhost/eggembt_test/notes?socket=$SOCK"
run 0 "$EGGEMBT" run "$MODEL" --agent "sh $TMP/note-agent.sh" --quiescence 40 \
    --max-events 12 --max-runs 1 --log "$NOTEURL" --quiet
[ "$(sql "SELECT note_truncated FROM eggembt_test.eggembt_runs WHERE log_name='notes'")" = "1" ] \
    || fail "the truncated note is not flagged in the database"
[ "$(sql "SELECT run_json LIKE '%[truncated: note was 100000 bytes; the stored-note limit is 65536 bytes]%' FROM eggembt_test.eggembt_runs WHERE log_name='notes'")" = "1" ] \
    || fail "the database run JSON lacks the truncation marker"
[ "$(sql "SELECT CHAR_LENGTH(run_json) > 65536 FROM eggembt_test.eggembt_runs WHERE log_name='notes'")" = "1" ] \
    || fail "the note was not stored at the expected bound"

begin database-transitions
# DeepSeek V4.1 Flash: transition visit and firing-interval statistics
# (v0.1.4 item 5). The database keeps one row per run and transition; the
# command sums them and a log in the URL limits the sums.
run 0 "$EGGEMBT" logs "$URL1" --transitions --json "$TMP/transitions.json" --no-color
has "Transition statistics" && has "visits" && has "timed"
[ "$(sql "SELECT COUNT(*) FROM eggembt_test.eggembt_transitions WHERE log_name='runs'")" -ge 1 ] \
    || fail "no transition statistics were stored"
[ "$(sql "SELECT SUM(visits) FROM eggembt_test.eggembt_transitions WHERE log_name='runs'")" -ge 1 ] \
    || fail "the transition visits were not counted"
[ "$(sql "SELECT SUM(measured) FROM eggembt_test.eggembt_transitions WHERE log_name='runs'")" -ge 1 ] \
    || fail "no firing interval was measured"
grep -q '"transition":' "$TMP/transitions.json" || fail "the statistics JSON has no transition"
grep -q '"visits":' "$TMP/transitions.json" || fail "the statistics JSON has no visits"
grep -q '"mean_ms":' "$TMP/transitions.json" || fail "the statistics JSON has no mean"
run 0 "$EGGEMBT" logs "$BASE?socket=$SOCK" --transitions --no-color
has "all logs" && has "Transition statistics"

begin database-report-transitions
# DeepSeek V4.1 Flash: the file-style aggregation over the log's run JSON and
# the SQL aggregation must agree on the same runs (v0.1.5 item 1). Both use
# the same printer and JSON builder, so the arrays are byte-identical.
run 0 "$EGGEMBT" report "$MODEL" --log "$URL1" --transitions \
    --json "$TMP/report-transitions.json" --no-color
has "Transition statistics" && has "Timing split"
run 0 "$EGGEMBT" logs "$URL1" --transitions --json "$TMP/log-transitions.json" --no-color
has "Transition statistics" && has "Timing split"
grep -o '"transitions":\[[^]]*\]' "$TMP/report-transitions.json" >"$TMP/report-transitions.arr"
grep -o '"transitions":\[[^]]*\]' "$TMP/log-transitions.json" >"$TMP/log-transitions.arr"
cmp -s "$TMP/report-transitions.arr" "$TMP/log-transitions.arr" \
    || fail "report and logs disagree on the transition statistics of the same runs"
[ "$(sql "SELECT SUM(input_measured) FROM eggembt_test.eggembt_transitions WHERE log_name='runs'")" -ge 1 ] \
    || fail "no input-to-output interval was stored"
[ "$(sql "SELECT SUM(end_measured) FROM eggembt_test.eggembt_transitions WHERE log_name='runs'")" -ge 1 ] \
    || fail "no end-to-end interval was stored"

begin database-window
# DeepSeek V4.1 Flash: v0.2.6 TODO.md item 2 -- the transition table can be
# cut to a session-start window. The database path joins the session rows,
# and its console/JSON note must agree with the file path.
run 0 "$EGGEMBT" logs "$URL1" --transitions --since 2020-01-01 --until 2099-12-31 \
    --json "$TMP/window.json" --no-color
has "Transition window" && has "of" && has "runs"
grep -q '"transition_window":' "$TMP/window.json" \
    || fail "the database statistics JSON lacks the window"
grep -q '"undated":0' "$TMP/window.json" \
    || fail "a current database run was treated as undated"
run 0 "$EGGEMBT" logs "$URL1" --transitions --until 2020-01-01 --no-color
has "outside"
run 0 "$EGGEMBT" report "$MODEL" --log "$URL1" --transitions --until 2020-01-01 --no-color
has "outside"
run 2 "$EGGEMBT" logs "$URL1" --transitions --since 2020-02-31 --no-color
has "invalid date"
run 2 "$EGGEMBT" logs "$URL1" --since 2020-01-01 --no-color
has "need --transitions"

begin database-continues
# A second session restores the earlier runs before appending; the display
# name never carries a password.
FIRST=$(sql "SELECT COUNT(*) FROM eggembt_test.eggembt_runs WHERE log_name='runs'")
run 0 "$EGGEMBT" run "$MODEL" --simulate --seed 4 --quiescence 40 --max-runs 1 \
    --log "$URL1" --no-color
has "Continuing from mariadb://root@localhost/eggembt_test/runs?socket=$SOCK: $FIRST earlier run(s) restored"
# DeepSeek V4.1 Flash: the second open is attempt 2 (v0.1.8 item 1).
[ "$(sql "SELECT COUNT(*) FROM eggembt_test.eggembt_sessions WHERE log_name='runs'")" = "2" ] \
    || fail "the second session did not add a session row"
[ "$(sql "SELECT COUNT(DISTINCT attempt) FROM eggembt_test.eggembt_runs WHERE log_name='runs'")" = "2" ] \
    || fail "the runs do not form two attempts"
[ "$(sql "SELECT attempt FROM eggembt_test.eggembt_runs WHERE log_name='runs' ORDER BY seq DESC LIMIT 1")" = "2" ] \
    || fail "the new run was not stored as attempt 2"

begin database-report
RUNS=$(sql "SELECT COUNT(*) FROM eggembt_test.eggembt_runs WHERE log_name='runs'")
run 0 "$EGGEMBT" report "$MODEL" --log "$URL1" --no-color
has "Run log  mariadb://root@localhost/eggembt_test/runs?socket=$SOCK: $RUNS of $RUNS runs replayed" \
    && has "Coverage" && has "Runs  $RUNS recorded" && has "Attempts  2 in the log"
# DeepSeek V4.1 Flash: the timer travels in the session rows and the report
# emits the calibration data (v0.2.0).
run 0 "$EGGEMBT" report "$MODEL" --log "$URL1" --json "$TMP/db-report.json" --no-color
grep -q '"quiescence_checks"' "$TMP/db-report.json" \
    || fail "the report JSON lacks the quiescence checks"
grep -q '"quiescence_ms":40' "$TMP/db-report.json" \
    || fail "the report JSON lacks the recorded timer"
# The attempt filter works on the database exactly as on a file.
run 0 "$EGGEMBT" report "$MODEL" --log "$URL1" --attempt 1 --no-color
has "1 of 1 runs replayed  (attempt 1 of 2)"
run 0 "$EGGEMBT" report "$MODEL" --log "$URL1" --attempt 2 --no-color
has "1 of 1 runs replayed  (attempt 2 of 2)"
run 2 "$EGGEMBT" report "$MODEL" --log "$URL1" --attempt 9 --no-color
has "no attempt 9"

begin database-old-schema
# A database written before the session table and the attempt column reads as
# one attempt, like an old file log. The next writer recreates the schema and
# continues at attempt 2 instead of reusing 1.
LEGACY="mariadb://root@localhost/eggembt_test/legacy?socket=$SOCK"
run 0 "$EGGEMBT" run "$MODEL" --simulate --seed 3 --quiescence 40 --max-runs 1 \
    --log "$LEGACY" --quiet
sql 'DROP TABLE eggembt_test.eggembt_sessions'
sql 'ALTER TABLE eggembt_test.eggembt_runs DROP COLUMN attempt'
# DeepSeek V4.1 Flash: a database from before the version marker is the
# pre-versioning layout, not a broken one (v0.2.0).
sql 'ALTER TABLE eggembt_test.eggembt_logs DROP COLUMN schema_version'
run 0 "$EGGEMBT" report "$MODEL" --log "$LEGACY" --no-color
has "1 of 1 runs replayed" && hasnt "Attempts"
run 0 "$EGGEMBT" run "$MODEL" --simulate --seed 4 --quiescence 40 --max-runs 1 \
    --log "$LEGACY" --quiet
[ "$(sql "SELECT COUNT(*) FROM eggembt_test.eggembt_sessions WHERE log_name='legacy'")" = "1" ] \
    || fail "the old database did not regain the session table"
[ "$(sql "SELECT schema_version FROM eggembt_test.eggembt_logs WHERE name='legacy'")" = "2" ] \
    || fail "the old database did not regain the schema version"
[ "$(sql "SELECT attempt FROM eggembt_test.eggembt_runs WHERE log_name='legacy' ORDER BY seq DESC LIMIT 1")" = "2" ] \
    || fail "the old database did not continue at attempt 2"
run 0 "$EGGEMBT" report "$MODEL" --log "$LEGACY" --attempt 2 --no-color
has "1 of 1 runs replayed  (attempt 2 of 2)"
run 0 "$EGGEMBT" report "$MODEL" --log "$LEGACY" --no-color
has "Attempts  2 in the log" && has "attempt 1   1 run(s)" && has "attempt 2   1 run(s)"
awk '/attempt 1   1 run/ {one=NR} /attempt 2   1 run/ {two=NR}
     END {exit !(one && two && one < two)}' "$TMP/out" \
    || fail "the attempt table is not oldest first"

begin database-v1-migration
# DeepSeek V4.1 Flash: v0.2.7 (TODO.md item 8) -- a reader accepts the old
# layout, and the next writer migrates it in place. Version 1 lacked the
# note marker; the migration adds it and stamps the database 2.
sql 'ALTER TABLE eggembt_test.eggembt_runs DROP COLUMN note_truncated'
sql "UPDATE eggembt_test.eggembt_logs SET schema_version=1"
run 0 "$EGGEMBT" report "$MODEL" --log "$URL1" --no-color
has "runs replayed"
[ "$(sql "SELECT COUNT(*) FROM information_schema.columns WHERE table_schema='eggembt_test' AND table_name='eggembt_runs' AND column_name='note_truncated'")" = "0" ] \
    || fail "the reader created the version-2 column"
run 0 "$EGGEMBT" run "$MODEL" --simulate --seed 6 --quiescence 40 --max-runs 1 \
    --log "$URL1" --quiet
[ "$(sql "SELECT COUNT(*) FROM information_schema.columns WHERE table_schema='eggembt_test' AND table_name='eggembt_runs' AND column_name='note_truncated'")" = "1" ] \
    || fail "the writer did not add the version-2 column"
[ "$(sql "SELECT COUNT(*) FROM eggembt_test.eggembt_logs WHERE schema_version<>2")" = "0" ] \
    || fail "the writer did not stamp every log with schema version 2"
[ "$(sql "SELECT note_truncated FROM eggembt_test.eggembt_runs WHERE log_name='runs' ORDER BY seq DESC LIMIT 1")" = "0" ] \
    || fail "the migrated run column defaults to truncated"

begin database-future-schema
# DeepSeek V4.1 Flash: a database whose layout is newer than this binary
# knows is refused before a migration or a read touches it (v0.2.0). A reader
# must not discover an unknown column halfway through.
sql "UPDATE eggembt_test.eggembt_logs SET schema_version=3 WHERE name='runs'"
run 2 "$EGGEMBT" report "$MODEL" --log "$URL1" --no-color
has "uses database schema version 3; this eggembt supports up to 2 -- upgrade eggembt before reading it"
run 2 "$EGGEMBT" run "$MODEL" --simulate --quiescence 40 --max-runs 1 \
    --log "$URL1" --quiet
has "uses database schema version 3; this eggembt supports up to 2"
run 3 "$EGGEMBT" logs "$URL1" --no-color
has "uses database schema version 3; this eggembt supports up to 2"
run 3 "$EGGEMBT" logs "$URL1" --transitions --no-color
has "uses database schema version 3; this eggembt supports up to 2"
sql "UPDATE eggembt_test.eggembt_logs SET schema_version=2 WHERE name='runs'"
run 0 "$EGGEMBT" report "$MODEL" --log "$URL1" --no-color
has "runs replayed"

begin database-compare
run 0 "$EGGEMBT" campaign "$MODEL" --simulate --seed 7 --quiescence 40 --max-runs 3 \
    --log "$URL2" --quiet
run 0 "$EGGEMBT" compare "$MODEL" "$URL1" "$URL2" --no-color
has "Overlap" && has "campaigns as a whole"

begin database-reuse
run 0 "$EGGEMBT" run "$MODEL" --simulate --seed 5 --quiescence 40 --max-runs 1 \
    --previous "$MODEL" --reuse-log "$URL2" --no-color
has "Reusing pheromones from mariadb://root@localhost/eggembt_test/runs-two?socket=$SOCK"

begin database-password-is-redacted
run 0 "$EGGEMBT" run "$MODEL" --simulate --seed 3 --quiescence 40 --max-runs 1 \
    --log "$SECRET" --no-color
hasnt "s3cret"
run 0 "$EGGEMBT" report "$MODEL" --log "$SECRET" --no-color
has "mariadb://eggembt@localhost/eggembt_test/secret?socket=$SOCK" && hasnt "s3cret"

begin database-fresh-log
# A log name that was never stored is an empty log for `run`, not an error:
# the writer creates it. `report` says clearly that it does not exist.
FRESH="mariadb://root@localhost/eggembt_fresh/new?socket=$SOCK"
run 0 "$EGGEMBT" run "$MODEL" --simulate --seed 3 --quiescence 40 --max-runs 1 \
    --log "$FRESH" --no-color
has "Runs  1 recorded"
run 2 "$EGGEMBT" report "$MODEL" --log "mariadb://root@localhost/eggembt_fresh/never?socket=$SOCK" --no-color
has "no run log named \"never\""

begin database-logs
# DeepSeek V4.1 Flash: the maintenance listing (v0.1.3 item 1.2). The URL may
# name a log to narrow the listing; without one every named log is shown.
run 0 "$EGGEMBT" logs "$BASE?socket=$SOCK" --json "$TMP/logs.json" --no-color
has "Run logs" && has "runs" && has "runs-two" && has "run(s)"
grep -q '"name":"runs"' "$TMP/logs.json" || fail "the JSON listing has no runs log"
grep -q '"graph":' "$TMP/logs.json" || fail "the JSON listing has no graph fingerprint"
run 0 "$EGGEMBT" logs "$URL1" --no-color
has "Run logs" && has "1 log(s)" && has "runs"
run 0 "$EGGEMBT" logs "$SECRET" --no-color
has "secret" && hasnt "s3cret"
run 2 "$EGGEMBT" logs "$BASE/never?socket=$SOCK" --no-color
has "no run log named \"never\""
run 2 "$EGGEMBT" logs "$MODEL" --no-color
has "mariadb://"

begin database-logs-delete
# Deletion needs an explicitly named log; the implicit "default" is refused.
# The runs leave with the log through ON DELETE CASCADE.
RETIRED="mariadb://root@localhost/eggembt_test/retired?socket=$SOCK"
run 0 "$EGGEMBT" run "$MODEL" --simulate --seed 3 --quiescence 40 --max-runs 1 \
    --log "$RETIRED" --quiet
[ "$(sql "SELECT COUNT(*) FROM eggembt_test.eggembt_runs WHERE log_name='retired'")" -ge 1 ] \
    || fail "the retired log has no runs to cascade"
run 2 "$EGGEMBT" logs "$BASE?socket=$SOCK" --delete --no-color
has "name it in the URL"
run 2 "$EGGEMBT" logs "$RETIRED" --dry-run --no-color
has "--dry-run needs --delete"
run 2 "$EGGEMBT" logs "mariadb://root@localhost/eggembt_test/absent?socket=$SOCK" --delete --no-color
has "no run log named \"absent\""
# DeepSeek V4.1 Flash: a dry run reports the log and its run count and leaves
# the rows alone (v0.2.0).
run 0 "$EGGEMBT" logs "$RETIRED" --delete --dry-run --json "$TMP/dry-run.json" --no-color
has "Would delete run log" && has "retired"
[ "$(sql "SELECT COUNT(*) FROM eggembt_test.eggembt_logs WHERE name='retired'")" = "1" ] \
    || fail "the dry run deleted the log row"
[ "$(sql "SELECT COUNT(*) FROM eggembt_test.eggembt_runs WHERE log_name='retired'")" -ge 1 ] \
    || fail "the dry run deleted the runs"
grep -q '"dry_run":true' "$TMP/dry-run.json" || fail "the dry-run JSON has no dry_run flag"
grep -q '"runs":' "$TMP/dry-run.json" || fail "the dry-run JSON has no run count"
run 0 "$EGGEMBT" logs "$RETIRED" --delete --json "$TMP/deleted.json" --no-color
has "Deleted run log" && has "retired"
[ "$(sql "SELECT COUNT(*) FROM eggembt_test.eggembt_logs WHERE name='retired'")" = "0" ] \
    || fail "the log row was not deleted"
[ "$(sql "SELECT COUNT(*) FROM eggembt_test.eggembt_runs WHERE log_name='retired'")" = "0" ] \
    || fail "the runs were not deleted with the log"
[ "$(sql "SELECT COUNT(*) FROM eggembt_test.eggembt_transitions WHERE log_name='retired'")" = "0" ] \
    || fail "the transition statistics were not deleted with the log"
[ "$(sql "SELECT COUNT(*) FROM eggembt_test.eggembt_sessions WHERE log_name='retired'")" = "0" ] \
    || fail "the session rows were not deleted with the log"
grep -q '"deleted":"retired"' "$TMP/deleted.json" || fail "the deletion JSON has no deleted log"
run 2 "$EGGEMBT" report "$MODEL" --log "$RETIRED" --no-color
has "no run log named \"retired\""

begin database-wrong-model
run 2 "$EGGEMBT" run "$OTHER_MODEL" --simulate --quiescence 40 --max-runs 1 \
    --log "$URL1" --no-color
has "belongs to a different model; use another log"

begin database-errors
run 2 "$EGGEMBT" report "$MODEL" --log "mariadb://host" --no-color
has "invalid run log URL"
run 2 "$EGGEMBT" report "$MODEL" --log "mariadb://root@localhost/eggembt_test/runs?socket=$TMP/absent.sock" --no-color
has "cannot connect to MariaDB"

echo
echo "$TESTS tests, $FAILS failure(s)"
[ "$FAILS" -eq 0 ]
