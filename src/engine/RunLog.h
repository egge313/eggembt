// Persistent form of a run, and replay of persisted runs into a CoverageDb.
//
// Runs are stored from a *named initial marking*, never by StateId/EdgeId:
// those depend on the order in which the lazy graph happened to be expanded
// and mean nothing in the next session. Two forms exist:
//   * path runs: the exact transition ids fired (model simulations, fully
//     determined runs);
//   * event runs: the live events of the SUT as the plug-in reported them.
//     Replay feeds them through a BeliefTracker again, so the ambiguity
//     handling (definite vs. ambiguous coverage) is reproduced exactly.
// Replaying against a (possibly fresh) graph rebuilds all coverage,
// backtraces and counters, and tells you when a model change has made a
// trace incompatible.
//
// This header is Qt-free; the JSON-lines file format lives in io/RunLogIO.
#pragma once

#include "engine/BeliefTracker.h"
#include "engine/CoverageDb.h"
#include "engine/Events.h"
#include "model/Temporal.h"  // DeepSeek V4.1 Flash: v0.3.7 temporal properties

#include <cstdint>
#include <string>
#include <vector>

namespace pn {

// DeepSeek V4.1 Flash: one certainly credited transition visit in the form
// the run log keeps it (v0.1.4 item 5). A transition id is portable across
// graphs; the duration is the event interval described at TransitionTiming.
struct PersistedTransitionTiming {
    std::string transition;
    std::uint64_t durationMs = 0;       // event-to-event upper bound
    bool measured = false;
    // DeepSeek V4.1 Flash: the split intervals (v0.1.5 item 1). Input-to-output
    // runs on the agent's clock; end-to-end on the tester's clock.
    std::uint64_t inputToOutputMs = 0;
    bool inputToOutputMeasured = false;
    std::uint64_t endToEndMs = 0;
    bool endToEndMeasured = false;
};

struct PersistedRun {
    std::string initialMarking;             // name in net.initialMarkings
    std::vector<std::string> transitions;   // path run: transition ids, in firing order
    std::vector<SutEvent> events;           // event run: live events (then `transitions` is empty)
    // DeepSeek V4.1 Flash: the file-local attempt (campaign invocation) this
    // run belongs to (v0.1.8 item 1). The reader assigns it; 0 means the
    // record did not name one, and an old log without markers becomes
    // attempt 1. The writer stamps its own attempt, so a run built by a
    // session does not need to set it.
    std::uint64_t attempt = 0;
    RunOutcome outcome = RunOutcome::Completed;
    // DeepSeek V4.1 Flash: the run ended at a usage cap (v0.2.8, TODO.md item
    // 11). An old log has no such key and reads as an ordinary run.
    bool usageCap = false;
    // DeepSeek V4.1 Flash: the first error marking or error transition the run
    // reached (v0.2.9, TODO.md item 7). An old log has no such key.
    FirstError firstError;
    std::string detail;
    std::string note;
    std::vector<DumpRecord> dumps;          // ascending stepIndex (steps of a path run, events of an event run)
    // DeepSeek V4.1 Flash: one record per certainly credited transition visit,
    // in firing order (v0.1.4 item 5). Path replays and old logs may have
    // none; the database aggregates what is present.
    std::vector<PersistedTransitionTiming> timings;

    // GLM-5.3-Flash: the crash entry ("t:<id>" / "m:<name>") this run's
    // spontaneous death was attributed to, when the outcome is sut_crashed
    // (empty otherwise). The recording alone cannot re-derive it -- the
    // belief at the death is not recorded -- so it travels with the run for
    // the rebuild's parity.
    std::string crashAttribution;

    // DeepSeek V4.1 Flash: the structured death category of a spontaneous
    // crash (v0.1.5 item 3), e.g. "segfault". It travels with the run so a
    // report from the log can group crashes without parsing the label.
    std::string crashKind;

    // GLM-5.3-Flash: the crash attempts this run counted, as their entry keys
    // in counting order. The settle timing of the recorded steps cannot be
    // replayed (which credits the final settle adds after a death is not in
    // the recording), so the trail itself travels with the run.
    std::vector<std::string> crashAttempts;

    // GLM-5.3-Flash: the command hooks this run executed, in firing order.
    // They travel with the run so the report shows the evidence of every
    // data check after a restore; the commands are NOT re-executed when the
    // recording is restored or replayed.
    std::vector<HookRecord> hooks;

    // DeepSeek V4.1 Flash: the temporal properties' verdicts (v0.3.7, TODO.md
    // item T17). An older log has no such key and replays without verdicts.
    std::vector<TemporalResult> temporal;
};

const char *toString(RunOutcome o);
bool parseOutcome(const std::string &s, RunOutcome &out);  // "open" is not accepted
const char *toString(DumpMode m);
bool parseDumpMode(const std::string &s, DumpMode &out);
// DeepSeek V4.1 Flash: the kind of an error site (v0.2.9, TODO.md item 7).
const char *toString(ErrorSiteKind kind);
bool parseErrorSiteKind(const std::string &s, ErrorSiteKind &out);

// Converts a finished run. The initial state must equal one of the net's named
// initial markings; otherwise initialMarking is left empty (and replay fails).
PersistedRun toPersisted(const ReachabilityGraph &rg, const RunRecord &run);

struct ReplayResult {
    bool ok = false;
    std::string error;    // set when !ok
    RunId run = kNoRun;   // id of the replayed run in the db when ok
};

// Replays `pr` into `db`, expanding the lazy graph `rg` as needed (`db` must
// have been built on the same `rg`). The whole run is validated first; if any
// step is unknown or not enabled, or an event run hits a deviation or deadlock
// before its last event, nothing is recorded.
//
// For event runs, `config` should be the TrackerConfig the run was recorded
// with. A different livelock timeout changes where a Livelock verdict would
// appear, but never the coverage: a run recorded as ending in a livelock
// replays fine with detection switched off.
ReplayResult replay(CoverageDb &db, ReachabilityGraph &rg, const PersistedRun &pr,
                    const TrackerConfig &config = {});

}  // namespace pn
