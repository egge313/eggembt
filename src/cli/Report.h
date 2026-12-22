// What the command-line tool prints and writes about a model and its coverage.
#pragma once

#include "cli/Console.h"
#include "engine/Json.h"
#include "engine/OverlapAnalysis.h"
#include "engine/Session.h"
#include "io/RunLogIO.h"
#include "model/NetDiff.h"

#include <optional>
#include <string>
#include <vector>

namespace cli {

// "closed:1, open:2" (places without tokens are left out; "(empty)" if none).
std::string formatMarking(const pn::Net &net, const pn::Marking &marking);

// DeepSeek V4.1 Flash: " (specification 1.2, SUT 3.4)" from the model's
// optional version fields (doku section 42); empty when neither is declared.
std::string modelVersionSuffix(const pn::Net &net);

// DeepSeek V4.1 Flash: what changed between two specification versions (doku
// section 43), for `eggembt diff` and for the comparison `run --previous`
// prints before it reuses the older campaign's pheromone.
void printNetDiff(const Console &con, const pn::NetDiff &diff);
pn::JsonValue netDiffJson(const pn::NetDiff &diff);

// Coverage figures, what is still uncovered, the error markings with their
// hit/dump budgets, and the findings of all recorded runs. The coverage block
// also shows the cumulative first-visit curve at a few equal run counts, so a
// campaign cannot hide a throughput difference behind a larger run count.
void printCoverage(const Console &con, const pn::Net &net, const pn::CoverageDb &db);
void printRunsAndFindings(const Console &con, const pn::CoverageDb &db);

// DeepSeek V4.1 Flash: the static findings of the specification and whether
// the SUT ever hit them (v0.2.9, TODO.md item 9). A deadlock in the model is
// a target even when the SUT never deadlocks; every certain terminal cycle
// is a livelock target even when no run traversed it. The status uses the
// session's target policies.
void printSpecificationFindings(const Console &con, const pn::Session &session);
pn::JsonValue specificationFindingsJson(const pn::Session &session);

// DeepSeek V4.1 Flash: the fixed claims a spontaneous crash disproved (doku
// section 46). The run records carry the crash attribution, so a report
// re-derives the disproofs from the log without any extra persistence.
void printFixedDisproofs(const Console &con, const pn::Net &net, const pn::CoverageDb &db);
pn::JsonValue fixedDisproofsJson(const pn::Net &net, const pn::CoverageDb &db);

// GLM-5.3-Flash: the crash predictions of the model and their reproduction
// experiments (engine/CrashCredibility.h) -- one row per entry: the crash
// site, its prediction, where its experiment stands, and its post-mortem
// budget. Prints nothing when there are no entries at all.
void printCrashPredictions(const Console &con, const pn::CoverageDb &db);
// GLM-5.3-Flash: the command hooks the runs executed (doku section 18); no
// block when no run executed one.
void printHookRuns(const Console &con, const pn::CoverageDb &db);

// GLM-5.3-Flash: for every definitely covered transition, the chain of moves
// that led into its first definite visit (doku section 12, item 2 -- the
// GUI half of the item, closed as a textual report).
void printBacktraces(const Console &con, const pn::Net &net, const pn::ReachabilityGraph &rg,
                     const pn::CoverageDb &db);

// GLM-5.3-Flash: wall-clock time of a campaign (total, mean and longest run,
// SUT events per second) -- the second goodness criterion next to coverage,
// and the one that tells seeds apart.
void printTime(const Console &con, const pn::CampaignReport &report, bool campaign = true);

// GLM-5.3-Flash: how much the runs of a campaign overlap, as mean pairwise
// Jaccard indices (one line) -- "overlap 40%" means two runs share less than
// half of what they cover, i.e. the steering explored more than it repeated.
void printOverlap(const Console &con, const pn::OverlapMatrix &m);

// DeepSeek V4.1 Flash: per-transition visit and timing statistics (v0.1.4
// item 5; the split intervals are v0.1.5 item 1). The same table serves the
// MariaDB `logs --transitions` query and `report --log FILE --transitions`,
// so the two paths cannot drift. `context` is the log display name.
void printTransitionStats(const Console &con, const pn::TransitionStatsResult &stats,
                          const std::string &context);
pn::JsonValue transitionStatsJson(const pn::TransitionStatsResult &stats);

// DeepSeek V4.1 Flash: the --since/--until cut, shown before the table so a
// reader knows which attempts the numbers describe (v0.2.6, TODO.md item 2).
// The line names the window, the kept runs, and any run that could not be
// placed because its log has no session start.
void printTransitionWindow(const Console &con, const pn::RunLogWindow &window,
                           const pn::RunLogWindowCut &cut, std::size_t totalRuns);
pn::JsonValue transitionWindowJson(const pn::RunLogWindow &window,
                                   const pn::RunLogWindowCut &cut, std::size_t totalRuns);

// DeepSeek V4.1 Flash: the recorded trace of a run (doku section 21): the initial
// marking, then every step in firing order. `onlyRun` is 1-based, 0 = every
// run; `full` prints the whole trace, otherwise a long one keeps its last 20
// steps behind a "...". Uses the run log's own `steps` (transition ids) or,
// for event runs, the recorded events.
void printTraces(const Console &con, const pn::Net &net, const std::vector<pn::PersistedRun> &runs,
                 int onlyRun, bool full, bool toError = false);

// Machine-readable counterpart for CI.
// `elements` adds every known state and edge with its hit counts (the
// --coverage-elements switch); the default keeps the report compact.
pn::JsonValue coverageJson(const pn::Net &net, const pn::CoverageDb &db, bool elements = false);
// DeepSeek V4.1 Flash: the two equal-run views. `crashKindsJson` groups the
// spontaneous deaths by the agent's `crash_kind` (an empty kind is reported
// as "unclassified"); `coverageCurveJson` gives cumulative first-visit
// states, edges, and transitions at the same run counts for every report.
pn::JsonValue crashKindsJson(const pn::CoverageDb &db);
pn::JsonValue coverageCurveJson(const pn::CoverageDb &db);
// DeepSeek V4.1 Flash: the per-element counts behind the coloured net
// drawing (v0.2.8, TODO.md item 12): every place with its visit count and
// every transition with its hit count, so another tool can draw the same
// picture without parsing DOT.
pn::JsonValue netCoverageJson(const pn::Net &net, const pn::CoverageDb &db);
pn::JsonValue campaignJson(const pn::Net &net, const pn::Session &session, const pn::CampaignReport &report,
                           bool coverageElements = false,
                           const std::optional<pn::SessionConfig::ReuseInfo> &reuse = std::nullopt,
                           const std::vector<std::string> &notes = {});

// DeepSeek V4.1 Flash: temporal property verdicts (v0.3.7, TODO.md item T17).
// The per-property summary counts satisfied, violated and unfinished runs;
// the per-run list carries each verdict with the step where it latched.
pn::JsonValue temporalPropertiesJson(const pn::CoverageDb &db);
pn::JsonValue temporalRunsJson(const pn::CoverageDb &db);

// DeepSeek V4.1 Flash (T2, v0.3.1): what the edge channels named by
// --edge-channel-saturation-detection did. The console block is silent when
// nothing was watched; the JSON array is always emitted (possibly empty) so
// the schema does not depend on the option.
void printEdgeChannelSaturation(const Console &con, const pn::Net &net,
                                const std::vector<pn::AntColony::SaturationRow> &rows);
pn::JsonValue edgeChannelSaturationJson(const pn::Net &net,
                                        const std::vector<pn::AntColony::SaturationRow> &rows);

// DeepSeek V4.1 Flash: the colony's pheromone, keyed readably (doku section 21):
// per edge the source and target markings, the transition, attract, repel and
// the static region; per (marking, T-suffix) pair its list and both channels.
// Edge ids are session-local, so the JSON never mentions them.
pn::JsonValue pheromoneJson(const pn::Net &net, const pn::Session &session);

// GLM-5.3-Flash: the overlap section of a campaign report (pairwise Jaccard
// matrices between the runs, and their means).
pn::JsonValue overlapJson(const pn::OverlapMatrix &m);

// True for the outcomes that mean the SUT (or the protocol) misbehaved.
bool isFailure(pn::RunOutcome outcome);

}  // namespace cli
