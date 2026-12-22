// Plain C++17 Petri net model. Deliberately free of Qt so the engine
// (enabling/firing, reachability graph, coverage) can be unit-tested and
// reused without a GUI. Only the loader at the edge knows about Qt.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace pn {

using PlaceIndex = std::uint32_t;
using TransitionIndex = std::uint32_t;
using TokenCount = std::uint32_t;

// GLM-5.3-Flash: "no transition" sentinel for API slots that optionally carry
// a transition (e.g. which error transition a crash dump belongs to).
inline constexpr TransitionIndex kNoTransition = 0xFFFFFFFFu;

// GLM-5.3-Flash: "no place" sentinel, same idea (e.g. a command hook without
// a "when" guard).
inline constexpr PlaceIndex kNoPlace = 0xFFFFFFFFu;

enum class TransitionKind {
    Controllable,  // tester stimulates the SUT
    Observable,    // SUT emits an output the tester sees
    Internal       // not visible from outside
};

// DeepSeek V4.1 Flash: the reserved lifecycle transition labels (doku section
// 26). A CONTROLLABLE transition whose label is one of these words is not an
// ordinary input: the tester still sends the label to the SUT (the SUT's own
// start/restart/stop/pause/resume control is what makes the feature usable for
// SUTs that cannot be restarted from the command line), and the engine applies
// the word's meaning on top. The words are reserved in exactly this spelling;
// on an observable or internal transition a label like "start" stays an
// ordinary label, because a SUT may legitimately report such a word.
//
// Landing: a lifecycle transition with post arcs is an ordinary model step --
// the arcs say where the marking goes. One without post arcs is ENGINE-LANDED:
// the token game does not fire it (the graph gives it no edge; the state is
// merely not a deadlock), and the engine supplies the landing:
//   * start, restart  the run's initial marking (the SUT is back at its
//                     beginning);
//   * resume          the belief the pause suspended (the SUT continues where
//                     it was);
//   * stop, pause     no landing -- they only set the lifecycle gate.
enum class LifecycleAction {
    None,     // not a reserved lifecycle label
    Start,    // bring the SUT up from "not running"
    Restart,  // bring it back to the run's beginning
    Stop,     // take it down until the next start/restart
    Pause,    // suspend it; its state stays as it is
    Resume    // continue after a pause
};

inline const char *toString(LifecycleAction a)
{
    switch (a) {
    case LifecycleAction::None:    return "";
    case LifecycleAction::Start:   return "start";
    case LifecycleAction::Restart: return "restart";
    case LifecycleAction::Stop:    return "stop";
    case LifecycleAction::Pause:   return "pause";
    case LifecycleAction::Resume:  return "resume";
    }
    return "";
}

// The exact reserved words. Case-sensitive: "Start" is an ordinary label.
inline LifecycleAction lifecycleOf(const std::string &label)
{
    if (label == "start")
        return LifecycleAction::Start;
    if (label == "restart")
        return LifecycleAction::Restart;
    if (label == "stop")
        return LifecycleAction::Stop;
    if (label == "pause")
        return LifecycleAction::Pause;
    if (label == "resume")
        return LifecycleAction::Resume;
    return LifecycleAction::None;
}

enum class MatchMode {
    Exact,       // marking must equal the given tokens (unlisted places hold 0)
    Covers,      // marking must hold at least the given tokens; other places are free
    // DeepSeek V4.1 Flash: an incomplete marking fixes only the listed places;
    // every other place is ignored ("ignore what is in the rest of the
    // places").  Unlike "covers", a listed place must hold exactly the given
    // count, so an incomplete marking is an exact partial assignment.
    Incomplete
};

inline const char *toString(MatchMode mode)
{
    switch (mode) {
    case MatchMode::Exact:      return "exact";
    case MatchMode::Covers:     return "covers";
    case MatchMode::Incomplete: return "incomplete";
    }
    return "exact";
}

// DeepSeek V4.1 Flash: TODO.md item 1 (doku section 49). A new specification
// version may declare that an element is new or changed relative to the
// previous version. The declaration is metadata: it changes no token game and
// no graph fingerprint, but eggembt diff reports it, and a change of the
// declaration is itself a difference.
enum class ChangeMark {
    None,
    Added,
    Modified
};

inline const char *toString(ChangeMark mark)
{
    switch (mark) {
    case ChangeMark::None:     return "none";
    case ChangeMark::Added:    return "added";
    case ChangeMark::Modified: return "modified";
    }
    return "none";
}

// DeepSeek V4.1 Flash: a transition's role in the pheromone history (doku
// section 45). A PRELUDE step belongs to the sequence that leads into the
// actual working of the system; an INTERLUDE step is the same phenomenon
// inside it. Neither shapes the pheromone: no deposit lands on its edge, its
// step does not advance the (marking, T-suffix) cascade, and it does not count
// toward the way-in price of a catastrophe. The step still counts as coverage
// and the ants still walk it, so the exploration is unchanged; only the
// teaching is kept off the boilerplate.
// DeepSeek V4.1 Flash: the reading of a temporal property (v0.3.7, TODO.md
// item T17; journal.md section 35). `require` wants the formula to hold: a
// definite true verdict is a satisfaction, a definite false verdict a
// violation. `forbid` is the dual: a definite true verdict of the formula is a
// violation, a false verdict a satisfaction. `seek` is a test goal: a true
// verdict is a satisfaction, an unresolved or false verdict at the end is
// unfinished.
enum class TemporalKind {
    Require,
    Forbid,
    Seek
};

inline const char *toString(TemporalKind kind)
{
    switch (kind) {
    case TemporalKind::Require: return "require";
    case TemporalKind::Forbid:  return "forbid";
    case TemporalKind::Seek:    return "seek";
    }
    return "require";
}

inline bool parseTemporalKind(const std::string &text, TemporalKind &out)
{
    for (TemporalKind k : {TemporalKind::Require, TemporalKind::Forbid, TemporalKind::Seek}) {
        if (text == toString(k)) {
            out = k;
            return true;
        }
    }
    return false;
}

// One temporal property of the specification. `formula` is the canonical
// parsed form; the loader refuses a formula that does not parse.
struct TemporalProperty {
    std::string name;
    TemporalKind kind = TemporalKind::Require;
    std::string formula;
};

enum class PheromoneRole {
    Normal,
    Prelude,
    Interlude
};

inline const char *toString(PheromoneRole role)
{
    switch (role) {
    case PheromoneRole::Normal:    return "normal";
    case PheromoneRole::Prelude:   return "prelude";
    case PheromoneRole::Interlude: return "interlude";
    }
    return "normal";
}

inline bool suppressesPheromone(PheromoneRole role)
{
    return role != PheromoneRole::Normal;
}

struct Place {
    std::string id;
    std::optional<TokenCount> bound;  // optional per-place token limit
    // DeepSeek V4.1 Flash: "added"/"modified" declaration (doku section 49).
    ChangeMark changeMark = ChangeMark::None;
};

struct WeightedArc {
    PlaceIndex place;
    TokenCount weight;
    // DeepSeek V4.1 Flash: the same "added"/"modified" declaration as on
    // places, transitions and markings (v0.2.9, TODO.md item 11; doku section
    // 49). It is review metadata and does not affect firing or the graph.
    ChangeMark changeMark = ChangeMark::None;
};

// How the SUT is asked for a post-mortem when an error marking is reached.
// GLM-5.3-Flash: also used for error *transitions*, so it now lives above
// struct Transition.
enum class DumpMode {
    None,      // spec/protocol fault: report and cover it, but no dump, no restart
    Snapshot,  // non-destructive dump; the SUT keeps running
    Crash      // controlled crash for a genuine crash dump; the run ends
};

// GLM-5.3-Flash: the probable class of a predicted SUT crash. Egge: "Sometimes
// an SUT crash is nondeterministic. It can be random, rare, sometimes, or
// often (but not always). Any of these indicate a bug." The class words
// calibrate the credibility machinery (engine/CrashCredibility.h): each gives
// the prior mean of the crash probability and the give-up budget of the
// reproduction experiment.
enum class CrashClass {
    Always,     // crashes (nearly) every time the place is reached
    Often,      // crashes often, but not always
    Sometimes,  // crashes about every other time
    Rare,       // crashes seldom
    Random      // no idea about the frequency
};

inline const char *toString(CrashClass c)
{
    switch (c) {
    case CrashClass::Always:    return "always";
    case CrashClass::Often:     return "often";
    case CrashClass::Sometimes: return "sometimes";
    case CrashClass::Rare:      return "rare";
    case CrashClass::Random:    return "random";
    }
    return "random";
}

// GLM-5.3-Flash: one crash prediction in the specification, either on a
// transition (crash while it steps) or on a named marking (crash while the SUT
// is certainly in it). A crash is a TARGET until it is certain to be
// deterministic: the campaign seeks the place and reproduces the crash (the
// binomial credibility experiment, engine/CrashCredibility.h) before it lets
// the catastrophe teaching avoid the way in.
//
//   class       the probable class (the word above); calibrates the prior
//               mean and the give-up budget
//   p           explicit prior mean in (0,1); overrides the class default
//   attempts    explicit give-up budget (attempts of the reproduction
//               experiment); overrides the class default
//   crashDump   post-mortem to ask the plug-in for when the crash is
//               attributed to this prediction (same words as everywhere)
//   maxDumps    how many such post-mortems over all runs
struct CrashPrediction {
    CrashClass crashClass = CrashClass::Random;  // spelled "class" in the file
    std::optional<double> p;
    std::optional<std::uint32_t> attempts;
    DumpMode crashDump = DumpMode::None;
    std::uint32_t maxDumps = 1;
};

// GLM-5.3-Flash: when the hook's shell command runs. A synchronous command
// blocks the run loop while it executes (bounded by --hook-timeout, the child
// is killed at the timeout); an asynchronous one is fire-and-forget: eggembt does
// not wait for it and never kills it -- the children are reaped when eggembt
// exits.
enum class HookMode {
    Sync,
    Async
};

inline const char *toString(HookMode mode)
{
    switch (mode) {
    case HookMode::Sync:  return "sync";
    case HookMode::Async: return "async";
    }
    return "sync";
}

// GLM-5.3-Flash: a shell command attached to a transition (the "command" key
// of the JSON model): after all, a Petri net model only covers the
// concurrent/distributed aspect of computing, so the campaign may want to
// invoke e.g. data oriented testing during a run, too. The command runs when
// a step of the transition is *certain* (the same certainty rule as an error
// transition or a milestone) and, with a "when" place, only while that place
// holds a token in every state the belief spans after the step (the guard
// reads, it never consumes). "times" caps the executions over the whole
// campaign (unset: every qualifying step; "once" = times 1).
struct CommandHook {
    std::string run;                     // handed to sh -c verbatim
    HookMode mode = HookMode::Sync;
    std::optional<std::uint32_t> times;  // unset: unlimited over the campaign
    PlaceIndex when = kNoPlace;          // kNoPlace: no guard
};

// DeepSeek V4.1 Flash: a transition that fires only with a very low probability.
// Egge: "It is possible that there are transitions, which fire with a very low
// probability. It should be possible to mark them as such, and it would be a
// good idea to have an option to hunt them down even if this meant that the
// rest of the RG exceeds permissible coverage." The marker is descriptive plus
// a bounded hunting budget; --hunt-rare decides whether a campaign chases it.
//
//   p          the declared probability, strictly in (0,1). The engine cannot
//              observe the SUT's real probability, so this is reported (and is
//              a promise by the modeller), not used for scheduling.
//   attempts   how many dwells / sends the hunt may spend on this transition
//              over one campaign. Every dwell counts, even several within one
//              run (Egge: "Every dwell, even within one run").
//   waitForMs  how long a dwell at the enabling state lasts (milliseconds).
//              0 means "do not dwell"; the hunt then only steers the campaign
//              towards the transition. A dwell ends early on any real event
//              (a quiescence report is not an event: it is the silence the
//              dwell is about).
struct RareSpec {
    double p = 0.001;
    std::uint32_t attempts = 100;
    std::uint32_t waitForMs = 0;
};

// DeepSeek V4.1 Flash: the "fixed" annotation of a transition (doku section
// 46). It records that a known bug at this step has been repaired -- either
// as a plain claim ("fixed": true) or with one or more pointers into a bug
// tracker ("fixed": "#deadbeef", or several "fixed" keys / an array). The
// annotation is metadata, not a testing target: it changes no coverage and
// no guidance. Its one active consequence is the report of a DISPROOF: if
// the SUT dies spontaneously at this transition anyway, the crash is
// attributed to the transition and every report says that the fixed claim
// was disproved. A transition cannot carry both "fixed" and "crash": the
// former says the bug is gone, the latter predicts it is still there.
struct FixedClaim {
    bool plain = false;                  // "fixed": true
    std::vector<std::string> references; // bug-tracker IDs or pointers

    bool empty() const { return !plain && references.empty(); }
};

// One spelling for every report and comparison: "true", "#123", or
// "true, #123, #456" for a claim that has both forms.
inline std::string fixedText(const FixedClaim &claim)
{
    std::string out = claim.plain ? "true" : std::string();
    for (const std::string &reference : claim.references)
        out += (out.empty() ? "" : ", ") + reference;
    return out.empty() ? "none" : out;
}

struct Transition {
    std::string id;
    std::string label;  // maps to a SUT action/event; may be empty for Internal
    TransitionKind kind = TransitionKind::Internal;

    // DeepSeek V4.1 Flash: set by the loader (and NetBuilder::lifecycle) when a
    // controllable transition carries a reserved lifecycle label; see
    // LifecycleAction above. None for every ordinary transition.
    LifecycleAction lifecycle = LifecycleAction::None;

    // GLM-5.3-Flash: whether a step of this transition is reported by the SUT
    // as a visible event (an Observed event carrying the label). Observable
    // transitions are always traced; internal ones are traced when they carry
    // a label -- unless the model overrides it with an explicit "traced" key
    // (JSON loader), which makes a named internal step silent. NetBuilder::
    // build() and the JSON loader derive the default from kind and label.
    bool traced = false;

    // DeepSeek V4.1 Flash: the SUT is HELD at this transition's event until the
    // tracker has acknowledged that it handled it (batch 19: synchronized
    // events). Only the SUT's own moves qualify -- an observable step or a
    // traced internal one; a controllable transition is acknowledged as a
    // stimulus already. The loader enforces that. The campaign must also turn
    // synchronization on (--sync-events): the model opts in per transition,
    // the run opts in as a whole.
    bool synchronized = false;

    // GLM-5.3-Flash: the transition is driven by a human operator, so the
    // wall clock says nothing about it. A run that steps this transition does
    // not let the catastrophe pheromones grow with the way in (they stay flat
    // for that run). Nothing else changes: the step still counts as coverage.
    bool unpredictable = false;

    // DeepSeek V4.1 Flash: the prelude/interlude marker (doku section 45).
    // Normal means an ordinary step; the other two keep the step out of the
    // pheromone history without changing its coverage.
    PheromoneRole pheromoneRole = PheromoneRole::Normal;

    // DeepSeek V4.1 Flash: how long the tester must allow this transition to
    // stay enabled before a silent SUT may be called quiescent (v0.2.5). 0
    // keeps the campaign's global --quiescence timer. This is a local
    // exception for one slow step, not a second campaign timer: the agent may
    // still report quiescence at the global interval, and the tester holds
    // that report until this transition's wait has elapsed.
    std::uint32_t quiescenceMs = 0;

    // GLM-5.3-Flash: the transition itself is an error. When a step of it is
    // *certain* (the belief set knows exactly which transition fired), the
    // session reacts as if an error marking had been reached: the run fails,
    // the crash-dump request (below) is honoured and the ant colony marks the
    // spot. Untraced internal transitions cannot carry this tag because their
    // steps are never visible to the tester (the loader rejects that).
    bool error = false;

    // GLM-5.3-Flash: post-mortem request for error transitions, same meaning
    // as the crashDump field of error markings.
    DumpMode crashDump = DumpMode::None;
    std::uint32_t maxDumps = 1;  // dumps to collect over all runs

    // GLM-5.3-Flash: the transition is a MILESTONE. When a step of it is
    // *certain* (same certainty rule as an error transition: every possible
    // state advanced by this very transition), the session deposits positive
    // pheromones at every possible state -- almost as much as a target marking
    // gets (AntConfig::depositMilestone, times this rank), so the colony
    // advertises the way to it. Untraced internal transitions cannot carry
    // the tag because their steps are never visible (the loader rejects that,
    // exactly as for "error"). milestoneRank >= 1: a higher rank means a more
    // important milestone and a stronger deposit.
    bool milestone = false;
    std::uint32_t milestoneRank = 1;

    // GLM-5.3-Flash: the transition may crash the SUT nondeterministically.
    // While the crash is sought (not yet certain to be deterministic), a
    // definite step of this transition is one attempt of the reproduction
    // experiment and a run that dies with this step as the last credited one
    // is a hit. Untraced internal transitions cannot carry the tag because
    // their steps are never visible to the tester (the loader rejects that,
    // exactly as for "error" and "milestone"). A transition that is also
    // "error" cannot carry it either: an error transition is a certain
    // reaction, not a probable crash (the loader rejects that too).
    std::optional<CrashPrediction> crashPrediction;

    // DeepSeek V4.1 Flash: the bug at this transition is claimed fixed (see
    // FixedClaim). A spontaneous crash attributed to this transition disproves
    // the claim and is reported; the loader rejects "fixed" together with
    // "crash", because the two say opposite things.
    std::optional<FixedClaim> fixed;

    // GLM-5.3-Flash: the shell command this transition fires when a step of
    // it is certain (see CommandHook). Untraced internal transitions cannot
    // carry one because their steps are never visible to the tester (the
    // loader rejects that, exactly as for "error" and "milestone").
    std::optional<CommandHook> command;

    // DeepSeek V4.1 Flash: the transition is rare (see RareSpec). Same
    // visibility rule as "error", "milestone" and "crash": an untraced
    // internal step is never seen, so it cannot be hunted. The campaign only
    // chases it with --hunt-rare; without that switch the marker is inert.
    std::optional<RareSpec> rare;

    // DeepSeek V4.1 Flash: "added"/"modified" declaration (doku section 49).
    ChangeMark changeMark = ChangeMark::None;

    // All three lists are sorted by place index.
    std::vector<WeightedArc> pre;      // normal input arcs: need m(p) >= w, consume w
    std::vector<WeightedArc> post;     // output arcs: produce w
    std::vector<WeightedArc> inhibit;  // inhibitor arcs: need m(p) < w, consume nothing
};

struct TokenEntry {
    PlaceIndex place;
    TokenCount tokens;  // always > 0 in a sparse marking
};

// Sparse marking: sorted by place index, no zero entries.
using SparseMarking = std::vector<TokenEntry>;

// What the tester does about an error marking.
enum class TargetPolicy {
    UntilCovered,  // seek it until `targetHits` definite visits, then avoid it
    Once,          // seek it until the first definite visit, then avoid it
    Avoid          // never seek it; treat it as a catastrophe from the start
};

// GLM-5.3-Flash: the one spelling used everywhere a policy is printed or
// parsed (--deadlock-policy, the --json report); same words as DumpMode's
// toString in engine/RunLog.cpp.
inline const char *toString(TargetPolicy policy)
{
    switch (policy) {
    case TargetPolicy::UntilCovered: return "until_covered";
    case TargetPolicy::Once:         return "once";
    case TargetPolicy::Avoid:        return "avoid";
    }
    return "until_covered";
}

struct NamedMarking {
    std::string name;
    SparseMarking tokens;
    MatchMode match = MatchMode::Exact;  // only meaningful for target/error markings
    // DeepSeek V4.1 Flash: "added"/"modified" declaration (doku section 49).
    ChangeMark changeMark = ChangeMark::None;

    // Error markings only (ignored for initial and target markings):
    TargetPolicy policy = TargetPolicy::UntilCovered;
    std::optional<TokenCount> targetHits;  // unset: use the global coverage threshold
    DumpMode crashDump = DumpMode::None;
    std::uint32_t maxDumps = 1;  // dumps to collect over all runs; relevant if crashDump != None

    // GLM-5.3-Flash: a target marking can be intentional ("good target state").
    // Such states are normal targets during testing, but the moment the SUT is
    // certainly in one the campaign ends -- that marking *is* the campaign's
    // purpose. Non-intentional target markings stay what they were: idle
    // states used by the livelock analysis that never end a run.
    bool intentional = false;

    // GLM-5.3-Flash: the marking may crash the SUT nondeterministically while
    // it is certainly in this marking. Same experiment as on a transition:
    // a run that certainly reaches the marking is one attempt, a run that
    // dies while certainly in it is a hit. Works on any named marking
    // (initial, target or error). A marking with policy "avoid" cannot carry
    // it (the loader rejects that): what the tester avoids cannot be sought.
    std::optional<CrashPrediction> crash;
};

// Definite visits after which an error marking counts as satisfied (and the
// tester starts avoiding it). 0 means "satisfied from the start".
inline std::uint32_t effectiveTargetHits(const NamedMarking &m, std::uint32_t globalThreshold)
{
    switch (m.policy) {
    case TargetPolicy::Once:
        return 1;
    case TargetPolicy::Avoid:
        return 0;
    case TargetPolicy::UntilCovered:
        break;
    }
    return m.targetHits.value_or(globalThreshold);
}

// DeepSeek V4.1 Flash: the testing strategy a model can declare (doku section
// 27), used by the Session as the default when the command line does not
// override it. It is advice about HOW to test the model, not part of the
// system: goals says whether targets/milestones or fresh coverage should win,
// errors says how strongly a satisfied error is avoided.
enum class GoalPriority {
    Balanced,  // the historical weights: targets and fresh coverage close together
    Targets,   // targets and milestones before fresh coverage
    Coverage   // fresh behaviour before targets
};

enum class ErrorPriority {
    Balanced,  // the historical caution
    Seek,      // reach the error first; accept more risk on the way
    Avoid      // keep away from satisfied errors more strongly
};

inline const char *toString(GoalPriority p)
{
    switch (p) {
    case GoalPriority::Balanced: return "balanced";
    case GoalPriority::Targets:  return "targets";
    case GoalPriority::Coverage: return "coverage";
    }
    return "balanced";
}

inline const char *toString(ErrorPriority p)
{
    switch (p) {
    case ErrorPriority::Balanced: return "balanced";
    case ErrorPriority::Seek:     return "seek";
    case ErrorPriority::Avoid:    return "avoid";
    }
    return "balanced";
}

inline bool parseGoalPriority(const std::string &text, GoalPriority &out)
{
    if (text == "balanced") { out = GoalPriority::Balanced; return true; }
    if (text == "targets")  { out = GoalPriority::Targets;  return true; }
    if (text == "coverage") { out = GoalPriority::Coverage; return true; }
    return false;
}

inline bool parseErrorPriority(const std::string &text, ErrorPriority &out)
{
    if (text == "balanced") { out = ErrorPriority::Balanced; return true; }
    if (text == "seek")     { out = ErrorPriority::Seek;     return true; }
    if (text == "avoid")    { out = ErrorPriority::Avoid;    return true; }
    return false;
}

// What the model declares; the command line overrides it.
struct Strategy {
    GoalPriority goals = GoalPriority::Balanced;
    ErrorPriority errors = ErrorPriority::Balanced;
    // DeepSeek V4.1 Flash: the model's frontier deposit, when it depends on a
    // particular pressure (v0.2.5). Unset keeps the campaign default (1.0);
    // --unexplored-attraction overrides it. The value travels with the
    // specification instead of the shell history.
    std::optional<double> frontierDeposit;
};

struct Net {
    std::string name;

    // DeepSeek V4.1 Flash: the specification's own version and the SUT version
    // it was written for (doku section 42). Both are free-form strings so a
    // project can use its own scheme; empty means "not declared". They travel
    // into every report and into the campaign log, so a result can be tied to
    // the exact specification and product revision that produced it.
    std::string specVersion;
    std::string sutVersion;

    // DeepSeek V4.1 Flash: where the campaign log goes (doku section 42). A
    // relative path is resolved against the model file's directory, so a model
    // can keep its log next to itself. Empty means "no campaign log".
    std::string logFile;

    std::vector<Place> places;
    std::vector<Transition> transitions;
    Strategy strategy;  // DeepSeek V4.1 Flash: the model's testing advice

    // DeepSeek V4.1 Flash: temporal properties over the places (v0.3.7,
    // TODO.md item T17; journal.md section 35). Empty when the model declares
    // none, which keeps every older model unchanged.
    std::vector<TemporalProperty> properties;

    std::vector<NamedMarking> initialMarkings;  // at least one
    std::vector<NamedMarking> targetMarkings;    // legitimate end states
    std::vector<NamedMarking> errorMarkings;    // error wins over target if both match

    std::unordered_map<std::string, PlaceIndex> placeIndex;
    std::unordered_map<std::string, TransitionIndex> transitionIndex;

    std::optional<PlaceIndex> findPlace(const std::string &id) const {
        auto it = placeIndex.find(id);
        if (it == placeIndex.end()) return std::nullopt;
        return it->second;
    }

    std::optional<TransitionIndex> findTransition(const std::string &id) const {
        auto it = transitionIndex.find(id);
        if (it == transitionIndex.end()) return std::nullopt;
        return it->second;
    }

    // GLM-5.3-Flash: all named markings that carry a crash prediction, in the
    // order error, target, then initial markings -- error wins over target if
    // both match, the same rule the net's markings follow. A death of the SUT
    // while it is certainly in one of them is attributed to that prediction.
    std::vector<const NamedMarking *> crashMarkings() const {
        std::vector<const NamedMarking *> out;
        for (const auto *list : {&errorMarkings, &targetMarkings, &initialMarkings})
            for (const NamedMarking &m : *list)
                if (m.crash) out.push_back(&m);
        return out;
    }
};

}  // namespace pn
