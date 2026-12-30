// Tests for the ant colony: back-propagation depth, the three kinds of
// events (catastrophes, targets, unexplored territory), saturation,
// evaporation, determinism, and the colony's influence on the suggester.
#include "ElevatorModel.h"
#include "engine/AntColony.h"
#include "engine/BeliefTracker.h"
#include "engine/CoverageDb.h"
#include "engine/ReachabilityGraph.h"
#include "engine/Suggester.h"
#include "engine/TSuffix.h"
#include "model/NetBuilder.h"

#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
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

static bool near(double a, double b, double eps = 1e-6) { return std::fabs(a - b) <= eps; }

static StateId findState(const ReachabilityGraph &g, const Marking &m)
{
    for (StateId s = 0; s < g.numStates(); ++s)
        if (g.marking(s) == m)
            return s;
    return kNoState;
}

static bool firePath(CoverageDb &db, ReachabilityGraph &rg, const std::vector<std::string> &ids)
{
    for (const std::string &id : ids) {
        const auto t = rg.net().findTransition(id);
        if (!t || !db.runOpen())
            return false;
        rg.expand(db.currentState());
        const auto e = rg.findEdge(db.currentState(), *t);
        if (!e || !db.step(*e))
            return false;
    }
    return true;
}

static void pathRun(CoverageDb &db, ReachabilityGraph &rg, std::size_t initial,
                    const std::vector<std::string> &ids)
{
    db.beginRun(rg.addInitial(initial));
    CHECK(firePath(db, rg, ids));
    db.endRun(RunOutcome::Completed);
}

// A chain p0 -t0-> p1 -t1-> ... -t6-> p7: eight states S0..S7 and edges 0..6
// (edge i is S_i -> S_{i+1}) once fully explored. All inputs.
static Net makeChain(bool errorAtEnd)
{
    NetBuilder b;
    std::vector<PlaceIndex> p;
    for (int i = 0; i < 8; ++i)
        p.push_back(b.place("p" + std::to_string(i)));
    for (int i = 0; i < 7; ++i) {
        const auto t = b.transition("t" + std::to_string(i), TransitionKind::Controllable,
                                    "t" + std::to_string(i));
        b.input(p[static_cast<std::size_t>(i)], t).output(t, p[static_cast<std::size_t>(i) + 1]);
    }
    b.initial("start", {{p[0], 1}});
    if (errorAtEnd) {
        ErrorOptions o;
        o.targetHits = 2;
        b.errorMarking("end", {{p[7], 1}}, MatchMode::Exact, o);
    }
    return b.build();
}

static std::vector<std::string> chainPath()
{
    return {"t0", "t1", "t2", "t3", "t4", "t5", "t6"};
}

// ---------------------------------------------------------------------------
// Back-propagation
// ---------------------------------------------------------------------------

static void testBackpropDepthIsAtLeastFive()
{
    const Net net = makeChain(false);
    ReachabilityGraph rg(net);
    rg.addInitial(0);
    rg.exploreAll();
    CoverageDb db(rg);

    for (unsigned asked : {0u, 1u, 4u, 5u}) {
        AntConfig cfg;
        cfg.backpropDepth = asked;
        CHECK(AntColony(rg, db, cfg).backpropDepth() == 5);
    }
    AntConfig deeper;
    deeper.backpropDepth = 8;
    CHECK(AntColony(rg, db, deeper).backpropDepth() == 8);
}

static void testDepositReachesExactlyFivePreviousNodes()
{
    const Net net = makeChain(false);
    ReachabilityGraph rg(net);
    rg.addInitial(0);
    rg.exploreAll();
    CoverageDb db(rg);

    AntConfig cfg;
    cfg.depthDecay = 0.5;
    AntColony colony(rg, db, cfg);
    colony.depositAttract(7, 1.0);  // an event at S7

    // Five nodes behind S7 are S6..S2; the edges entering S7..S3 get 1, 1/2, 1/4, 1/8, 1/16.
    CHECK(near(colony.attract(6), 1.0));
    CHECK(near(colony.attract(5), 0.5));
    CHECK(near(colony.attract(4), 0.25));
    CHECK(near(colony.attract(3), 0.125));
    CHECK(near(colony.attract(2), 0.0625));
    CHECK(colony.attract(1) == 0.0);  // the sixth node back is out of reach
    CHECK(colony.attract(0) == 0.0);
    CHECK(colony.repel(6) == 0.0);    // the other channel is untouched

    // A deeper setting reaches further.
    AntConfig wide = cfg;
    wide.backpropDepth = 8;
    AntColony deepColony(rg, db, wide);
    deepColony.depositRepel(7, 1.0);
    CHECK(near(deepColony.repel(0), 1.0 / 64.0));  // depth 6
}

static void testDepositsAreCappedAtTauMax()
{
    const Net net = makeChain(false);
    ReachabilityGraph rg(net);
    rg.addInitial(0);
    rg.exploreAll();
    CoverageDb db(rg);
    AntConfig cfg;
    cfg.depthDecay = 0.5;
    cfg.tauMax = 10.0;
    AntColony colony(rg, db, cfg);
    colony.depositAttract(7, 100.0);
    CHECK(near(colony.attract(6), 10.0));  // 100 -> capped
    CHECK(near(colony.attract(5), 10.0));  // 50 -> capped
    CHECK(near(colony.attract(4), 10.0));  // 25 -> capped
    CHECK(near(colony.attract(3), 10.0));  // 12.5 -> capped
    CHECK(near(colony.attract(2), 6.25));  // below the cap
    colony.depositAttract(7, 100.0);
    CHECK(near(colony.attract(2), 10.0));  // repeated deposits add up to the cap, not beyond
}

// GLM-5.3-Flash: a catastrophe's deposit is priced by the way in. The longer
// the path to the error state, the more campaign time a repeat visit wastes,
// so the base deposit grows with the inputs the run spent getting there --
// up to the cap, beyond which however long the run was makes no difference.
static void testCatastropheDepositGrowsWithTheWayIn()
{
    const AntConfig cfg;  // base 3.0, a quarter extra per input, 8 inputs counted at most
    CHECK(near(cfg.catastropheDeposit(0), 3.0));    // no way in: the flat deposit
    CHECK(near(cfg.catastropheDeposit(1), 3.75));   // one input in: base plus a quarter
    CHECK(near(cfg.catastropheDeposit(4), 6.0));    // four inputs in: twice the base
    CHECK(near(cfg.catastropheDeposit(8), 9.0));    // the cap: three times the base
    CHECK(near(cfg.catastropheDeposit(100), 9.0));  // a very long run changes nothing more

    AntConfig flat;                 // the old behaviour is one switch away
    flat.catastropheTimeWeight = 0.0;
    CHECK(near(flat.catastropheDeposit(5), 3.0));

    AntConfig shortReach;           // weight and cap are independent knobs
    shortReach.catastropheTimeWeight = 1.0;
    shortReach.catastropheTimeCap = 2;
    CHECK(near(shortReach.catastropheDeposit(9), 9.0));
    CHECK(near(shortReach.catastropheDeposit(1), 6.0));
}

// ---------------------------------------------------------------------------
// What ants meet
// ---------------------------------------------------------------------------

static void testAnAntThatFindsATargetMarksTheWayIn()
{
    const Net net = makeChain(true);  // error marking at S7, target 2 hits
    ReachabilityGraph rg(net);
    rg.addInitial(0);
    rg.exploreAll();
    CoverageConfig ccfg;
    ccfg.threshold = 5;  // edges visited once are not saturated
    CoverageDb db(rg, ccfg);
    pathRun(db, rg, 0, chainPath());  // covers every edge and reaches S7 once: 1 of 2 hits

    AntConfig cfg;
    cfg.antsPerIteration = 1;
    cfg.depthDecay = 0.5;
    cfg.evaporationAttract = 0.0;
    cfg.maxSteps = 20;
    AntColony colony(rg, db, cfg);
    colony.iterate({0});

    CHECK(colony.stats().foundTarget == 1 && colony.stats().died == 0);
    // Target deposit 2.0 at S7, five nodes back.
    CHECK(near(colony.attract(6), 2.0));
    CHECK(near(colony.attract(5), 1.0));
    CHECK(near(colony.attract(4), 0.5));
    CHECK(near(colony.attract(3), 0.25));
    CHECK(near(colony.attract(2), 0.125));
    CHECK(colony.attract(1) == 0.0 && colony.attract(0) == 0.0);
}

// s0 -go-> e (an avoided error: a catastrophe), s0 -safe-> t -back-> s0
static Net makeCatastropheNet()
{
    NetBuilder b;
    const auto s0 = b.place("s0");
    const auto e = b.place("e");
    const auto t = b.place("t");
    const auto go = b.transition("go", TransitionKind::Controllable, "go");
    const auto safe = b.transition("safe", TransitionKind::Controllable, "safe");
    const auto back = b.transition("back", TransitionKind::Observable, "back");
    b.input(s0, go).output(go, e);
    b.input(s0, safe).output(safe, t);
    b.input(t, back).output(back, s0);
    b.initial("start", {{s0, 1}});
    ErrorOptions o;
    o.policy = TargetPolicy::Avoid;
    b.errorMarking("bad", {{e, 1}}, MatchMode::Exact, o);
    return b.build();
}

static void testCatastrophesRepelAndAreAvoidedAfterwards()
{
    const Net net = makeCatastropheNet();
    ReachabilityGraph rg(net);
    const StateId s0 = rg.addInitial(0);
    rg.exploreAll();
    CoverageDb db(rg);

    AntConfig cfg;
    cfg.seed = 7;
    cfg.maxSteps = 10;
    AntColony colony(rg, db, cfg);

    const EdgeId go = *rg.findEdge(s0, *net.findTransition("go"));
    const EdgeId safe = *rg.findEdge(s0, *net.findTransition("safe"));
    CHECK(near(colony.inputWeight(go), colony.inputWeight(safe)));  // no preference to start with

    for (int i = 0; i < 10; ++i)
        colony.iterate({s0});

    CHECK(colony.stats().died >= 1);  // ants learn about the catastrophe by dying in it
    CHECK(colony.stats().died < colony.stats().ants / 4);
    CHECK(colony.repel(go) > 0.0);
    // The signal also spills, weaker, onto the edges that lead back to the place
    // where the catastrophe can happen (safe -> back -> s0 -> go): that is
    // back-propagation through a cycle. The direct way in is marked far more.
    CHECK(colony.repel(safe) < colony.repel(go));
    CHECK(colony.attract(safe) > 0.0);  // the other way leads to unexplored edges
    // The colony now strongly prefers the safe input.
    CHECK(colony.inputWeight(go) < 0.1 * colony.inputWeight(safe));

    // Repellent pheromone evaporates slowly, and keeps ageing without ants.
    const double before = colony.repel(go);
    for (int i = 0; i < 50; ++i)
        colony.iterate({});
    CHECK(colony.repel(go) < before);
    CHECK(near(colony.repel(go), before * std::pow(0.98, 50), before * 0.01));
}

// DeepSeek V4.1 Flash: evaporation can wait for the run boundary (doku
// section 27). Without it, a lesson halves every ~34 suggestions: a run with
// hundreds of suggestions keeps only a few percent of what it learned early.
// With the boundary, the ants still walk, but one run costs one aging step.
static void testAgingCanWaitForTheRunBoundary()
{
    const Net net = makeChain(false);
    ReachabilityGraph rg(net);
    rg.addInitial(0);
    rg.exploreAll();
    CoverageDb db(rg);

    const auto t2 = *net.findTransition("t2");  // S2 -> S3
    const StateId s3 = findState(rg, Marking{0, 0, 0, 1, 0, 0, 0, 0});
    const EdgeId intoS3 = *rg.findEdge(s3 - 1, t2);

    AntConfig cfg;
    cfg.tsuffixLength = 4;
    cfg.antsPerIteration = 0;  // no walks: only the aging is under test
    AntColony colony(rg, db, cfg);
    TraceCascade cascade;
    cascade.setLength(4);
    cascade.push(stepHashOf(net.transitions[t2]));

    colony.depositRepel(s3, 9.0);
    colony.depositPairRepel(s3, cascade, 9.0);
    const double edgeBefore = colony.repel(intoS3);
    const double pairBefore = colony.pairRepel(s3, cascade);
    CHECK(near(edgeBefore, 9.0));
    CHECK(near(pairBefore, 9.0));

    // 200 suggestions of one long run: nothing ages.
    for (int i = 0; i < 200; ++i)
        colony.iterate({}, /*evaporate=*/false);
    CHECK(near(colony.repel(intoS3), edgeBefore));
    CHECK(near(colony.pairRepel(s3, cascade), pairBefore));

    // One run boundary: exactly one evaporation step.
    colony.age();
    CHECK(near(colony.repel(intoS3), edgeBefore * 0.98, 1e-6));
    CHECK(near(colony.pairRepel(s3, cascade), pairBefore * 0.98, 1e-6));

    // The old behaviour: 200 per-suggestion agings leave 1.8% of the lesson.
    AntColony perSuggestion(rg, db, cfg);
    perSuggestion.depositRepel(s3, 9.0);
    for (int i = 0; i < 200; ++i)
        perSuggestion.iterate({});
    CHECK(near(perSuggestion.repel(intoS3), 9.0 * std::pow(0.98, 200), 1e-3));
    CHECK(perSuggestion.repel(intoS3) < 0.02 * 9.0);
}

static void testMaturedTargetsAreSparedByMergeEvaporation()
{
    // DeepSeek V4.1 Flash: the merge-time exception (doku section 34). The
    // chain ends in an error marking with targetHits 2; two full paths mature
    // it. Its way in then keeps the catastrophe pheromone through age(true),
    // while an ordinary state's deposits and pairs age at the usual rates.
    const Net net = makeChain(true);
    ReachabilityGraph rg(net);
    rg.addInitial(0);
    rg.exploreAll();
    CoverageDb db(rg);
    pathRun(db, rg, 0, chainPath());
    pathRun(db, rg, 0, chainPath());
    CHECK(db.isErrorSatisfied(0));

    const auto t5 = *net.findTransition("t5");
    const auto t6 = *net.findTransition("t6");
    const StateId s6 = findState(rg, Marking{0, 0, 0, 0, 0, 0, 1, 0});
    const StateId s7 = findState(rg, Marking{0, 0, 0, 0, 0, 0, 0, 1});
    const EdgeId intoS6 = *rg.findEdge(s6 - 1, t5);
    const EdgeId intoS7 = *rg.findEdge(s6, t6);

    TraceCascade atS6;
    atS6.setLength(4);
    atS6.push(stepHashOf(net.transitions[t5]));
    TraceCascade atS7;
    atS7.setLength(4);
    atS7.push(stepHashOf(net.transitions[t6]));

    AntConfig cfg;
    cfg.tsuffixLength = 4;
    cfg.antsPerIteration = 0;
    AntColony colony(rg, db, cfg);
    colony.depositRepel(s7, 9.0);  // the matured error's way in
    colony.depositPairRepel(s7, atS7, 9.0);
    colony.depositPairRepel(s6, atS6, 9.0);  // an ordinary arrival
    CHECK(near(colony.repel(intoS7), 9.0));
    CHECK(near(colony.pairRepel(s7, atS7), 9.0));
    const double ordinaryEdge = colony.repel(intoS6);
    CHECK(near(ordinaryEdge, 6.3));  // one back-propagation step at depthDecay 0.7

    colony.age(/*spareMatureTargets=*/true);
    CHECK(near(colony.repel(intoS7), 9.0));       // matured: spared
    CHECK(near(colony.pairRepel(s7, atS7), 9.0));  // its pair: spared too
    CHECK(near(colony.repel(intoS6), ordinaryEdge * 0.98));
    CHECK(near(colony.pairRepel(s6, atS6), 9.0 * 0.98));

    // Without the exception the same boundary ages the matured way in too.
    colony.age();
    CHECK(near(colony.repel(intoS7), 9.0 * 0.98));
    CHECK(near(colony.pairRepel(s7, atS7), 9.0 * 0.98));
}

static void testUnexploredTerritoryAttractsAndLazyExpansionIsBudgeted()
{
    // s0 -a-> s1 -b-> s2, explored lazily; nothing covered yet.
    NetBuilder b;
    const auto s0 = b.place("s0");
    const auto s1 = b.place("s1");
    const auto s2 = b.place("s2");
    const auto a = b.transition("a", TransitionKind::Controllable, "a");
    const auto bt = b.transition("b", TransitionKind::Controllable, "b");
    b.input(s0, a).output(a, s1);
    b.input(s1, bt).output(bt, s2);
    b.initial("start", {{s0, 1}});
    const Net net = b.build();

    {   // the ants may expand: they reach s1, see the uncovered edge b, and mark the way in
        ReachabilityGraph rg(net);
        const StateId start = rg.addInitial(0);
        CoverageDb db(rg);
        AntConfig cfg;
        cfg.antsPerIteration = 1;
        cfg.evaporationAttract = 0.0;
        AntColony colony(rg, db, cfg);
        colony.iterate({start});
        CHECK(colony.stats().foundUnexplored == 1);
        CHECK(near(colony.attract(0), 1.0));  // the edge s0 -> s1
    }
    {   // no budget to expand: the ant cannot even leave the unexpanded start
        ReachabilityGraph rg(net);
        const StateId start = rg.addInitial(0);
        CoverageDb db(rg);
        AntConfig cfg;
        cfg.antsPerIteration = 1;
        cfg.expansionBudget = 0;
        AntColony colony(rg, db, cfg);
        colony.iterate({start});
        CHECK(colony.stats().exhausted == 1 && colony.stats().foundUnexplored == 0);
        CHECK(rg.numExpanded() == 0);
    }
    {   // the frontier deposit is the configurable amount (v0.2.3)
        ReachabilityGraph rg(net);
        const StateId start = rg.addInitial(0);
        CoverageDb db(rg);
        AntConfig cfg;
        cfg.antsPerIteration = 1;
        cfg.evaporationAttract = 0.0;
        cfg.depositUnexplored = 7.5;
        AntColony colony(rg, db, cfg);
        colony.iterate({start});
        CHECK(colony.stats().foundUnexplored == 1);
        CHECK(near(colony.attract(0), 7.5));
    }
    {   // an exceptionally high amount is capped like every deposit
        ReachabilityGraph rg(net);
        const StateId start = rg.addInitial(0);
        CoverageDb db(rg);
        AntConfig cfg;
        cfg.antsPerIteration = 1;
        cfg.evaporationAttract = 0.0;
        cfg.depositUnexplored = 1000.0;
        AntColony colony(rg, db, cfg);
        colony.iterate({start});
        CHECK(colony.stats().foundUnexplored == 1);
        CHECK(near(colony.attract(0), cfg.tauMax));
    }
}

static void testSaturatedEdgesLoseTheirAttraction()
{
    const Net net = makeChain(false);
    ReachabilityGraph rg(net);
    rg.addInitial(0);
    rg.exploreAll();
    CoverageDb db(rg);  // threshold 1
    AntConfig cfg;
    cfg.depthDecay = 0.5;
    cfg.evaporationAttract = 0.0;
    AntColony colony(rg, db, cfg);

    colony.depositAttract(7, 1.0);
    CHECK(colony.attract(6) > 0.0 && colony.attract(5) > 0.0);

    pathRun(db, rg, 0, {"t0", "t1", "t2", "t3", "t4", "t5"});  // saturates edges 0..5, not edge 6
    colony.iterate({});                                         // only ages / sweeps
    CHECK(colony.attract(5) == 0.0);   // saturated: wiped
    CHECK(colony.attract(2) == 0.0);
    CHECK(colony.attract(6) > 0.0);    // still worth reaching
}

static void testAttractiveAndRepellentPheromoneEvaporateAtDifferentRates()
{
    const Net net = makeChain(false);
    ReachabilityGraph rg(net);
    rg.addInitial(0);
    rg.exploreAll();
    CoverageDb db(rg);
    AntConfig cfg;
    AntColony colony(rg, db, cfg);
    colony.depositAttract(7, 1.0);
    colony.depositRepel(7, 1.0);
    for (int i = 0; i < 10; ++i)
        colony.iterate({});
    CHECK(near(colony.attract(6), std::pow(0.90, 10), 1e-4));
    CHECK(near(colony.repel(6), std::pow(0.98, 10), 1e-4));
    CHECK(colony.repel(6) > colony.attract(6));  // the memory of a catastrophe lasts longer

    // DeepSeek V4.1 Flash: both rates are configuration, not constants
    // (v0.2.4); the aging step uses each channel's own value.
    AntConfig custom;
    custom.evaporationAttract = 0.25;
    custom.evaporationRepel = 0.4;
    custom.antsPerIteration = 0;
    AntColony configured(rg, db, custom);
    configured.depositAttract(7, 1.0);
    configured.depositRepel(7, 1.0);
    configured.age();
    CHECK(near(configured.attract(6), 0.75, 1e-5));
    CHECK(near(configured.repel(6), 0.60, 1e-5));
}

static void testInputWeightCombinesPheromoneAndNovelty()
{
    // s0 -x-> s1 -ox-> s0 and s0 -y-> s2 -oy-> s0
    NetBuilder b;
    const auto s0 = b.place("s0");
    const auto s1 = b.place("s1");
    const auto s2 = b.place("s2");
    const auto x = b.transition("x", TransitionKind::Controllable, "x");
    const auto ox = b.transition("ox", TransitionKind::Observable, "ox");
    const auto y = b.transition("y", TransitionKind::Controllable, "y");
    const auto oy = b.transition("oy", TransitionKind::Observable, "oy");
    b.input(s0, x).output(x, s1);
    b.input(s1, ox).output(ox, s0);
    b.input(s0, y).output(y, s2);
    b.input(s2, oy).output(oy, s0);
    b.initial("start", {{s0, 1}});
    const Net net = b.build();

    ReachabilityGraph rg(net);
    const StateId start = rg.addInitial(0);
    rg.exploreAll();
    const EdgeId ex = *rg.findEdge(start, x);
    const EdgeId ey = *rg.findEdge(start, y);
    const StateId sx = rg.edge(ex).target;
    const StateId sy = rg.edge(ey).target;

    {   // untouched: equal, and 0.1 each (no pheromone, no hits)
        CoverageDb db(rg);
        AntColony colony(rg, db);
        CHECK(near(colony.inputWeight(ex), 0.1) && near(colony.inputWeight(ey), 0.1));
    }
    // The model is a cycle, so a deposit also spills onto the other branch: from the
    // event state the walk goes back through s0 and reaches the other input two steps
    // behind, with the default decay of 0.7 per step (0.7^2 = 0.49).
    {   // repellent pheromone lowers the weight: exp(-3) at the event, exp(-1.47) at the spill
        CoverageDb db(rg);
        AntColony colony(rg, db);
        colony.depositRepel(sx, 3.0);
        CHECK(near(colony.repel(ex), 3.0) && near(colony.repel(ey), 3.0 * 0.49, 1e-5));
        CHECK(near(colony.inputWeight(ex), 0.1 * std::exp(-3.0), 1e-6));
        CHECK(near(colony.inputWeight(ey), 0.1 * std::exp(-3.0 * 0.49), 1e-5));
        CHECK(colony.inputWeight(ex) < colony.inputWeight(ey));
    }
    {   // attractive pheromone raises it
        CoverageDb db(rg);
        AntColony colony(rg, db);
        colony.depositAttract(sy, 5.0);
        CHECK(near(colony.inputWeight(ey), 5.1, 1e-5));
        CHECK(near(colony.inputWeight(ex), 0.1 + 5.0 * 0.49, 1e-5));
        CHECK(colony.inputWeight(ey) > colony.inputWeight(ex));
    }
    {   // novelty: a visited edge is less interesting, a saturated one hardly at all
        CoverageConfig ccfg;
        ccfg.threshold = 3;
        CoverageDb db(rg, ccfg);
        AntColony colony(rg, db);
        pathRun(db, rg, 0, {"x"});
        CHECK(near(colony.inputWeight(ex), 0.1 * 0.5));  // 1/(1+1)
        pathRun(db, rg, 0, {"x"});
        pathRun(db, rg, 0, {"x"});
        CHECK(near(colony.inputWeight(ex), 0.1 * 0.01));  // saturated
        CHECK(near(colony.inputWeight(ey), 0.1));
    }
}

// ---------------------------------------------------------------------------
// Determinism and sanity
// ---------------------------------------------------------------------------

static void testSameSeedSameColony()
{
    const Net net = testmodels::makeElevatorNet();
    std::vector<double> attract[2], repel[2];
    AntStats stats[2];
    for (int run = 0; run < 2; ++run) {
        ReachabilityGraph rg(net);
        const StateId start = rg.addInitial(0);
        CoverageDb db(rg);
        AntConfig cfg;
        cfg.seed = 42;
        AntColony colony(rg, db, cfg);
        for (int i = 0; i < 30; ++i)
            colony.iterate({start});
        for (EdgeId e = 0; e < rg.numEdges(); ++e) {
            attract[run].push_back(colony.attract(e));
            repel[run].push_back(colony.repel(e));
        }
        stats[run] = colony.stats();
    }
    CHECK(attract[0] == attract[1] && repel[0] == repel[1]);
    CHECK(stats[0].ants == stats[1].ants && stats[0].foundUnexplored == stats[1].foundUnexplored);
    CHECK(!attract[0].empty());
}

static void testPheromoneStaysWithinBounds()
{
    const Net net = testmodels::makeElevatorNet();
    ReachabilityGraph rg(net);
    const StateId start = rg.addInitial(0);
    CoverageDb db(rg);
    AntConfig cfg;
    cfg.tauMax = 3.0;
    AntColony colony(rg, db, cfg);
    for (int i = 0; i < 100; ++i)
        colony.iterate({start});
    CHECK(colony.stats().ants == 100 * cfg.antsPerIteration);
    bool inBounds = true;
    for (EdgeId e = 0; e < rg.numEdges(); ++e) {
        inBounds = inBounds && colony.attract(e) >= 0.0 && colony.attract(e) <= 3.0
                   && colony.repel(e) >= 0.0 && colony.repel(e) <= 3.0;
    }
    CHECK(inBounds);
}

// CoPilot (T0, v0.3.0): MMAS starts every attractive trail at tauMax, keeps
// it at or above tauMin through evaporation, and raises it by deposits; the
// repellent channel keeps its [0, tauMax] range and no floor.
static void testMMASStartsAtTheCeilingAndKeepsItsFloor()
{
    const Net net = makeChain(false);
    ReachabilityGraph rg(net);
    rg.addInitial(0);
    rg.exploreAll();
    CoverageDb db(rg);

    AntConfig cfg;
    cfg.algorithm = AntAlgorithm::MMAS;
    cfg.tauMax = 10.0;
    cfg.mmasTauMinRatio = 0.1;
    cfg.evaporationAttract = 0.5;
    cfg.evaporationRepel = 0.5;
    cfg.antsPerIteration = 0;
    AntColony colony(rg, db, cfg);
    CHECK(colony.algorithm() == AntAlgorithm::MMAS);
    CHECK(near(colony.tauMin(), 1.0));
    for (EdgeId e = 0; e < rg.numEdges(); ++e) {
        CHECK(near(colony.attract(e), 10.0));  // optimistic start
        CHECK(near(colony.repel(e), 0.0));
    }

    colony.age();
    CHECK(near(colony.attract(0), 5.0));
    for (int i = 0; i < 10; ++i)
        colony.age();
    for (EdgeId e = 0; e < rg.numEdges(); ++e)
        CHECK(near(colony.attract(e), 1.0));  // never below tauMin

    colony.depositAttract(7, 0.5);
    CHECK(near(colony.attract(6), 1.5));  // a deposit raises the floor
    colony.depositAttract(7, 100.0);
    CHECK(near(colony.attract(6), 10.0));  // and is still capped

    colony.depositRepel(7, 1.0);
    CHECK(near(colony.repel(6), 1.0));
    for (int i = 0; i < 100; ++i)
        colony.age();
    CHECK(colony.repel(6) >= 0.0 && colony.repel(6) < 0.01);  // no repel floor
}

static void testMMASSaturationLeavesTheFloorAndEraseReturnsToIt()
{
    const Net net = makeChain(false);
    ReachabilityGraph rg(net);
    rg.addInitial(0);
    rg.exploreAll();
    CoverageDb db(rg);

    AntConfig cfg;
    cfg.algorithm = AntAlgorithm::MMAS;
    cfg.tauMax = 10.0;
    cfg.mmasTauMinRatio = 0.1;
    cfg.evaporationAttract = 0.0;
    cfg.antsPerIteration = 0;
    AntColony colony(rg, db, cfg);
    colony.depositAttract(7, 10.0);

    pathRun(db, rg, 0, {"t0", "t1", "t2", "t3", "t4", "t5"});  // saturates edges 0..5
    colony.iterate({});
    CHECK(near(colony.attract(5), 1.0));   // saturated: the floor, not zero
    CHECK(near(colony.attract(6), 10.0));  // still worth reaching

    // Erasing a transition removes its lesson and returns its trails to the
    // MMAS floor, the lowest value the rule allows.
    colony.depositAttract(7, 10.0);
    const TransitionIndex t5 = *net.findTransition("t5");
    const AntColony::EraseResult erased = colony.eraseTransition(t5);
    CHECK(erased.edges == 1);
    for (EdgeId e = 0; e < rg.numEdges(); ++e)
        if (rg.edge(e).transition == t5)
            CHECK(near(colony.attract(e), 1.0));
}

// DeepSeek V4.1 Flash (T17, v0.3.6): MMAS's attractive floor and the classic
// saturated novelty (0.01) are separate factors, so a saturated MMAS edge
// carries both.  With the default 0.05 ratio the floor is 0.5; the weight of
// the saturated edge is therefore (0.5 + 0.1) * 0.01, not 0.01 or 0.5 alone.
static void testMMASSaturatedWeightKeepsBothFloors()
{
    const Net net = makeChain(false);
    ReachabilityGraph rg(net);
    rg.addInitial(0);
    rg.exploreAll();
    CoverageDb db(rg);

    AntConfig cfg;
    cfg.algorithm = AntAlgorithm::MMAS;
    cfg.tauMax = 10.0;
    cfg.mmasTauMinRatio = 0.05;
    cfg.evaporationAttract = 0.0;
    cfg.antsPerIteration = 0;
    AntColony colony(rg, db, cfg);
    CHECK(near(colony.tauMin(), 0.5));

    pathRun(db, rg, 0, {"t0"});  // saturates edge 0, leaves edge 1 fresh
    colony.iterate({});
    CHECK(near(colony.attract(0), 0.5));
    CHECK(near(colony.inputWeight(0), (0.5 + 0.1) * 0.01));
    CHECK(near(colony.inputWeight(1), 10.0 + 0.1));
    CHECK(colony.inputWeight(1) > colony.inputWeight(0));
}

// ---------------------------------------------------------------------------
// The colony's influence on the suggester
// ---------------------------------------------------------------------------

static void testPheromoneSteersTheSuggester()
{
    // s0 -x-> s1 -ox-> s0 and s0 -y-> s2 -oy-> s0, both inputs equally good on paper.
    NetBuilder b;
    const auto s0 = b.place("s0");
    const auto s1 = b.place("s1");
    const auto s2 = b.place("s2");
    const auto x = b.transition("x", TransitionKind::Controllable, "x");
    const auto ox = b.transition("ox", TransitionKind::Observable, "ox");
    const auto y = b.transition("y", TransitionKind::Controllable, "y");
    const auto oy = b.transition("oy", TransitionKind::Observable, "oy");
    b.input(s0, x).output(x, s1);
    b.input(s1, ox).output(ox, s0);
    b.input(s0, y).output(y, s2);
    b.input(s2, oy).output(oy, s0);
    b.initial("start", {{s0, 1}});
    const Net net = b.build();

    ReachabilityGraph rg(net);
    rg.addInitial(0);
    rg.exploreAll();
    CoverageDb db(rg);
    const StateId sx = findState(rg, Marking{0, 1, 0});
    const StateId sy = findState(rg, Marking{0, 0, 1});

    BeliefTracker tr(rg, &db);
    tr.beginRun(0);

    Suggester plain(rg, db);
    CHECK(plain.suggest(tr).label == "x");  // a tie, the lower index wins

    {   // repellent pheromone on the way to x
        AntColony colony(rg, db);
        colony.depositRepel(sx, 3.0);
        Suggester sg(rg, db);
        sg.setAntColony(&colony);
        const Suggestion s = sg.suggest(tr);
        CHECK(s.status == SuggestionStatus::Suggest && s.label == "y");
    }
    {   // attractive pheromone on the way to y
        AntColony colony(rg, db);
        colony.depositAttract(sy, 5.0);
        Suggester sg(rg, db);
        sg.setAntColony(&colony);
        CHECK(sg.suggest(tr).label == "y");
    }
    {   // no pheromone: nothing changes
        AntColony colony(rg, db);
        Suggester sg(rg, db);
        sg.setAntColony(&colony);
        CHECK(sg.suggest(tr).label == "x");
    }
    tr.endRun(RunOutcome::Completed);
}

// ---------------------------------------------------------------------------
// GLM-5.3-Flash: the off-target region (doku section 12 item 5)
// ---------------------------------------------------------------------------

// GLM-5.3-Flash: states from which no target marking is reachable are a
// further repellent region (doku section 12 item 5). The corridor serves
// back to the target idle state; the "b" branch ends in a place that can only
// spin in place -- no target marking is reachable from it, and it is no
// target either (it moves, so it is no deadlock; no livelock findings are
// wired in here). The way into it carries static repel; the serving corridor
// does not.
static void testStatesWithoutATargetMarkingRepel()
{
    NetBuilder b;
    const auto s0 = b.place("s0");
    const auto s1 = b.place("s1");
    const auto lost = b.place("lost");
    const auto a = b.transition("a", TransitionKind::Controllable, "a");
    const auto oa = b.transition("oa", TransitionKind::Observable, "oa");
    const auto bb = b.transition("b", TransitionKind::Controllable, "b");
    const auto spin = b.transition("spin", TransitionKind::Observable, "spin");
    b.input(s0, a).output(a, s1);
    b.input(s1, oa).output(oa, s0);
    b.input(s0, bb).output(bb, lost);
    b.input(lost, spin).output(spin, lost);
    b.initial("start", {{s0, 1}});
    b.targetMarking("idle", {{s0, 1}});
    const Net net = b.build();

    // Grown lazily: at first only the start state is expanded, so nothing is
    // PROVEN lost yet and the way into the unknown is not priced.
    ReachabilityGraph rg(net);
    const StateId start = rg.addInitial(0);
    rg.expand(start);
    CoverageDb db(rg);
    AntColony colony(rg, db);
    colony.iterate({});
    const EdgeId ea = *rg.findEdge(start, a);
    const EdgeId eb = *rg.findEdge(start, bb);
    CHECK(near(colony.region(ea), 0.0) && near(colony.region(eb), 0.0));

    // Fully explored, the lost place cannot reach the target marking (and
    // there is no unknown left to hope into, and it is no target): its way in
    // is repellent, the serving corridor is not. The region is set, not
    // accumulated: it reads the same after every further iteration.
    rg.exploreAll();
    colony.iterate({});
    colony.iterate({});
    CHECK(near(colony.region(eb), 1.0));
    CHECK(near(colony.region(ea), 0.0));
    const StateId s1s = rg.edge(ea).target;
    const EdgeId eoa = *rg.findEdge(s1s, oa);
    CHECK(near(colony.region(eoa), 0.0));
    // The spin edge leads deeper into the region: also a way in.
    const StateId lostS = rg.edge(eb).target;
    CHECK(near(colony.region(*rg.findEdge(lostS, spin)), 1.0));

    // An ant's weight for the edge into the region carries the region repel.
    CHECK(near(colony.inputWeight(eb), 0.1 * std::exp(-1.0), 1e-6));
    CHECK(near(colony.inputWeight(ea), 0.1));

    {   // Switched off, the region says nothing.
        AntConfig cfg;
        cfg.offTargetRepel = 0.0;
        AntColony quiet(rg, db, cfg);
        quiet.iterate({});
        CHECK(near(quiet.region(eb), 0.0));
        CHECK(near(quiet.inputWeight(eb), 0.1));
    }
}

// GLM-5.3-Flash: the region never convicts unknown territory. From s0 the
// branch "a" ends in a certainly lost place (only a spin move, no target
// reachable, no target), the branch "c" leads into an unexpanded state -- a
// target marking might lie beyond it, so its way in stays clean.
static void testTheRegionSparesUnknownTerritory()
{
    NetBuilder b;
    const auto s0 = b.place("s0");
    const auto lost = b.place("lost");
    const auto u = b.place("u");
    const auto a = b.transition("a", TransitionKind::Controllable, "a");
    const auto c = b.transition("c", TransitionKind::Controllable, "c");
    const auto spin = b.transition("spin", TransitionKind::Observable, "spin");
    b.input(s0, a).output(a, lost);
    b.input(s0, c).output(c, u);
    b.input(lost, spin).output(spin, lost);
    b.initial("start", {{s0, 1}});
    b.targetMarking("idle", {{s0, 1}});
    const Net net = b.build();

    ReachabilityGraph rg(net);
    const StateId start = rg.addInitial(0);
    rg.expand(start);
    rg.expand(rg.edge(*rg.findEdge(start, a)).target);  // lost, but not u
    CoverageDb db(rg);
    AntColony colony(rg, db);
    colony.iterate({});
    const EdgeId ea = *rg.findEdge(start, a);
    const EdgeId ec = *rg.findEdge(start, c);
    CHECK(near(colony.region(ea), 1.0));  // certainly lost: no target marking, no sought target, no unknown
    CHECK(near(colony.region(ec), 0.0));  // unknown: a target marking might lie beyond
}

// GLM-5.3-Flash: the region steers the suggester. Two equally good inputs;
// the x branch ends in a spin-loop dead end from which no target marking is
// reachable, the y branch serves back to the target idle state. The colony's
// region makes y win the tie; without the colony (or with the region switched
// off) the deterministic tie-break keeps the lower index, x.
static void testTheRegionSteersTheSuggester()
{
    NetBuilder b;
    const auto s0 = b.place("s0");
    const auto s1 = b.place("s1");
    const auto s2 = b.place("s2");
    const auto x = b.transition("x", TransitionKind::Controllable, "x");
    const auto spin = b.transition("spin", TransitionKind::Observable, "spin");
    const auto y = b.transition("y", TransitionKind::Controllable, "y");
    const auto oy = b.transition("oy", TransitionKind::Observable, "oy");
    b.input(s0, x).output(x, s1);
    b.input(s1, spin).output(spin, s1);
    b.input(s0, y).output(y, s2);
    b.input(s2, oy).output(oy, s0);
    b.initial("start", {{s0, 1}});
    b.targetMarking("idle", {{s0, 1}});
    const Net net = b.build();

    ReachabilityGraph rg(net);
    rg.addInitial(0);
    rg.exploreAll();
    const StateId start = rg.addInitial(0);
    const EdgeId ex = *rg.findEdge(start, x);
    const EdgeId ey = *rg.findEdge(start, y);

    CoverageDb plainDb(rg);
    BeliefTracker tr(rg, &plainDb);
    Suggester plain(rg, plainDb);
    tr.beginRun(0);
    CHECK(plain.suggest(tr).label == "x");  // the tie, lower index wins

    {   // The colony's region repels the way into the dead end.
        CoverageDb db(rg);
        AntColony colony(rg, db);
        colony.iterate({});
        CHECK(near(colony.region(ex), 1.0));
        CHECK(near(colony.region(ey), 0.0));
        Suggester sg(rg, db);
        sg.setAntColony(&colony);
        const Suggestion s = sg.suggest(tr);
        CHECK(s.status == SuggestionStatus::Suggest && s.label == "y");
    }
    {   // Region switched off: the plain tie-break again.
        CoverageDb db(rg);
        AntConfig cfg;
        cfg.offTargetRepel = 0.0;
        AntColony colony(rg, db, cfg);
        colony.iterate({});
        CHECK(near(colony.region(ex), 0.0));
        Suggester sg(rg, db);
        sg.setAntColony(&colony);
        CHECK(sg.suggest(tr).label == "x");
    }
    tr.endRun(RunOutcome::Completed);
}

// ---------------------------------------------------------------------------
// GLM-5.3-Flash: the T-suffix layer (doku section 16)
// ---------------------------------------------------------------------------

// GLM-5.3-Flash: a T-suffix is a list of truncated traces, each element a
// mini-hash created from the current trace. THE SUFFIX CASCADE, EXACTLY. A
// run's trace is its sequence of steps s_1, ..., s_m, each hashed by
// stepHashOf() of the transition that fired. With kTraceSeed as the hash of
// an empty suffix, element k after m steps is
//
//     H_k(m) = mix(H_{k-1}(m-1), s_m)     for k = 1..N,     H_k(0) = kTraceSeed
//
// so H_1(m) = mix(kTraceSeed, s_m) depends only on the last step, H_2(m) on
// the last two, ..., and H_N(m) is the mini-hash created from the current
// trace, truncated to its last N steps. The reference fold of the last
// min(k, m) steps onto kTraceSeed must reproduce every element.
static void testTraceCascadeFollowsTheRecurrence()
{
    const std::vector<std::uint32_t> steps = {stepHash("p"), stepHash("q"), stepHash("r"),
                                              stepHash("s"), stepHash("t")};
    const auto fold = [&](std::size_t from, std::size_t count) {
        std::uint32_t h = kTraceSeed;
        for (std::size_t i = 0; i < count; ++i)
            h = mix(h, steps[from + i]);
        return h;
    };

    TraceCascade tc;
    tc.setLength(4);
    CHECK(tc.length() == 4);
    CHECK(tc.elements()[0] == kTraceSeed && tc.elements()[kMaxTSuffix - 1] == kTraceSeed);

    for (std::size_t m = 1; m <= steps.size(); ++m) {
        tc.push(steps[m - 1]);
        for (std::size_t k = 1; k <= 4; ++k) {
            // element k folds the last min(k, m) steps onto kTraceSeed: with
            // fewer steps taken, the missing deeper history contributes
            // kTraceSeed, the hash of nothing.
            const std::size_t count = std::min(k, m);
            CHECK(tc.elements()[k - 1] == fold(m - count, count));
        }
        // entries at or beyond the length stay kTraceSeed, so a pair key is
        // determined by the length alone
        CHECK(tc.elements()[4] == kTraceSeed);
    }

    // A reset is a run's begin: every element back to kTraceSeed.
    tc.reset();
    CHECK(tc.elements()[0] == kTraceSeed && tc.elements()[3] == kTraceSeed);

    // The length is capped at kMaxTSuffix; 0 is off.
    TraceCascade capped;
    capped.setLength(1000);
    CHECK(capped.length() == kMaxTSuffix);
    capped.setLength(0);
    CHECK(capped.length() == 0);
    capped.setLength(kMaxTSuffix + 1);
    CHECK(capped.length() == kMaxTSuffix);

    // extended() pushes one step on a copy; the original is untouched.
    TraceCascade base;
    base.setLength(4);
    base.push(steps[0]);
    const TraceCascade extended = base.extended(steps[1]);
    TraceCascade twice;
    twice.setLength(4);
    twice.push(steps[0]);
    twice.push(steps[1]);
    CHECK(extended == twice);
    CHECK(base != twice);
    CHECK(base.elements()[0] == fold(0, 1));
    CHECK(base.elements()[1] == fold(0, 1));  // the short-trace rule: min(2, 1) steps

    // Order sensitivity: the same two steps in the other order give other
    // elements.
    TraceCascade ab, ba;
    ab.setLength(2);
    ba.setLength(2);
    ab.push(steps[0]);
    ab.push(steps[1]);
    ba.push(steps[1]);
    ba.push(steps[0]);
    CHECK(ab != ba);
    CHECK(ab.elements()[0] != ba.elements()[0]);
    CHECK(ab.elements()[1] != ba.elements()[1]);

    // Two traces ending in the same two steps share the first two elements
    // and differ from the third on: the T-suffix identifies the arrival ROUTE.
    TraceCascade a, b;
    a.setLength(4);
    b.setLength(4);
    a.push(steps[0]);                                      // p q r
    a.push(steps[1]);
    a.push(steps[2]);
    b.push(steps[3]);                                      // s t q r
    b.push(steps[4]);
    b.push(steps[1]);
    b.push(steps[2]);
    CHECK(a.elements()[0] == b.elements()[0]);  // last step r
    CHECK(a.elements()[1] == b.elements()[1]);  // last two q r
    CHECK(a.elements()[2] != b.elements()[2]);  // third: p q r vs t q r
    CHECK(a.elements()[3] != b.elements()[3]);
}

// s0 -x-> s1 and s0 -y-> s1, both inputs arriving at the SAME state; s1
// -ox-> s0 keeps the graph a cycle. Two routes, one arrival state.
static Net makeTwoRouteNet()
{
    NetBuilder b;
    const auto s0 = b.place("s0");
    const auto s1 = b.place("s1");
    const auto x = b.transition("x", TransitionKind::Controllable, "x");
    const auto y = b.transition("y", TransitionKind::Controllable, "y");
    const auto ox = b.transition("ox", TransitionKind::Observable, "ox");
    b.input(s0, x).output(x, s1);
    b.input(s0, y).output(y, s1);
    b.input(s1, ox).output(ox, s0);
    b.initial("start", {{s0, 1}});
    return b.build();
}

static void testPairsSeparateRoutesAndAreCapped()
{
    const Net net = makeTwoRouteNet();
    ReachabilityGraph rg(net);
    const StateId start = rg.addInitial(0);
    rg.exploreAll();
    const TransitionIndex tx = *net.findTransition("x");
    const TransitionIndex ty = *net.findTransition("y");
    const EdgeId ex = *rg.findEdge(start, tx);
    const StateId s1 = rg.edge(ex).target;

    AntConfig cfg;
    cfg.tsuffixLength = 4;
    CoverageDb db(rg);
    AntColony colony(rg, db, cfg);

    const std::uint32_t hx = stepHashOf(net.transitions[tx]);
    const std::uint32_t hy = stepHashOf(net.transitions[ty]);
    TraceCascade viaX, viaY;
    viaX.setLength(4);
    viaY.setLength(4);
    viaX.push(hx);
    viaY.push(hy);
    CHECK(viaX != viaY);

    colony.depositPairRepel(s1, viaX, 2.0);
    CHECK(near(colony.pairRepel(s1, viaX), 2.0));
    CHECK(near(colony.pairRepel(s1, viaY), 0.0));  // the other route is untouched
    CHECK(near(colony.pairAttract(s1, viaX), 0.0));
    CHECK(colony.pairCount() == 1);

    colony.depositPairAttract(s1, viaY, 1.5);
    CHECK(near(colony.pairAttract(s1, viaY), 1.5));
    CHECK(colony.pairCount() == 2);

    // tauMax caps every pair deposit, like every other.
    colony.depositPairAttract(s1, viaY, 100.0);
    CHECK(near(colony.pairAttract(s1, viaY), cfg.tauMax));
    colony.depositPairRepel(s1, viaX, 100.0);
    CHECK(near(colony.pairRepel(s1, viaX), cfg.tauMax));

    {   // the default is off: the deposits are no-ops, the store stays empty
        CoverageDb db2(rg);
        AntColony off(rg, db2);
        CHECK(off.tsuffixLength() == 0);
        off.depositPairAttract(s1, viaX, 5.0);
        off.depositPairRepel(s1, viaX, 5.0);
        CHECK(off.pairCount() == 0);
        CHECK(near(off.pairAttract(s1, viaX), 0.0));
        CHECK(near(off.pairRepel(s1, viaX), 0.0));
    }
}

// DeepSeek V4.1 Flash (T3, v0.3.1): the P-tail stores every suffix length
// 1..N and a lookup takes the strongest match. Two arrivals that agree on
// their last two steps but differ in the third therefore share a lesson under
// --ptail 3, while the exact T-suffix of the same length keeps them apart.
static void testPTailMatchesShorterSuffixes()
{
    const Net net = makeTwoRouteNet();
    ReachabilityGraph rg(net);
    const StateId start = rg.addInitial(0);
    rg.exploreAll();
    const TransitionIndex tx = *net.findTransition("x");
    const TransitionIndex ty = *net.findTransition("y");
    const TransitionIndex tox = *net.findTransition("ox");
    const EdgeId ex = *rg.findEdge(start, tx);
    const StateId s1 = rg.edge(ex).target;

    const std::uint32_t hx = stepHashOf(net.transitions[tx]);
    const std::uint32_t hy = stepHashOf(net.transitions[ty]);
    const std::uint32_t hox = stepHashOf(net.transitions[tox]);

    // A = x, y, ox; B = y, ox. They share the one- and two-step suffixes.
    TraceCascade a, b;
    a.setLength(3);
    b.setLength(3);
    a.push(hx);
    a.push(hy);
    a.push(hox);
    b.push(hy);
    b.push(hox);

    AntConfig cfg;
    cfg.ptailLength = 3;
    CoverageDb db(rg);
    AntColony colony(rg, db, cfg);
    colony.depositPairAttract(s1, a, 1.5);
    colony.depositPairRepel(s1, a, 2.5);
    CHECK(colony.pairCount() == 3);  // one entry for each length 1..3
    CHECK(near(colony.pairAttract(s1, a), 1.5));  // the exact window matches
    CHECK(near(colony.pairRepel(s1, a), 2.5));
    CHECK(near(colony.pairAttract(s1, b), 1.5));  // the shared two-step tail matches
    CHECK(near(colony.pairRepel(s1, b), 2.5));
    CHECK(near(colony.pairAttract(s1, TraceCascade{}), 0.0));  // no step shared

    // The exact T-suffix of the same length does not transfer the lesson.
    AntConfig exact;
    exact.tsuffixLength = 3;
    CoverageDb db2(rg);
    AntColony tsuffix(rg, db2, exact);
    TraceCascade ta, tb;
    ta.setLength(3);
    tb.setLength(3);
    ta.push(hx);
    ta.push(hy);
    ta.push(hox);
    tb.push(hy);
    tb.push(hox);
    tsuffix.depositPairAttract(s1, ta, 1.5);
    CHECK(tsuffix.pairCount() == 1);
    CHECK(near(tsuffix.pairAttract(s1, ta), 1.5));
    CHECK(near(tsuffix.pairAttract(s1, tb), 0.0));
}

// DeepSeek V4.1 Flash (T2, v0.3.1): the watched edge channels. A deposit
// that reaches tauMax sets the per-channel cap bit; the report counts the
// edges of the named transition and says when both channels hit the cap.
static void testSaturationReportNamesTheConflict()
{
    const Net net = makeTwoRouteNet();
    ReachabilityGraph rg(net);
    const StateId start = rg.addInitial(0);
    rg.exploreAll();
    const TransitionIndex tx = *net.findTransition("x");
    const EdgeId ex = *rg.findEdge(start, tx);

    AntConfig cfg;
    cfg.saturationWatch = {tx};
    CoverageDb db(rg);
    AntColony colony(rg, db, cfg);
    CHECK(colony.saturationReport().size() == 1);

    colony.depositAttract(rg.edge(ex).target, 100.0);
    colony.depositRepel(rg.edge(ex).target, 100.0);
    const std::vector<AntColony::SaturationRow> rows = colony.saturationReport();
    CHECK(rows.size() == 1);
    if (rows.size() != 1)
        return;
    CHECK(rows[0].transition == tx);
    CHECK(rows[0].edges == 1);
    CHECK(rows[0].attractCapped == 1);
    CHECK(rows[0].repelCapped == 1);
    CHECK(rows[0].bothCapped == 1);
    CHECK(near(rows[0].maxAttract, cfg.tauMax));
    CHECK(near(rows[0].maxRepel, cfg.tauMax));

    // A transition not named on the command line is not in the report.
    AntConfig none;
    CoverageDb db2(rg);
    AntColony quiet(rg, db2, none);
    quiet.depositAttract(rg.edge(ex).target, 100.0);
    CHECK(quiet.saturationReport().empty());
}

// CoPilot (T0, v0.3.0): a pair repel must never raise the pair's attract.
// The pair store is sparse and keeps its own [0, tauMax] rule, so an MMAS
// colony's edge floor does not leak into it.
static void testMMASPairRepelDoesNotRaiseAttract()
{
    const Net net = makeTwoRouteNet();
    ReachabilityGraph rg(net);
    const StateId start = rg.addInitial(0);
    rg.exploreAll();
    const TransitionIndex tx = *net.findTransition("x");
    const EdgeId ex = *rg.findEdge(start, tx);
    const StateId s1 = rg.edge(ex).target;

    AntConfig cfg;
    cfg.algorithm = AntAlgorithm::MMAS;
    cfg.tsuffixLength = 4;
    cfg.tauMax = 10.0;
    cfg.mmasTauMinRatio = 0.1;
    CoverageDb db(rg);
    AntColony colony(rg, db, cfg);

    TraceCascade viaX;
    viaX.setLength(4);
    viaX.push(stepHashOf(net.transitions[tx]));

    colony.depositPairRepel(s1, viaX, 2.0);
    CHECK(near(colony.pairRepel(s1, viaX), 2.0));
    CHECK(near(colony.pairAttract(s1, viaX), 0.0));

    colony.depositPairAttract(s1, viaX, 1.5);
    CHECK(near(colony.pairAttract(s1, viaX), 1.5));  // not optimistically raised
    colony.depositPairRepel(s1, viaX, 100.0);
    CHECK(near(colony.pairRepel(s1, viaX), 10.0));
    CHECK(near(colony.pairAttract(s1, viaX), 1.5));

    // The pair store keeps ordinary evaporation and pruning under MMAS: the
    // MMAS floor belongs to the edge channel, not to this sparse store.
    for (int i = 0; i < 700; ++i)
        colony.age();
    CHECK(colony.pairCount() == 0);
    CHECK(near(colony.pairAttract(s1, viaX), 0.0));
    CHECK(near(colony.pairRepel(s1, viaX), 0.0));
}

static void testErasingATransitionDropsItsEdgeAndPairTeaching()
{
    const Net net = makeTwoRouteNet();
    ReachabilityGraph rg(net);
    const StateId start = rg.addInitial(0);
    rg.exploreAll();
    const TransitionIndex tx = *net.findTransition("x");
    const TransitionIndex ty = *net.findTransition("y");
    const EdgeId ex = *rg.findEdge(start, tx);
    const EdgeId ey = *rg.findEdge(start, ty);
    const StateId s1 = rg.edge(ex).target;

    AntConfig cfg;
    cfg.tsuffixLength = 4;
    CoverageDb db(rg);
    AntColony colony(rg, db, cfg);
    colony.depositAttract(s1, 3.0);
    colony.depositRepel(s1, 2.0);
    CHECK(near(colony.attract(ex), 3.0));
    CHECK(near(colony.attract(ey), 3.0));

    TraceCascade viaX, viaY;
    viaX.setLength(4);
    viaY.setLength(4);
    viaX.push(stepHashOf(net.transitions[tx]));
    viaY.push(stepHashOf(net.transitions[ty]));
    colony.depositPairAttract(s1, viaX, 1.0);
    colony.depositPairAttract(s1, viaY, 1.0);
    CHECK(colony.pairCount() == 2);

    const AntColony::EraseResult erased = colony.eraseTransition(tx);
    CHECK(erased.edges == 1);  // only x's edge carried pheromone
    CHECK(erased.pairs == 1);  // only the arrival context ending in x
    CHECK(near(colony.attract(ex), 0.0));
    CHECK(near(colony.repel(ex), 0.0));
    CHECK(near(colony.attract(ey), 3.0));  // the other route is untouched
    CHECK(near(colony.pairAttract(s1, viaX), 0.0));
    CHECK(near(colony.pairAttract(s1, viaY), 1.0));
    CHECK(colony.pairCount() == 1);
}

static void testPairsEvaporateAndArePruned()
{
    const Net net = makeTwoRouteNet();
    ReachabilityGraph rg(net);
    rg.addInitial(0);
    rg.exploreAll();
    const StateId s1 = findState(rg, Marking{0, 1});

    AntConfig cfg;
    cfg.tsuffixLength = 4;
    cfg.antsPerIteration = 2;  // the walks are irrelevant here; keep them cheap
    cfg.maxSteps = 4;
    CoverageDb db(rg);
    AntColony colony(rg, db, cfg);

    const std::uint32_t hx = stepHashOf(net.transitions[*net.findTransition("x")]);
    TraceCascade viaX;
    viaX.setLength(4);
    viaX.push(hx);

    colony.depositPairAttract(s1, viaX, 1.0);
    colony.depositPairRepel(s1, viaX, 1.0);
    for (int i = 0; i < 10; ++i)
        colony.iterate({});
    // The pair store evaporates with the same per-iteration rates as the
    // edge channels.
    CHECK(near(colony.pairAttract(s1, viaX), std::pow(0.90, 10), 1e-4));
    CHECK(near(colony.pairRepel(s1, viaX), std::pow(0.98, 10), 1e-4));
    CHECK(colony.pairCount() == 1);  // both channels above the 1e-4 floor
    // When both channels fall below the floor, the entry is pruned.
    for (int i = 0; i < 500; ++i)
        colony.iterate({});
    CHECK(colony.pairCount() == 0);
    CHECK(near(colony.pairAttract(s1, viaX), 0.0));
    CHECK(near(colony.pairRepel(s1, viaX), 0.0));
}

// s0 -x-> s1 -ox-> s0 and s0 -y-> s2 -oy-> s0: two inputs with different
// arrival states.
static Net makeTwoTargetNet()
{
    NetBuilder b;
    const auto s0 = b.place("s0");
    const auto s1 = b.place("s1");
    const auto s2 = b.place("s2");
    const auto x = b.transition("x", TransitionKind::Controllable, "x");
    const auto ox = b.transition("ox", TransitionKind::Observable, "ox");
    const auto y = b.transition("y", TransitionKind::Controllable, "y");
    const auto oy = b.transition("oy", TransitionKind::Observable, "oy");
    b.input(s0, x).output(x, s1);
    b.input(s1, ox).output(ox, s0);
    b.input(s0, y).output(y, s2);
    b.input(s2, oy).output(oy, s0);
    b.initial("start", {{s0, 1}});
    return b.build();
}

// DeepSeek V4.1 Flash: the readable view of the pair store (--dump-pheromone,
// doku section 21): every entry carries its state, its T-suffix and both
// channels, sorted so a dump is reproducible.
static void testPairEntriesAreReadableAndSorted()
{
    const Net net = makeTwoRouteNet();
    ReachabilityGraph rg(net);
    const StateId start = rg.addInitial(0);
    rg.exploreAll();
    const TransitionIndex tx = *net.findTransition("x");
    const TransitionIndex ty = *net.findTransition("y");
    const EdgeId ex = *rg.findEdge(start, tx);
    const StateId s1 = rg.edge(ex).target;
    const EdgeId ey = *rg.findEdge(start, ty);
    const StateId s2 = rg.edge(ey).target;

    AntConfig cfg;
    cfg.tsuffixLength = 4;
    CoverageDb db(rg);
    AntColony colony(rg, db, cfg);
    CHECK(colony.pairEntries().empty());  // nothing deposited yet

    // The two routes may converge on the same marking, so a row is identified
    // by its T-suffix element, not by its state.
    TraceCascade viaX;
    viaX.setLength(4);
    viaX.push(stepHashOf(net.transitions[tx]));
    colony.depositPairAttract(s1, viaX, 1.5);
    colony.depositPairRepel(s1, viaX, 0.25);

    TraceCascade viaY;
    viaY.setLength(4);
    viaY.push(stepHashOf(net.transitions[ty]));
    colony.depositPairAttract(s2, viaY, 2.0);

    const std::vector<AntColony::PairEntry> rows = colony.pairEntries();
    CHECK(rows.size() == 2);
    CHECK(rows[0].state <= rows[1].state);  // sorted by state first
    bool sawX = false, sawY = false;
    for (const AntColony::PairEntry &e : rows) {
        if (e.tsuffix == viaX.elements()) {
            sawX = true;
            CHECK(e.state == s1);
            CHECK(near(e.attract, 1.5));
            CHECK(near(e.repel, 0.25));
        } else if (e.tsuffix == viaY.elements()) {
            sawY = true;
            CHECK(e.state == s2);
            CHECK(near(e.attract, 2.0));
            CHECK(near(e.repel, 0.0));
        }
    }
    CHECK(sawX && sawY);
}

static void testPairWeightRidesOnTheEdgeWeight()
{
    const Net net = makeTwoTargetNet();
    ReachabilityGraph rg(net);
    const StateId start = rg.addInitial(0);
    rg.exploreAll();
    const TransitionIndex tx = *net.findTransition("x");
    const EdgeId ex = *rg.findEdge(start, tx);
    const EdgeId ey = *rg.findEdge(start, *net.findTransition("y"));
    const StateId sx = rg.edge(ex).target;

    AntConfig cfg;
    cfg.tsuffixLength = 4;
    CoverageDb db(rg);
    AntColony colony(rg, db, cfg);

    // The pair pheromone of the arrival context this edge would create rides
    // on top of the edge channels: the pair repulsion joins the exponent of
    // the decay. `trace` is the ant's cascade; the consult extends it by the
    // edge's own step, so the deposit sits under exactly that key.
    const TraceCascade trace;  // length 4, all kTraceSeed
    colony.depositPairRepel(sx, trace.extended(stepHashOf(net.transitions[tx])), 2.0);
    CHECK(near(colony.inputWeight(ex, trace), 0.1 * std::exp(-2.0), 1e-6));
    CHECK(near(colony.inputWeight(ey, trace), 0.1));      // the other route untouched
    CHECK(near(colony.inputWeight(ex), 0.1));             // the edge channels untouched

    {   // with the layer off, the two-argument form is the plain weight
        CoverageDb db2(rg);
        AntColony off(rg, db2);
        CHECK(near(off.inputWeight(ex, trace), off.inputWeight(ex)));
    }
}

static void testPairLayerSteersTheSuggester()
{
    const Net net = makeTwoTargetNet();
    ReachabilityGraph rg(net);
    rg.addInitial(0);
    rg.exploreAll();
    const StateId sx = findState(rg, Marking{0, 1, 0});
    const StateId sy = findState(rg, Marking{0, 0, 1});

    CoverageDb db(rg);
    BeliefTracker tr(rg, &db);
    tr.beginRun(0);

    Suggester plain(rg, db);
    CHECK(plain.suggest(tr).label == "x");  // a tie, the lower index wins

    const TraceCascade trace;  // the run cascade at the first suggestion: all kTraceSeed
    const std::uint32_t hx = stepHashOf(net.transitions[*net.findTransition("x")]);
    const std::uint32_t hy = stepHashOf(net.transitions[*net.findTransition("y")]);

    {   // a catastrophe suffered via the x route repels that route only
        AntConfig cfg;
        cfg.tsuffixLength = 4;
        AntColony colony(rg, db, cfg);
        colony.depositPairRepel(sx, trace.extended(hx), 2.0);
        Suggester sg(rg, db);
        sg.setAntColony(&colony);
        sg.setTraceCascade(&trace);
        CHECK(sg.suggest(tr).label == "y");
    }
    {   // a milestone reached via the y route attracts that route only
        AntConfig cfg;
        cfg.tsuffixLength = 4;
        AntColony colony(rg, db, cfg);
        colony.depositPairAttract(sy, trace.extended(hy), 5.0);
        Suggester sg(rg, db);
        sg.setAntColony(&colony);
        sg.setTraceCascade(&trace);
        CHECK(sg.suggest(tr).label == "y");
    }
    {   // without the run cascade the pairs are not consulted at all
        AntConfig cfg;
        cfg.tsuffixLength = 4;
        AntColony colony(rg, db, cfg);
        colony.depositPairRepel(sx, trace.extended(hx), 2.0);
        Suggester sg(rg, db);
        sg.setAntColony(&colony);
        CHECK(sg.suggest(tr).label == "x");
    }
    {   // with the layer off the pairs are empty and the tie stands
        CoverageDb db2(rg);
        BeliefTracker tr2(rg, &db2);
        tr2.beginRun(0);
        AntColony colony(rg, db2);  // tsuffixLength 0 (the default)
        Suggester sg(rg, db2);
        sg.setAntColony(&colony);
        sg.setTraceCascade(&trace);
        CHECK(sg.suggest(tr2).label == "x");
        tr2.endRun(RunOutcome::Completed);
    }
    tr.endRun(RunOutcome::Completed);
}

// DeepSeek V4.1 Flash (T2, v0.3.3): PACS keeps elite walks and GACS keeps
// the MMAS bounds plus its stagnation smoothing. The tests use the chain so
// the target and the frontier are both reachable and the population has
// something to remember.
static void testPacsKeepsEliteWalks()
{
    // A chain that ends in an intentional target: every completed walk earns
    // the target reward, so the population has something to keep.
    NetBuilder b;
    std::vector<PlaceIndex> p;
    for (int i = 0; i < 8; ++i)
        p.push_back(b.place("p" + std::to_string(i)));
    for (int i = 0; i < 7; ++i) {
        const auto t = b.transition("t" + std::to_string(i), TransitionKind::Controllable,
                                    "t" + std::to_string(i));
        b.input(p[static_cast<std::size_t>(i)], t)
            .output(t, p[static_cast<std::size_t>(i) + 1]);
    }
    b.initial("start", {{p[0], 1}});
    b.targetMarking("done", {{p[7], 1}}, MatchMode::Exact, true);
    const Net net = b.build();
    ReachabilityGraph rg(net);
    const StateId start = rg.addInitial(0);
    CoverageDb db(rg);
    AntConfig cfg;
    cfg.algorithm = AntAlgorithm::PACS;
    cfg.pacsPopulation = 4;
    cfg.seed = 9;
    AntColony colony(rg, db, cfg);
    CHECK(colony.algorithm() == AntAlgorithm::PACS);
    for (int i = 0; i < 40; ++i)
        colony.iterate({start});
    CHECK(colony.stats().ants == 40 * cfg.antsPerIteration);
    CHECK(colony.stats().populationReplacements > 0);  // walks were remembered
}

static void testGacsSmoothsAfterStagnation()
{
    const Net net = makeChain(false);
    ReachabilityGraph rg(net);
    rg.addInitial(0);
    rg.exploreAll();
    CoverageDb db(rg);
    AntConfig cfg;
    cfg.algorithm = AntAlgorithm::GACS;
    cfg.antsPerIteration = 0;
    cfg.tauMax = 10.0;
    cfg.mmasTauMinRatio = 0.1;
    cfg.evaporationAttract = 0.5;
    cfg.gacsStagnation = 1;
    cfg.gacsSmoothing = 0.5;
    AntColony colony(rg, db, cfg);
    CHECK(colony.algorithm() == AntAlgorithm::GACS);
    CHECK(boundedTrail(colony.algorithm()));
    for (EdgeId e = 0; e < rg.numEdges(); ++e)
        CHECK(near(colony.attract(e), 10.0));  // GACS inherits the optimistic start
    colony.age();
    CHECK(near(colony.attract(0), 5.0));
    colony.iterate({});  // no walk, no improvement: the stagnation rule fires
    CHECK(colony.stats().smoothingEvents == 1);
    CHECK(near(colony.attract(0), 6.25));  // 2.5 + 0.5 * (10 - 2.5)
}

static void testLookaheadCountsFrontierChecks()
{
    const Net net = testmodels::makeElevatorNet();
    ReachabilityGraph rg(net);
    const StateId start = rg.addInitial(0);
    CoverageDb db(rg);
    AntConfig cfg;
    cfg.lookaheadSteps = 2;
    cfg.seed = 3;
    AntColony colony(rg, db, cfg);
    for (int i = 0; i < 5; ++i)
        colony.iterate({start});
    CHECK(colony.stats().lookaheadChecks > 0);
}

// DeepSeek V4.1 Flash (T12, v0.3.4): Scratch and Persistent follow the
// count-based novelty and local update of docs/question-egge-claude.md.
static void testScratchUsesCountBasedNovelty()
{
    const Net net = makeChain(false);
    ReachabilityGraph rg(net);
    rg.addInitial(0);
    rg.exploreAll();
    CoverageConfig ccfg;
    ccfg.threshold = 10;
    CoverageDb db(rg, ccfg);
    pathRun(db, rg, 0, chainPath());
    const EdgeId e0 = 0;
    CHECK(db.edge(e0).definite == 1);

    AntConfig defaults;
    CHECK(near(defaults.xi, 0.1) && near(defaults.a0, 0.0) && near(defaults.q0, 0.3));
    CHECK(near(defaults.kappa, 1.0) && near(defaults.eta, 0.5));

    AntConfig cfg;
    cfg.algorithm = AntAlgorithm::Scratch;
    cfg.antsPerIteration = 1;
    cfg.maxSteps = 1;
    cfg.seed = 1;
    cfg.eta = 2.0;
    cfg.kappa = 2.0;
    AntColony colony(rg, db, cfg);
    CHECK(colony.algorithm() == AntAlgorithm::Scratch);
    CHECK(std::string(toString(colony.algorithm())) == "scratch");
    CHECK(localUpdateRule(colony.algorithm()));
    CHECK(!boundedTrail(colony.algorithm()));

    // Before any ant walks, n_ant is zero: (1 + 1 + 0)^(-2).
    const double base = 0.1 * std::pow(1.0 + 1.0, -2.0)
                        * std::exp(-cfg.lambda * colony.region(e0));
    CHECK(near(colony.inputWeight(e0), base, 1e-9));
    colony.iterate({0}, /*evaporate=*/false);
    CHECK(colony.stats().localUpdates == 1);
    CHECK(colony.antVisits(e0) == 1);
    CHECK(colony.antVisits(1) == 0);
    const double visited = 0.1 * std::pow(1.0 + 1.0 + 2.0, -2.0)
                           * std::exp(-cfg.lambda * (colony.repel(e0) + colony.region(e0)));
    CHECK(near(colony.inputWeight(e0), visited, 1e-7));

    // n_ant resets at the start of the next colony iteration.
    colony.iterate({0}, /*evaporate=*/false);
    CHECK(colony.stats().localUpdates == 2);
    CHECK(colony.antVisits(e0) == 1);
    CHECK(near(colony.inputWeight(e0), visited, 1e-7));

    // Classic keeps its historical saturating novelty (1/(1 + n_cov) below
    // the threshold) and never runs a local update.
    AntConfig classic;
    classic.maxSteps = 1;
    AntColony old(rg, db, classic);
    CHECK(old.algorithm() == AntAlgorithm::ClassicACO);
    CHECK(!localUpdateRule(old.algorithm()));
    old.iterate({0}, /*evaporate=*/false);
    CHECK(old.stats().localUpdates == 0);
    CHECK(old.antVisits(e0) == 0);
    const double classicWeight = 0.1 * (1.0 / (1.0 + 1.0))
                                 * std::exp(-classic.lambda * old.region(e0));
    CHECK(near(old.inputWeight(e0), classicWeight, 1e-7));
}

static void testScratchLeavesLearnedChannelsAlone()
{
    const Net net = makeChain(false);
    ReachabilityGraph rg(net);
    rg.addInitial(0);
    rg.exploreAll();
    CoverageConfig ccfg;
    ccfg.threshold = 10;
    CoverageDb db(rg, ccfg);
    pathRun(db, rg, 0, chainPath());

    AntConfig cfg;
    cfg.algorithm = AntAlgorithm::Scratch;
    cfg.antsPerIteration = 1;
    cfg.maxSteps = 1;
    cfg.seed = 1;
    AntColony colony(rg, db, cfg);
    colony.depositAttract(1, 6.0);
    colony.depositRepel(1, 3.0);
    CHECK(near(colony.attract(0), 6.0));
    CHECK(near(colony.repel(0), 3.0));
    colony.iterate({0}, /*evaporate=*/false);
    CHECK(colony.stats().localUpdates == 1);
    CHECK(near(colony.attract(0), 6.0));
    CHECK(near(colony.repel(0), 3.0));
}

static void testPersistentPullsAttractTowardBaseline()
{
    const Net net = makeChain(false);
    ReachabilityGraph rg(net);
    rg.addInitial(0);
    rg.exploreAll();
    CoverageConfig ccfg;
    ccfg.threshold = 10;
    CoverageDb db(rg, ccfg);
    pathRun(db, rg, 0, chainPath());

    AntConfig cfg;
    cfg.algorithm = AntAlgorithm::Persistent;
    cfg.antsPerIteration = 1;
    cfg.maxSteps = 1;
    cfg.seed = 1;
    cfg.xi = 0.25;
    cfg.a0 = 2.0;
    AntColony colony(rg, db, cfg);
    CHECK(colony.algorithm() == AntAlgorithm::Persistent);
    CHECK(std::string(toString(colony.algorithm())) == "persistent");
    CHECK(localUpdateRule(colony.algorithm()));
    colony.depositAttract(1, 6.0);
    colony.depositRepel(1, 3.0);
    colony.iterate({0}, /*evaporate=*/false);
    CHECK(colony.stats().localUpdates == 1);
    CHECK(near(colony.attract(0), 5.0));  // 0.75 * 6 + 0.25 * 2
    CHECK(near(colony.repel(0), 3.0));    // the repel channel is untouched
    CHECK(near(colony.attract(1), 0.0));  // only the traversed input is pulled
}

static void testScratchQ0ExploitationAndSampling()
{
    // p0 -x-> p1 -ox-> p0 and p0 -y-> p2 -oy-> p0, with an intentional
    // target at p0 so the off-target region stays clean for the ant start.
    NetBuilder b;
    const auto p0 = b.place("p0");
    const auto p1 = b.place("p1");
    const auto p2 = b.place("p2");
    const auto x = b.transition("x", TransitionKind::Controllable, "x");
    const auto ox = b.transition("ox", TransitionKind::Observable, "ox");
    const auto y = b.transition("y", TransitionKind::Controllable, "y");
    const auto oy = b.transition("oy", TransitionKind::Observable, "oy");
    b.input(p0, x).output(x, p1);
    b.input(p1, ox).output(ox, p0);
    b.input(p0, y).output(y, p2);
    b.input(p2, oy).output(oy, p0);
    b.initial("start", {{p0, 1}});
    b.targetMarking("goal", {{p0, 1}}, MatchMode::Exact, true);
    const Net net = b.build();

    ReachabilityGraph rg(net);
    const StateId start = rg.addInitial(0);
    rg.exploreAll();
    CoverageConfig ccfg;
    ccfg.threshold = 10;
    CoverageDb db(rg, ccfg);
    pathRun(db, rg, 0, {"x", "ox"});
    pathRun(db, rg, 0, {"y", "oy"});
    const EdgeId ex = *rg.findEdge(start, x);
    const EdgeId ey = *rg.findEdge(start, y);
    const StateId sx = rg.edge(ex).target;
    CHECK(ex != ey);

    AntConfig base;
    base.algorithm = AntAlgorithm::Scratch;
    base.antsPerIteration = 1;
    base.maxSteps = 1;
    base.seed = 7;
    base.depthDecay = 0.0;

    AntConfig greedyCfg = base;
    greedyCfg.q0 = 1.0;
    AntColony greedy(rg, db, greedyCfg);
    greedy.depositAttract(sx, 5.0);  // x weighs 51 times y
    bool alwaysX = true;
    for (int i = 0; i < 20; ++i) {
        greedy.iterate({start}, /*evaporate=*/false);
        alwaysX = alwaysX && greedy.antVisits(ex) == 1 && greedy.antVisits(ey) == 0;
    }
    CHECK(alwaysX);

    AntConfig sampleCfg = base;
    sampleCfg.q0 = 0.0;
    AntColony sampling(rg, db, sampleCfg);
    sampling.depositAttract(sx, 5.0);
    int yPicks = 0;
    for (int i = 0; i < 1000; ++i) {
        sampling.iterate({start}, /*evaporate=*/false);
        yPicks += static_cast<int>(sampling.antVisits(ey));
    }
    CHECK(yPicks > 0);     // pure proportional sampling still explores y
    CHECK(yPicks < 1000);
}

// DeepSeek V4.1 Flash (T9, v0.3.5): Tabu search contributes its short-term
// memory and aspiration to the coverage colony, not its tour local search.
// The recent list is per ant: a covered input edge traversed in the last k
// steps is penalised on a revisit, and a fresh ant starts with an empty list.
static void testTabuMemoryPenalisesRecentInputEdges()
{
    AntConfig defaults;
    CHECK(defaults.tabuTenure == 5);
    CHECK(near(defaults.tabuPenalty, 0.15));
    CHECK(std::string(toString(AntAlgorithm::Tabu)) == "tabu");
    CHECK(!localUpdateRule(AntAlgorithm::Tabu));
    CHECK(!boundedTrail(AntAlgorithm::Tabu));

    // One covered input self-loop p0 -x-> p0. No target marking means the
    // edge has no aspiration excuse once its target is expanded and covered.
    NetBuilder b;
    const auto p0 = b.place("p0");
    const auto x = b.transition("x", TransitionKind::Controllable, "x");
    b.input(p0, x).output(x, p0);
    b.initial("start", {{p0, 1}});
    const Net net = b.build();
    ReachabilityGraph rg(net);
    const StateId start = rg.addInitial(0);
    rg.exploreAll();
    CoverageConfig ccfg;
    ccfg.threshold = 10;
    CoverageDb db(rg, ccfg);
    pathRun(db, rg, 0, {"x"});
    const EdgeId ex = *rg.findEdge(start, x);
    CHECK(db.edge(ex).definite == 1);

    AntConfig cfg;
    cfg.algorithm = AntAlgorithm::Tabu;
    cfg.antsPerIteration = 1;
    cfg.maxSteps = 2;
    cfg.seed = 1;
    cfg.evaporationAttract = 0.0;
    AntColony colony(rg, db, cfg);
    const double base = colony.inputWeight(ex);
    CHECK(near(colony.tabuWeight(ex, base, {}), base, 1e-12));
    CHECK(near(colony.tabuWeight(ex, base, {ex}), base * 0.15, 1e-12));

    // Step 1 records x; step 2 sees x in the list and penalises it. A second
    // iteration starts a fresh ant, so the total is one penalty per walk, not
    // a growing count from a colony-wide list.
    colony.iterate({start}, /*evaporate=*/false);
    CHECK(colony.stats().tabuPenalties == 1);
    CHECK(colony.stats().tabuAspirations == 0);
    colony.iterate({start}, /*evaporate=*/false);
    CHECK(colony.stats().tabuPenalties == 2);
    CHECK(colony.stats().tabuAspirations == 0);

    // Tenure 0 (and penalty 1) switch the memory off; other rules ignore it.
    AntConfig off = cfg;
    off.tabuTenure = 0;
    AntColony noTenure(rg, db, off);
    CHECK(near(noTenure.tabuWeight(ex, base, {ex}), base, 1e-12));
    noTenure.iterate({start}, /*evaporate=*/false);
    CHECK(noTenure.stats().tabuPenalties == 0);

    AntConfig neutral = cfg;
    neutral.tabuPenalty = 1.0;
    AntColony noPenalty(rg, db, neutral);
    CHECK(near(noPenalty.tabuWeight(ex, base, {ex}), base, 1e-12));
    noPenalty.iterate({start}, /*evaporate=*/false);
    CHECK(noPenalty.stats().tabuPenalties == 0);
    CHECK(noPenalty.stats().tabuAspirations == 0);

    AntConfig hard = cfg;
    hard.tabuPenalty = 0.0;
    AntColony hardBan(rg, db, hard);
    CHECK(near(hardBan.tabuWeight(ex, hardBan.inputWeight(ex), {ex}), 0.0, 1e-12));

    AntConfig classic;
    AntColony other(rg, db, classic);
    CHECK(near(other.tabuWeight(ex, base, {ex}), base, 1e-12));

    // A two-edge cycle x, y, x, y tests the ring's tenure: with tenure 1 the
    // first edge has already left the ring when it returns; with tenure 2 both
    // returning edges are still remembered and penalised.
    NetBuilder cyc;
    const auto c0 = cyc.place("c0");
    const auto c1 = cyc.place("c1");
    const auto cx = cyc.transition("cx", TransitionKind::Controllable, "cx");
    const auto cy = cyc.transition("cy", TransitionKind::Controllable, "cy");
    cyc.input(c0, cx).output(cx, c1);
    cyc.input(c1, cy).output(cy, c0);
    cyc.initial("start", {{c0, 1}});
    const Net cycNet = cyc.build();
    ReachabilityGraph cycRg(cycNet);
    const StateId cycStart = cycRg.addInitial(0);
    cycRg.exploreAll();
    CoverageConfig cycCfg;
    cycCfg.threshold = 10;
    CoverageDb cycDb(cycRg, cycCfg);
    pathRun(cycDb, cycRg, 0, {"cx", "cy"});

    AntConfig tenure1;
    tenure1.algorithm = AntAlgorithm::Tabu;
    tenure1.antsPerIteration = 1;
    tenure1.maxSteps = 4;
    tenure1.seed = 1;
    tenure1.tabuTenure = 1;
    tenure1.evaporationAttract = 0.0;
    AntColony ring1(cycRg, cycDb, tenure1);
    ring1.iterate({cycStart}, /*evaporate=*/false);
    CHECK(ring1.stats().tabuPenalties == 0);

    AntConfig tenure2 = tenure1;
    tenure2.tabuTenure = 2;
    AntColony ring2(cycRg, cycDb, tenure2);
    ring2.iterate({cycStart}, /*evaporate=*/false);
    CHECK(ring2.stats().tabuPenalties == 2);

    // An environment edge is never penalised even when its id is in the
    // recent list of a Tabu ant.
    const Net catNet = makeCatastropheNet();
    ReachabilityGraph catRg(catNet);
    catRg.addInitial(0);
    catRg.exploreAll();
    CoverageDb catDb(catRg);
    AntConfig catCfg;
    catCfg.algorithm = AntAlgorithm::Tabu;
    AntColony catColony(catRg, catDb, catCfg);
    EdgeId back = kNoEdge;
    for (StateId s = 0; s < catRg.numStates(); ++s) {
        const EdgeRange range = catRg.successors(s);
        for (std::size_t i = 0; i < range.size(); ++i) {
            const EdgeId e = catRg.firstEdge(s) + static_cast<EdgeId>(i);
            if (catRg.edge(e).transition == *catNet.findTransition("back"))
                back = e;
        }
    }
    CHECK(back != kNoEdge);
    const double backBase = catColony.inputWeight(back);
    CHECK(near(catColony.tabuWeight(back, backBase, {back}), backBase, 1e-12));
}

// DeepSeek V4.1 Flash (T9, v0.3.5): aspiration lets a remembered edge through
// when the move still reaches something unresolved: an uncovered edge, an
// unexpanded target, or a still-sought target. A forbidden target is never
// excused.
static void testTabuAspirationExcusesUsefulRevisits()
{
    // Uncovered edge, and unexpanded target: both block the tabu penalty.
    const Net chain = makeChain(false);
    ReachabilityGraph lazy(chain);
    const StateId s0 = lazy.addInitial(0);
    lazy.expand(s0);
    CoverageDb empty(lazy);
    AntConfig cfg;
    cfg.algorithm = AntAlgorithm::Tabu;
    AntColony aspirationColony(lazy, empty, cfg);
    const EdgeId e0 = 0;
    const double uncovered = aspirationColony.inputWeight(e0);
    CHECK(near(aspirationColony.tabuWeight(e0, uncovered, {e0}), uncovered, 1e-12));

    // An uncovered outgoing edge from the target also excuses the revisit.
    ReachabilityGraph midRg(chain);
    midRg.addInitial(0);
    midRg.exploreAll();
    CoverageConfig midCfg;
    midCfg.threshold = 10;
    CoverageDb midDb(midRg, midCfg);
    pathRun(midDb, midRg, 0, {"t0"});
    AntConfig midAnt;
    midAnt.algorithm = AntAlgorithm::Tabu;
    const EdgeId mt0 = *midRg.findEdge(0, *chain.findTransition("t0"));
    AntColony midColony(midRg, midDb, midAnt);
    const double midBase = midColony.inputWeight(mt0);
    CHECK(near(midColony.tabuWeight(mt0, midBase, {mt0}), midBase, 1e-12));

    // Once the target's outgoing edge is covered too, t0 no longer aspires.
    CoverageDb fullDb(midRg, midCfg);
    pathRun(fullDb, midRg, 0, {"t0", "t1"});
    AntColony fullColony(midRg, fullDb, midAnt);
    const double fullBase = fullColony.inputWeight(mt0);
    CHECK(near(fullColony.tabuWeight(mt0, fullBase, {mt0}), fullBase * 0.15, 1e-12));

    // Still-sought error target: one visit of two, so the board seeks it.
    NetBuilder b;
    const auto q0 = b.place("q0");
    const auto q1 = b.place("q1");
    const auto q2 = b.place("q2");
    const auto go = b.transition("go", TransitionKind::Controllable, "go");
    const auto next = b.transition("next", TransitionKind::Controllable, "next");
    b.input(q0, go).output(go, q1);
    b.input(q1, next).output(next, q2);
    b.initial("start", {{q0, 1}});
    ErrorOptions o;
    o.targetHits = 2;
    b.errorMarking("sought", {{q1, 1}}, MatchMode::Exact, o);
    const Net net = b.build();
    ReachabilityGraph rg(net);
    const StateId start = rg.addInitial(0);
    rg.exploreAll();
    CoverageConfig ccfg;
    ccfg.threshold = 10;
    CoverageDb db(rg, ccfg);
    pathRun(db, rg, 0, {"go"});  // one hit: still sought
    const EdgeId ego = *rg.findEdge(start, go);
    CHECK(db.edge(ego).definite == 1);

    AntConfig soughtCfg = cfg;
    soughtCfg.antsPerIteration = 0;
    AntColony sought(rg, db, soughtCfg);
    sought.iterate({start}, /*evaporate=*/false);  // refresh the target board
    const double base = sought.inputWeight(ego);
    CHECK(near(sought.tabuWeight(ego, base, {ego}), base, 1e-12));

    // A forbidden target is never excused, even when its edge is uncovered.
    const Net catNet = makeCatastropheNet();
    ReachabilityGraph catRg(catNet);
    catRg.addInitial(0);
    catRg.exploreAll();
    CoverageDb catDb(catRg);
    AntConfig catCfg = cfg;
    catCfg.antsPerIteration = 0;
    AntColony catColony(catRg, catDb, catCfg);
    catColony.iterate({0}, /*evaporate=*/false);  // refresh the target board
    const EdgeId catGo = *catRg.findEdge(0, *catNet.findTransition("go"));
    const double goBase = catColony.inputWeight(catGo);
    CHECK(near(catColony.tabuWeight(catGo, goBase, {catGo}), goBase * 0.15, 1e-12));
}

// ---------------------------------------------------------------------------
// DeepSeek V4.1 Flash (T19, v0.3.8): ants as temporal predictors
// ---------------------------------------------------------------------------

static Net makeTemporalStepNet(const std::vector<TemporalProperty> &props)
{
    NetBuilder b("ant-temporal");
    const auto s0 = b.place("s0");
    const auto s1 = b.place("s1");
    const auto t = b.transition("t0", TransitionKind::Controllable, "t0");
    b.input(s0, t).output(t, s1);
    b.initial("start", {{s0, 1}});
    b.targetMarking("end", {{s1, 1}}, MatchMode::Exact, /*intentional=*/false);
    Net net = b.build();
    net.properties = props;
    return net;
}

// A chain s0 -t0-> s1 -t1-> ... whose edges are already explored and covered,
// so no ordinary arrival event competes with the temporal deposits.
static void coverChain(ReachabilityGraph &rg, CoverageDb &db,
                       const std::vector<std::string> &ids)
{
    rg.addInitial(0);
    rg.exploreAll();
    pathRun(db, rg, 0, ids);
}

static void testTemporalViolationsRepelAndSatisfactionsAttract()
{
    // s0 -t0-> s1 -t1-> bad
    NetBuilder b("ant-temporal-verdicts");
    const auto s0 = b.place("s0");
    const auto s1 = b.place("s1");
    const auto bad = b.place("bad");
    const auto t0 = b.transition("t0", TransitionKind::Controllable, "t0");
    const auto t1 = b.transition("t1", TransitionKind::Controllable, "t1");
    b.input(s0, t0).output(t0, s1);
    b.input(s1, t1).output(t1, bad);
    b.initial("start", {{s0, 1}});
    b.targetMarking("end-bad", {{bad, 1}}, MatchMode::Exact, /*intentional=*/false);
    Net net = b.build();
    net.properties = {
        {"no-bad", TemporalKind::Require, "G NOT bad"},
        {"never-bad", TemporalKind::Forbid, "F bad"},
        {"find-bad", TemporalKind::Seek, "F bad"},
        {"must-bad", TemporalKind::Require, "F bad"},
    };
    ReachabilityGraph rg(net);
    CoverageDb db(rg);
    coverChain(rg, db, {"t0", "t1"});
    const StateId start = 0;
    const EdgeId e0 = *rg.findEdge(start, *net.findTransition("t0"));
    const StateId s1id = rg.edge(e0).target;
    const EdgeId e1 = *rg.findEdge(s1id, *net.findTransition("t1"));

    AntConfig cfg;
    cfg.antsPerIteration = 1;
    cfg.maxSteps = 10;
    cfg.depthDecay = 0.5;
    cfg.evaporationAttract = 0.0;
    cfg.evaporationRepel = 0.0;
    AntColony colony(rg, db, cfg);
    colony.iterate({start}, /*evaporate=*/false);

    CHECK(colony.stats().temporalViolated == 2);
    CHECK(colony.stats().temporalSatisfied == 2);
    CHECK(colony.stats().ants == 1);
    CHECK(colony.stats().exhausted == 0);
    // Two violations deposit 3 each at bad; two satisfactions deposit 2 each.
    CHECK(near(colony.repel(e1), 6.0));
    CHECK(near(colony.repel(e0), 3.0));
    CHECK(near(colony.attract(e1), 4.0));
    CHECK(near(colony.attract(e0), 2.0));
}

static void testTemporalSatisfactionContinuesAndLatches()
{
    // s0 -t0-> s1 -t1-> s2 -t2-> s3
    NetBuilder b("ant-temporal-latch");
    std::vector<PlaceIndex> p;
    for (int i = 0; i < 4; ++i)
        p.push_back(b.place("p" + std::to_string(i)));
    for (int i = 0; i < 3; ++i) {
        const auto t = b.transition("t" + std::to_string(i), TransitionKind::Controllable,
                                    "t" + std::to_string(i));
        b.input(p[static_cast<std::size_t>(i)], t)
            .output(t, p[static_cast<std::size_t>(i) + 1]);
    }
    b.initial("start", {{p[0], 1}});
    b.targetMarking("end-p3", {{p[3], 1}}, MatchMode::Exact, /*intentional=*/false);
    Net net = b.build();
    net.properties = {
        {"find-s2", TemporalKind::Seek, "F p2"},
        {"must-s2", TemporalKind::Require, "F p2"},
    };
    ReachabilityGraph rg(net);
    CoverageDb db(rg);
    coverChain(rg, db, {"t0", "t1", "t2"});
    const StateId start = 0;
    const EdgeId e0 = *rg.findEdge(start, *net.findTransition("t0"));
    const StateId s1 = rg.edge(e0).target;
    const EdgeId e1 = *rg.findEdge(s1, *net.findTransition("t1"));
    const StateId s2 = rg.edge(e1).target;
    const EdgeId e2 = *rg.findEdge(s2, *net.findTransition("t2"));

    AntConfig cfg;
    cfg.antsPerIteration = 1;
    cfg.maxSteps = 10;
    cfg.depthDecay = 0.5;
    cfg.evaporationAttract = 0.0;
    cfg.evaporationRepel = 0.0;
    AntColony colony(rg, db, cfg);
    colony.iterate({start}, /*evaporate=*/false);

    CHECK(colony.stats().temporalSatisfied == 2);
    CHECK(colony.stats().temporalViolated == 0);
    CHECK(colony.stats().ants == 1);
    // Both verdicts fire at p2 and latch: the walk continues to p3 without a
    // second deposit on the outgoing edge t2.
    CHECK(near(colony.attract(e1), 4.0));
    CHECK(near(colony.attract(e0), 2.0));
    CHECK(near(colony.attract(e2), 0.0));
    CHECK(near(colony.repel(e1), 0.0));
    CHECK(near(colony.repel(e0), 0.0));
}

static void testTemporalForbidSatisfactionIsTheDual()
{
    // s0 -t0-> s1 -t1-> bad, with bad unmarked at s1.
    NetBuilder b("ant-temporal-forbid-satisfied");
    const auto s0 = b.place("s0");
    const auto s1 = b.place("s1");
    const auto bad = b.place("bad");
    const auto t0 = b.transition("t0", TransitionKind::Controllable, "t0");
    const auto t1 = b.transition("t1", TransitionKind::Controllable, "t1");
    b.input(s0, t0).output(t0, s1);
    b.input(s1, t1).output(t1, bad);
    b.initial("start", {{s0, 1}});
    b.targetMarking("end-bad", {{bad, 1}}, MatchMode::Exact, /*intentional=*/false);
    Net net = b.build();
    // X bad is definitely false once the next marking (s1) is seen.
    net.properties = {{"no-next-bad", TemporalKind::Forbid, "X bad"}};
    ReachabilityGraph rg(net);
    CoverageDb db(rg);
    coverChain(rg, db, {"t0", "t1"});
    const StateId start = 0;
    const EdgeId e0 = *rg.findEdge(start, *net.findTransition("t0"));
    const StateId s1id = rg.edge(e0).target;
    const EdgeId e1 = *rg.findEdge(s1id, *net.findTransition("t1"));

    AntConfig cfg;
    cfg.antsPerIteration = 1;
    cfg.maxSteps = 10;
    cfg.depthDecay = 0.5;
    cfg.evaporationAttract = 0.0;
    cfg.evaporationRepel = 0.0;
    AntColony colony(rg, db, cfg);
    colony.iterate({start}, /*evaporate=*/false);

    CHECK(colony.stats().temporalSatisfied == 1);
    CHECK(colony.stats().temporalViolated == 0);
    CHECK(near(colony.attract(e0), 2.0));
    CHECK(near(colony.attract(e1), 0.0));
    CHECK(near(colony.repel(e0), 0.0));
}

static void testTemporalStartStateIsObserved()
{
    {
        // Forbid s0 is true in the start marking: the ant ends before walking.
        const Net net = makeTemporalStepNet({{"no-start", TemporalKind::Forbid, "s0"}});
        ReachabilityGraph rg(net);
        CoverageDb db(rg);
        coverChain(rg, db, {"t0"});
        AntConfig cfg;
        cfg.antsPerIteration = 1;
        cfg.maxSteps = 10;
        cfg.evaporationAttract = 0.0;
        cfg.evaporationRepel = 0.0;
        AntColony colony(rg, db, cfg);
        colony.iterate({0}, /*evaporate=*/false);
        CHECK(colony.stats().temporalViolated == 1);
        CHECK(colony.stats().temporalSatisfied == 0);
        CHECK(colony.stats().ants == 1);
        CHECK(colony.stats().exhausted == 0);
        const EdgeId e0 = *rg.findEdge(0, *net.findTransition("t0"));
        CHECK(near(colony.repel(e0), 0.0));
        CHECK(near(colony.attract(e0), 0.0));
    }
    {
        // Seek s0 is already true at the start; the walk still continues.
        const Net net = makeTemporalStepNet({{"has-start", TemporalKind::Seek, "s0"}});
        ReachabilityGraph rg(net);
        CoverageDb db(rg);
        coverChain(rg, db, {"t0"});
        AntConfig cfg;
        cfg.antsPerIteration = 1;
        cfg.maxSteps = 10;
        cfg.evaporationAttract = 0.0;
        cfg.evaporationRepel = 0.0;
        AntColony colony(rg, db, cfg);
        colony.iterate({0}, /*evaporate=*/false);
        CHECK(colony.stats().temporalSatisfied == 1);
        CHECK(colony.stats().temporalViolated == 0);
        CHECK(colony.stats().exhausted == 1);
    }
}

static void testTemporalUnfinishedWalkDepositsNothing()
{
    NetBuilder b("ant-temporal-unfinished");
    const auto s0 = b.place("s0");
    const auto s1 = b.place("s1");
    b.place("missing");
    const auto t = b.transition("t0", TransitionKind::Controllable, "t0");
    b.input(s0, t).output(t, s1);
    b.initial("start", {{s0, 1}});
    b.targetMarking("end", {{s1, 1}}, MatchMode::Exact, /*intentional=*/false);
    Net net = b.build();
    // All three are pending on every open prefix. Only atEnd would decide
    // them, and ants must not call atEnd.
    net.properties = {
        {"must-see", TemporalKind::Require, "F missing"},
        {"seek-see", TemporalKind::Seek, "F missing"},
        {"forbid-see", TemporalKind::Forbid, "F missing"},
    };
    ReachabilityGraph rg(net);
    CoverageDb db(rg);
    coverChain(rg, db, {"t0"});
    AntConfig cfg;
    cfg.antsPerIteration = 1;
    cfg.maxSteps = 10;
    cfg.evaporationAttract = 0.0;
    cfg.evaporationRepel = 0.0;
    AntColony colony(rg, db, cfg);
    colony.iterate({0}, /*evaporate=*/false);
    CHECK(colony.stats().temporalSatisfied == 0);
    CHECK(colony.stats().temporalViolated == 0);
    CHECK(colony.stats().exhausted == 1);
    const EdgeId e0 = *rg.findEdge(0, *net.findTransition("t0"));
    CHECK(near(colony.attract(e0), 0.0));
    CHECK(near(colony.repel(e0), 0.0));
}

static void testTemporalMonitorSwitchAndCaps()
{
    {
        // Switched off, a property violated at the start does nothing.
        const Net net = makeTemporalStepNet({{"no-start", TemporalKind::Forbid, "s0"}});
        ReachabilityGraph rg(net);
        CoverageDb db(rg);
        coverChain(rg, db, {"t0"});
        AntConfig cfg;
        cfg.antsPerIteration = 1;
        cfg.maxSteps = 10;
        cfg.temporalMonitor = false;
        cfg.evaporationAttract = 0.0;
        cfg.evaporationRepel = 0.0;
        AntColony colony(rg, db, cfg);
        colony.iterate({0}, /*evaporate=*/false);
        CHECK(colony.stats().temporalSatisfied == 0);
        CHECK(colony.stats().temporalViolated == 0);
        CHECK(colony.stats().temporalResidualCaps == 0);
        CHECK(colony.stats().exhausted == 1);
        const EdgeId e0 = *rg.findEdge(0, *net.findTransition("t0"));
        CHECK(near(colony.attract(e0), 0.0));
        CHECK(near(colony.repel(e0), 0.0));
    }
    {
        // A left-deep until chain grows past the residual cap; the cap is
        // counted once per ant and the conservative Unknown never deposits.
        NetBuilder b("ant-temporal-cap");
        const auto p = b.place("p");
        b.place("q");
        const auto s1 = b.place("s1");
        const auto t = b.transition("t0", TransitionKind::Controllable, "t0");
        b.input(p, t).output(t, s1);
        b.initial("start", {{p, 1}});
        b.targetMarking("end", {{s1, 1}}, MatchMode::Exact, /*intentional=*/false);
        Net net = b.build();
        std::string formula = "p U q";
        for (int i = 1; i < 25; ++i)
            formula = "(" + formula + ") U q";
        net.properties = {{"growing", TemporalKind::Require, formula}};
        ReachabilityGraph rg(net);
        CoverageDb db(rg);
        coverChain(rg, db, {"t0"});
        AntConfig cfg;
        cfg.antsPerIteration = 1;
        cfg.maxSteps = 10;
        cfg.evaporationAttract = 0.0;
        cfg.evaporationRepel = 0.0;
        AntColony colony(rg, db, cfg);
        colony.iterate({0}, /*evaporate=*/false);
        CHECK(colony.stats().temporalResidualCaps == 1);
        CHECK(colony.stats().temporalSatisfied == 0);
        CHECK(colony.stats().temporalViolated == 0);
        const EdgeId e0 = *rg.findEdge(0, *net.findTransition("t0"));
        CHECK(near(colony.attract(e0), 0.0));
        CHECK(near(colony.repel(e0), 0.0));
    }
}

// ---------------------------------------------------------------------------
// DeepSeek V4.1 Flash (T23, 26 December 2026): property suffix (plan section 7)
// ---------------------------------------------------------------------------

// Two routes from S to the same marking M:
//   S -a-> A={s1,p} -a2-> M={m}
//   S -b-> B={s2}   -b2-> M={m}
// Route A sees s1 (F s1 decided) and p=1/q=0 (G(p -> F q) evolves into an
// F q obligation); route B leaves both obligations open. G NOT p is
// memoryless on route B and definitely false on route A, so it never appears
// in either normalized tuple.
static Net makePropertyForkNet()
{
    NetBuilder b("property-fork");
    const auto s0 = b.place("s0");
    const auto s1 = b.place("s1");
    const auto s2 = b.place("s2");
    const auto p = b.place("p");
    b.place("q");
    const auto m = b.place("m");
    const auto a = b.transition("a", TransitionKind::Controllable, "a");
    const auto a2 = b.transition("a2", TransitionKind::Controllable, "a2");
    const auto bb = b.transition("b", TransitionKind::Controllable, "b");
    const auto b2 = b.transition("b2", TransitionKind::Controllable, "b2");
    b.input(s0, a).output(a, s1).output(a, p);
    b.input(s1, a2).input(p, a2).output(a2, m);
    b.input(s0, bb).output(bb, s2);
    b.input(s2, b2).output(b2, m);
    b.initial("start", {{s0, 1}});
    Net net = b.build();
    net.properties = {
        {"seen-s1", TemporalKind::Require, "F s1"},
        {"response", TemporalKind::Require, "G (p -> F q)"},
        {"no-p", TemporalKind::Require, "G NOT p"},
    };
    return net;
}

static void testSuffixKindConfigAndGating()
{
    CHECK(std::string(toString(SuffixKind::Trace)) == "trace");
    CHECK(std::string(toString(SuffixKind::Property)) == "property");
    SuffixKind kind = SuffixKind::Property;
    CHECK(parseSuffixKind("trace", kind) && kind == SuffixKind::Trace);
    CHECK(parseSuffixKind("property", kind) && kind == SuffixKind::Property);
    CHECK(!parseSuffixKind("both", kind) && kind == SuffixKind::Property);
    CHECK(!parseSuffixKind("", kind) && kind == SuffixKind::Property);

    AntConfig cfg;
    CHECK(cfg.suffixKind == SuffixKind::Trace);
    CHECK(!cfg.tracePairLayerOn() && !cfg.propertyPairLayerOn() && !cfg.pairLayerOn());
    cfg.tsuffixLength = 4;
    CHECK(cfg.tracePairLayerOn() && !cfg.propertyPairLayerOn() && cfg.pairLayerOn());
    cfg.ptailLength = 3;
    CHECK(cfg.tracePairLayerOn() && !cfg.propertyPairLayerOn() && cfg.pairLayerOn());
    cfg.suffixKind = SuffixKind::Property;  // ignores both trace lengths
    CHECK(!cfg.tracePairLayerOn() && cfg.propertyPairLayerOn() && cfg.pairLayerOn());

    const Net net = makePropertyForkNet();
    ReachabilityGraph rg(net);
    rg.addInitial(0);
    rg.exploreAll();
    CoverageDb db(rg);
    AntColony property(rg, db, cfg);
    CHECK(property.suffixKind() == SuffixKind::Property);
    CHECK(property.propertyPairLayerOn() && !property.tracePairLayerOn() && property.pairLayerOn());
    CHECK(property.traceLength() == 0);
    CHECK(property.tsuffixLength() == 4 && property.ptailLength() == 3);

    AntConfig propertyOnly;
    propertyOnly.suffixKind = SuffixKind::Property;
    CoverageDb db2(rg);
    AntColony property2(rg, db2, propertyOnly);
    CHECK(property2.pairLayerOn() && property2.propertyPairLayerOn()
          && !property2.tracePairLayerOn());
    CHECK(property2.traceLength() == 0);

    AntConfig traceOnly;
    traceOnly.ptailLength = 3;
    CoverageDb db3(rg);
    AntColony trace(rg, db3, traceOnly);
    CHECK(trace.traceLength() == 3);
    CHECK(trace.tracePairLayerOn() && !trace.propertyPairLayerOn());
}

static void testPropertyPairStoreKeysOnStableResidualTuples()
{
    const Net net = makePropertyForkNet();
    ReachabilityGraph rg(net);
    const StateId start = rg.addInitial(0);
    rg.exploreAll();
    const StateId stateA = findState(rg, Marking{0, 1, 0, 1, 0, 0});
    const StateId stateB = findState(rg, Marking{0, 0, 1, 0, 0, 0});
    const StateId m = findState(rg, Marking{0, 0, 0, 0, 0, 1});
    CHECK(start != kNoState && stateA != kNoState && stateB != kNoState && m != kNoState);

    PropertyResidualContext atStart(net);
    atStart.observeState(rg, start);
    CHECK(atStart.size() == 3);
    CHECK(atStart.tuple(net).size() == 2);  // the memoryless G NOT p is dropped

    PropertyResidualContext ctxA = atStart;
    ctxA.observeState(rg, stateA);
    ctxA.observeState(rg, m);
    PropertyResidualContext ctxB = atStart;
    ctxB.observeState(rg, stateB);
    ctxB.observeState(rg, m);
    CHECK(ctxA != ctxB);
    const TemporalResidualTuple ta = ctxA.tuple(net);
    const TemporalResidualTuple tb = ctxB.tuple(net);
    CHECK(ta != tb);
    CHECK(ta.size() == 1);
    if (ta.size() == 1) {
        CHECK(ta[0].propertyIndex == 1);
        CHECK(ta[0].id == ctxA.residuals()[1].stableId(net));
        CHECK(ta[0].id.find("F(ATOM") != std::string::npos);  // the F q obligation
        CHECK(ta[0].propertyIndex != 2);
    }
    CHECK(tb.size() == 2);
    if (tb.size() == 2) {
        CHECK(tb[0].propertyIndex == 0 && tb[0].id == ctxB.residuals()[0].stableId(net));
        CHECK(tb[1].propertyIndex == 1 && tb[1].id == ctxB.residuals()[1].stableId(net));
        CHECK(tb[0].propertyIndex != 2 && tb[1].propertyIndex != 2);
    }
    if (!ta.empty() && tb.size() == 2)
        CHECK(ta[0].id != tb[1].id);
    CHECK(ctxA.residuals()[0].isDefiniteConstant());  // F s1 decided TRUE
    CHECK(ctxB.residuals()[0].text(net) == "F s1");
    CHECK(ctxB.residuals()[1].text(net) == "G (NOT p OR F q)");
    CHECK(ctxA.residuals()[1].text(net).find("F q") != std::string::npos);
    CHECK(ctxB.residuals()[2].isMemoryless());

    AntConfig cfg;
    cfg.suffixKind = SuffixKind::Property;
    cfg.antsPerIteration = 0;
    CoverageDb db(rg);
    AntColony colony(rg, db, cfg);
    CHECK(colony.pairCount() == 0);

    colony.depositPairRepel(m, ctxA, 2.0);
    CHECK(near(colony.pairRepel(m, ctxA), 2.0));
    CHECK(near(colony.propertyPairRepel(m, ta), 2.0));
    CHECK(near(colony.pairRepel(m, ctxB), 0.0));
    CHECK(near(colony.propertyPairRepel(m, tb), 0.0));
    CHECK(near(colony.pairAttract(m, ctxA), 0.0));
    CHECK(colony.pairCount() == 1);

    colony.depositPairAttract(m, ctxB, 1.5);
    CHECK(near(colony.pairAttract(m, ctxB), 1.5));
    CHECK(near(colony.propertyPairAttract(m, tb), 1.5));
    CHECK(near(colony.pairAttract(m, ctxA), 0.0));
    CHECK(colony.pairCount() == 2);

    const TemporalResidualTuple empty;
    colony.depositPropertyPairAttract(m, empty, 0.75);
    CHECK(near(colony.propertyPairAttract(m, empty), 0.75));
    CHECK(colony.pairCount() == 3);

    // tauMax caps both channels like the trace store.
    colony.depositPairAttract(m, ctxB, 100.0);
    CHECK(near(colony.pairAttract(m, ctxB), cfg.tauMax));
    colony.depositPairRepel(m, ctxA, 100.0);
    CHECK(near(colony.pairRepel(m, ctxA), cfg.tauMax));

    // pairEntries: property rows sorted by state then normalized tuple.
    const auto rows = colony.pairEntries();
    CHECK(rows.size() == 3);
    if (rows.size() == 3) {
        for (const auto &row : rows) {
            CHECK(row.kind == SuffixKind::Property);
            CHECK(row.state == m);
            CHECK(row.length == 0);
            for (std::uint32_t element : row.tsuffix)
                CHECK(element == 0);
        }
        CHECK(rows[0].residuals == empty);
        CHECK(near(rows[0].attract, 0.75) && near(rows[0].repel, 0.0));
        CHECK(rows[1].residuals == tb);  // propertyIndex 0 sorts before 1
        CHECK(near(rows[1].attract, cfg.tauMax) && near(rows[1].repel, 0.0));
        CHECK(rows[2].residuals == ta);
        CHECK(near(rows[2].attract, 0.0) && near(rows[2].repel, cfg.tauMax));
    }

    // In property mode the trace-store methods are inert.
    TraceCascade trace;
    trace.setLength(4);
    trace.push(424242u);
    colony.depositPairAttract(m, trace, 5.0);
    colony.depositPairRepel(m, trace, 5.0);
    CHECK(near(colony.pairAttract(m, trace), 0.0));
    CHECK(near(colony.pairRepel(m, trace), 0.0));
    CHECK(colony.pairCount() == 3);

    {   // The default and trace mode leave the property store inert.
        Net net2 = makePropertyForkNet();
        ReachabilityGraph rg2(net2);
        rg2.addInitial(0);
        rg2.exploreAll();
        const StateId m2 = findState(rg2, Marking{0, 0, 0, 0, 0, 1});
        CHECK(m2 != kNoState);
        PropertyResidualContext ctx(net2);
        ctx.observeState(rg2, 0);
        CoverageDb dboff(rg2);
        AntColony off(rg2, dboff);
        off.depositPairAttract(m2, ctx, 5.0);
        off.depositPropertyPairAttract(m2, ctx.tuple(net2), 5.0);
        CHECK(off.pairCount() == 0);
        CHECK(near(off.propertyPairAttract(m2, ctx.tuple(net2)), 0.0));
        CHECK(near(off.pairAttract(m2, ctx), 0.0));

        AntConfig traceCfg;
        traceCfg.tsuffixLength = 4;
        CoverageDb dbtrace(rg2);
        AntColony traceColony(rg2, dbtrace, traceCfg);
        traceColony.depositPairAttract(m2, ctx, 5.0);
        traceColony.depositPropertyPairAttract(m2, ctx.tuple(net2), 5.0);
        CHECK(traceColony.pairCount() == 0);
        CHECK(near(traceColony.propertyPairRepel(m2, ctx.tuple(net2)), 0.0));
        TraceCascade t4;
        t4.setLength(4);
        t4.push(7u);
        traceColony.depositPairAttract(m2, t4, 1.25);
        CHECK(traceColony.pairCount() == 1);
        const auto traceRows = traceColony.pairEntries();
        CHECK(traceRows.size() == 1 && traceRows[0].kind == SuffixKind::Trace);
        if (!traceRows.empty())
            CHECK(traceRows[0].residuals.empty());
        CHECK(near(traceColony.pairAttract(m2, t4), 1.25));
    }
}

static void testPropertyPairSteersTheSuggesterAndWeight()
{
    Net net = makeTwoTargetNet();
    net.properties = {{"seen-s1", TemporalKind::Require, "F s1"}};
    ReachabilityGraph rg(net);
    const StateId start = rg.addInitial(0);
    rg.exploreAll();
    const StateId sx = findState(rg, Marking{0, 1, 0});
    const StateId sy = findState(rg, Marking{0, 0, 1});
    CHECK(start != kNoState && sx != kNoState && sy != kNoState);
    const TransitionIndex tx = *net.findTransition("x");
    const TransitionIndex ty = *net.findTransition("y");
    const EdgeId ex = *rg.findEdge(start, tx);
    const EdgeId ey = *rg.findEdge(start, ty);

    PropertyResidualContext atStart(net);
    atStart.observeState(rg, start);
    PropertyResidualContext atX = atStart;
    atX.observeState(rg, sx);
    PropertyResidualContext atY = atStart;
    atY.observeState(rg, sy);
    CHECK(atX.tuple(net).empty());  // F s1 satisfied at sx
    CHECK(atY.tuple(net).size() == 1);

    AntConfig cfg;
    cfg.suffixKind = SuffixKind::Property;
    cfg.antsPerIteration = 0;
    CoverageDb db(rg);
    AntColony colony(rg, db, cfg);
    CHECK(near(colony.inputWeight(ex), 0.1));
    colony.depositPairRepel(sx, atX, 2.0);
    CHECK(near(colony.inputWeight(ex, atStart), 0.1 * std::exp(-2.0), 1e-6));
    CHECK(near(colony.inputWeight(ey, atStart), 0.1));
    CHECK(near(colony.inputWeight(ex), 0.1));

    BeliefTracker tr(rg, &db);
    tr.beginRun(0);
    {   // no steering without a property context
        Suggester plain(rg, db);
        CHECK(plain.suggest(tr).label == "x");
        Suggester sg(rg, db);
        sg.setAntColony(&colony);
        CHECK(sg.suggest(tr).label == "x");
    }
    {   // the property pair steers away from x
        Suggester sg(rg, db);
        sg.setAntColony(&colony);
        sg.setPropertyResidualContext(&atStart);
        CHECK(sg.suggest(tr).label == "y");
    }
    tr.endRun(RunOutcome::Completed);

    {   // a property-pair attract at sy steers toward y as well
        CoverageDb db2(rg);
        AntColony attract(rg, db2, cfg);
        attract.depositPairAttract(sy, atY, 5.0);
        BeliefTracker tr2(rg, &db2);
        tr2.beginRun(0);
        Suggester sg(rg, db2);
        sg.setAntColony(&attract);
        sg.setPropertyResidualContext(&atStart);
        CHECK(sg.suggest(tr2).label == "y");
        tr2.endRun(RunOutcome::Completed);
    }
    {   // with the property layer off the context is ignored and the tie stands
        CoverageDb db3(rg);
        AntColony off(rg, db3);
        BeliefTracker tr3(rg, &db3);
        tr3.beginRun(0);
        Suggester sg(rg, db3);
        sg.setAntColony(&off);
        sg.setPropertyResidualContext(&atStart);
        CHECK(sg.suggest(tr3).label == "x");
        CHECK(near(off.inputWeight(ex, atStart), off.inputWeight(ex)));
        tr3.endRun(RunOutcome::Completed);
    }
}

static void testPropertyPairsSeparateForkRoutesWhereEdgesCannot()
{
    const Net net = makePropertyForkNet();
    ReachabilityGraph rg(net);
    const StateId start = rg.addInitial(0);
    rg.exploreAll();
    const StateId stateA = findState(rg, Marking{0, 1, 0, 1, 0, 0});
    const StateId stateB = findState(rg, Marking{0, 0, 1, 0, 0, 0});
    const StateId m = findState(rg, Marking{0, 0, 0, 0, 0, 1});
    CHECK(start != kNoState && stateA != kNoState && stateB != kNoState && m != kNoState);

    PropertyResidualContext atStart(net);
    atStart.observeState(rg, start);
    PropertyResidualContext ctxA = atStart;
    ctxA.observeState(rg, stateA);
    ctxA.observeState(rg, m);
    PropertyResidualContext ctxB = atStart;
    ctxB.observeState(rg, stateB);
    ctxB.observeState(rg, m);
    const TemporalResidualTuple ta = ctxA.tuple(net);
    const TemporalResidualTuple tb = ctxB.tuple(net);
    CHECK(ta != tb);
    CHECK(ta.size() == 1 && tb.size() == 2);

    AntConfig cfg;
    cfg.suffixKind = SuffixKind::Property;
    cfg.antsPerIteration = 0;
    CoverageDb db(rg);
    AntColony colony(rg, db, cfg);
    colony.depositPairRepel(m, ctxA, 2.0);
    CHECK(near(colony.pairRepel(m, ctxA), 2.0));
    CHECK(near(colony.pairRepel(m, ctxB), 0.0));
    CHECK(colony.pairCount() == 1);
    colony.depositPairAttract(m, ctxB, 1.5);
    CHECK(near(colony.pairAttract(m, ctxB), 1.5));
    CHECK(near(colony.pairAttract(m, ctxA), 0.0));
    CHECK(colony.pairCount() == 2);

    const TransitionIndex ta2 = *net.findTransition("a2");
    const TransitionIndex tb2 = *net.findTransition("b2");
    const EdgeId ea2 = *rg.findEdge(stateA, ta2);
    const EdgeId eb2 = *rg.findEdge(stateB, tb2);
    CHECK(rg.edge(ea2).target == m && rg.edge(eb2).target == m);
    // Pair deposits did not touch the edge channels.
    CHECK(near(colony.repel(ea2), 0.0));
    CHECK(near(colony.repel(eb2), 0.0));
    // A catastrophe at the shared marking back-propagates equally to both routes.
    colony.depositRepel(m, 2.0);
    CHECK(near(colony.repel(ea2), 2.0));
    CHECK(near(colony.repel(eb2), 2.0));
    CHECK(near(colony.repel(ea2), colony.repel(eb2)));

    // The property store keeps the two obligations apart.
    const auto rows = colony.pairEntries();
    CHECK(rows.size() == 2);
    if (rows.size() == 2) {
        CHECK(rows[0].kind == SuffixKind::Property && rows[1].kind == SuffixKind::Property);
        CHECK(rows[0].state == m && rows[1].state == m);
        CHECK((rows[0].residuals == ta && rows[1].residuals == tb)
              || (rows[0].residuals == tb && rows[1].residuals == ta));
    }
}

static void testPropertyResidualTupleDropsMemorylessAndConstants()
{
    Net forkNet = makePropertyForkNet();
    forkNet.properties = {{"never-q", TemporalKind::Require, "G NOT q"}};
    ReachabilityGraph rg(forkNet);
    const StateId start = rg.addInitial(0);
    rg.exploreAll();
    const StateId stateA = findState(rg, Marking{0, 1, 0, 1, 0, 0});
    const StateId stateB = findState(rg, Marking{0, 0, 1, 0, 0, 0});
    const StateId m = findState(rg, Marking{0, 0, 0, 0, 0, 1});
    CHECK(start != kNoState && stateA != kNoState && stateB != kNoState && m != kNoState);

    PropertyResidualContext atStart(forkNet);
    CHECK(atStart.size() == 1);
    CHECK(atStart.residuals()[0].isMemoryless());
    CHECK(atStart.tuple(forkNet).empty());
    PropertyResidualContext ctxA = atStart;
    ctxA.observeState(rg, start);
    ctxA.observeState(rg, stateA);
    ctxA.observeState(rg, m);
    PropertyResidualContext ctxB = atStart;
    ctxB.observeState(rg, start);
    ctxB.observeState(rg, stateB);
    ctxB.observeState(rg, m);
    CHECK(ctxA.tuple(forkNet).empty());
    CHECK(ctxB.tuple(forkNet).empty());
    CHECK(ctxA.tuple(forkNet) == ctxB.tuple(forkNet));

    AntConfig cfg;
    cfg.suffixKind = SuffixKind::Property;
    cfg.antsPerIteration = 0;
    CoverageDb db(rg);
    AntColony colony(rg, db, cfg);
    colony.depositPairRepel(m, ctxA, 2.0);
    // Same empty tuple: the key reduces to the marking alone.
    CHECK(near(colony.pairRepel(m, ctxB), 2.0));
    CHECK(colony.pairCount() == 1);

    // Definite constants are dropped: at the start s0 is definitely true and
    // s1 definitely false; G NOT s1 is memoryless.
    const Net stepNet = makeTemporalStepNet({
        {"at-start", TemporalKind::Require, "s0"},
        {"not-yet", TemporalKind::Require, "s1"},
        {"safe", TemporalKind::Require, "G NOT s1"},
    });
    ReachabilityGraph stepRg(stepNet);
    const StateId stepStart = stepRg.addInitial(0);
    stepRg.exploreAll();
    PropertyResidualContext step(stepNet);
    step.observeState(stepRg, stepStart);
    CHECK(step.residuals().size() == 3);
    if (step.residuals().size() == 3) {
        CHECK(step.residuals()[0].isDefiniteConstant());
        CHECK(step.residuals()[1].isDefiniteConstant());
        CHECK(step.residuals()[2].isMemoryless());
    }
    CHECK(step.tuple(stepNet).empty());
}

static void testPropertyPairSlotAlignmentAndCappedResidual()
{
    const Net net = makeTemporalStepNet({
        {"ok0", TemporalKind::Require, "F s1"},
        {"bad", TemporalKind::Require, "F ("},
        {"ok2", TemporalKind::Require, "F s1"},
    });
    ReachabilityGraph rg(net);
    const StateId start = rg.addInitial(0);
    rg.exploreAll();
    PropertyResidualContext ctx(net);
    CHECK(ctx.size() == 3);
    if (ctx.size() == 3) {
        CHECK(ctx.residuals()[0].valid());
        CHECK(!ctx.residuals()[1].valid());
        CHECK(ctx.residuals()[2].valid());
    }
    ctx.observeState(rg, start);
    const TemporalResidualTuple tuple = ctx.tuple(net);
    CHECK(tuple.size() == 2);
    if (tuple.size() == 2) {
        CHECK(tuple[0].propertyIndex == 0);
        CHECK(tuple[1].propertyIndex == 2);
        CHECK(tuple[0].id == ctx.residuals()[0].stableId(net));
        CHECK(tuple[1].id == ctx.residuals()[2].stableId(net));
        CHECK(tuple[0].id == tuple[1].id);
    }

    AntConfig cfg;
    cfg.suffixKind = SuffixKind::Property;
    cfg.antsPerIteration = 0;
    cfg.temporalMonitor = false;  // property pairs do not need the ant monitor
    CoverageDb db(rg);
    AntColony colony(rg, db, cfg);
    CHECK(colony.propertyPairLayerOn());
    const auto &initial = colony.propertyInitialResiduals();
    CHECK(initial.size() == 3);
    if (initial.size() == 3) {
        CHECK(initial[0].valid());
        CHECK(!initial[1].valid());
        CHECK(initial[2].valid());
    }
    PropertyResidualContext fromColony;
    fromColony.reset(initial);
    CHECK(fromColony.size() == 3);
    fromColony.observeState(rg, start);
    CHECK(fromColony.tuple(net) == tuple);
    CHECK(near(colony.inputWeight(0, fromColony), colony.inputWeight(0)));
    colony.depositPairAttract(start, fromColony, 1.25);
    CHECK(near(colony.pairAttract(start, fromColony), 1.25));
    CHECK(colony.pairCount() == 1);

    AntConfig offCfg;
    offCfg.antsPerIteration = 0;
    CoverageDb offDb(rg);
    AntColony off(rg, offDb, offCfg);
    CHECK(off.propertyInitialResiduals().empty());

    // A capped residual stays a key component with the distinct cap prefix.
    NetBuilder b("property-capped");
    const auto p = b.place("p");
    b.place("q");
    const auto s = b.place("s");
    const auto t = b.transition("t", TransitionKind::Controllable, "t");
    b.input(p, t).output(t, s);
    b.initial("start", {{p, 1}});
    Net capNet = b.build();
    std::string formula = "p U q";
    for (int i = 1; i < 25; ++i)
        formula = "(" + formula + ") U q";
    capNet.properties = {{"growing", TemporalKind::Require, formula}};
    ReachabilityGraph capRg(capNet);
    const StateId capStart = capRg.addInitial(0);
    capRg.exploreAll();
    const StateId capNext = findState(capRg, Marking{0, 0, 1});
    CHECK(capNext != kNoState);
    PropertyResidualContext capCtx(capNet);
    capCtx.observeState(capRg, capStart);
    capCtx.observeState(capRg, capNext);
    CHECK(capCtx.residuals().size() == 1);
    if (capCtx.residuals().size() == 1) {
        CHECK(capCtx.residuals()[0].capped());
        CHECK(capCtx.residuals()[0].isConstant());
        CHECK(!capCtx.residuals()[0].isDefiniteConstant());
    }
    const TemporalResidualTuple capTuple = capCtx.tuple(capNet);
    CHECK(capTuple.size() == 1);
    if (capTuple.size() == 1) {
        CHECK(capTuple[0].propertyIndex == 0);
        CHECK(capTuple[0].id.rfind("r1:capped:", 0) == 0);
        CHECK(capTuple[0].id == capCtx.residuals()[0].stableId(capNet));
    }
    AntConfig capCfg;
    capCfg.suffixKind = SuffixKind::Property;
    capCfg.antsPerIteration = 0;
    CoverageDb capDb(capRg);
    AntColony capColony(capRg, capDb, capCfg);
    const TemporalResidualTuple empty;
    capColony.depositPropertyPairRepel(capNext, capTuple, 2.0);
    CHECK(near(capColony.propertyPairRepel(capNext, capTuple), 2.0));
    CHECK(near(capColony.propertyPairRepel(capNext, empty), 0.0));
    CHECK(capColony.pairCount() == 1);
    capColony.depositPropertyPairAttract(capNext, empty, 1.0);
    CHECK(capColony.pairCount() == 2);  // capped and empty keys are distinct
}

static void testPropertyPairsEvaporatePruneSpareAndErase()
{
    {   // evaporation and pruning match the trace pair store
        Net net = makeTwoRouteNet();
        net.properties = {{"find-s1", TemporalKind::Require, "F s1"}};
        ReachabilityGraph rg(net);
        const StateId start = rg.addInitial(0);
        rg.exploreAll();
        const StateId s1 = findState(rg, Marking{0, 1});
        CHECK(s1 != kNoState);
        PropertyResidualContext ctx(net);
        ctx.observeState(rg, start);
        ctx.observeState(rg, s1);
        const TemporalResidualTuple tuple = ctx.tuple(net);
        CHECK(tuple.empty());
        AntConfig cfg;
        cfg.suffixKind = SuffixKind::Property;
        cfg.antsPerIteration = 0;
        cfg.maxSteps = 4;
        CoverageDb db(rg);
        AntColony colony(rg, db, cfg);
        colony.depositPropertyPairAttract(s1, tuple, 1.0);
        colony.depositPropertyPairRepel(s1, tuple, 1.0);
        for (int i = 0; i < 10; ++i)
            colony.iterate({});
        CHECK(near(colony.propertyPairAttract(s1, tuple), std::pow(0.90, 10), 1e-4));
        CHECK(near(colony.propertyPairRepel(s1, tuple), std::pow(0.98, 10), 1e-4));
        CHECK(colony.pairCount() == 1);
        for (int i = 0; i < 500; ++i)
            colony.iterate({});
        CHECK(colony.pairCount() == 0);
        CHECK(near(colony.propertyPairAttract(s1, tuple), 0.0));
        CHECK(near(colony.propertyPairRepel(s1, tuple), 0.0));
    }
    {   // age(true) spares a property pair at a matured Forbidden target
        Net net = makeChain(true);
        net.properties = {{"find-end", TemporalKind::Require, "F p7"}};
        ReachabilityGraph rg(net);
        rg.addInitial(0);
        rg.exploreAll();
        CoverageDb db(rg);
        pathRun(db, rg, 0, chainPath());
        pathRun(db, rg, 0, chainPath());
        CHECK(db.isErrorSatisfied(0));
        const StateId s6 = findState(rg, Marking{0, 0, 0, 0, 0, 0, 1, 0});
        const StateId s7 = findState(rg, Marking{0, 0, 0, 0, 0, 0, 0, 1});
        CHECK(s6 != kNoState && s7 != kNoState);
        PropertyResidualContext ctx(net);
        ctx.observeState(rg, 0);
        const TemporalResidualTuple tuple = ctx.tuple(net);
        CHECK(!tuple.empty());
        AntConfig cfg;
        cfg.suffixKind = SuffixKind::Property;
        cfg.antsPerIteration = 0;
        AntColony colony(rg, db, cfg);
        colony.depositPropertyPairRepel(s7, tuple, 9.0);
        colony.depositPropertyPairRepel(s6, tuple, 9.0);
        colony.age(/*spareMatureTargets=*/true);
        CHECK(near(colony.propertyPairRepel(s7, tuple), 9.0));
        CHECK(near(colony.propertyPairRepel(s6, tuple), 9.0 * 0.98));
        colony.age();
        CHECK(near(colony.propertyPairRepel(s7, tuple), 9.0 * 0.98));
        CHECK(near(colony.propertyPairRepel(s6, tuple), 9.0 * 0.98 * 0.98));
    }
    {   // eraseTransition wipes property-mode edges but keeps the property store
        Net net = makeChain(false);
        net.properties = {{"find-end", TemporalKind::Require, "F p7"}};
        ReachabilityGraph rg(net);
        rg.addInitial(0);
        rg.exploreAll();
        const StateId s6 = findState(rg, Marking{0, 0, 0, 0, 0, 0, 1, 0});
        const StateId s7 = findState(rg, Marking{0, 0, 0, 0, 0, 0, 0, 1});
        CHECK(s6 != kNoState && s7 != kNoState);
        PropertyResidualContext ctx(net);
        ctx.observeState(rg, 0);
        const TemporalResidualTuple tuple = ctx.tuple(net);
        CHECK(!tuple.empty());
        AntConfig cfg;
        cfg.suffixKind = SuffixKind::Property;
        cfg.antsPerIteration = 0;
        CoverageDb db(rg);
        AntColony colony(rg, db, cfg);
        colony.depositAttract(s7, 3.0);
        colony.depositPropertyPairAttract(s7, tuple, 2.0);
        CHECK(colony.pairCount() == 1);
        const TransitionIndex t6 = *net.findTransition("t6");
        const EdgeId e6 = *rg.findEdge(s6, t6);
        CHECK(near(colony.attract(e6), 3.0));
        const AntColony::EraseResult erased = colony.eraseTransition(t6);
        CHECK(erased.edges == 1);
        CHECK(erased.pairs == 0);
        CHECK(near(colony.attract(e6), 0.0));
        CHECK(near(colony.propertyPairAttract(s7, tuple), 2.0));
        CHECK(colony.pairCount() == 1);
        const auto rows = colony.pairEntries();
        CHECK(rows.size() == 1 && rows[0].kind == SuffixKind::Property
              && rows[0].residuals == tuple);
    }
}

// ---------------------------------------------------------------------------
// DeepSeek V4.1 Flash (T27 C.c, 30 December 2026): property coverage pairs
// and the Scratch/Persistent novelty term
// ---------------------------------------------------------------------------

static void testPropertyCoveragePairNoveltyAndVirtualVisits()
{
    Net net = makeChain(false);
    net.properties = {{"find-end", TemporalKind::Seek, "F p7"}};
    ReachabilityGraph rg(net);
    const StateId start = rg.addInitial(0);
    rg.exploreAll();
    CoverageConfig ccfg;
    ccfg.threshold = 100;
    CoverageDb db(rg, ccfg);
    pathRun(db, rg, 0, {"t0"});
    const TransitionIndex t0 = *net.findTransition("t0");
    const EdgeId e0 = *rg.findEdge(start, t0);
    const StateId s1 = rg.edge(e0).target;
    CHECK(db.edge(e0).definite == 1);

    PropertyResidualContext atStart(net);
    atStart.observeState(rg, start);
    PropertyResidualContext atArrival = atStart;
    atArrival.observeState(rg, s1);
    const TemporalResidualTuple tuple = atArrival.tuple(net);
    CHECK(!tuple.empty());

    AntConfig cfg;
    cfg.algorithm = AntAlgorithm::Scratch;
    cfg.antsPerIteration = 2;
    cfg.maxSteps = 1;
    cfg.seed = 1;
    cfg.q0 = 1.0;
    cfg.eta = 2.0;
    cfg.kappa = 2.0;
    cfg.propertyCoverage = true;
    AntColony colony(rg, db, cfg);
    CHECK(colony.propertyCoverageOn());
    CHECK(colony.propertyCoverageVisits(e0, tuple) == 0);
    CHECK(colony.propertyCoverageAntVisits(e0, tuple) == 0);

    const auto expected = [&](double nCov, double nAnt) {
        const double novelty = std::pow(1.0 + nCov + cfg.eta * nAnt, -cfg.kappa);
        return std::pow(colony.attract(e0) + 0.1, cfg.alpha)
               * std::pow(novelty, cfg.beta)
               * std::exp(-cfg.lambda * (colony.repel(e0) + colony.region(e0)));
    };

    // With coverage on and a non-empty arrival tuple, the pair count (not
    // the historical edge count) drives the Scratch weight. A pair at another
    // tuple on the same edge does not leak into this one.
    CHECK(near(colony.inputWeight(e0, atStart), expected(0.0, 0.0), 1e-9));
    colony.notePropertyCoverageVisit(e0, tuple);
    colony.notePropertyCoverageVisit(e0, tuple);
    TemporalResidualTuple other = tuple;
    other[0].id += ":other";
    colony.notePropertyCoverageVisit(e0, other);
    CHECK(colony.propertyCoverageVisits(e0, tuple) == 2);
    CHECK(colony.propertyCoverageVisits(e0, other) == 1);
    CHECK(near(colony.inputWeight(e0, atStart), expected(2.0, 0.0), 1e-9));

    // Ant traversals increment only the per-iteration virtual pair count;
    // the real-run count is untouched. The next iterate() resets it.
    colony.iterate({start}, /*evaporate=*/false);
    CHECK(colony.stats().localUpdates == 2);
    CHECK(colony.antVisits(e0) == 2);
    CHECK(colony.propertyCoverageVisits(e0, tuple) == 2);
    CHECK(colony.propertyCoverageAntVisits(e0, tuple) == 2);
    CHECK(near(colony.inputWeight(e0, atStart), expected(2.0, 2.0), 1e-9));
    colony.iterate({start}, /*evaporate=*/false);
    CHECK(colony.stats().localUpdates == 4);
    CHECK(colony.propertyCoverageVisits(e0, tuple) == 2);
    CHECK(colony.propertyCoverageAntVisits(e0, tuple) == 2);  // reset, not 4
    CHECK(near(colony.inputWeight(e0, atStart), expected(2.0, 2.0), 1e-9));

    // Off: the historical edge term is unchanged and the pair API is inert.
    AntConfig offCfg = cfg;
    offCfg.propertyCoverage = false;
    AntColony offColony(rg, db, offCfg);
    CHECK(!offColony.propertyCoverageOn());
    offColony.notePropertyCoverageVisit(e0, tuple);
    CHECK(offColony.propertyCoverageVisits(e0, tuple) == 0);
    CHECK(offColony.propertyCoverageAntVisits(e0, tuple) == 0);
    const double historical = std::pow(offColony.attract(e0) + 0.1, offCfg.alpha)
                              * std::pow(1.0 + 1.0, -offCfg.kappa * offCfg.beta)
                              * std::exp(-offCfg.lambda
                                         * (offColony.repel(e0) + offColony.region(e0)));
    CHECK(near(offColony.inputWeight(e0, atStart), historical, 1e-9));
    CHECK(near(offColony.inputWeight(e0), historical, 1e-9));
}

static void testPropertyCoverageEmptyTupleFallsBackToEdgeCount()
{
    // A memoryless safety property has no normalized residual obligation, so
    // the tuple is empty even with coverage on; the historical edge count is
    // still used for both real and virtual visits.
    Net net = makeChain(false);
    net.properties = {{"never-end", TemporalKind::Require, "G NOT p7"}};
    ReachabilityGraph rg(net);
    const StateId start = rg.addInitial(0);
    rg.exploreAll();
    CoverageDb db(rg);
    pathRun(db, rg, 0, {"t0"});
    const EdgeId e0 = *rg.findEdge(start, *net.findTransition("t0"));
    CHECK(db.edge(e0).definite == 1);
    PropertyResidualContext ctx(net);
    ctx.observeState(rg, start);
    CHECK(ctx.tuple(net).empty());

    AntConfig cfg;
    cfg.algorithm = AntAlgorithm::Scratch;
    cfg.antsPerIteration = 2;
    cfg.maxSteps = 1;
    cfg.seed = 1;
    cfg.q0 = 1.0;
    cfg.propertyCoverage = true;
    AntColony colony(rg, db, cfg);
    const double before = std::pow(colony.attract(e0) + 0.1, cfg.alpha)
                          * std::pow(1.0 + 1.0, -cfg.kappa * cfg.beta)
                          * std::exp(-cfg.lambda * (colony.repel(e0) + colony.region(e0)));
    CHECK(near(colony.inputWeight(e0, ctx), before, 1e-9));
    colony.iterate({start}, /*evaporate=*/false);
    CHECK(colony.antVisits(e0) == 2);
    CHECK(colony.propertyCoverageVisits(e0, ctx.tuple(net)) == 0);
    CHECK(colony.propertyCoverageAntVisits(e0, ctx.tuple(net)) == 0);
    const double after = std::pow(colony.attract(e0) + 0.1, cfg.alpha)
                         * std::pow(1.0 + 1.0 + cfg.eta * 2.0, -cfg.kappa * cfg.beta)
                         * std::exp(-cfg.lambda * (colony.repel(e0) + colony.region(e0)));
    CHECK(near(colony.inputWeight(e0, ctx), after, 1e-9));
}

static void testPropertyCoveragePairsAreBounded()
{
    Net net = makeChain(false);
    net.properties = {{"find-end", TemporalKind::Seek, "F p7"}};
    ReachabilityGraph rg(net);
    const StateId start = rg.addInitial(0);
    rg.exploreAll();
    CoverageDb db(rg);
    const EdgeId e0 = *rg.findEdge(start, *net.findTransition("t0"));
    AntConfig cfg;
    cfg.antsPerIteration = 0;
    cfg.propertyCoverage = true;
    AntColony colony(rg, db, cfg);
    const std::size_t cap = AntColony::kMaxPropertyCoveragePairs;

    auto tupleFor = [](std::size_t i) {
        TemporalResidualTuple t;
        TemporalResidualEntry entry;
        entry.propertyIndex = 0;
        entry.id = "r1:bounded:" + std::to_string(i);
        t.push_back(std::move(entry));
        return t;
    };
    for (std::size_t i = 0; i < cap; ++i) {
        const TemporalResidualTuple t = tupleFor(i);
        colony.notePropertyCoverageVisit(e0, t);
    }
    const TemporalResidualTuple first = tupleFor(0);
    const TemporalResidualTuple last = tupleFor(cap - 1);
    const TemporalResidualTuple overflow = tupleFor(cap);
    CHECK(colony.propertyCoverageVisits(e0, first) == 1);
    CHECK(colony.propertyCoverageVisits(e0, last) == 1);
    colony.notePropertyCoverageVisit(e0, overflow);
    CHECK(colony.propertyCoverageVisits(e0, overflow) == 0);  // new key past cap ignored
    colony.notePropertyCoverageVisit(e0, first);
    CHECK(colony.propertyCoverageVisits(e0, first) == 2);     // existing key still counts
    const TemporalResidualTuple empty;
    colony.notePropertyCoverageVisit(e0, empty);
    CHECK(colony.propertyCoverageVisits(e0, empty) == 0);
}

// ---------------------------------------------------------------------------

int main()
{
    const std::vector<std::pair<const char *, std::function<void()>>> tests = {
        {"backpropDepthIsAtLeastFive", testBackpropDepthIsAtLeastFive},
        {"depositReachesExactlyFivePreviousNodes", testDepositReachesExactlyFivePreviousNodes},
        {"depositsAreCappedAtTauMax", testDepositsAreCappedAtTauMax},
        {"catastropheDepositGrowsWithTheWayIn", testCatastropheDepositGrowsWithTheWayIn},  // GLM-5.3-Flash
        {"anAntThatFindsATargetMarksTheWayIn", testAnAntThatFindsATargetMarksTheWayIn},
        {"catastrophesRepelAndAreAvoidedAfterwards", testCatastrophesRepelAndAreAvoidedAfterwards},
        {"unexploredTerritoryAttractsAndLazyExpansionIsBudgeted",
         testUnexploredTerritoryAttractsAndLazyExpansionIsBudgeted},
        {"saturatedEdgesLoseTheirAttraction", testSaturatedEdgesLoseTheirAttraction},
        {"attractiveAndRepellentPheromoneEvaporateAtDifferentRates",
         testAttractiveAndRepellentPheromoneEvaporateAtDifferentRates},
        {"inputWeightCombinesPheromoneAndNovelty", testInputWeightCombinesPheromoneAndNovelty},
        {"sameSeedSameColony", testSameSeedSameColony},
        {"pheromoneStaysWithinBounds", testPheromoneStaysWithinBounds},
        {"MMASStartsAtTheCeilingAndKeepsItsFloor", testMMASStartsAtTheCeilingAndKeepsItsFloor},  // CoPilot
        {"MMASSaturationLeavesTheFloorAndEraseReturnsToIt",
         testMMASSaturationLeavesTheFloorAndEraseReturnsToIt},  // CoPilot
        {"MMASSaturatedWeightKeepsBothFloors",
         testMMASSaturatedWeightKeepsBothFloors},  // DeepSeek V4.1 Flash
        {"pheromoneSteersTheSuggester", testPheromoneSteersTheSuggester},
        {"statesWithoutATargetMarkingRepel", testStatesWithoutATargetMarkingRepel},  // GLM-5.3-Flash
        {"theRegionSparesUnknownTerritory", testTheRegionSparesUnknownTerritory},  // GLM-5.3-Flash
        {"theRegionSteersTheSuggester", testTheRegionSteersTheSuggester},  // GLM-5.3-Flash
        {"traceCascadeFollowsTheRecurrence", testTraceCascadeFollowsTheRecurrence},  // GLM-5.3-Flash
        {"pairsSeparateRoutesAndAreCapped", testPairsSeparateRoutesAndAreCapped},  // GLM-5.3-Flash
        {"pTailMatchesShorterSuffixes", testPTailMatchesShorterSuffixes},  // DeepSeek V4.1 Flash
        {"saturationReportNamesTheConflict", testSaturationReportNamesTheConflict},  // DeepSeek V4.1 Flash
        {"MMASPairRepelDoesNotRaiseAttract", testMMASPairRepelDoesNotRaiseAttract},  // CoPilot
        {"erasingATransitionDropsItsEdgeAndPairTeaching",
         testErasingATransitionDropsItsEdgeAndPairTeaching},  // DeepSeek V4.1 Flash
        {"pairsEvaporateAndArePruned", testPairsEvaporateAndArePruned},  // GLM-5.3-Flash
        {"agingCanWaitForTheRunBoundary", testAgingCanWaitForTheRunBoundary},  // DeepSeek V4.1 Flash
        {"maturedTargetsAreSparedByMergeEvaporation", testMaturedTargetsAreSparedByMergeEvaporation},  // DeepSeek V4.1 Flash
        {"pairWeightRidesOnTheEdgeWeight", testPairWeightRidesOnTheEdgeWeight},  // GLM-5.3-Flash
        {"pairLayerSteersTheSuggester", testPairLayerSteersTheSuggester},  // GLM-5.3-Flash
        {"pairEntriesAreReadableAndSorted", testPairEntriesAreReadableAndSorted},  // DeepSeek V4.1 Flash
        {"pacsKeepsEliteWalks", testPacsKeepsEliteWalks},  // DeepSeek V4.1 Flash
        {"gacsSmoothsAfterStagnation", testGacsSmoothsAfterStagnation},  // DeepSeek V4.1 Flash
        {"lookaheadCountsFrontierChecks", testLookaheadCountsFrontierChecks},  // DeepSeek V4.1 Flash
        {"scratchUsesCountBasedNovelty", testScratchUsesCountBasedNovelty},  // DeepSeek V4.1 Flash
        {"scratchLeavesLearnedChannelsAlone", testScratchLeavesLearnedChannelsAlone},  // DeepSeek V4.1 Flash
        {"persistentPullsAttractTowardBaseline", testPersistentPullsAttractTowardBaseline},  // DeepSeek V4.1 Flash
        {"scratchQ0ExploitationAndSampling", testScratchQ0ExploitationAndSampling},  // DeepSeek V4.1 Flash
        {"tabuMemoryPenalisesRecentInputEdges", testTabuMemoryPenalisesRecentInputEdges},  // DeepSeek V4.1 Flash
        {"tabuAspirationExcusesUsefulRevisits", testTabuAspirationExcusesUsefulRevisits},  // DeepSeek V4.1 Flash
        {"temporalViolationsRepelAndSatisfactionsAttract",
         testTemporalViolationsRepelAndSatisfactionsAttract},  // DeepSeek V4.1 Flash
        {"temporalSatisfactionContinuesAndLatches",
         testTemporalSatisfactionContinuesAndLatches},  // DeepSeek V4.1 Flash
        {"temporalForbidSatisfactionIsTheDual",
         testTemporalForbidSatisfactionIsTheDual},  // DeepSeek V4.1 Flash
        {"temporalStartStateIsObserved", testTemporalStartStateIsObserved},  // DeepSeek V4.1 Flash
        {"temporalUnfinishedWalkDepositsNothing",
         testTemporalUnfinishedWalkDepositsNothing},  // DeepSeek V4.1 Flash
        {"temporalMonitorSwitchAndCaps", testTemporalMonitorSwitchAndCaps},  // DeepSeek V4.1 Flash
        {"suffixKindConfigAndGating", testSuffixKindConfigAndGating},  // DeepSeek V4.1 Flash (T23)
        {"propertyPairStoreKeysOnStableResidualTuples",
         testPropertyPairStoreKeysOnStableResidualTuples},  // DeepSeek V4.1 Flash (T23)
        {"propertyPairSteersTheSuggesterAndWeight",
         testPropertyPairSteersTheSuggesterAndWeight},  // DeepSeek V4.1 Flash (T23)
        {"propertyPairsSeparateForkRoutesWhereEdgesCannot",
         testPropertyPairsSeparateForkRoutesWhereEdgesCannot},  // DeepSeek V4.1 Flash (T23)
        {"propertyResidualTupleDropsMemorylessAndConstants",
         testPropertyResidualTupleDropsMemorylessAndConstants},  // DeepSeek V4.1 Flash (T23)
        {"propertyPairSlotAlignmentAndCappedResidual",
         testPropertyPairSlotAlignmentAndCappedResidual},  // DeepSeek V4.1 Flash (T23)
        {"propertyPairsEvaporatePruneSpareAndErase",
         testPropertyPairsEvaporatePruneSpareAndErase},  // DeepSeek V4.1 Flash (T23)
        {"propertyCoveragePairNoveltyAndVirtualVisits",
         testPropertyCoveragePairNoveltyAndVirtualVisits},  // DeepSeek V4.1 Flash (T27 C.c)
        {"propertyCoverageEmptyTupleFallsBackToEdgeCount",
         testPropertyCoverageEmptyTupleFallsBackToEdgeCount},  // DeepSeek V4.1 Flash (T27 C.c)
        {"propertyCoveragePairsAreBounded",
         testPropertyCoveragePairsAreBounded},  // DeepSeek V4.1 Flash (T27 C.c)
    };
    for (const auto &t : tests) {
        const int before = g_failures;
        t.second();
        std::printf("%s %s\n", g_failures == before ? "PASS" : "FAIL", t.first);
    }
    std::printf("%d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
