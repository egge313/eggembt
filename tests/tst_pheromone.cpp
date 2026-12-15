// DeepSeek V4.1 Flash: the pheromone benchmark. One campaign shape, run with
// and without the ant colony, shows what the guidance buys: a large model
// (1000 reachable states, 2016 edges) whose only way into the region under
// test is a fork, where the one-step way crashes the SUT and the two-step way
// is safe. The campaign starts a new run at the fork every time, so the
// catastrophe lesson has to survive from one run to the next.
//
// The measured effect, and the reason this test exists (doku section 25):
//   without the colony the campaign explores the region once and then walks
//   into the crashing shortcut at the start of every following run; with the
//   colony's edge pheromone alone nothing changes, because a sought crash is
//   attractive while it is still being reproduced and the attract saturates
//   the channel; with the (marking, T-suffix) pair layer on, the catastrophe
//   pair keeps the lesson that the still-sought target's attract cannot
//   overwrite, and the campaign alternates safe run / crash instead of
//   crashing every time -- roughly three times the coverage for the same run
//   budget.
//
// The second benchmark (DeepSeek V4.1 Flash) runs the same model with and
// without --evaporate-between-runs: per-suggestion aging largely forgets a
// lesson within a long run, aging at run boundaries keeps it (doku section 27).
//
// The third (DeepSeek V4.1 Flash) sweeps the evaporation rates themselves and
// pins the measured plateau: 0.005 to 0.10 per suggestion give the same
// outcome here, because the fork is reached about five suggestions after the
// deposit; the run boundary still matters (doku section 31).
//
// The SUT is a synchronous plug-in (it applies the input while stimulate()
// runs and pushes its events at once): no thread and no SUT-side moves, so the
// benchmark measures the engine's own guidance work. The model is
// deterministic, so every number below is reproducible; the campaign seeds
// vary the seeded tie-breaks, and the graph seed varies the region's skip
// edge. The benchmark is deliberately fast (about six seconds): a larger
// graph measures the same thing for minutes (a 10000-state run measured 1994
// covered edges with the pair layer against 1001 without any, 4 runs of 1000).
#include "engine/Session.h"
#include "engine/SutPlugin.h"
#include "model/NetBuilder.h"

#include <algorithm>  // DeepSeek V4.1 Flash: the evaporation sweep's maxStimuli
#include <chrono>
#include <cmath>  // DeepSeek V4.1 Flash: the retention figures in the sweep
#include <cstdio>
#include <map>
#include <string>
#include <utility>
#include <vector>

using namespace pn;

static int g_failures = 0;

#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            ++g_failures;                                                                 \
        }                                                                                 \
    } while (0)

namespace {

// A plug-in that behaves exactly as the control part of the model says, in the
// caller's thread: the input is applied inside stimulate(), the Stimulated
// event is pushed at once, and 'mine' kills the SUT after the acknowledgement
// (the crash a real SUT would suffer). No own moves, no quiescence report.
class SynchronousSut : public ISutPlugin {
public:
    SynchronousSut(const Net &net, std::map<std::string, double> crashAt)
        : net_(net), crashAt_(std::move(crashAt))
    {
    }

    PluginCapabilities capabilities() const override
    {
        PluginCapabilities c;
        c.crash = true;
        return c;
    }

    bool startRun(const std::string &initialMarking, const PluginRunOptions &, EventQueue &events,
                  std::string *error) override
    {
        const NamedMarking *m = nullptr;
        for (const NamedMarking &c : net_.initialMarkings)
            if (c.name == initialMarking)
                m = &c;
        if (!m) {
            if (error)
                *error = "no initial marking '" + initialMarking + "'";
            return false;
        }
        marking_.assign(net_.places.size(), 0);
        for (const TokenEntry &e : m->tokens)
            marking_[e.place] = static_cast<int>(e.tokens);
        events_ = &events;
        dead_ = false;
        clock_ = 0;
        return true;
    }

    bool stimulate(const std::string &label, std::string *error) override
    {
        if (dead_) {
            if (error)
                *error = "the SUT is down";
            return false;
        }
        TransitionIndex found = kNoTransition;
        for (std::size_t i = 0; i < net_.transitions.size(); ++i)
            if (net_.transitions[i].label == label) {
                found = static_cast<TransitionIndex>(i);
                break;
            }
        if (found == kNoTransition || !isEnabled(net_.transitions[found], marking_)) {
            if (error)
                *error = "'" + label + "' is not enabled";
            return false;
        }
        fire(net_.transitions[found]);
        push(EventKind::Stimulated, label);
        if (crashAt_.count(label) && crashAt_.at(label) > 0.0) {
            dead_ = true;
            push(EventKind::Died, "crashed while handling stimulus '" + label + "'");
        }
        return true;
    }

    PostMortem postMortem(DumpMode mode) override
    {
        PostMortem pm;
        pm.ok = mode != DumpMode::None;
        pm.files.push_back("synchronous-dump");
        return pm;
    }

    void stopRun(StopReason) override { events_ = nullptr; }
    std::string pollFault() override { return {}; }

private:
    static bool isEnabled(const Transition &t, const std::vector<int> &marking)
    {
        for (const WeightedArc &a : t.pre)
            if (marking[a.place] < static_cast<int>(a.weight))
                return false;
        for (const WeightedArc &a : t.inhibit)
            if (marking[a.place] >= static_cast<int>(a.weight))
                return false;
        return true;
    }

    void fire(const Transition &t)
    {
        for (const WeightedArc &a : t.pre)
            marking_[a.place] -= static_cast<int>(a.weight);
        for (const WeightedArc &a : t.post)
            marking_[a.place] += static_cast<int>(a.weight);
    }

    void push(EventKind kind, const std::string &label)
    {
        if (events_)
            events_->push(SutEvent{kind, label, static_cast<std::int64_t>(++clock_)});
    }

    const Net &net_;
    std::map<std::string, double> crashAt_;
    std::vector<int> marking_;
    EventQueue *events_ = nullptr;
    std::uint64_t clock_ = 0;
    bool dead_ = false;
};

// The scenario. A five-step corridor leads to a fork F:
//   F --mine--> B   one step, and the SUT dies handling it;
//   F --safe1-> C --safe2-> B   two steps, safe.
// Behind B lies the region (a ring with a skip edge), the part of the model
// the campaign has to cover. Every run starts in the corridor, so every run
// faces the same fork with the same memory.
Net makeDiamondNet(int region, std::uint64_t graphSeed, int corridorSteps = 5)
{
    NetBuilder b("pheromone-benchmark");
    std::vector<PlaceIndex> corridor;
    for (int i = 0; i < corridorSteps; ++i)
        corridor.push_back(b.place("p" + std::to_string(i)));
    const auto fork = b.place("F");
    const auto safeWay = b.place("C");
    const auto inner = b.place("B");

    for (int i = 0; i < corridorSteps - 1; ++i) {
        const auto t = b.transition("corr" + std::to_string(i), TransitionKind::Controllable,
                                    "corr" + std::to_string(i));
        b.input(corridor[static_cast<std::size_t>(i)], t)
            .output(t, corridor[static_cast<std::size_t>(i) + 1]);
    }
    const auto last = b.transition("corr" + std::to_string(corridorSteps - 1),
                                   TransitionKind::Controllable,
                                   "corr" + std::to_string(corridorSteps - 1));
    b.input(corridor[static_cast<std::size_t>(corridorSteps - 1)], last).output(last, fork);

    const auto mine = b.transition("mine", TransitionKind::Controllable, "mine");
    b.input(fork, mine).output(mine, inner);
    const auto safe1 = b.transition("safe1", TransitionKind::Controllable, "safe1");
    b.input(fork, safe1).output(safe1, safeWay);
    const auto safe2 = b.transition("safe2", TransitionKind::Controllable, "safe2");
    b.input(safeWay, safe2).output(safe2, inner);

    std::vector<PlaceIndex> r;
    for (int i = 0; i < region; ++i)
        r.push_back(b.place("r" + std::to_string(i)));
    const auto in0 = b.transition("in0", TransitionKind::Controllable, "in0");
    b.input(inner, in0).output(in0, r[0]);
    const auto in1 = b.transition("in1", TransitionKind::Controllable, "in1");
    b.input(inner, in1).output(in1, r[1 % static_cast<std::size_t>(region)]);
    const int skipBy = 2 + static_cast<int>(graphSeed % 13);
    for (int i = 0; i < region; ++i) {
        const auto ring = b.transition("r" + std::to_string(i) + "_ring", TransitionKind::Controllable,
                                       "r" + std::to_string(i) + "_ring");
        b.input(r[static_cast<std::size_t>(i)], ring)
            .output(ring, r[static_cast<std::size_t>((i + 1) % region)]);
        const auto skip = b.transition("r" + std::to_string(i) + "_skip", TransitionKind::Controllable,
                                       "r" + std::to_string(i) + "_skip");
        b.input(r[static_cast<std::size_t>(i)], skip)
            .output(skip, r[static_cast<std::size_t>((i + skipBy) % region)]);
    }

    b.initial("start", {{corridor[0], 1}});
    // Non-intentional targets are legitimate ends, not campaign goals: they
    // keep the corridor and the region out of the livelock and off-target-region
    // analyses, which would otherwise veto the very moves under test.
    b.targetMarking("idle", {{corridor[0], 1}});
    b.targetMarking("region-idle", {{r[0], 1}});
    return b.build();
}

struct Guidance {
    bool ants = false;
    std::size_t tsuffix = 0;
    const char *name = "";
    bool betweenRuns = false;  // DeepSeek V4.1 Flash
    // DeepSeek V4.1 Flash: the evaporation sweep (doku section 31).
    double evaporationAttract = 0.10;
    double evaporationRepel = 0.02;
    // DeepSeek V4.1 Flash (T2, v0.3.1): the sought target's deposit.
    double targetAttraction = 2.0;
    std::size_t ptail = 0;  // DeepSeek V4.1 Flash (T3, v0.3.1)
    bool targetPriority = false;  // DeepSeek V4.1 Flash (T4)
};

struct Outcome {
    std::size_t runs = 0;
    std::size_t stimuli = 0;
    std::size_t crashes = 0;
    std::size_t covered = 0;
    std::size_t longRuns = 0;  // runs that reached at least half the event budget
    std::size_t maxStimuli = 0;  // suggestions in the longest run (DeepSeek V4.1 Flash)
    std::int64_t wallMs = 0;
    // DeepSeek V4.1 Flash (T4, v0.3.1): whether the campaign reached its
    // intentional target, and why it stopped.
    bool targetReached = false;
    std::uint64_t goalHits = 0;
    std::string stopReason;
    std::string firstDetail;
    // DeepSeek V4.1 Flash (T4): the milestone on the frontier step and the
    // pheromone left on the prelude and frontier edges.
    bool milestoneReached = false;
    double preludeAttract = 0.0;
    double frontierAttract = 0.0;
};

Outcome runCampaign(const Net &net, const Guidance &guidance, std::uint64_t seed, int maxEvents, int maxRuns)
{
    SynchronousSut sut(net, std::map<std::string, double>{{"mine", 1.0}});

    SessionConfig cfg;
    cfg.useAnts = guidance.ants;
    cfg.ants.seed = seed;
    cfg.ants.tsuffixLength = guidance.tsuffix;
    cfg.ants.ptailLength = guidance.ptail;  // DeepSeek V4.1 Flash (T3)
    cfg.ants.depositTarget = guidance.targetAttraction;  // DeepSeek V4.1 Flash (T2)
    // DeepSeek V4.1 Flash: the evaporation sweep (doku section 31).
    cfg.ants.evaporationAttract = guidance.evaporationAttract;
    cfg.ants.evaporationRepel = guidance.evaporationRepel;
    cfg.selectionSeed = seed;
    cfg.coverage.crashAttempts = 2;
    cfg.poll = std::chrono::milliseconds(0);
    cfg.idleTimeout = std::chrono::milliseconds(1000);
    cfg.stimulusAckTimeout = std::chrono::milliseconds(1000);
    cfg.maxEventsPerRun = static_cast<std::size_t>(maxEvents);
    cfg.maxRuns = static_cast<std::size_t>(maxRuns);
    cfg.analyzeModel = true;
    cfg.evaporateBetweenRuns = guidance.betweenRuns;  // DeepSeek V4.1 Flash
    if (guidance.targetPriority)
        cfg.goalPriority = GoalPriority::Targets;

    Session session(net, cfg);
    const auto t0 = std::chrono::steady_clock::now();
    const CampaignReport rep = session.runCampaign(sut);
    Outcome o;
    o.runs = rep.runs.size();
    o.wallMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    for (const RunReport &r : rep.runs) {
        o.stimuli += r.stimuli;
        if (r.outcome == RunOutcome::SutCrashed)
            ++o.crashes;
        if (r.events >= static_cast<std::size_t>(maxEvents) / 2)
            ++o.longRuns;
        o.maxStimuli = std::max(o.maxStimuli, r.stimuli);  // DeepSeek V4.1 Flash: the run interval
    }
    o.covered = rep.summary.edgesCovered;
    o.targetReached = rep.complete
                      && rep.stopReason.rfind("the good target marking", 0) == 0;
    if (!net.targetMarkings.empty())
        o.goalHits = session.coverage().targetMarkingHits(0);
    o.stopReason = rep.stopReason;
    if (!rep.runs.empty())
        o.firstDetail = rep.runs.front().detail;
    for (const RunReport &r : rep.runs)
        for (const std::string &m : r.milestonesReached)
            if (m == "frontier")
                o.milestoneReached = true;
    for (EdgeId e = 0; e < session.graph().numEdges(); ++e) {
        const Transition &t = net.transitions[session.graph().edge(e).transition];
        if (t.pheromoneRole == PheromoneRole::Prelude)
            o.preludeAttract += session.ants().attract(e);
        if (t.id == "frontier")
            o.frontierAttract += session.ants().attract(e);
    }
    return o;
}

// DeepSeek V4.1 Flash: the benchmark. The assertions hold for every campaign
// seed on this model, not as an average: the effect is structural (the fork
// is faced afresh by every run), not a lucky sample.
void testThePheromonesKeepTheCampaignOffACrashingShortcut()
{
    constexpr int kRegion = 1000;
    constexpr int kMaxEvents = 200;
    constexpr int kMaxRuns = 6;
    const std::uint64_t kGraphSeed = 7;
    const Net net = makeDiamondNet(kRegion, kGraphSeed);

    struct Sample {
        std::uint64_t seed;
        Guidance guidance;
        Outcome outcome;
    };
    std::vector<Sample> samples;
    for (std::uint64_t seed : {1ull, 2ull, 3ull}) {
        for (const Guidance &g : {Guidance{false, 0, "no ants"},
                                  Guidance{true, 0, "ants, no T-suffix"},
                                  Guidance{true, 4, "ants, T-suffix 4"}}) {
            samples.push_back({seed, g, runCampaign(net, g, seed, kMaxEvents, kMaxRuns)});
        }
    }

    std::printf("pheromone benchmark: %d states, %d edges, %d runs of %d events, graph seed %llu\n",
                static_cast<int>(net.places.size()), static_cast<int>(net.transitions.size()), kMaxRuns,
                kMaxEvents, (unsigned long long)kGraphSeed);
    for (const Sample &s : samples)
        std::printf("  seed %llu %-16s runs %zu crashes %zu long %zu covered %zu stimuli %zu (%lld ms)\n",
                    (unsigned long long)s.seed, s.guidance.name, s.outcome.runs, s.outcome.crashes,
                    s.outcome.longRuns, s.outcome.covered, s.outcome.stimuli, (long long)s.outcome.wallMs);

    for (std::uint64_t seed : {1ull, 2ull, 3ull}) {
        const Outcome *plain = nullptr;
        const Outcome *edge = nullptr;
        const Outcome *pair = nullptr;
        for (const Sample &s : samples) {
            if (s.seed != seed)
                continue;
            if (!s.guidance.ants)
                plain = &s.outcome;
            else if (s.guidance.tsuffix == 0)
                edge = &s.outcome;
            else
                pair = &s.outcome;
        }
        CHECK(plain && edge && pair);
        if (!plain || !edge || !pair)
            continue;

        // Without the pair layer the campaign explores the region once and
        // then crashes at the start of every following run: one long run of
        // the six, five crashes, and only the first run's coverage.
        CHECK(plain->longRuns == 1);
        CHECK(plain->crashes == static_cast<std::size_t>(kMaxRuns - 1));
        CHECK(edge->covered <= plain->covered);
        CHECK(edge->crashes >= plain->crashes);

        // With both layers the catastrophe pair survives the still-sought
        // target's attract: the campaign alternates a safe run and a crash,
        // so half the runs do real work and the coverage more than doubles.
        CHECK(pair->longRuns >= plain->longRuns + 2);
        CHECK(pair->crashes <= plain->crashes - 2);
        CHECK(pair->covered >= 2 * plain->covered);
        CHECK(pair->covered > 2 * edge->covered);
        CHECK(pair->stimuli >= 2 * plain->stimuli);
    }
}

// DeepSeek V4.1 Flash: does evaporation ruin progress (doku section 27)?
// The same benchmark, twice: once with the historical per-suggestion aging
// and once with --evaporate-between-runs. The default halves a lesson every
// ~34 suggestions (0.98 per suggestion), so during a run of hundreds of
// suggestions a lesson from its start is almost gone by its end; at a run
// boundary one run costs one 2% step. The measured effect below is
// structural on this model: the per-suggestion campaign crashes at the fork
// three times in six runs and covers about 586 edges, the between-runs
// campaign crashes twice, keeps four runs productive and covers about 777.
void testEvaporationBetweenRunsKeepsProgress()
{
    constexpr int kRegion = 1000;
    constexpr int kMaxEvents = 200;
    constexpr int kMaxRuns = 6;
    const std::uint64_t kGraphSeed = 7;
    const Net net = makeDiamondNet(kRegion, kGraphSeed);

    std::printf("evaporation benchmark: %d runs of %d events, graph seed %llu\n", kMaxRuns, kMaxEvents,
                (unsigned long long)kGraphSeed);
    for (std::uint64_t seed : {1ull, 2ull}) {
        const Guidance perSuggestion{true, 4, "per-suggestion", false};
        const Guidance betweenRuns{true, 4, "between runs", true};
        const Outcome per = runCampaign(net, perSuggestion, seed, kMaxEvents, kMaxRuns);
        const Outcome between = runCampaign(net, betweenRuns, seed, kMaxEvents, kMaxRuns);
        std::printf("  seed %llu per-suggestion: crashes %zu long %zu covered %zu (%lld ms)\n",
                    (unsigned long long)seed, per.crashes, per.longRuns, per.covered, (long long)per.wallMs);
        std::printf("  seed %llu between runs:   crashes %zu long %zu covered %zu (%lld ms)\n",
                    (unsigned long long)seed, between.crashes, between.longRuns, between.covered,
                    (long long)between.wallMs);

        CHECK(per.runs == between.runs);  // both hit the same run budget
        CHECK(between.crashes < per.crashes);
        CHECK(between.longRuns > per.longRuns);
        CHECK(between.covered >= per.covered + 100);
        CHECK(between.stimuli > per.stimuli);
    }
}

// DeepSeek V4.1 Flash: the publication says "the same contrast held at 400
// events" without naming which parts of the contrast. Run the longer budget
// and record the crash, long-run, and coverage counts, so the sentence can be
// precise (v0.2.3). The structural relations are asserted, not just printed.
void testEvaporationContrastAtFourHundredEvents()
{
    constexpr int kRegion = 1000;
    constexpr int kMaxEvents = 400;
    constexpr int kMaxRuns = 6;
    constexpr std::uint64_t kGraphSeed = 7;
    const Net net = makeDiamondNet(kRegion, kGraphSeed);

    std::printf("evaporation at 400 events: %d runs, graph seed %llu\n", kMaxRuns,
                (unsigned long long)kGraphSeed);
    for (std::uint64_t seed : {1ull, 2ull}) {
        const Guidance perSuggestion{true, 4, "per-suggestion", false};
        const Guidance betweenRuns{true, 4, "between runs", true};
        const Outcome per = runCampaign(net, perSuggestion, seed, kMaxEvents, kMaxRuns);
        const Outcome between = runCampaign(net, betweenRuns, seed, kMaxEvents, kMaxRuns);
        std::printf("  seed %llu per-suggestion: crashes %zu long %zu covered %zu stimuli %zu\n",
                    (unsigned long long)seed, per.crashes, per.longRuns, per.covered, per.stimuli);
        std::printf("  seed %llu between runs:   crashes %zu long %zu covered %zu stimuli %zu\n",
                    (unsigned long long)seed, between.crashes, between.longRuns, between.covered,
                    between.stimuli);

        CHECK(between.crashes <= per.crashes);
        CHECK(between.longRuns >= per.longRuns);
        CHECK(between.covered > per.covered + 100);
    }
}

// DeepSeek V4.1 Flash: what would make --evaporate-between-runs shine more
// brightly than on the shallow fork? The lesson is laid at the end of a run
// and must survive until the next run reaches the fork. On the five-step
// corridor that interval is about five suggestions, so even a fast decay
// keeps most of the lesson. A deep corridor lengthens the interval without
// changing anything else about the choice; this test measures the two aging
// schedules there (v0.2.3). The region is smaller so the experiment stays
// cheap; the fork, not the ring size, is the subject.
void testDeepCorridorMakesBoundaryEvaporationMatter()
{
    constexpr int kRegion = 200;
    constexpr int kMaxEvents = 500;
    constexpr int kMaxRuns = 6;
    constexpr std::uint64_t kGraphSeed = 7;
    constexpr std::uint64_t kSeed = 1;
    constexpr int kDeepCorridor = 200;
    const Guidance perSuggestion{true, 4, "per-suggestion", false};
    const Guidance betweenRuns{true, 4, "between runs", true};

    std::printf("corridor depth: %d runs of %d events, region %d\n", kMaxRuns, kMaxEvents,
                kRegion);
    Outcome perAt200;
    Outcome betweenAt200;
    for (int corridorSteps : {5, 25, 50, 100, kDeepCorridor}) {
        const Net net = makeDiamondNet(kRegion, kGraphSeed, corridorSteps);
        const Outcome per = runCampaign(net, perSuggestion, kSeed, kMaxEvents, kMaxRuns);
        const Outcome between = runCampaign(net, betweenRuns, kSeed, kMaxEvents, kMaxRuns);
        std::printf("  %3d steps: per crashes %zu long %zu covered %zu stimuli %zu; "
                    "between crashes %zu long %zu covered %zu stimuli %zu\n",
                    corridorSteps, per.crashes, per.longRuns, per.covered, per.stimuli,
                    between.crashes, between.longRuns, between.covered, between.stimuli);
        if (corridorSteps == kDeepCorridor) {
            perAt200 = per;
            betweenAt200 = between;
        }
    }

    // DeepSeek V4.1 Flash: would a lower evaporation rate rescue the
    // per-suggestion schedule on a long run? The rate is not a CLI knob, but
    // the engine's configuration exposes it and the question is the scaling
    // law, not the user interface. A slower decay should retain more of the
    // lesson across the deep corridor.
    Outcome perSlow;
    std::printf("  rate sweep at %d steps, per suggestion:\n", kDeepCorridor);
    for (double rate : {0.02, 0.005, 0.001, 0.0002}) {
        Guidance g = perSuggestion;
        g.evaporationRepel = rate;
        const Net net = makeDiamondNet(kRegion, kGraphSeed, kDeepCorridor);
        const Outcome o = runCampaign(net, g, kSeed, kMaxEvents, kMaxRuns);
        std::printf("    repel %g: crashes %zu long %zu covered %zu stimuli %zu\n", rate,
                    o.crashes, o.longRuns, o.covered, o.stimuli);
        if (rate == 0.005)
            perSlow = o;
    }

    // DeepSeek V4.1 Flash: the long interval is the difference. The boundary
    // schedule keeps the lesson; per-suggestion aging has almost nothing left
    // when the next run reaches the fork. The exact counts are recorded in the
    // journal; these relations are the claim.
    CHECK(betweenAt200.crashes < perAt200.crashes);
    CHECK(betweenAt200.longRuns > perAt200.longRuns);
    CHECK(betweenAt200.covered > perAt200.covered);
    // Four times slower per-suggestion aging recovers the boundary result on
    // this interval: the mechanism is retention, not the boundary itself.
    CHECK(perSlow.crashes <= betweenAt200.crashes);
    CHECK(perSlow.longRuns >= betweenAt200.longRuns);
    CHECK(perSlow.covered + 5 >= betweenAt200.covered);
}

// DeepSeek V4.1 Flash: the evaporation sweep (doku section 31). The endpoints
// were pinned above (2 % per suggestion, 2 % per run); this one moves the
// parameters gradually and records what the benchmark actually does.
//
// Measured, and now asserted: the per-suggestion repel rate from 0.005 to 0.10
// does not move the outcome at all -- 3 crashes and 3 productive runs of 6,
// about 586 covered edges -- even though the nominal retention over a 200-event
// run falls from 37 % to essentially zero. The fork is reached about five
// suggestions after a run starts, and the lesson was laid at the previous run's
// end, so only that short interval has to be survived, not the whole run. Two
// overlapping protections carry it: the (marking, T-suffix) pair repel and the
// attract of the safe route around the crash. The run boundary still matters
// (2 crashes, 4 productive runs, about 777 edges), and the same rate x run
// length keeps the same outcome. A cliff would need a much longer interval
// between the deposit and the fork, or a much weaker deposit; that is a
// calibration this benchmark deliberately does not manufacture.
void testEvaporationParametersSitOnAPlateau()
{
    constexpr int kRegion = 1000;
    constexpr int kMaxEvents = 200;
    constexpr int kMaxRuns = 6;
    const std::uint64_t kGraphSeed = 7;
    const Net net = makeDiamondNet(kRegion, kGraphSeed);
    const double kRates[] = {0.005, 0.01, 0.02, 0.05, 0.10};
    const std::uint64_t kSeeds[] = {1, 2};

    std::printf("evaporation sweep: %d runs of %d events, graph seed %llu, tsuffix 4\n", kMaxRuns,
                kMaxEvents, (unsigned long long)kGraphSeed);

    struct Row {
        double rate;
        bool betweenRuns;
        std::uint64_t seed;
        Outcome outcome;
    };
    std::vector<Row> rows;

    for (std::uint64_t seed : kSeeds) {
        for (double rate : kRates) {
            Guidance g;
            g.ants = true;
            g.tsuffix = 4;
            g.name = "per suggestion";
            g.evaporationRepel = rate;
            rows.push_back({rate, false, seed, runCampaign(net, g, seed, kMaxEvents, kMaxRuns)});
        }
        for (double rate : {0.02, 0.10}) {
            Guidance g;
            g.ants = true;
            g.tsuffix = 4;
            g.name = "between runs";
            g.betweenRuns = true;
            g.evaporationRepel = rate;
            rows.push_back({rate, true, seed, runCampaign(net, g, seed, kMaxEvents, kMaxRuns)});
        }
    }

    for (const Row &r : rows) {
        const double retention = std::pow(1.0 - r.rate, r.betweenRuns ? 1.0 : static_cast<double>(r.outcome.maxStimuli));
        std::printf("  rate %.3f %-14s seed %llu crashes %zu long %zu covered %zu maxStimuli %zu retention %.4f\n",
                    r.rate, r.betweenRuns ? "between runs" : "per suggestion", (unsigned long long)r.seed,
                    r.outcome.crashes, r.outcome.longRuns, r.outcome.covered, r.outcome.maxStimuli, retention);
    }

    // The scaling pair: the same per-run loss of repel, twice the run length.
    struct ScaleRow {
        double rate;
        int events;
        std::uint64_t seed;
        Outcome outcome;
    };
    std::vector<ScaleRow> scaling;
    std::printf("evaporation scaling: (rate, events)\n");
    for (std::uint64_t seed : kSeeds) {
        for (const std::pair<double, int> &p : {std::pair<double, int>{0.04, 100}, std::pair<double, int>{0.02, 200}}) {
            Guidance g;
            g.ants = true;
            g.tsuffix = 4;
            g.name = "scaling";
            g.evaporationRepel = p.first;
            const Outcome o = runCampaign(net, g, seed, p.second, kMaxRuns);
            std::printf("  rate %.3f events %d seed %llu crashes %zu long %zu covered %zu maxStimuli %zu\n",
                        p.first, p.second, (unsigned long long)seed, o.crashes, o.longRuns, o.covered, o.maxStimuli);
            scaling.push_back({p.first, p.second, seed, o});
        }
    }

    // The other edge of the plateau: a much faster attract decay. Even this
    // does not move the choice in this benchmark; the goal attract is re-laid
    // and the pair layer carries the lesson.
    std::vector<Outcome> attract;
    std::printf("evaporation attract side:\n");
    for (std::uint64_t seed : kSeeds) {
        Guidance g;
        g.ants = true;
        g.tsuffix = 4;
        g.name = "attract 0.50";
        g.evaporationAttract = 0.50;
        const Outcome o = runCampaign(net, g, seed, kMaxEvents, kMaxRuns);
        std::printf("  rate attract 0.500 seed %llu crashes %zu long %zu covered %zu maxStimuli %zu\n",
                    (unsigned long long)seed, o.crashes, o.longRuns, o.covered, o.maxStimuli);
        attract.push_back(o);
    }

    // --- the measured plateau ------------------------------------------------------------
    for (std::uint64_t seed : kSeeds) {
        std::vector<const Row *> per;
        std::vector<const Row *> between;
        for (const Row &r : rows) {
            if (r.seed != seed)
                continue;
            (r.betweenRuns ? between : per).push_back(&r);
        }
        CHECK(per.size() == 5);
        CHECK(between.size() == 2);
        if (per.empty() || between.empty())
            continue;

        // Every per-suggestion rate lands on the same outcome: same crashes,
        // same productive runs, coverage within the one-edge tie-break wobble.
        for (const Row *r : per) {
            CHECK(r->outcome.crashes == per.front()->outcome.crashes);
            CHECK(r->outcome.longRuns == per.front()->outcome.longRuns);
            CHECK(r->outcome.covered + 1 >= per.front()->outcome.covered);
            CHECK(r->outcome.covered <= per.front()->outcome.covered + 1);
            // The nominal retention over the longest run is tiny at the top
            // rates -- the flat outcome is not because the run was short.
            CHECK(r->outcome.maxStimuli >= 100);
        }
        CHECK(per.front()->outcome.crashes == 3);
        CHECK(per.front()->outcome.longRuns == 3);

        // Aging at the run boundary is still visibly better.
        for (const Row *r : between) {
            CHECK(r->outcome.crashes == 2);
            CHECK(r->outcome.longRuns == 4);
            CHECK(r->outcome.covered >= 700);
        }
        CHECK(between.front()->outcome.crashes < per.front()->outcome.crashes);
        CHECK(between.front()->outcome.longRuns > per.front()->outcome.longRuns);
        CHECK(between.front()->outcome.covered >= per.front()->outcome.covered + 100);
    }

    // rate x run length: the guidance profile is the same, only the run length
    // changes how much coverage a run buys.
    for (std::uint64_t seed : kSeeds) {
        const ScaleRow *shortRun = nullptr;
        const ScaleRow *longRun = nullptr;
        for (const ScaleRow &r : scaling) {
            if (r.seed != seed)
                continue;
            if (r.events == 100)
                shortRun = &r;
            else
                longRun = &r;
        }
        CHECK(shortRun && longRun);
        if (!shortRun || !longRun)
            continue;
        CHECK(shortRun->outcome.crashes == longRun->outcome.crashes);
        CHECK(shortRun->outcome.longRuns == longRun->outcome.longRuns);
        CHECK(longRun->outcome.covered > shortRun->outcome.covered * 3 / 2);
    }

    // The attract side of the plateau: no collapse at 50 % per suggestion.
    CHECK(attract.size() == 2);
    for (const Outcome &o : attract) {
        CHECK(o.crashes == 3);
        CHECK(o.longRuns == 3);
        CHECK(o.covered >= 585);
    }
}

}  // namespace

// DeepSeek V4.1 Flash: what does marking the five-step corridor as a prelude
// change in the fork campaign (v0.2.4)? The marker is a modelling claim: the
// setup is not part of the behaviour the colony should learn. The ants still
// walk the corridor and it still counts as coverage; only its teaching is
// suppressed. The pair layer keys a visit by the marking and the recent trace,
// and the trace is reset at the start of every run. The corridor therefore
// contributes no prefix to the key, but the deciding step itself -- `mine` or
// `safe2` -- remains in the trace, so the two routes still have different
// pair keys. The campaign keeps the pair-layer result: two crashes, two long
// runs, and 394 covered edges, exactly as with the corridor normal. Seeds 1--3
// agree.
//
// This is also the regression for the per-run trace reset: before the reset,
// a prelude run inherited the previous run's tail, the catastrophe pair at B
// was deposited under a key the next run could never look up, and the prelude
// campaign collapsed to the edge-only outcome (three crashes, one long run,
// 201 edges).
void testPreludeCorridorOnTheForkBenchmark()
{
    constexpr int kRegion = 1000;
    constexpr int kMaxEvents = 200;
    constexpr int kMaxRuns = 4;
    constexpr std::uint64_t kGraphSeed = 7;
    const Guidance ants{true, 4, "ants, T-suffix 4", false};

    std::printf("prelude corridor: %d runs of %d events\n", kMaxRuns, kMaxEvents);
    for (std::uint64_t seed : {1ull, 2ull, 3ull}) {
        const Net normal = makeDiamondNet(kRegion, kGraphSeed);
        Net prelude = makeDiamondNet(kRegion, kGraphSeed);
        for (Transition &t : prelude.transitions)
            if (t.id.rfind("corr", 0) == 0)
                t.pheromoneRole = PheromoneRole::Prelude;
        const Outcome n = runCampaign(normal, ants, seed, kMaxEvents, kMaxRuns);
        const Outcome p = runCampaign(prelude, ants, seed, kMaxEvents, kMaxRuns);

        std::printf("  seed %llu: normal   crashes %zu long %zu covered %zu stimuli %zu\n"
                    "          prelude  crashes %zu long %zu covered %zu stimuli %zu\n",
                    static_cast<unsigned long long>(seed), n.crashes, n.longRuns, n.covered, n.stimuli,
                    p.crashes, p.longRuns, p.covered, p.stimuli);

        CHECK(n.crashes == 2);
        CHECK(n.longRuns == 2);
        CHECK(n.covered == 394);
        CHECK(p.crashes == n.crashes);
        CHECK(p.longRuns == n.longRuns);
        CHECK(p.covered == n.covered);
        CHECK(p.stimuli == n.stimuli);
    }
}

// DeepSeek V4.1 Flash (T2, v0.3.1): can a smaller sought-target deposit let
// the catastrophe repel compete on the shared edge? The fork benchmark is
// the clean place to ask: the crash is sought, so its way in is attractive,
// and the catastrophe's later repel lands on the same saturated edge. The
// sweep changes only --target-attraction and keeps the pair layer off.
void testTargetAttractionOnTheFork()
{
    constexpr int kRegion = 1000;
    constexpr int kMaxEvents = 200;
    constexpr int kMaxRuns = 6;
    constexpr std::uint64_t kGraphSeed = 7;
    constexpr std::uint64_t kSeed = 1;
    const Net net = makeDiamondNet(kRegion, kGraphSeed);

    std::printf("target attraction sweep: edge channel only, %d runs of %d events\n",
                kMaxRuns, kMaxEvents);
    std::vector<Outcome> rows;
    for (double attraction : {0.0, 0.25, 0.5, 1.0, 2.0, 5.0, 10.0}) {
        Guidance g;
        g.ants = true;
        g.tsuffix = 0;
        g.name = "edge-only";
        g.targetAttraction = attraction;
        const Outcome o = runCampaign(net, g, kSeed, kMaxEvents, kMaxRuns);
        std::printf("  target attraction %5.2f: crashes %zu long %zu covered %zu stimuli %zu\n",
                    attraction, o.crashes, o.longRuns, o.covered, o.stimuli);
        rows.push_back(o);
    }
    // The shared edge is at tauMax under both channels in every row, so the
    // target's deposit size cannot change the saturated balance.  This is
    // the measured reason the detection feature exists.
    for (const Outcome &o : rows) {
        CHECK(o.crashes == rows.front().crashes);
        CHECK(o.longRuns == rows.front().longRuns);
        CHECK(o.covered == rows.front().covered);
        CHECK(o.stimuli == rows.front().stimuli);
    }
}

// DeepSeek V4.1 Flash (T4, v0.3.1): a large, partly explored graph and a
// frontier behind a long approach. The old ring stands for the part the
// campaign has already seen; the frontier corridor leads to the only marking
// the next campaign should care about. The recipe is the one in TODO.md: make
// the frontier marking an intentional target, mark the milestones on its
// approach, and mark the setup corridor as a prelude. The test compares the
// recipe with the same model where the frontier is an ordinary target marking
// and no transition carries a milestone.
Net makeFrontierNet(int preludeSteps, int oldRegion, int frontierSteps,
                    bool intentionalTarget, bool milestones, bool prelude)
{
    NetBuilder b("frontier-benchmark");
    std::vector<PlaceIndex> corridor;
    for (int i = 0; i < preludeSteps; ++i)
        corridor.push_back(b.place("p" + std::to_string(i)));
    const auto hub = b.place("H");

    for (int i = 0; i < preludeSteps - 1; ++i) {
        const auto t = b.transition("pre" + std::to_string(i), TransitionKind::Controllable,
                                    "pre" + std::to_string(i));
        b.input(corridor[static_cast<std::size_t>(i)], t)
            .output(t, corridor[static_cast<std::size_t>(i) + 1]);
    }
    const auto preLast = b.transition("pre" + std::to_string(preludeSteps - 1),
                                      TransitionKind::Controllable,
                                      "pre" + std::to_string(preludeSteps - 1));
    b.input(corridor[static_cast<std::size_t>(preludeSteps - 1)], preLast).output(preLast, hub);

    // The large part: many short branches, so the hub really is a choice
    // between a lot of old behaviour and the one branch that matters.
    for (int i = 0; i < oldRegion; ++i) {
        const auto p = b.place("old" + std::to_string(i));
        const auto go = b.transition("old" + std::to_string(i) + "_go",
                                     TransitionKind::Controllable,
                                     "old" + std::to_string(i) + "_go");
        b.input(hub, go).output(go, p);
        const auto back = b.transition("old" + std::to_string(i) + "_back",
                                       TransitionKind::Controllable,
                                       "old" + std::to_string(i) + "_back");
        b.input(p, back).output(back, hub);
    }

    // The frontier: a long corridor and the marking the campaign seeks.
    std::vector<PlaceIndex> frontier;
    for (int i = 0; i < frontierSteps; ++i)
        frontier.push_back(b.place("f" + std::to_string(i)));
    const auto front = b.transition("frontier", TransitionKind::Controllable, "frontier");
    b.input(hub, front).output(front, frontier[0]);
    if (milestones)
        b.milestone(front, 1);
    for (int i = 0; i < frontierSteps - 1; ++i) {
        const auto t = b.transition("f" + std::to_string(i) + "_next",
                                    TransitionKind::Controllable,
                                    "f" + std::to_string(i) + "_next");
        b.input(frontier[static_cast<std::size_t>(i)], t)
            .output(t, frontier[static_cast<std::size_t>(i) + 1]);
    }

    b.initial("start", {{corridor[0], 1}});
    // The frontier marking is the first state of the unexplored corridor:
    // the campaign's job is to get there, and the corridor beyond is what the
    // next campaign continues from.
    b.targetMarking("frontier-entry", {{frontier[0], 1}},
                    MatchMode::Exact, intentionalTarget);
    Net net = b.build();
    if (prelude)
        for (Transition &t : net.transitions)
            if (t.id.rfind("pre", 0) == 0)
                t.pheromoneRole = PheromoneRole::Prelude;
    return net;
}

void testFrontierTargetRecipe()
{
    constexpr int kPreludeSteps = 20;
    constexpr int kOldRegion = 600;
    constexpr int kFrontierSteps = 50;
    constexpr int kMaxEvents = 200;
    constexpr int kMaxRuns = 4;
    const Guidance ants{true, 0, "ants"};
    Guidance targetAnts = ants;
    targetAnts.targetPriority = true;
    Guidance recipeAnts = targetAnts;

    std::printf("frontier recipe: %d old branches, %d-step prelude, %d-step frontier, "
                "%d runs of %d events\n",
                kOldRegion, kPreludeSteps, kFrontierSteps, kMaxRuns, kMaxEvents);
    for (std::uint64_t seed : {1ull, 2ull}) {
        const Net plain = makeFrontierNet(kPreludeSteps, kOldRegion, kFrontierSteps,
                                          false, false, false);
        const Net target = makeFrontierNet(kPreludeSteps, kOldRegion, kFrontierSteps,
                                          true, false, false);
        const Net recipe = makeFrontierNet(kPreludeSteps, kOldRegion, kFrontierSteps,
                                          true, true, true);
        const Outcome p = runCampaign(plain, ants, seed, kMaxEvents, kMaxRuns);
        const Outcome t = runCampaign(target, targetAnts, seed, kMaxEvents, kMaxRuns);
        const Outcome r = runCampaign(recipe, recipeAnts, seed, kMaxEvents, kMaxRuns);
        std::printf("  seed %llu plain   runs %zu goal %llu covered %zu stop '%s'\n",
                    (unsigned long long)seed, p.runs, (unsigned long long)p.goalHits, p.covered,
                    p.stopReason.c_str());
        std::printf("          target  runs %zu goal %llu covered %zu stop '%s'\n",
                    t.runs, (unsigned long long)t.goalHits, t.covered, t.stopReason.c_str());
        std::printf("          recipe  runs %zu goal %llu covered %zu milestone %d "
                    "prelude attract %.2f frontier attract %.2f stop '%s'\n",
                    r.runs, (unsigned long long)r.goalHits, r.covered, r.milestoneReached ? 1 : 0,
                    r.preludeAttract, r.frontierAttract, r.stopReason.c_str());

        // Without the frontier target the campaign spends its runs on the
        // large old region and never enters the one-step frontier.
        CHECK(!p.targetReached);
        CHECK(p.goalHits == 0);
        CHECK(p.runs == static_cast<std::size_t>(kMaxRuns));
        // The priority target is the decisive lever: the suggester routes to
        // it in the first run, before the old branches' fresh edges win.
        CHECK(t.targetReached);
        CHECK(t.runs == 1);
        CHECK(t.goalHits >= 1);
        CHECK(!t.milestoneReached);
        // The recipe reaches it just as fast, and the modelling claims hold:
        // the frontier step is a milestone, and the prelude corridor teaches
        // no pheromone while the frontier edge does.
        CHECK(r.targetReached);
        CHECK(r.runs == 1);
        CHECK(r.goalHits >= 1);
        CHECK(r.milestoneReached);
        CHECK(r.preludeAttract == 0.0);
        CHECK(r.frontierAttract > 0.0);
        CHECK(r.covered == t.covered);
    }
}

int main()
{
    const std::pair<const char *, void (*)()> tests[] = {
        {"thePheromonesKeepTheCampaignOffACrashingShortcut",
         testThePheromonesKeepTheCampaignOffACrashingShortcut},
        {"evaporationBetweenRunsKeepsProgress", testEvaporationBetweenRunsKeepsProgress},  // DeepSeek V4.1 Flash
        {"evaporationContrastAtFourHundredEvents",
         testEvaporationContrastAtFourHundredEvents},  // DeepSeek V4.1 Flash
        {"deepCorridorMakesBoundaryEvaporationMatter",
         testDeepCorridorMakesBoundaryEvaporationMatter},  // DeepSeek V4.1 Flash
        {"evaporationParametersSitOnAPlateau",
         testEvaporationParametersSitOnAPlateau},  // DeepSeek V4.1 Flash
        {"preludeCorridorOnTheForkBenchmark",
         testPreludeCorridorOnTheForkBenchmark},  // DeepSeek V4.1 Flash
        {"targetAttractionOnTheFork", testTargetAttractionOnTheFork},  // DeepSeek V4.1 Flash (T2)
        {"frontierTargetRecipe", testFrontierTargetRecipe},  // DeepSeek V4.1 Flash (T4)
    };
    for (const auto &t : tests) {
        const int before = g_failures;
        t.second();
        std::printf("%s %s\n", g_failures == before ? "PASS" : "FAIL", t.first);
    }
    std::printf("%d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
