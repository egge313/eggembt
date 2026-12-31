// The test session: ties the model, the live SUT and all the guidance together.
//
// A Session owns the reachability graph, the merged coverage, the belief
// tracker, the suggester, the ant colony and the event queue, and drives a
// plug-in through test runs on ONE thread (the caller's). The plug-in's events
// reach it asynchronously through the queue.
//
// ONE RUN, repeated until nothing is left to cover:
//   1. start the SUT in an initial marking
//   2. wait briefly for events, then feed every queued event to the tracker
//   3. react to what the tracker says: a deviation, quiescence or run-time
//      livelock ends the run (optionally with a post-mortem); entering an error
//      marking or certainly stepping an error transition takes a post-mortem
//      if its settings ask for one and its budget (max_dumps) allows, and a
//      Crash ends the run (GLM-5.3-Flash); certainly entering an intentional
//      ("good") target marking ends the run -- and the campaign
//   4. if something changed: let the ants walk, ask the suggester, and send the
//      suggested input; while an input is in flight (sent, not yet reported
//      back as a Stimulated event) no second input is sent
//   5. stop when the suggester says Done or Stuck and the SUT has settled, when
//      the run is too long, or when the SUT or plug-in misbehaves (Aborted)
//
// "SETTLED" matters: Done and Stuck end a run only if the model expects no
// further output. If outputs are still possible the Session keeps listening,
// because the SUT may be busy: that is how a run-time livelock gets noticed
// (events keep coming without progress) and how a SUT that fell silent when it
// owed an output gets noticed (the plug-in's Quiescent event is a deviation).
//
// WHAT IS PERSISTED. After every run the `runSink` gets the run as a
// PersistedRun (events with capture timestamps, dumps, outcome); append it to a
// run log. restore() replays such runs into a fresh session, so coverage,
// target phases and dump budgets continue where the last session stopped.
//
// Not thread-safe, except requestStop().
#pragma once

#include <sys/types.h>  // GLM-5.3-Flash: pid_t of the asynchronous hook children

#include <map>

#include "engine/AntColony.h"
#include "engine/BeliefTracker.h"
#include "engine/CoverageDb.h"
#include "engine/EventQueue.h"
#include "engine/LivelockAnalysis.h"
#include "engine/ReachabilityGraph.h"
#include "engine/RunLog.h"
#include "engine/Suggester.h"
#include "engine/SutPlugin.h"
#include "engine/TSuffix.h"
#include "engine/TargetBoard.h"
#include "engine/TemporalMonitor.h"  // DeepSeek V4.1 Flash: v0.3.7 temporal properties

#include <atomic>
#include <chrono>
#include <functional>
#include <optional>  // DeepSeek V4.1 Flash: strategy overrides
#include <string>
#include <vector>

namespace pn {

// What to do about faults that are not error markings of the model.
struct DumpPolicy {
    DumpMode onDeviation = DumpMode::None;
    DumpMode onQuiescence = DumpMode::None;
    DumpMode onLivelock = DumpMode::None;
};

struct RunReport;

struct SessionConfig {
    GenerationLimits graph;
    CoverageConfig coverage;
    TrackerConfig tracker;       // run-time livelock timeout lives here
    SuggesterConfig suggester;
    AntConfig ants;
    TargetPolicies targets;      // deadlock / livelock policies; copied into suggester and ants

    bool useAnts = true;
    std::size_t antIterationsPerSuggestion = 1;

    // Explore the whole model first (up to the graph limits) and run the static
    // livelock analysis; its certain findings become livelock targets.
    bool analyzeModel = true;
    LivelockOptions livelock;

    DumpPolicy dumps;
    PluginRunOptions plugin;     // quiescence timeout, passed to the plug-in

    // DeepSeek V4.1 Flash: hold synchronized events (doku section 19). The model
    // opts in per transition ("sync": true) and this switch opts in per
    // campaign; both must agree, and the plug-in must offer the eventAcks
    // capability, or the run says why it stays unsynchronized.
    bool syncEvents = false;

    // GLM-5.3-Flash: command hooks (the "command" key of the JSON, doku
    // section 18). hookTimeoutSeconds bounds a SYNCHRONOUS hook: a child
    // still running after it is killed and its execution counts as failed.
    // logPath, when set, is handed to every hook as EGGEMBT_LOG (the path of the
    // open run log), so a hook can append to what the session records.
    std::uint32_t hookTimeoutSeconds = 60;
    std::string logPath;

    std::vector<std::size_t> initialMarkings;  // indices to cycle through; empty: all of them

    std::size_t maxRuns = 100;
    std::size_t maxEventsPerRun = 10000;
    // DeepSeek V4.1 Flash (T4, v0.3.3): the campaign's marking cap. It counts
    // NEW markings credited during this campaign and stops after the run that
    // crosses the cap; 0 means no cap. This is not GenerationLimits::maxStates,
    // which bounds the reachability graph.
    std::size_t maxMarkings = 0;
    // DeepSeek V4.1 Flash: a wall-clock budget for the whole campaign (doku
    // section 27). 0 means no limit. The deadline is checked between runs and
    // during a run's loop; a run cut short ends as Completed with
    // budgetReached set, and the campaign's stopReason becomes "time budget
    // reached". A budget is planning advice, not a fault: the exit code stays
    // that of an ordinary campaign.
    std::chrono::milliseconds timeBudget{0};
    std::size_t maxConsecutiveAborts = 3;
    std::size_t eventQueueCapacity = 65536;

    // DeepSeek V4.1 Flash: the testing strategy (doku section 27). The model
    // may declare one with "strategy" in the JSON; these optionals are the
    // command line's override (--goal-priority / --error-priority). Unset
    // means "as the model says" (whose default is Balanced/Balanced).
    std::optional<GoalPriority> goalPriority;
    std::optional<ErrorPriority> errorPriority;

    // DeepSeek V4.1 Flash: evaporate the pheromone at RUN boundaries instead
    // of at every suggestion (--evaporate-between-runs, doku section 27). A
    // long run makes many suggestions; per-suggestion aging decays a lesson
    // learned at one end of the run before the next run can use it. With this
    // on, the ants still walk at every suggestion, but both channels age once
    // per finished run.
    bool evaporateBetweenRuns = false;

    // DeepSeek V4.1 Flash: hunt the transitions the model marks "rare"
    // (--hunt-rare, doku section 30). Rare goals outrank everything else, an
    // enabled SUT-move rare transition is given its wait-for as a dwell, and
    // the campaign does not call itself coverage-complete while an unseen rare
    // transition still has attempts left. Off is the historical behaviour.
    bool huntRare = false;

    // DeepSeek V4.1 Flash (T20 lane C / T24 C.a): record per-property
    // residual coverage on real runs (--property-coverage). Off leaves the
    // monitor and every persisted field at the historical shape. The resolved
    // switch is copied to ants.propertyCoverage; setting either field is
    // enough for direct API callers.
    bool propertyCoverage = false;

    // DeepSeek V4.1 Flash (T28): let the suggester treat accepting temporal
    // product states as goals (--suggest-property-goals). Off is the
    // historical behaviour. The resolved switch is copied to
    // suggester.suggestPropertyGoals; setting either field is enough for
    // direct API callers.
    bool suggestPropertyGoals = false;

    // GLM-5.3-Flash: seed for the suggester's tie-breaks. 0 (the default)
    // keeps the fully deterministic choice: among equally scored inputs the
    // more robust one wins, then the lower transition index. A non-zero seed
    // picks randomly -- but reproducibly -- among exactly equal candidates, so
    // campaigns with different seeds test in a different order while each
    // single campaign stays reproducible. (The ant colony is seeded
    // separately, with ants.seed / --ant-seed.)
    std::uint64_t selectionSeed = 0;

    // GLM-5.3-Flash: whether the catastrophe pheromones are priced by the way
    // in (see AntConfig::catastropheDeposit). The wall clock is the reasoning:
    // reaching a deeper error state costs more campaign time, so its way in
    // deserves harder repel. With false the deposit stays flat
    // (depositCatastrophe), e.g. when reaching speed is not the point or the
    // SUT's timing is dominated by something a run cannot measure. This is
    // also what --flat-catastrophe sets on the CLI. Independent of it, a run
    // whose way in crossed an "unpredictable" (human-operator) transition
    // deposits flat as well: the wall clock says nothing about a human's
    // reaction time.
    bool catastropheTimePricing = true;

    // GLM-5.3-Flash: how much of an earlier round's pheromone teaching a
    // continued campaign starts with, in percent (doku section 16). The run
    // log saves every round's runs; restoring them rebuilds their milestone
    // and catastrophe deposits -- and the (marking, T-suffix) pair deposits --
    // scaled by this factor (the merge of several rounds is unchanged: the
    // deposits accumulate as before). 50, the default, halves the inherited
    // knowledge: it is second-hand and may be stale, so a fresh round should
    // weigh what it learns itself higher and keep exploring. 100 keeps the
    // old full strength, 0 ignores the inherited teaching entirely. The
    // factor does not compound across rounds: the log stores recordings, not
    // pheromone state, so every continuation re-derives the knowledge at
    // log strength times this factor. Also what --restored-pheromones sets
    // on the CLI.
    unsigned restoredPheromonePercent = 50;

    // DeepSeek V4.1 Flash: let the rebuilt pheromone age while several runs are
    // merged (--evaporate-restored-pheromones). Before each restored run after
    // the first, the teaching already rebuilt from the earlier runs ages once
    // with the colony's ordinary rates. Deposits that lead into a MATURED
    // target -- a target, error, deadlock or livelock whose phase is Satisfied
    // (TargetPhase) -- are spared, because that finding has already reached its
    // visited-N criterion and its lesson should stay loud. Milestones are not
    // matured targets and age normally; a still-sought crash experiment is
    // Seeking, not Satisfied, so it ages too. The newest restored run enters at
    // full rebuilt strength. Off preserves the historical merge: no aging at
    // all between restored runs.
    bool evaporateRestoredPheromones = false;

    // DeepSeek V4.1 Flash: which pheromone channels a merge rebuilds (doku
    // section 44). Both true is the historical whole merge; --merge-good-only
    // leaves the bad channel (catastrophe repel) out, --merge-bad-only leaves
    // the good channel (milestone and seek attract) out. The channels are
    // rebuilt independently, so a campaign can, for instance, start with the
    // old crashes in mind but no old goals. The off-target region is derived
    // from the graph, not from the log, and is unaffected.
    bool restoreAttract = true;
    bool restoreRepel = true;

    // DeepSeek V4.1 Flash: the machine-readable outcome of --reuse-log, so a
    // CI job does not have to parse the console or the campaign note. It is a
    // type on SessionConfig but not a member: it is report provenance, not a
    // steering switch, and the session's config never changes after
    // construction.
    struct ReuseInfo {
        std::string log;
        std::size_t replayed = 0;
        std::size_t skipped = 0;
        std::size_t total = 0;
    };

    std::chrono::milliseconds poll{20};                  // longest idle wait for events per loop
    std::chrono::milliseconds idleTimeout{10000};        // no event while waiting: abort (0: never)
    std::chrono::milliseconds stimulusAckTimeout{5000};  // an input never reported back: abort (0: never)

    // Called with every finished run, e.g. to append it to a run log.
    std::function<void(const PersistedRun &)> runSink;
    // Called with the report of every finished run, e.g. to print progress.
    std::function<void(const RunReport &)> progress;
};

// DeepSeek V4.1 Flash: a "fixed" claim the SUT itself disproved. A
// spontaneous death is attributed to the transition of the last credited step
// (or to a crash prediction); when that transition carries a fixed claim, the
// crash is evidence that the bug is still there, and every report says so
// (doku section 46). The references are copied from the claim so the report
// still names the bug tracker entry after the model has moved on.
struct FixedDisproof {
    std::string transition;             // transition id
    std::string label;                  // its label, empty when it has none
    bool plain = false;                 // the claim was "fixed": true
    std::vector<std::string> references;  // the bug-tracker references, if any
};

struct RunReport {
    RunId id = kNoRun;
    RunOutcome outcome = RunOutcome::Aborted;
    std::string detail;
    // DeepSeek V4.1 Flash: the structured category of a spontaneous death
    // (v0.1.5 item 3), e.g. "segfault"; empty when the run did not die or the
    // agent did not classify it. `detail` keeps the human label.
    std::string crashKind;
    std::size_t events = 0;
    std::size_t stimuli = 0;                 // inputs sent
    std::size_t dumps = 0;                   // post-mortems collected
    std::vector<std::string> errorsReached;  // names of error markings the SUT was certainly in
    // DeepSeek V4.1 Flash: the first error marking or error transition this run
    // reached (v0.2.9, TODO.md item 7); the run may have continued afterwards.
    FirstError firstError;

    // DeepSeek V4.1 Flash: fixed claims this run's spontaneous crash disproved
    // (doku section 46). Empty for every ordinary run.
    std::vector<FixedDisproof> fixedDisproved;

    // DeepSeek V4.1 Flash: the temporal properties' verdicts (v0.3.7, TODO.md
    // item T17). Empty for a model without properties.
    std::vector<TemporalResult> temporal;

    // GLM-5.3-Flash: labels of milestone transitions the SUT certainly stepped
    // in this run (mirror of errorsReached; a milestone is a success, so the
    // reaction is positive pheromone instead of ending the run).
    std::vector<std::string> milestonesReached;

    std::vector<std::string> notes;          // e.g. "plug-in cannot snapshot: no dump taken"
    bool coverageDone = false;               // the suggester had nothing left to cover
    bool stuck = false;                      // goals remain but none reachable from here

    // GLM-5.3-Flash: name of the intentional ("good") target marking the run
    // ended in, if any. Reaching one certainly ends the campaign.
    std::string goodTarget;
    std::uint32_t newStates = 0;
    std::uint32_t newEdges = 0;
    // DeepSeek V4.1 Flash: wall-clock time of the run in milliseconds, with
    // sub-millisecond precision. A truncated whole millisecond would report
    // the fastest runs as 0 ms, and a seconds field as 0.0 s (v0.1.2 item 1).
    double durationMs = 0.0;
    // DeepSeek V4.1 Flash: the campaign's wall-clock budget ended this run
    // (the outcome is Completed; the campaign stops after it).
    bool budgetReached = false;
    // DeepSeek V4.1 Flash: the run ended at one of the experiment's own usage
    // caps (v0.2.8, TODO.md item 11) -- the event limit, or the campaign's
    // wall-clock budget. The console says "stopped" and the JSON records
    // `"termination": "usage-cap"`; the outcome stays Completed because a cap
    // is a boundary of the experiment, not a fault of the SUT.
    bool usageCap = false;
};

struct CampaignReport {
    std::vector<RunReport> runs;
    std::vector<std::string> warnings;  // problems with the model found by the static analysis
    bool complete = false;  // everything explored is covered and all targets are satisfied
    std::string stopReason;
    // DeepSeek V4.1 Flash: the campaign stopped at a usage cap (v0.2.8,
    // TODO.md item 11). `usageCapReason` is the short explanation used by the
    // console and JSON: "run limit reached", "time budget reached" or
    // "state limit reached". A state-limit cap can coexist with an otherwise
    // complete campaign, because it truncates the graph rather than a run.
    bool usageCap = false;
    std::string usageCapReason;
    // DeepSeek V4.1 Flash (T4, v0.3.3): the campaign's fresh markings and its
    // cap, so a report can say "marking limit reached" without reconstructing
    // the run list.
    std::size_t newMarkings = 0;
    std::size_t markingLimit = 0;
    CoverageSummary summary;
    // DeepSeek V4.1 Flash (T2, v0.3.1): the watched edge channels, empty
    // unless --edge-channel-saturation-detection named transitions. Filled
    // at the end of the campaign, so the report can name the capped edges.
    std::vector<AntColony::SaturationRow> saturation;
    // DeepSeek V4.1 Flash: wall-clock time of the whole campaign in
    // milliseconds, with sub-millisecond precision (v0.1.2 item 1).
    double wallMs = 0.0;
    // DeepSeek V4.1 Flash (T5, v0.3.3): user + system CPU time of the campaign
    // process, in milliseconds. Unlike wall time it is not inflated by a
    // loaded machine, so configurations can be compared across waves.
    double cpuMs = 0.0;
};

class Session {
public:
    explicit Session(const Net &net, SessionConfig config = {});
    ~Session();  // GLM-5.3-Flash: reaps the asynchronous hook children

    Session(const Session &) = delete;
    Session &operator=(const Session &) = delete;

    // Explores the model and runs the static livelock analysis (done once;
    // runCampaign does it automatically if config.analyzeModel is set). A model
    // whose initial marking lies inside a terminal cycle without a target marking
    // (a cyclic protocol that never declares an idle state as a target) is a livelock
    // by definition and leaves the suggester nowhere to go: this is reported in
    // warnings().
    const LivelockReport &analyzeModel();

    // Replays a recorded run so that coverage continues from it.
    ReplayResult restore(const PersistedRun &run);

    // DeepSeek V4.1 Flash: replay a run recorded against an earlier
    // specification version and rebuild only its pheromone teaching, not its
    // coverage (doku section 43). The run is replayed into a scratch coverage
    // database, so no state, edge, target phase or crash experiment of the
    // older campaign leaks into this one. A run that no longer fits the
    // specification returns !ok and teaches nothing.
    ReplayResult restorePheromones(const PersistedRun &run);

    // DeepSeek V4.1 Flash: erase the pheromone a set of transitions taught
    // (v0.2.5), after every restore and reuse has rebuilt the old teaching.
    // This is the post-fix step: the graph and the coverage stay, but the
    // path to and through the repaired site is re-learned instead of trusted.
    AntColony::EraseResult erasePheromones(const std::vector<TransitionIndex> &transitions);

    RunReport runOnce(ISutPlugin &plugin);
    CampaignReport runCampaign(ISutPlugin &plugin);

    // Thread-safe: ends the current run (Aborted) and the campaign.
    void requestStop() { stop_ = true; }

    const Net &net() const { return net_; }
    const ReachabilityGraph &graph() const { return rg_; }
    const CoverageDb &coverage() const { return db_; }
    const LivelockReport &staticReport() const { return static_; }
    bool modelAnalyzed() const { return analyzed_; }
    const std::vector<std::string> &warnings() const { return warnings_; }
    const AntColony &ants() const { return ants_; }
    // GLM-5.3-Flash: whether ant-colony guidance takes part in this session
    // (switched off with --no-ants or SessionConfig::useAnts = false).
    bool antsEnabled() const { return cfg_.useAnts; }

    // DeepSeek V4.1 Flash: is a rare transition still unseen and still within
    // its attempt budget? With --hunt-rare an otherwise complete campaign
    // keeps running while this is true (doku section 30).
    bool rareHuntPending() const
    {
        for (std::size_t t = 0; t < net_.transitions.size(); ++t)
            if (net_.transitions[t].rare && db_.transitionHits(static_cast<TransitionIndex>(t)) == 0
                && db_.rareAttempts(static_cast<TransitionIndex>(t)) < net_.transitions[t].rare->attempts)
                return true;
        return false;
    }

    // GLM-5.3-Flash: the configuration this session was built with, so the
    // report can say which switches steered the campaign (target policies,
    // post-mortem switches, coverage threshold, ...). Read-only; the Session
    // never changes its config after construction.
    const SessionConfig &config() const { return cfg_; }

private:
    // DeepSeek V4.1 Flash: choose among the model's initial markings, taking
    // the plug-in's advertised capability into account (doku section 41).
    std::optional<std::size_t> pickInitialMarking(const PluginCapabilities &caps, std::string *error);

    // GLM-5.3-Flash: after a successful replay, rebuild from the recording the
    // pheromones the live run would have left behind (see Session::restore).
    // DeepSeek V4.1 Flash (T27 C.c): restore() also reconstructs the real-run
    // (edge, residual) coverage counts; restorePheromones() keeps the main
    // coverage untouched, so its rebuild leaves those counts alone.
    void rebuildPheromones(const PersistedRun &run, const RunRecord &rec,
                           bool rebuildPropertyCoverage = true);

    // GLM-5.3-Flash: after a successful replay, continue the crash experiments
    // with what the run's carried trail and attribution say (see
    // Session::restore). Runs before the pheromone rebuild, whose seek-vs-
    // catastrophe choice reads the entry statuses this settles.
    void rebuildCrashExperiment(const PersistedRun &run);

    Net net_;
    SessionConfig cfg_;
    // DeepSeek V4.1 Flash: the current campaign's wall-clock deadline. Set by
    // runCampaign (or by a direct runOnce with a configured budget) and cleared
    // when that call returns.
    std::optional<std::chrono::steady_clock::time_point> deadline_;
    ReachabilityGraph rg_;
    TemporalMonitor temporal_;
    CoverageDb db_;
    BeliefTracker tracker_;
    Suggester suggester_;
    AntColony ants_;
    EventQueue queue_;

    // GLM-5.3-Flash: the live run's T-suffix cascade (doku section 16). Its
    // length comes from the ant configuration at construction; it is reset at
    // every run's begin and advanced with every definite step the tracker
    // credits. The pair deposits and the suggester's pair consults read it;
    // the restore's rebuild walks its own copy over the recorded steps.
    TraceCascade run_;
    // DeepSeek V4.1 Flash (T23): the live run's property residual context,
    // initialized from the aligned initial residuals and the start marking at
    // every run. It advances on every credited step target, including a
    // prelude/interlude step; the property pair store and the suggester's
    // property pair consult read its normalized tuple.
    PropertyResidualContext runResiduals_;

    LivelockReport static_;
    std::vector<std::string> warnings_;
    bool analyzed_ = false;
    std::atomic<bool> stop_{false};
    std::size_t runCounter_ = 0;
    // DeepSeek V4.1 Flash: how many earlier-version runs have contributed
    // pheromone in this session (restorePheromones), so merge-time aging can
    // treat the first one as the baseline and age between the rest.
    std::size_t pheromoneRestores_ = 0;

    // GLM-5.3-Flash: command hooks (doku section 18). hooksFired_ counts the
    // executions per transition over the WHOLE campaign (a hook's "times"
    // budget); hookChildren_ collects the asynchronous children so they are
    // reaped -- never killed -- at destruction.
    std::map<TransitionIndex, std::uint32_t> hooksFired_;
    std::vector<pid_t> hookChildren_;

    // DeepSeek V4.1 Flash: the labels of the model's synchronized transitions
    // (doku section 19), and whether the "the plug-in cannot acknowledge"
    // note was already given in this campaign.
    std::vector<std::string> syncLabels_;
    bool syncNoteGiven_ = false;
};

}  // namespace pn
