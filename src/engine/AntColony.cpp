#include "engine/AntColony.h"

#include <algorithm>
#include <cmath>

namespace pn {

AntColony::AntColony(ReachabilityGraph &rg, const CoverageDb &db, AntConfig config)
    : rg_(rg), db_(db), cfg_(std::move(config)), board_(rg, db, cfg_.targets), reverse_(rg), rng_(cfg_.seed)
{
    cfg_.backpropDepth = std::max(cfg_.backpropDepth, kMinBackpropDepth);

    // CoPilot: allocate the channels now so an already explored graph gets
    // MMAS's optimistic tauMax start before the first walk.
    ensure();
}

std::vector<AntColony::PairEntry> AntColony::pairEntries() const
{
    // DeepSeek V4.1 Flash: a read-only view of the (marking, T-suffix) store for the
    // pheromone dump. Sorted, because the hash map's order is not a contract.
    std::vector<PairEntry> rows;
    rows.reserve(pairs_.size());
    for (const auto &kv : pairs_) {
        PairEntry e;
        e.state = kv.first.state;
        e.length = kv.first.length;
        e.tsuffix = kv.first.tsuffix;
        e.attract = kv.second.attract;
        e.repel = kv.second.repel;
        rows.push_back(e);
    }
    std::sort(rows.begin(), rows.end(), [](const PairEntry &a, const PairEntry &b) {
        if (a.state != b.state)
            return a.state < b.state;
        if (a.length != b.length)
            return a.length < b.length;
        return a.tsuffix < b.tsuffix;
    });
    return rows;
}

void AntColony::setLivelockFindings(const std::vector<LivelockFinding> &findings)
{
    board_.setLivelockFindings(findings);
}

double AntColony::uniform01()
{
    // 53 random bits, so the result is the same on every standard library.
    return static_cast<double>(rng_() >> 11) * (1.0 / 9007199254740992.0);
}

void AntColony::ensure()
{
    const std::size_t n = rg_.numEdges();
    const std::size_t oldEdges = attract_.size();
    if (attract_.size() < n) {
        // CoPilot: MMAS starts every trail at tauMax, including the edges the
        // lazy graph adds after the colony was built. The primitive rule keeps
        // the historical zero start.
        const auto initial = cfg_.algorithm == AntAlgorithm::MMAS
                                 ? static_cast<float>(cfg_.tauMax)
                                 : 0.0f;
        attract_.resize(n, initial);
        repel_.resize(n, 0.0f);
    }
    // GLM-5.3-Flash: the trace-step hash of every transition (doku section
    // 16), computed once per transition (label, or "I:" + id when silent).
    const std::size_t t = rg_.net().transitions.size();
    if (stepHashes_.size() < t)
        for (std::size_t i = stepHashes_.size(); i < t; ++i)
            stepHashes_.push_back(stepHashOf(rg_.net().transitions[i]));
    // DeepSeek V4.1 Flash (T2): the saturation watch follows the lazy graph.
    if (satWatched_.size() < t) {
        satWatched_.resize(t, 0);
        for (const TransitionIndex watched : cfg_.saturationWatch)
            if (watched < t)
                satWatched_[watched] = 1;
    }
    if (satFlags_.size() < n) {
        satFlags_.resize(n, 0);
        for (std::size_t e = oldEdges; e < n; ++e) {
            const TransitionIndex tr = rg_.edge(static_cast<EdgeId>(e)).transition;
            if (tr < satWatched_.size() && satWatched_[tr] != 0)
                satFlags_[e] |= 1;  // watched; no channel has reached its cap yet
        }
    }
}

// DeepSeek V4.1 Flash (T2, v0.3.1): the watched channels at the end of the
// session. The rows follow the command line's order, so a report reads like
// the request; a transition the graph never used still gets a zero row.
std::vector<AntColony::SaturationRow> AntColony::saturationReport() const
{
    std::vector<SaturationRow> rows;
    rows.reserve(cfg_.saturationWatch.size());
    for (const TransitionIndex watched : cfg_.saturationWatch) {
        SaturationRow row;
        row.transition = watched;
        for (EdgeId e = 0; e < rg_.numEdges(); ++e) {
            if (rg_.edge(e).transition != watched)
                continue;
            ++row.edges;
            if (e < satFlags_.size()) {
                if ((satFlags_[e] & 2) != 0)
                    ++row.attractCapped;
                if ((satFlags_[e] & 4) != 0)
                    ++row.repelCapped;
                if ((satFlags_[e] & 6) == 6)
                    ++row.bothCapped;
            }
            row.maxAttract = std::max(row.maxAttract, attract(e));
            row.maxRepel = std::max(row.maxRepel, repel(e));
        }
        rows.push_back(row);
    }
    return rows;
}

// DeepSeek V4.1 Flash: renamed to `off-target` in journal §36; the computation
// is unchanged.
// GLM-5.3-Flash: the off-target region (doku section 12 item 5). Recomputed
// only when the graph grew. The seeds are the states behind which a
// legitimate end is KNOWN to exist or the future is unknown: states of kind
// Target, states the board is still SEEKING (an error marking, a deadlock, a
// livelock -- the campaign goes there on purpose, so the region must not
// repel the way in), and expanded states that can still step into unknown
// territory (an edge into an unexpanded state, or an incomplete expansion
// cut off by the limits). Everything expanded that reaches none of the seeds
// can never reach a target marking: the region. Every edge into it is SET to
// offTargetRepel -- never accumulated, never evaporated; edges into unknown
// territory stay clean.
void AntColony::refreshOffTargetRegionIfGrown()
{
    const std::size_t states = rg_.numStates();
    const std::size_t edges = rg_.numEdges();
    if (states == regionStatesSeen_ && edges == regionEdgesSeen_)
        return;
    reverse_.sync();
    regionStatesSeen_ = states;
    regionEdgesSeen_ = edges;
    region_.assign(edges, 0.0f);
    if (cfg_.offTargetRepel <= 0.0 || rg_.net().targetMarkings.empty())
        return;

    // The target phases decide which states are legitimate places to go;
    // refresh the board here so the classification is current even on an
    // iteration where no ant walks.
    board_.refresh();

    std::vector<char> reached(states, 0);
    std::vector<StateId> work;
    const auto seed = [&](StateId s) {
        if (!reached[s]) {
            reached[s] = 1;
            work.push_back(s);
        }
    };
    for (const StateId s : rg_.statesOfKind(StateKind::Target))
        seed(s);
    for (StateId s = 0; s < states; ++s) {
        if (!rg_.isExpanded(s) || reached[s])
            continue;
        bool excused = rg_.isIncomplete(s) || board_.classOf(s) == TargetBoard::StateClass::Seeking;
        for (const Edge &x : rg_.successors(s)) {
            if (!rg_.isExpanded(x.target)) {
                excused = true;
                break;
            }
        }
        if (excused)
            seed(s);
    }
    while (!work.empty()) {
        const StateId s = work.back();
        work.pop_back();
        reverse_.forEachPredecessor(s, [&](const ReverseIndex::Pred &p) {
            if (!reached[p.from]) {
                reached[p.from] = 1;
                work.push_back(p.from);
            }
        });
    }
    for (EdgeId e = 0; e < edges; ++e) {
        const StateId target = rg_.edge(e).target;
        if (rg_.isExpanded(target) && !reached[target])
            region_[e] = static_cast<float>(cfg_.offTargetRepel);
    }
}

bool AntColony::pheromoneEdge(EdgeId e) const
{
    const TransitionIndex t = rg_.edge(e).transition;
    return t >= rg_.net().transitions.size()
           || !suppressesPheromone(rg_.net().transitions[t].pheromoneRole);
}

void AntColony::deposit(StateId at, double amount, std::vector<float> &channel, bool attractive)
{
    reverse_.sync();
    ensure();
    reverse_.backwardWalk(at, cfg_.backpropDepth, [&](EdgeId e, StateId, StateId, unsigned depth) {
        // DeepSeek V4.1 Flash: a prelude/interlude edge is not a deposit site
        // (doku section 45). The walk continues through it, so a lesson
        // behind such a corridor still reaches the meaningful edges.
        if (!pheromoneEdge(e))
            return;
        const double value = amount * std::pow(cfg_.depthDecay, static_cast<double>(depth));
        // CoPilot: every deposit is capped at tauMax; MMAS also keeps an
        // attractive trail above its floor. Repellent pheromone may fall to
        // zero, which is what "nothing bad was taught here" means.
        const double lo = cfg_.algorithm == AntAlgorithm::MMAS && attractive ? cfg_.tauMin() : 0.0;
        const double next = std::clamp(static_cast<double>(channel[e]) + value, lo, cfg_.tauMax);
        channel[e] = static_cast<float>(next);
        // DeepSeek V4.1 Flash (T2): record a watched edge whose deposit
        // reached the cap. The channel can then say no more, which is the
        // saturation the report is about.
        if (e < satFlags_.size() && (satFlags_[e] & 1) != 0 && value > 0.0
            && next >= cfg_.tauMax - 1e-9)
            satFlags_[e] |= attractive ? 2 : 4;
    });
}

void AntColony::depositAttract(StateId at, double amount)
{
    deposit(at, amount, attract_, true);
}

void AntColony::depositRepel(StateId at, double amount)
{
    deposit(at, amount, repel_, false);
}

// GLM-5.3-Flash: the pair store (doku section 16). A deposit lands flat under
// the one (marking, T-suffix) pair -- the marking `at`, arrived at with the
// T-suffix `arrival` -- capped at tauMax like every deposit. No back-propagation
// here: the edge channels still do the propagating, the pairs only refine
// what they already say.
void AntColony::depositPairAttract(StateId at, const TraceCascade &arrival, double amount)
{
    if (!cfg_.pairLayerOn())
        return;

    // CoPilot: the sparse pair store keeps its own [0, tauMax] rule; MMAS
    // bounds the edge channels, and a pair floor would retain every entry
    // forever.
    const auto lay = [&](std::size_t length) {
        PairPheromone &p = pairs_[PairKey{at, length, arrival.elements()}];
        p.attract = static_cast<float>(
            std::clamp(static_cast<double>(p.attract) + amount, 0.0, cfg_.tauMax));
    };
    if (cfg_.ptailLength == 0) {
        lay(cfg_.tsuffixLength);
        return;
    }
    // DeepSeek V4.1 Flash (T3): a P-tail lesson lands under every suffix
    // length, so it can be met by a later arrival that shares only the
    // shorter tail.
    for (std::size_t n = 1; n <= cfg_.ptailLength; ++n)
        lay(n);
}

void AntColony::depositPairRepel(StateId at, const TraceCascade &arrival, double amount)
{
    if (!cfg_.pairLayerOn())
        return;
    // CoPilot: a repel deposit must never touch the attract channel.
    const auto lay = [&](std::size_t length) {
        PairPheromone &p = pairs_[PairKey{at, length, arrival.elements()}];
        p.repel = static_cast<float>(
            std::clamp(static_cast<double>(p.repel) + amount, 0.0, cfg_.tauMax));
    };
    if (cfg_.ptailLength == 0) {
        lay(cfg_.tsuffixLength);
        return;
    }
    for (std::size_t n = 1; n <= cfg_.ptailLength; ++n)
        lay(n);
}

AntColony::EraseResult AntColony::eraseTransition(TransitionIndex t)
{
    EraseResult result;
    if (t >= rg_.net().transitions.size())
        return result;
    ensure();
    for (EdgeId e = 0; e < rg_.numEdges(); ++e) {
        if (rg_.edge(e).transition != t)
            continue;
        if (attract_[e] != 0.0f || repel_[e] != 0.0f)
            ++result.edges;
        // CoPilot: erasing a lesson returns an MMAS trail to its floor, not
        // below it; the primitive rule returns to zero as before.
        attract_[e] = static_cast<float>(cfg_.algorithm == AntAlgorithm::MMAS ? cfg_.tauMin() : 0.0);
        repel_[e] = 0.0f;
    }
    const std::uint32_t first = mix(kTraceSeed, stepHashOf(rg_.net().transitions[t]));
    for (auto it = pairs_.begin(); it != pairs_.end();) {
        if (it->first.tsuffix[0] == first) {
            it = pairs_.erase(it);
            ++result.pairs;
        } else {
            ++it;
        }
    }
    return result;
}

// DeepSeek V4.1 Flash (T3): the pair lookup. A T-suffix matches the complete
// list only. A P-tail consults every stored length 1..N and returns the
// strongest match, so an arrival that shares only the last steps still meets
// the lesson; the exact N-step key, when present, is one of those matches.
double AntColony::pairAttract(StateId at, const TraceCascade &arrival) const
{
    if (!cfg_.pairLayerOn())
        return 0.0;
    if (cfg_.ptailLength == 0) {
        const auto it = pairs_.find(PairKey{at, cfg_.tsuffixLength, arrival.elements()});
        return it == pairs_.end() ? 0.0 : static_cast<double>(it->second.attract);
    }
    double best = 0.0;
    for (std::size_t n = 1; n <= cfg_.ptailLength; ++n) {
        const auto it = pairs_.find(PairKey{at, n, arrival.elements()});
        if (it != pairs_.end())
            best = std::max(best, static_cast<double>(it->second.attract));
    }
    return best;
}

double AntColony::pairRepel(StateId at, const TraceCascade &arrival) const
{
    if (!cfg_.pairLayerOn())
        return 0.0;
    if (cfg_.ptailLength == 0) {
        const auto it = pairs_.find(PairKey{at, cfg_.tsuffixLength, arrival.elements()});
        return it == pairs_.end() ? 0.0 : static_cast<double>(it->second.repel);
    }
    double best = 0.0;
    for (std::size_t n = 1; n <= cfg_.ptailLength; ++n) {
        const auto it = pairs_.find(PairKey{at, n, arrival.elements()});
        if (it != pairs_.end())
            best = std::max(best, static_cast<double>(it->second.repel));
    }
    return best;
}

std::uint32_t AntColony::edgeStepHash(EdgeId e) const
{
    const TransitionIndex t = rg_.edge(e).transition;
    return t < stepHashes_.size() ? stepHashes_[t] : stepHashOf(rg_.net().transitions[t]);
}

// GLM-5.3-Flash: the ant's weight with the pair layer (doku section 16). The
// pair pheromone of the arrival context this edge would create -- its target,
// arrived at with `trace` extended by the edge's own step -- rides on top of
// the edge channels, in the same two places: the attraction joins the base of
// the power, the repulsion joins the exponent of the decay.
double AntColony::inputWeight(EdgeId e, const TraceCascade &trace) const
{
    if (!cfg_.pairLayerOn())
        return inputWeight(e);
    const StateId target = rg_.edge(e).target;
    // DeepSeek V4.1 Flash: a prelude/interlude step does not extend the
    // cascade (doku section 45), so the pair it would arrive under is the
    // current one.
    const TraceCascade arrival = pheromoneEdge(e) ? trace.extended(edgeStepHash(e)) : trace;
    return weight(e, pairAttract(target, arrival), pairRepel(target, arrival));
}

double AntColony::weight(EdgeId e, double extraAttract, double extraRepel) const
{
    const double novelty = db_.isSaturatedEdge(e) ? 0.01 : 1.0 / (1.0 + static_cast<double>(db_.edge(e).definite));
    // GLM-5.3-Flash: the static off-target region rides with the learned repel
    // (doku section 12 item 5); `extra` carries the (marking, T-suffix) pair
    // layer (doku section 16), both channels in the same places.
    return std::pow(attract(e) + extraAttract + 0.1, cfg_.alpha) * std::pow(novelty, cfg_.beta)
           * std::exp(-cfg_.lambda * (repel(e) + region(e) + extraRepel));
}

double AntColony::inputWeight(EdgeId e) const
{
    return weight(e, 0.0, 0.0);
}

EdgeId AntColony::choose(StateId at, const TraceCascade &trace)
{
    const Net &net = rg_.net();
    const EdgeRange edges = rg_.successors(at);
    const EdgeId first = rg_.firstEdge(at);

    std::vector<EdgeId> inputs;
    std::vector<EdgeId> environment;
    for (std::size_t i = 0; i < edges.size(); ++i) {
        const EdgeId e = first + static_cast<EdgeId>(i);
        const bool isInput = net.transitions[edges.first[i].transition].kind == TransitionKind::Controllable;
        (isInput ? inputs : environment).push_back(e);
    }
    if (inputs.empty() && environment.empty())
        return kNoEdge;

    bool takeEnvironment;
    if (inputs.empty())
        takeEnvironment = true;
    else if (environment.empty())
        takeEnvironment = false;
    else
        takeEnvironment = uniform01() < cfg_.pEnvironment;

    const std::vector<EdgeId> &pool = takeEnvironment ? environment : inputs;
    std::vector<double> weights;
    weights.reserve(pool.size());
    double total = 0.0;
    for (EdgeId e : pool) {
        double w;
        if (takeEnvironment) {
            // GLM-5.3-Flash: environment moves are untouched by the pair
            // layer (doku section 16) -- the SUT's own moves have no arrival
            // context an input trace could describe.
            w = cfg_.environmentWeight ? cfg_.environmentWeight(e) : 1.0;
        } else if (!cfg_.pairLayerOn()) {
            w = inputWeight(e);
        } else {
            // GLM-5.3-Flash: the (marking, T-suffix) pair consult (doku
            // section 16): the edge is weighed under the pair of the marking
            // it leads to, arrived at with the ant's trace extended by the
            // edge's own step.
            const StateId target = rg_.edge(e).target;
            const TraceCascade arrival = trace.extended(edgeStepHash(e));
            w = weight(e, pairAttract(target, arrival), pairRepel(target, arrival));
        }
        if (!(w > 0.0))
            w = 0.0;
        weights.push_back(w);
        total += w;
    }
    if (total <= 0.0)
        return pool[static_cast<std::size_t>(uniform01() * static_cast<double>(pool.size())) % pool.size()];

    double pick = uniform01() * total;
    for (std::size_t i = 0; i < pool.size(); ++i) {
        pick -= weights[i];
        if (pick < 0.0)
            return pool[i];
    }
    return pool.back();
}

// Returns true if something happened that ends the ant.
bool AntColony::arrive(StateId s)
{
    switch (board_.classOf(s)) {
    case TargetBoard::StateClass::Forbidden:
        depositRepel(s, cfg_.depositCatastrophe);
        ++stats_.died;
        return true;
    case TargetBoard::StateClass::Seeking:
        depositAttract(s, cfg_.depositTarget);
        ++stats_.foundTarget;
        return true;
    case TargetBoard::StateClass::Normal:
        break;
    }

    if (!rg_.isExpanded(s)) {
        if (expansionsLeft_ > 0) {
            rg_.expand(s);
            --expansionsLeft_;
        } else {
            depositAttract(s, cfg_.depositUnexplored);  // unexplored and out of budget to look
            ++stats_.foundUnexplored;
            return true;
        }
    }

    EdgeId e = rg_.firstEdge(s);
    for (const Edge &edge : rg_.successors(s)) {
        if (!board_.forbidden(edge.target) && db_.edge(e).definite == 0) {
            depositAttract(s, cfg_.depositUnexplored);
            ++stats_.foundUnexplored;
            return true;
        }
        ++e;
    }
    return false;
}

void AntColony::runAnt(StateId start)
{
    ++stats_.ants;
    // GLM-5.3-Flash: the ant carries its own T-suffix cascade (doku section
    // 16): all kTraceSeed at its start, one step pushed per edge it walks --
    // the ant's own arrival history, exactly the trace from which it arrived
    // wherever it stands.
    TraceCascade trace;
    trace.setLength(cfg_.ptailLength > 0 ? cfg_.ptailLength : cfg_.tsuffixLength);
    StateId cur = start;
    for (std::size_t step = 0; step < cfg_.maxSteps; ++step) {
        if (!rg_.isExpanded(cur)) {
            if (expansionsLeft_ == 0)
                break;
            rg_.expand(cur);
            --expansionsLeft_;
        }
        ensure();
        const EdgeId chosen = choose(cur, trace);
        if (chosen == kNoEdge)
            break;  // a dead end: nothing to learn here
        cur = rg_.edge(chosen).target;
        // DeepSeek V4.1 Flash: prelude/interlude steps stay out of the
        // pheromone history (doku section 45).
        if (pheromoneEdge(chosen))
            trace.push(edgeStepHash(chosen));  // GLM-5.3-Flash: the arrival step
        if (arrive(cur))
            return;
    }
    ++stats_.exhausted;
}

void AntColony::iterate(const std::vector<StateId> &starts, bool evaporate)
{
    ++stats_.iterations;

    // GLM-5.3-Flash: keep the static off-target region current before anything
    // walks or chooses (a no-op unless the graph grew).
    refreshOffTargetRegionIfGrown();

    if (!starts.empty()) {
        board_.refresh();
        reverse_.sync();
        ensure();
        expansionsLeft_ = cfg_.expansionBudget;
        for (std::size_t i = 0; i < cfg_.antsPerIteration; ++i) {
            const auto pick = static_cast<std::size_t>(uniform01() * static_cast<double>(starts.size()));
            runAnt(starts[std::min(pick, starts.size() - 1)]);
        }
    }

    // DeepSeek V4.1 Flash: a caller that evaporates between its own runs
    // asks the ants to walk without aging; age() runs once at its boundary.
    if (evaporate)
        age();
}

void AntColony::age(bool spareMatureTargets)
{
    // Evaporation, then saturated edges lose their attraction. A matured
    // target's way in is exempt from the evaporation (DeepSeek V4.1 Flash):
    // its phase is Satisfied, so the finding has reached its visited-N
    // criterion and the lesson should outlive the merge. The board is the
    // same source the ants and the suggester read; refreshing it here keeps
    // the exception aligned with the live target phases.
    ensure();
    std::vector<char> spared;
    if (spareMatureTargets && rg_.numStates() > 0) {
        board_.refresh();
        spared.assign(rg_.numStates(), 0);
        for (StateId s = 0; s < rg_.numStates(); ++s)
            spared[s] = board_.classOf(s) == TargetBoard::StateClass::Forbidden ? 1 : 0;
    }
    const auto isSparedEdge = [&](EdgeId e) {
        if (spared.empty())
            return false;
        const StateId target = rg_.edge(e).target;
        return target < spared.size() && spared[target] != 0;
    };

    const auto keepAttract = static_cast<float>(1.0 - cfg_.evaporationAttract);
    const auto keepRepel = static_cast<float>(1.0 - cfg_.evaporationRepel);
    for (std::size_t e = 0; e < attract_.size(); ++e) {
        // Saturation is a coverage rule, not evaporation: even a spared way in
        // loses its attraction once the edge is covered to the threshold. In
        // MMAS the trail falls to its floor instead of being wiped, because
        // every MMAS trail keeps a minimum chance.
        if (db_.isSaturatedEdge(static_cast<EdgeId>(e))) {
            attract_[e] = static_cast<float>(cfg_.algorithm == AntAlgorithm::MMAS
                                                 ? cfg_.tauMin()
                                                 : 0.0);
        }
        if (isSparedEdge(static_cast<EdgeId>(e)))
            continue;
        attract_[e] *= keepAttract;
        repel_[e] *= keepRepel;
        // CoPilot: MMAS bounds the attractive channel after every aging step;
        // the repellent channel is only capped.
        if (cfg_.algorithm == AntAlgorithm::MMAS) {
            attract_[e] = static_cast<float>(std::clamp(static_cast<double>(attract_[e]),
                                                        cfg_.tauMin(), cfg_.tauMax));
            repel_[e] = static_cast<float>(std::clamp(static_cast<double>(repel_[e]), 0.0, cfg_.tauMax));
        }
    }
    // GLM-5.3-Flash: the pair store evaporates with the same per-iteration
    // rates as the edge channels (doku section 16); an entry whose both
    // channels fell below the floor is pruned. A pair at a matured target is
    // spared for the same reason its incoming edges are.
    if (!pairs_.empty()) {
        constexpr double kPairFloor = 1e-4;
        for (auto it = pairs_.begin(); it != pairs_.end();) {
            if (spared.empty() || it->first.state >= spared.size() || spared[it->first.state] == 0) {
                it->second.attract = static_cast<float>(it->second.attract * keepAttract);
                it->second.repel = static_cast<float>(it->second.repel * keepRepel);
            }
            if (it->second.attract < kPairFloor && it->second.repel < kPairFloor)
                it = pairs_.erase(it);
            else
                ++it;
        }
    }
}

}  // namespace pn
