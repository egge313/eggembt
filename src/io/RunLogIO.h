// JSON-lines run log: one header line, then one line per finished run.
//
//   {"type":"header","format":"eggembt-runlog","version":1,"graph":"<fingerprint>"}
//   {"type":"session","attempt":1,"time":"2026-12-07T10:11:12Z","tool":"v0.2.0","quiescence_ms":500,"command":"..."}
//   {"type":"run","attempt":1,"initial":"start","steps":["open_cmd",...],"outcome":"completed", ...}
//   {"type":"run","attempt":1,"initial":"start","steps":[],"events":[{"kind":"stimulated","label":"door.open","t":12},...],...}
//
// "steps" holds the transition ids of a path run; "events" holds the live
// events of an event run (see engine/RunLog.h).
//
// A "session" line starts an attempt (one campaign invocation that appends to
// the log), and every run names its attempt.  Attempts are file-local,
// oldest first.  A run log written before this marker has no session lines
// and no attempt fields; its runs are attempt 1, so an old file and a
// concatenation of old files stay readable (each second header starts a new
// attempt).  `report --attempt N` replays one attempt; without the option
// every attempt is replayed.
//
// Runs are appended and flushed to the operating system as each run ends, so a
// crash of the SUT (or of the tester) loses at most the run in progress. The
// reader tolerates a truncated last line, which is what an interrupted append
// leaves, and the writer cuts such a fragment off before appending. The header
// ties the file to a model (see graphFingerprint); the writer refuses to append
// to a log of a different model.
#pragma once

#include "engine/RunLog.h"

#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace pn {

class MariaDb;

// DeepSeek V4.1 Flash: one attempt (session) in a run log (v0.1.8 item 1).
// `id` is file-local and counts from 1 in reading order; `runs` is the number
// of run records assigned to it.  The start time, tool, and command are
// empty for an attempt synthesised for an old log, which had no session line.
struct RunLogAttempt {
    unsigned long long id = 0;
    std::string started;   // ISO-8601 UTC, or empty
    std::string tool;
    std::string command;
    // DeepSeek V4.1 Flash: the campaign's quiescence timer, 0 when an old
    // session line did not record it. The report compares the measured
    // intervals against it (journal §59).
    unsigned long long quiescenceMs = 0;
    std::size_t runs = 0;
};

struct RunLogContents {
    std::string fingerprint;
    std::vector<PersistedRun> runs;
    std::vector<RunLogAttempt> attempts;
    std::vector<std::string> warnings;  // e.g. "line 7: ignored truncated last line"
};

struct RunLogReadResult {
    bool ok = false;
    // DeepSeek V4.1 Flash: the log does not exist yet (a missing file, an
    // empty file, or a name never stored in the database). `run --log` creates
    // it; every other command reports the error (v0.1.2 item 3).
    bool missing = false;
    std::string error;
    RunLogContents contents;
};

// Reads a JSON-lines file, or -- for a `mariadb://` path -- the named log in
// the database (v0.1.2 item 3). Both backends return the same contents.
RunLogReadResult readRunLog(const std::string &path);

// DeepSeek V4.1 Flash: database maintenance (v0.1.3 item 1.2). A URL that
// names a log in its path limits the listing to it; `--delete` requires such
// an explicit name, so the implicit "default" can never be destroyed by a
// typo. Both helpers only speak to a `mariadb://` URL. `dryRun` makes the
// delete path stop after the lookup and the run count (v0.2.0).
struct RunLogInfo {
    std::string name;
    std::string graph;
    std::string createdAt;
    unsigned long long runs = 0;
};

struct RunLogListResult {
    bool ok = false;
    // The schema has not been created in this database: there are no logs yet,
    // which is an empty list, not an error.
    bool schemaMissing = false;
    std::string error;
    std::vector<RunLogInfo> logs;
};

RunLogListResult listRunLogs(const std::string &path);

struct RunLogDeleteResult {
    bool ok = false;
    bool missing = false;  // no such log (or no schema yet)
    std::string error;
    unsigned long long runs = 0;
};

RunLogDeleteResult deleteRunLog(const std::string &path, bool dryRun = false);

// DeepSeek V4.1 Flash: the transition statistics the database aggregates per
// run (v0.1.4 item 5). The URL's log, when named, limits the query; without
// one the rows of every log in the database are summed. A missing schema is
// an empty result, not an error.
struct TransitionStat {
    std::string transition;
    unsigned long long visits = 0;
    // The event-to-event upper bound (v0.1.4 item 5).
    unsigned long long measured = 0;
    unsigned long long totalMs = 0;
    unsigned long long minMs = 0;
    unsigned long long maxMs = 0;
    // DeepSeek V4.1 Flash: the distribution of the same intervals (v0.2.5),
    // nearest-rank percentiles. A mean hides a bimodal latency; p50/p90/p99
    // show whether a long wait is typical or a tail. 0 when `measured` is 0.
    unsigned long long p50Ms = 0;
    unsigned long long p90Ms = 0;
    unsigned long long p99Ms = 0;
    // DeepSeek V4.1 Flash: the split intervals (v0.1.5 item 1). Each has its
    // own count because not every visit has an input or a local clock.
    unsigned long long inputMeasured = 0;
    unsigned long long inputTotalMs = 0;
    unsigned long long inputMinMs = 0;
    unsigned long long inputMaxMs = 0;
    unsigned long long endMeasured = 0;
    unsigned long long endTotalMs = 0;
    unsigned long long endMinMs = 0;
    unsigned long long endMaxMs = 0;
};

struct TransitionStatsResult {
    bool ok = false;
    bool schemaMissing = false;
    std::string error;
    std::vector<TransitionStat> stats;
};

// DeepSeek V4.1 Flash: a start-time window for transition statistics
// (v0.2.6, TODO.md item 2). A run carries no timestamp of its own, so the
// window selects whole attempts by the UTC start recorded on the session
// line. That is the natural granularity of a weekly report, and it avoids a
// per-run field that old logs could not carry. A date-only bound covers the
// whole day: --since YYYY-MM-DD starts at 00:00:00 and --until ends at
// 23:59:59. Undated runs (old logs without a session line) are excluded while
// a window is active; the count says how many, so the exclusion is visible.
struct RunLogWindow {
    std::string since;  // normalized YYYY-MM-DDTHH:MM:SS, empty = open
    std::string until;  // same, empty = open
    bool active() const { return !since.empty() || !until.empty(); }
};

struct RunLogWindowCut {
    std::size_t kept = 0;
    std::size_t outside = 0;
    std::size_t undated = 0;
};

// Parses one or both bounds; empty text leaves that side open. A bad date, or
// a since after the until, fills `error` and returns false.
bool parseRunLogWindow(const std::string &since, const std::string &until,
                       RunLogWindow *window, std::string *error);

// Keeps the runs whose attempt started inside the window. `attempts` is the
// log's own attempt table; a run whose attempt has no start is undated. The
// cut counts are filled when `cut` is not null. An inactive window keeps
// every run and reports all of them as kept.
std::vector<PersistedRun> filterRunsByWindow(const std::vector<PersistedRun> &runs,
                                             const std::vector<RunLogAttempt> &attempts,
                                             const RunLogWindow &window,
                                             RunLogWindowCut *cut = nullptr);

// DeepSeek V4.1 Flash: whether a campaign's measured intervals fit inside the
// quiescence timer it ran with (journal §59). One entry per attempt that
// recorded a timer and has at least one measured interval. The maximum prefers
// the tester-clock end-to-end interval and falls back to the event-to-event
// upper bound for logs written before the split existed. `exceeds()` is the
// warning condition: a silence longer than the timer can be a false
// quiescence.
struct QuiescenceCheck {
    unsigned long long attempt = 0;
    unsigned long long quiescenceMs = 0;
    unsigned long long maxIntervalMs = 0;
    std::string transition;
    std::string interval;  // "end-to-end" or "event-to-event"
    bool measured = false;

    bool exceeds() const { return measured && maxIntervalMs > quiescenceMs; }
};

// `onlyAttempt` = 0 checks every attempt; otherwise only that one.
std::vector<QuiescenceCheck> quiescenceChecks(const RunLogContents &contents,
                                              unsigned long long onlyAttempt = 0);

TransitionStatsResult listTransitionStats(const std::string &path,
                                          const RunLogWindow &window = RunLogWindow{},
                                          RunLogWindowCut *cut = nullptr);

// DeepSeek V4.1 Flash: the same aggregation over runs already read from a
// file or a database (v0.1.5 item 1). `report MODEL --log FILE --transitions`
// uses it, so file users get the table without MariaDB, and a test can
// compare both paths on the same runs.
TransitionStatsResult transitionStatsFromRuns(const std::vector<PersistedRun> &runs);

// DeepSeek V4.1 Flash: what a session line records about the campaign that
// opens the log (v0.1.8 item 1).  The command line is the same redacted text
// the campaign log keeps; the tool is the product version.
struct RunLogSession {
    std::string command;
    std::string tool;
    // The campaign's quiescence timer, 0 when the caller does not record one.
    unsigned long long quiescenceMs = 0;
};

class RunLogWriter {
public:
    RunLogWriter();
    ~RunLogWriter();

    // Creates the log with a header, or validates the header of an existing
    // log and appends to it. A file is created on disk; a `mariadb://` path
    // creates the schema and the named log in its database.  Every open
    // starts a new attempt: a session line is appended (or a session row is
    // inserted), and the runs that follow carry its number.
    bool open(const std::string &path, const std::string &fingerprint,
              const RunLogSession &session, std::string *error);
    // The same without campaign metadata, for callers that only need a log.
    bool open(const std::string &path, const std::string &fingerprint, std::string *error);
    bool append(const PersistedRun &run, std::string *error);  // one run, flushed
    void close();
    bool isOpen() const;
    unsigned long long attempt() const { return attempt_; }

private:
    bool openFile(const std::string &path, const std::string &fingerprint,
                  const RunLogSession &session, std::string *error);
    bool openDatabase(const std::string &path, const std::string &fingerprint,
                      const RunLogSession &session, std::string *error);

    std::ofstream file_;
    std::unique_ptr<MariaDb> db_;
    std::string dbLogName_;
    std::string dbDisplay_;
    unsigned long long dbNextSeq_ = 0;
    unsigned long long attempt_ = 0;
};

}  // namespace pn
