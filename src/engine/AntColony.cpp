#include "engine/AntColony.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace pn {

AntColony::AntColony(ReachabilityGraph &rg, const CoverageDb &db, AntConfig config)
    : rg_(rg), db_(db), cfg_(std::move(config)), board_(rg, db, cfg_.targets), reverse_(rg), rng_(cfg_.seed)
{
    cfg_.backpropDepth = std::max(cfg_.backpropDepth, kMinBackpropDepth);

    // DeepSeek V4.1 Flash (T19, v0.3.8): parse the model's temporal
    // properties once. A formula the loader would have refused simply has no
    // residual here; the loaders reject invalid formulas before a Session.
    // DeepSeek V4.1 Flash (T23): the property suffix parses its aligned
    // residual context even when the temporal ant monitor is off
    // (--no-ant-monitor). Invalid slots keep an invalid placeholder so the
    // declared property index is the slot's own index.
    const bool propertySuffix = cfg_.suffixKind == SuffixKind::Property;
    const bool needInitials = propertySuffix || cfg_.propertyCoverage;
    if (cfg_.temporalMonitor || needInitials) {
        if (needInitials)
            propertyInitials_.reserve(rg_.net().properties.size());
        for (const TemporalProperty &p : rg_.net().properties) {
            TemporalFormula formula;
            std::string canonical;
            std::string error;
            TemporalResidual initial;
            if (parseTemporalFormula(rg_.net(), p.formula, formula, canonical, error))
                initial = TemporalResidual(formula);
            if (!initial.valid()) {
                if (needInitials)
                    propertyInitials_.emplace_back();
                continue;
            }
            if (cfg_.temporalMonitor) {
                TemporalPropertyResidual watch;
                watch.name = p.name;
                watch.kind = p.kind;
                watch.initial = initial;
                temporalProps_.push_back(std::move(watch));
            }
            if (needInitials)
                propertyInitials_.push_back(std::move(initial));
        }
    }

    // CoPilot: allocate the channels now so an already explored graph gets
    // MMAS's optimistic tauMax start before the first walk.
    ensure();
}

std::vector<AntColony::PairEntry> AntColony::pairEntries() const
{
    // DeepSeek V4.1 Flash: a read-only view of the (marking, T-suffix) and
    // property pair stores for the pheromone dump. Sorted, because the hash
    // map's order is not a contract.
    std::vector<PairEntry> rows;
    rows.reserve(pairs_.size() + propertyPairs_.size());
    for (const auto &kv : pairs_) {
        PairEntry e;
        e.kind = SuffixKind::Trace;
        e.state = kv.first.state;
        e.length = kv.first.length;
        e.tsuffix = kv.first.tsuffix;
        e.attract = kv.second.attract;
        e.repel = kv.second.repel;
        rows.push_back(e);
    }
    for (const auto &kv : propertyPairs_) {
        PairEntry e;
        e.kind = SuffixKind::Property;
        e.state = kv.first.state;
        e.residuals = kv.first.residuals;
        e.attract = kv.second.attract;
        e.repel = kv.second.repel;
        rows.push_back(e);
    }
    const auto residualLess = [](const TemporalResidualTuple &a,
                                 const TemporalResidualTuple &b) {
        return std::lexicographical_compare(
            a.begin(), a.end(), b.begin(), b.end(),
            [](const TemporalResidualEntry &x, const TemporalResidualEntry &y) {
                if (x.propertyIndex != y.propertyIndex)
                    return x.propertyIndex < y.propertyIndex;
                return x.id < y.id;
            });
    };
    std::sort(rows.begin(), rows.end(), [&](const PairEntry &a, const PairEntry &b) {
        if (a.state != b.state)
            return a.state < b.state;
        if (a.kind != b.kind)
            return a.kind < b.kind;
        if (a.kind == SuffixKind::Trace) {
            if (a.length != b.length)
                return a.length < b.length;
            return a.tsuffix < b.tsuffix;
        }
        if (a.residuals != b.residuals)
            return residualLess(a.residuals, b.residuals);
        return false;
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
        // lazy graph adds after the colony was built. The classic rule keeps
        // the historical zero start. GACS inherits the bounded start.
        const auto initial = boundedTrail(cfg_.algorithm)
                                 ? static_cast<float>(cfg_.tauMax)
                                 : 0.0f;
        attract_.resize(n, initial);
        repel_.resize(n, 0.0f);
        // DeepSeek V4.1 Flash (T12): the per-edge virtual visit counts follow
        // the lazily growing graph too.
        antVisits_.resize(n, 0u);
        // DeepSeek V4.1 Flash (T2): a PACS bonus vector follows the graph too.
        populationBonus_.resize(n, 0.0f);
        if (!population_.empty())
            rebuildPopulationBonus();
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
        const double lo = boundedTrail(cfg_.algorithm) && attractive ? cfg_.tauMin() : 0.0;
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

// DeepSeek V4.1 Flash (T2, v0.3.3): PACS. The population is a small set of
// the best walks the ants have produced, scored by the rewards their arrivals
// earned. The bonus is the share of the population that used the edge, times
// pacsAttraction; it is a transient signal, not a deposit, so it neither
// evaporates nor survives a dump/rebuild. GACS also keeps the population: its
// candidate list is applied to the same choice.
double AntColony::populationBonus(EdgeId e) const
{
    if (cfg_.algorithm != AntAlgorithm::PACS && cfg_.algorithm != AntAlgorithm::GACS)
        return 0.0;
    return e < populationBonus_.size() ? static_cast<double>(populationBonus_[e]) : 0.0;
}

void AntColony::considerElite(const std::vector<EdgeId> &edges, double score)
{
    if (edges.empty())
        return;
    // The population share is per walk, not per visit: a walk that crosses
    // the same edge twice still contributes one member's share to it.
    EliteWalk walk;
    walk.edges = edges;
    std::sort(walk.edges.begin(), walk.edges.end());
    walk.edges.erase(std::unique(walk.edges.begin(), walk.edges.end()), walk.edges.end());
    walk.score = score;
    const std::size_t limit = std::max<std::size_t>(1, cfg_.pacsPopulation);
    if (population_.size() >= limit) {
        auto worst = std::min_element(population_.begin(), population_.end(),
                                      [](const EliteWalk &a, const EliteWalk &b) {
                                          return a.score < b.score;
                                      });
        if (worst != population_.end() && score <= worst->score)
            return;
        *worst = std::move(walk);
    } else {
        population_.push_back(std::move(walk));
    }
    ++stats_.populationReplacements;
    rebuildPopulationBonus();
}

void AntColony::rebuildPopulationBonus()
{
    populationBonus_.assign(rg_.numEdges(), 0.0f);
    if (population_.empty())
        return;
    for (const EliteWalk &walk : population_) {
        for (const EdgeId e : walk.edges) {
            if (e < populationBonus_.size())
                populationBonus_[e] += static_cast<float>(cfg_.pacsAttraction
                                                          / static_cast<double>(population_.size()));
        }
    }
}

// DeepSeek V4.1 Flash (T2, v0.3.3): GACS's globally adaptive weight. The
// paper's t runs to a fixed iteration horizon; a campaign has no such fixed
// horizon, so the configured horizon is the point at which the weight is
// within 1/e of its maximum. Deposits scale from omegaMin to omegaMax.
double AntColony::adaptiveOmega() const
{
    if (cfg_.algorithm != AntAlgorithm::GACS)
        return 1.0;
    const double horizon = std::max<std::size_t>(1, cfg_.gacsOmegaHorizon);
    const double t = static_cast<double>(stats_.iterations);
    const double matured = 1.0 - std::exp(-t / horizon);
    return cfg_.gacsOmegaMin + (cfg_.gacsOmegaMax - cfg_.gacsOmegaMin) * matured;
}

// DeepSeek V4.1 Flash (T2, v0.3.3): GACS's stagnation recovery. The score is
// the total arrival reward of this iteration; when it fails to improve on the
// best one for gacsStagnation iterations, the attractive channel is smoothed
// toward tauMax. Smoothing lowers the relative differences without erasing
// what the colony learned, and the next iteration starts a fresh count.
void AntColony::maybeSmoothForStagnation()
{
    if (cfg_.algorithm != AntAlgorithm::GACS)
        return;
    if (iterationScore_ > bestIterationScore_ + 1e-9) {
        bestIterationScore_ = iterationScore_;
        stagnantIterations_ = 0;
        return;
    }
    ++stagnantIterations_;
    if (stagnantIterations_ < std::max<std::size_t>(1, cfg_.gacsStagnation))
        return;
    const double lambda = std::clamp(cfg_.gacsSmoothing, 0.0, 1.0);
    for (float &value : attract_)
        value = static_cast<float>(static_cast<double>(value)
                                   + lambda * (cfg_.tauMax - static_cast<double>(value)));
    stagnantIterations_ = 0;
    ++stats_.smoothingEvents;
}

// DeepSeek V4.1 Flash (T3, v0.3.3): the bounded forward view. From the state
// an edge would enter, breadth-first search up to lookaheadSteps and report
// whether a rewarding arrival (a still-sought target, an unexpanded state, or
// an uncovered outgoing edge) or a forbidden one is within reach. The search
// is capped, so a wide or deep graph cannot turn one choice into a full
// exploration.
void AntColony::forwardView(StateId start, bool &good, bool &bad)
{
    good = false;
    bad = false;
    if (cfg_.lookaheadSteps == 0 || start >= rg_.numStates())
        return;
    ++stats_.lookaheadChecks;
    if (lookSeen_.size() < rg_.numStates())
        lookSeen_.resize(rg_.numStates(), 0);
    ++lookEpoch_;
    if (lookEpoch_ == 0) {
        std::fill(lookSeen_.begin(), lookSeen_.end(), 0);
        lookEpoch_ = 1;
    }
    lookQueue_.clear();
    lookQueue_.push_back(start);
    lookSeen_[start] = lookEpoch_;
    constexpr std::size_t kNodeBudget = 256;
    std::size_t head = 0;
    for (std::size_t depth = 0; depth <= cfg_.lookaheadSteps && head < lookQueue_.size(); ++depth) {
        const std::size_t end = lookQueue_.size();
        for (; head < end && head < kNodeBudget; ++head) {
            const StateId s = lookQueue_[head];
            const TargetBoard::StateClass cls = board_.classOf(s);
            if (cls == TargetBoard::StateClass::Forbidden) {
                bad = true;
                continue;
            }
            if (cls == TargetBoard::StateClass::Seeking || !rg_.isExpanded(s)) {
                good = true;
                continue;
            }
            // The view looks N steps ahead: the successors of a state at
            // depth N are the (N+1)-th step, so they stay out of the search.
            if (depth == cfg_.lookaheadSteps)
                continue;
            EdgeId e = rg_.firstEdge(s);
            for (const Edge &edge : rg_.successors(s)) {
                const TargetBoard::StateClass targetClass = board_.classOf(edge.target);
                if (targetClass == TargetBoard::StateClass::Forbidden)
                    bad = true;
                else if (db_.edge(e).definite == 0)
                    good = true;
                ++e;
            }
            e = rg_.firstEdge(s);
            for (const Edge &edge : rg_.successors(s)) {
                if (board_.classOf(edge.target) == TargetBoard::StateClass::Forbidden) {
                    ++e;
                    continue;
                }
                if (edge.target < lookSeen_.size() && lookSeen_[edge.target] != lookEpoch_) {
                    lookSeen_[edge.target] = lookEpoch_;
                    lookQueue_.push_back(edge.target);
                }
                ++e;
            }
            if (lookQueue_.size() >= kNodeBudget)
                break;
        }
        if (lookQueue_.size() >= kNodeBudget)
            break;
    }
}

// DeepSeek V4.1 Flash: the weight used by choose(), including the pair layer,
// the PACS population (inside weight()) and the T3 forward view. The public
// inputWeight() stays the pure pheromone view used by tests and callers.
double AntColony::choiceWeight(EdgeId e, const TraceCascade &trace,
                               const PropertyResidualContext *propertyContext)
{
    double extraAttract = 0.0;
    double extraRepel = 0.0;
    if (cfg_.tracePairLayerOn()) {
        const StateId target = rg_.edge(e).target;
        const TraceCascade arrival = pheromoneEdge(e) ? trace.extended(edgeStepHash(e)) : trace;
        extraAttract = pairAttract(target, arrival);
        extraRepel = pairRepel(target, arrival);
    }
    TemporalResidualTuple arrivalResiduals;
    const TemporalResidualTuple *arrivalResidualsPtr = nullptr;
    if ((cfg_.propertyPairLayerOn() || cfg_.propertyCoverage) && propertyContext) {
        const StateId target = rg_.edge(e).target;
        // The property residual context advances on every visited marking,
        // including a prelude/interlude step (the pair lookup and the
        // coverage key observe the candidate target regardless of
        // suppression). It is computed once for both uses.
        PropertyResidualContext arrival = *propertyContext;
        arrival.observeState(rg_, target);
        arrivalResiduals = arrival.tuple(rg_.net());
        if (cfg_.propertyPairLayerOn()) {
            extraAttract = propertyPairAttract(target, arrivalResiduals);
            extraRepel = propertyPairRepel(target, arrivalResiduals);
        }
        if (cfg_.propertyCoverage)
            arrivalResidualsPtr = &arrivalResiduals;
    }
    if (cfg_.lookaheadSteps > 0) {
        bool good = false;
        bool bad = false;
        forwardView(rg_.edge(e).target, good, bad);
        if (good)
            extraAttract += cfg_.lookaheadAttraction;
        if (bad)
            extraRepel += cfg_.lookaheadRepulsion;
    }
    return weight(e, extraAttract, extraRepel, arrivalResidualsPtr);
}

// GLM-5.3-Flash: the pair store (doku section 16). A deposit lands flat under
// the one (marking, T-suffix) pair -- the marking `at`, arrived at with the
// T-suffix `arrival` -- capped at tauMax like every deposit. No back-propagation
// here: the edge channels still do the propagating, the pairs only refine
// what they already say.
void AntColony::depositPairAttract(StateId at, const TraceCascade &arrival, double amount)
{
    if (!cfg_.tracePairLayerOn())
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
    if (!cfg_.tracePairLayerOn())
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

// DeepSeek V4.1 Flash (T23): the property pair store. Same flat deposit and
// [0, tauMax] cap as the trace store; keys are (marking, normalized stable
// residual tuple). The residual tuple is built from the stable ids, never
// from pool pointers or interning indices, so a rebuilt store matches live.
void AntColony::depositPropertyPairAttract(StateId at, const TemporalResidualTuple &residuals,
                                           double amount)
{
    if (!cfg_.propertyPairLayerOn())
        return;
    PropertyPairKey key;
    key.state = at;
    key.residuals = residuals;
    PairPheromone &p = propertyPairs_[std::move(key)];
    p.attract = static_cast<float>(
        std::clamp(static_cast<double>(p.attract) + amount, 0.0, cfg_.tauMax));
}

void AntColony::depositPropertyPairRepel(StateId at, const TemporalResidualTuple &residuals,
                                         double amount)
{
    if (!cfg_.propertyPairLayerOn())
        return;
    PropertyPairKey key;
    key.state = at;
    key.residuals = residuals;
    PairPheromone &p = propertyPairs_[std::move(key)];
    p.repel = static_cast<float>(
        std::clamp(static_cast<double>(p.repel) + amount, 0.0, cfg_.tauMax));
}

void AntColony::depositPairAttract(StateId at, const PropertyResidualContext &context, double amount)
{
    if (!cfg_.propertyPairLayerOn())
        return;
    depositPropertyPairAttract(at, context.tuple(rg_.net()), amount);
}

void AntColony::depositPairRepel(StateId at, const PropertyResidualContext &context, double amount)
{
    if (!cfg_.propertyPairLayerOn())
        return;
    depositPropertyPairRepel(at, context.tuple(rg_.net()), amount);
}

double AntColony::propertyPairAttract(StateId at, const TemporalResidualTuple &residuals) const
{
    if (!cfg_.propertyPairLayerOn())
        return 0.0;
    PropertyPairKey key;
    key.state = at;
    key.residuals = residuals;
    const auto it = propertyPairs_.find(key);
    return it == propertyPairs_.end() ? 0.0 : static_cast<double>(it->second.attract);
}

double AntColony::propertyPairRepel(StateId at, const TemporalResidualTuple &residuals) const
{
    if (!cfg_.propertyPairLayerOn())
        return 0.0;
    PropertyPairKey key;
    key.state = at;
    key.residuals = residuals;
    const auto it = propertyPairs_.find(key);
    return it == propertyPairs_.end() ? 0.0 : static_cast<double>(it->second.repel);
}

double AntColony::pairAttract(StateId at, const PropertyResidualContext &context) const
{
    if (!cfg_.propertyPairLayerOn())
        return 0.0;
    return propertyPairAttract(at, context.tuple(rg_.net()));
}

double AntColony::pairRepel(StateId at, const PropertyResidualContext &context) const
{
    if (!cfg_.propertyPairLayerOn())
        return 0.0;
    return propertyPairRepel(at, context.tuple(rg_.net()));
}

void AntColony::notePropertyCoverageVisit(EdgeId e, const TemporalResidualTuple &residuals)
{
    if (!cfg_.propertyCoverage || e >= rg_.numEdges() || residuals.empty())
        return;
    CoveragePairKey key{e, residuals};
    const auto it = propertyCoverageVisits_.find(key);
    if (it != propertyCoverageVisits_.end()) {
        ++it->second;
        return;
    }
    if (propertyCoverageVisits_.size() >= kMaxPropertyCoveragePairs)
        return;  // bounded product space: ignore new keys past the cap
    ++propertyCoverageVisits_[key];
}

std::uint64_t AntColony::propertyCoverageVisits(EdgeId e,
                                                const TemporalResidualTuple &residuals) const
{
    if (!cfg_.propertyCoverage || residuals.empty())
        return 0;
    const auto it = propertyCoverageVisits_.find(CoveragePairKey{e, residuals});
    return it == propertyCoverageVisits_.end() ? 0 : it->second;
}

std::uint32_t AntColony::propertyCoverageAntVisits(EdgeId e,
                                                   const TemporalResidualTuple &residuals) const
{
    if (!cfg_.propertyCoverage || residuals.empty())
        return 0;
    const auto it = propertyCoverageAntVisits_.find(CoveragePairKey{e, residuals});
    return it == propertyCoverageAntVisits_.end() ? 0 : it->second;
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
        // below it; the classic rule returns to zero as before.
        attract_[e] = static_cast<float>(boundedTrail(cfg_.algorithm) ? cfg_.tauMin() : 0.0);
        repel_[e] = 0.0f;
    }
    // DeepSeek V4.1 Flash (T23): a property pair entry has no trace-last-step
    // component (its key is the normalized residual tuple), so the property
    // store has nothing to drop here; only the edge channels are wiped. In
    // trace mode the historical arrival-context erase is unchanged.
    if (cfg_.tracePairLayerOn()) {
        const std::uint32_t first = mix(kTraceSeed, stepHashOf(rg_.net().transitions[t]));
        for (auto it = pairs_.begin(); it != pairs_.end();) {
            if (it->first.tsuffix[0] == first) {
                it = pairs_.erase(it);
                ++result.pairs;
            } else {
                ++it;
            }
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
    if (!cfg_.tracePairLayerOn())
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
    if (!cfg_.tracePairLayerOn())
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
    if (!cfg_.tracePairLayerOn())
        return inputWeight(e);
    const StateId target = rg_.edge(e).target;
    // DeepSeek V4.1 Flash: a prelude/interlude step does not extend the
    // cascade (doku section 45), so the pair it would arrive under is the
    // current one.
    const TraceCascade arrival = pheromoneEdge(e) ? trace.extended(edgeStepHash(e)) : trace;
    return weight(e, pairAttract(target, arrival), pairRepel(target, arrival));
}

double AntColony::inputWeight(EdgeId e, const PropertyResidualContext &context) const
{
    if (!cfg_.propertyPairLayerOn() && !cfg_.propertyCoverage)
        return inputWeight(e);
    const StateId target = rg_.edge(e).target;
    PropertyResidualContext arrival = context;
    arrival.observeState(rg_, target);
    const TemporalResidualTuple tuple = arrival.tuple(rg_.net());
    double extraAttract = 0.0;
    double extraRepel = 0.0;
    if (cfg_.propertyPairLayerOn()) {
        extraAttract = propertyPairAttract(target, tuple);
        extraRepel = propertyPairRepel(target, tuple);
    }
    return weight(e, extraAttract, extraRepel,
                  cfg_.propertyCoverage ? &tuple : nullptr);
}

double AntColony::weight(EdgeId e, double extraAttract, double extraRepel,
                         const TemporalResidualTuple *arrivalResiduals) const
{
    // DeepSeek V4.1 Flash (T12, v0.3.4): Scratch and Persistent replace the
    // saturating novelty with the count-based formula of the question
    // document, including the current iteration's virtual ant visits.
    // DeepSeek V4.1 Flash (T27 C.c): with --property-coverage on and a
    // non-empty normalized residual tuple, the coverage count is the count of
    // this (edge, tuple) pair, for real and virtual visits alike. An empty
    // tuple carries no non-trivially-constant obligation and keeps the
    // historical edge count. Off, the historical term is untouched.
    double definite = static_cast<double>(db_.edge(e).definite);
    double virtualVisits = static_cast<double>(antVisits(e));
    if (localUpdateRule(cfg_.algorithm) && cfg_.propertyCoverage
        && arrivalResiduals && !arrivalResiduals->empty()) {
        definite = static_cast<double>(propertyCoverageVisits(e, *arrivalResiduals));
        virtualVisits = static_cast<double>(propertyCoverageAntVisits(e, *arrivalResiduals));
    }
    const double novelty = localUpdateRule(cfg_.algorithm)
                               ? std::pow(1.0 + definite + cfg_.eta * virtualVisits,
                                          -cfg_.kappa)
                               : (db_.isSaturatedEdge(e) ? 0.01 : 1.0 / (1.0 + definite));
    // GLM-5.3-Flash: the static off-target region rides with the learned repel
    // (doku section 12 item 5); `extra` carries the (marking, T-suffix) pair
    // layer (doku section 16), both channels in the same places.
    // DeepSeek V4.1 Flash (T2): a PACS population adds its frequency-weighted
    // bonus to the attractive base in the same place.
    return std::pow(attract(e) + extraAttract + populationBonus(e) + 0.1, cfg_.alpha)
           * std::pow(novelty, cfg_.beta)
           * std::exp(-cfg_.lambda * (repel(e) + region(e) + extraRepel));
}

double AntColony::inputWeight(EdgeId e) const
{
    return weight(e, 0.0, 0.0);
}

EdgeId AntColony::choose(StateId at, const TraceCascade &trace,
                         const PropertyResidualContext *propertyContext,
                         const std::vector<EdgeId> &recent)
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

    std::vector<EdgeId> pool = takeEnvironment ? environment : inputs;
    // DeepSeek V4.1 Flash (T2, v0.3.3): GACS's candidate list. The TSP
    // analogue keeps the K nearest neighbours; here the K strongest input
    // edges under the current weight are kept, so a wide marking is decided
    // from a short list. The environment's own moves are not pruned: the SUT
    // offers them, the tester cannot choose them.
    if (!takeEnvironment && cfg_.algorithm == AntAlgorithm::GACS && cfg_.gacsCandidates > 0
        && pool.size() > cfg_.gacsCandidates) {
        std::vector<std::pair<double, EdgeId>> ranked;
        ranked.reserve(pool.size());
        for (const EdgeId e : pool)
            ranked.emplace_back(choiceWeight(e, trace, propertyContext), e);
        const auto keep = static_cast<std::ptrdiff_t>(cfg_.gacsCandidates);
        std::nth_element(ranked.begin(), ranked.begin() + keep, ranked.end(),
                         [](const std::pair<double, EdgeId> &a, const std::pair<double, EdgeId> &b) {
                             return a.first > b.first;
                         });
        ranked.resize(cfg_.gacsCandidates);
        pool.clear();
        for (const auto &entry : ranked)
            pool.push_back(entry.second);
    }

    std::vector<double> weights;
    weights.reserve(pool.size());
    double total = 0.0;
    for (EdgeId e : pool) {
        // DeepSeek V4.1 Flash: environment moves are untouched by the pair
        // layer, the population and the forward view -- the SUT's own moves
        // have no arrival context an input trace could describe.
        double w = takeEnvironment
                       ? (cfg_.environmentWeight ? cfg_.environmentWeight(e) : 1.0)
                       : choiceWeight(e, trace, propertyContext);
        // DeepSeek V4.1 Flash (T9, v0.3.5): Tabu's short-term memory applies
        // to input choices only. A candidate edge in the ant's recent list is
        // penalised unless the aspiration criterion excused it; count both
        // cases in the colony's activity statistics. Penalty 1 switches the
        // penalty off, so it reports no tabu activity.
        if (!takeEnvironment) {
            if (cfg_.algorithm == AntAlgorithm::Tabu && cfg_.tabuTenure > 0
                && std::clamp(cfg_.tabuPenalty, 0.0, 1.0) < 1.0
                && std::find(recent.begin(), recent.end(), e) != recent.end()) {
                if (tabuAspires(e))
                    ++stats_.tabuAspirations;
                else
                    ++stats_.tabuPenalties;
            }
            w = tabuWeight(e, w, recent);
        }
        weights.push_back(w > 0.0 ? w : 0.0);
        total += weights.back();
    }
    if (total <= 0.0)
        return pool[static_cast<std::size_t>(uniform01() * static_cast<double>(pool.size())) % pool.size()];
    // DeepSeek V4.1 Flash (T12, v0.3.4): the ACS pseudo-random-proportional
    // rule. With probability q0 take the heaviest input edge; otherwise
    // sample proportionally. Environment moves keep their own rule.
    if (!takeEnvironment && localUpdateRule(cfg_.algorithm) && uniform01() < cfg_.q0) {
        std::size_t best = 0;
        for (std::size_t i = 1; i < weights.size(); ++i)
            if (weights[i] > weights[best])
                best = i;
        return pool[best];
    }

    double pick = uniform01() * total;
    for (std::size_t i = 0; i < pool.size(); ++i) {
        pick -= weights[i];
        if (pick < 0.0)
            return pool[i];
    }
    return pool.back();
}

// DeepSeek V4.1 Flash (T12, v0.3.4): the Scratch/Persistent local update,
// called right after an ant traverses an input edge. Every input traversal
// increments that edge's virtual visit count for the current iteration.
// PERSISTENT also pulls the attractive channel toward a0; SCRATCH leaves the
// learned channels untouched, and neither mode ever touches the repel channel.
void AntColony::localUpdate(EdgeId e, const TemporalResidualTuple *arrivalResiduals)
{
    if (!localUpdateRule(cfg_.algorithm) || e >= rg_.numEdges())
        return;
    if (antVisits_.size() < rg_.numEdges() || attract_.size() < rg_.numEdges())
        ensure();
    ++antVisits_[e];
    if (cfg_.propertyCoverage && arrivalResiduals && !arrivalResiduals->empty()) {
        CoveragePairKey key{e, *arrivalResiduals};
        const auto it = propertyCoverageAntVisits_.find(key);
        if (it != propertyCoverageAntVisits_.end()) {
            if (it->second < std::numeric_limits<std::uint32_t>::max())
                ++it->second;
        } else if (propertyCoverageAntVisits_.size() < kMaxPropertyCoveragePairs) {
            propertyCoverageAntVisits_.emplace(std::move(key), 1u);
        }
    }
    ++stats_.localUpdates;
    if (cfg_.algorithm != AntAlgorithm::Persistent || e >= attract_.size())
        return;
    const double xi = std::clamp(cfg_.xi, 0.0, 1.0);
    const double current = static_cast<double>(attract_[e]);
    const double next = (1.0 - xi) * current + xi * cfg_.a0;
    attract_[e] = static_cast<float>(std::clamp(next, 0.0, cfg_.tauMax));
}

// DeepSeek V4.1 Flash (T9, v0.3.5): the tabu-adjusted input weight. A recent
// edge is multiplied by tabuPenalty unless aspiration excuses it (or the
// penalty is 1, where the multiplication is an identity). The caller records
// the statistics; this helper is also the direct expression of the rule for
// tests.
double AntColony::tabuWeight(EdgeId e, double baseWeight,
                             const std::vector<EdgeId> &recent) const
{
    if (cfg_.algorithm != AntAlgorithm::Tabu || cfg_.tabuTenure == 0)
        return baseWeight;
    if (e >= rg_.numEdges()
        || rg_.net().transitions[rg_.edge(e).transition].kind != TransitionKind::Controllable)
        return baseWeight;
    if (std::find(recent.begin(), recent.end(), e) == recent.end())
        return baseWeight;
    if (tabuAspires(e))
        return baseWeight;
    return baseWeight * std::clamp(cfg_.tabuPenalty, 0.0, 1.0);
}

// DeepSeek V4.1 Flash (T9, v0.3.5): the aspiration criterion. A remembered
// edge may still be taken without penalty when its target is unexpanded or
// a still-sought target, when the edge itself is uncovered, or when the
// target still has an uncovered outgoing edge (the one-step lookahead in the
// adaptation note). A forbidden target is never excused: catastrophe repel
// keeps its warning. This is the coverage analogue of "the move beats the
// best known solution".
bool AntColony::tabuAspires(EdgeId e) const
{
    if (e >= rg_.numEdges())
        return false;
    const StateId target = rg_.edge(e).target;
    if (board_.forbidden(target))
        return false;
    if (!rg_.isExpanded(target))
        return true;
    if (db_.edge(e).definite == 0)
        return true;
    if (board_.classOf(target) == TargetBoard::StateClass::Seeking)
        return true;
    EdgeId x = rg_.firstEdge(target);
    for (const Edge &edge : rg_.successors(target)) {
        if (!board_.forbidden(edge.target) && db_.edge(x).definite == 0)
            return true;
        ++x;
    }
    return false;
}

// Returns true if something happened that ends the ant. `reward` is the PACS
// walk score contributed by this arrival (DeepSeek V4.1 Flash, T2): a sought
// target is worth 3, a fresh frontier 2, a catastrophe -2, and an ordinary
// step 0. The reward also feeds GACS's stagnation counter.
bool AntColony::arrive(StateId s, double *reward)
{
    const double omega = adaptiveOmega();
    const auto credit = [&](double value) {
        iterationScore_ += value;
        if (reward)
            *reward += value;
    };
    switch (board_.classOf(s)) {
    case TargetBoard::StateClass::Forbidden:
        depositRepel(s, cfg_.depositCatastrophe * omega);
        ++stats_.died;
        credit(-2.0);
        return true;
    case TargetBoard::StateClass::Seeking:
        depositAttract(s, cfg_.depositTarget * omega);
        ++stats_.foundTarget;
        credit(3.0);
        return true;
    case TargetBoard::StateClass::Normal:
        break;
    }

    if (!rg_.isExpanded(s)) {
        if (expansionsLeft_ > 0) {
            rg_.expand(s);
            --expansionsLeft_;
            credit(1.0);
        } else {
            depositAttract(s, cfg_.depositUnexplored * omega);  // unexplored and out of budget to look
            ++stats_.foundUnexplored;
            credit(2.0);
            return true;
        }
    }

    EdgeId e = rg_.firstEdge(s);
    for (const Edge &edge : rg_.successors(s)) {
        if (!board_.forbidden(edge.target) && db_.edge(e).definite == 0) {
            depositAttract(s, cfg_.depositUnexplored * omega);
            ++stats_.foundUnexplored;
            credit(2.0);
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
    trace.setLength(cfg_.tracePairLayerOn()
                        ? (cfg_.ptailLength > 0 ? cfg_.ptailLength : cfg_.tsuffixLength)
                        : 0);
    // DeepSeek V4.1 Flash (T23): the ant's property residual context. It is
    // independent of temporalMonitor (--no-ant-monitor turns off the ants'
    // temporal verdicts, not the property suffix's residual state) and
    // advances on the exact marking of every visited state, including a
    // prelude/interlude step.
    PropertyResidualContext propertyContext;
    const bool trackPropertyContext = cfg_.propertyPairLayerOn() || cfg_.propertyCoverage;
    if (trackPropertyContext) {
        propertyContext.reset(propertyInitials_);
        propertyContext.observeState(rg_, start);
    }
    // DeepSeek V4.1 Flash (T9, v0.3.5): this ant's short-term memory: the
    // edge ids it traversed most recently, oldest first. It is per ant, so a
    // fresh walk starts with an empty list.
    std::vector<EdgeId> recent;
    std::vector<EdgeId> path;
    path.reserve(cfg_.maxSteps);
    double score = 0.0;
    bool ended = false;
    StateId cur = start;

    // DeepSeek V4.1 Flash (T19, v0.3.8): the ant's temporal monitor. It
    // carries one residual per property, advances each residual with the
    // exact marking of every visited graph state, and deposits only definite
    // verdicts. A definite violation ends the ant like a catastrophe; a
    // definite satisfaction continues the walk. A walk that runs out of
    // steps leaves its pending residuals unfinished and deposits nothing.
    struct AntTemporalState {
        TemporalResidual residual;
        TemporalStatus status = TemporalStatus::Pending;
        bool capCounted = false;
    };
    std::vector<AntTemporalState> temporal;
    if (!temporalProps_.empty()) {
        temporal.reserve(temporalProps_.size());
        for (const TemporalPropertyResidual &prop : temporalProps_)
            temporal.push_back({prop.initial, TemporalStatus::Pending, false});
    }
    const double temporalOmega = adaptiveOmega();
    const auto observeTemporal = [&](StateId s) -> bool {
        if (temporal.empty())
            return false;
        TemporalValuation valuation;
        const PlaceIndex places = static_cast<PlaceIndex>(rg_.net().places.size());
        const TokenCount *tokens = rg_.tokens(s);
        valuation.minTokens.assign(tokens, tokens + places);
        valuation.maxTokens = valuation.minTokens;
        valuation.empty = false;
        bool violated = false;
        for (std::size_t i = 0; i < temporal.size(); ++i) {
            AntTemporalState &state = temporal[i];
            if (state.status != TemporalStatus::Pending)
                continue;
            const TemporalTruth truth = state.residual.observe(valuation);
            if (state.residual.capped() && !state.capCounted) {
                state.capCounted = true;
                ++stats_.temporalResidualCaps;
            }
            const TemporalPropertyResidual &prop = temporalProps_[i];
            bool satisfied = false;
            bool bad = false;
            switch (prop.kind) {
            case TemporalKind::Require:
                satisfied = truth == TemporalTruth::True;
                bad = truth == TemporalTruth::False;
                break;
            case TemporalKind::Forbid:
                satisfied = truth == TemporalTruth::False;
                bad = truth == TemporalTruth::True;
                break;
            case TemporalKind::Seek:
                satisfied = truth == TemporalTruth::True;
                break;
            }
            if (bad) {
                state.status = TemporalStatus::Violated;
                depositRepel(s, cfg_.depositCatastrophe * temporalOmega);
                ++stats_.temporalViolated;
                violated = true;
            } else if (satisfied) {
                state.status = TemporalStatus::Satisfied;
                depositAttract(s, cfg_.depositTarget * temporalOmega);
                ++stats_.temporalSatisfied;
            }
        }
        return violated;
    };

    if (observeTemporal(start)) {
        // A violation already at the start is a definite (if unavoidable)
        // prediction; the ant does not need to walk on.
        score -= 2.0;
        iterationScore_ -= 2.0;
        ended = true;
    }
    for (std::size_t step = 0; step < cfg_.maxSteps && !ended; ++step) {
        if (!rg_.isExpanded(cur)) {
            if (expansionsLeft_ == 0)
                break;
            rg_.expand(cur);
            --expansionsLeft_;
        }
        ensure();
        const EdgeId chosen = choose(cur, trace, &propertyContext, recent);
        if (chosen == kNoEdge)
            break;  // a dead end: nothing to learn here
        cur = rg_.edge(chosen).target;
        // DeepSeek V4.1 Flash (T23/T27): the property residual context
        // observes every arrived marking, including a prelude/interlude step.
        // The arrival tuple is the coverage key of this virtual visit and the
        // pair key used by subsequent weight queries.
        TemporalResidualTuple arrivalResiduals;
        if (trackPropertyContext) {
            propertyContext.observeState(rg_, cur);
            if (cfg_.propertyCoverage)
                arrivalResiduals = propertyContext.tuple(rg_.net());
        }
        // DeepSeek V4.1 Flash (T12, v0.3.4): local update right after an
        // input edge is traversed; an environment move gets neither the
        // virtual visit nor the persistent pull.
        if (rg_.net().transitions[rg_.edge(chosen).transition].kind == TransitionKind::Controllable)
            localUpdate(chosen, cfg_.propertyCoverage ? &arrivalResiduals : nullptr);
        // DeepSeek V4.1 Flash (T9, v0.3.5): append the chosen edge to the
        // ant's recent list and keep at most tabuTenure entries. The SUT's
        // moves occupy slots in the walk's history too, but only input edges
        // are ever penalised in choose().
        if (cfg_.algorithm == AntAlgorithm::Tabu && cfg_.tabuTenure > 0) {
            recent.push_back(chosen);
            if (recent.size() > cfg_.tabuTenure)
                recent.erase(recent.begin());
        }
        path.push_back(chosen);
        // DeepSeek V4.1 Flash: prelude/interlude steps stay out of the
        // pheromone history (doku section 45).
        if (pheromoneEdge(chosen))
            trace.push(edgeStepHash(chosen));  // GLM-5.3-Flash: the arrival step
        // DeepSeek V4.1 Flash (T19): a definite temporal verdict at this
        // exact marking deposits with back-propagation before the ordinary
        // arrival logic. A violation ends the ant; a satisfaction continues.
        if (observeTemporal(cur)) {
            score -= 2.0;
            iterationScore_ -= 2.0;
            ended = true;
            break;
        }
        double reward = 0.0;
        if (arrive(cur, &reward)) {
            score += reward;
            ended = true;
            break;
        }
        score += reward;
    }
    // DeepSeek V4.1 Flash (T2, v0.3.3): PACS/GACS keep the best walks. Only a
    // walk that earned a reward competes: a wander or a catastrophe is not an
    // elite, and an empty population simply adds no bonus.
    if ((cfg_.algorithm == AntAlgorithm::PACS || cfg_.algorithm == AntAlgorithm::GACS)
        && (!path.empty()) && score > 0.0)
        considerElite(path, score);
    if (!ended)
        ++stats_.exhausted;
}

void AntColony::iterate(const std::vector<StateId> &starts, bool evaporate)
{
    ++stats_.iterations;
    // DeepSeek V4.1 Flash (T2, v0.3.3): GACS's stagnation rule scores one
    // iteration by the total arrival reward its ants earned.
    iterationScore_ = 0.0;
    // DeepSeek V4.1 Flash (T12, v0.3.4): n_ant(e) resets at the start of
    // every colony iteration, so only the current iteration's virtual visits
    // diversify the walk.
    if (localUpdateRule(cfg_.algorithm)) {
        ensure();
        std::fill(antVisits_.begin(), antVisits_.end(), 0u);
    }
    // DeepSeek V4.1 Flash (T27 C.c): the (edge, residual) virtual counts are
    // per iteration too, and never touch the real-run coverage map.
    if (cfg_.propertyCoverage)
        propertyCoverageAntVisits_.clear();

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
    maybeSmoothForStagnation();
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
    // DeepSeek V4.1 Flash (T5, v0.3.3): repeated decay of an unattended
    // classic trail eventually reaches the denormal range, where x86
    // arithmetic is much slower.  A value this small is far below the +0.1
    // base of the weight, so flushing it to zero changes no choice; MMAS
    // never sees the problem because its tauMin floor is 0.5.
    constexpr float kTrailFloor = 1e-30f;
    for (std::size_t e = 0; e < attract_.size(); ++e) {
        // Saturation is a coverage rule, not evaporation: even a spared way in
        // loses its attraction once the edge is covered to the threshold. In
        // MMAS the trail falls to its floor instead of being wiped, because
        // every MMAS trail keeps a minimum chance.
        if (db_.isSaturatedEdge(static_cast<EdgeId>(e))) {
            attract_[e] = static_cast<float>(boundedTrail(cfg_.algorithm)
                                                 ? cfg_.tauMin()
                                                 : 0.0);
        }
        if (isSparedEdge(static_cast<EdgeId>(e)))
            continue;
        attract_[e] *= keepAttract;
        repel_[e] *= keepRepel;
        if (attract_[e] < kTrailFloor)
            attract_[e] = 0.0f;
        if (repel_[e] < kTrailFloor)
            repel_[e] = 0.0f;
        // CoPilot: MMAS bounds the attractive channel after every aging step;
        // the repellent channel is only capped.
        if (boundedTrail(cfg_.algorithm)) {
            attract_[e] = static_cast<float>(std::clamp(static_cast<double>(attract_[e]),
                                                        cfg_.tauMin(), cfg_.tauMax));
            repel_[e] = static_cast<float>(std::clamp(static_cast<double>(repel_[e]), 0.0, cfg_.tauMax));
        }
    }
    // GLM-5.3-Flash: the pair store evaporates with the same per-iteration
    // rates as the edge channels (doku section 16); an entry whose both
    // channels fell below the floor is pruned. A pair at a matured target is
    // spared for the same reason its incoming edges are.
    constexpr double kPairFloor = 1e-4;
    if (!pairs_.empty()) {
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
    // DeepSeek V4.1 Flash (T23): the property pair store evaporates and
    // prunes exactly like the trace pair store.
    if (!propertyPairs_.empty()) {
        for (auto it = propertyPairs_.begin(); it != propertyPairs_.end();) {
            if (spared.empty() || it->first.state >= spared.size() || spared[it->first.state] == 0) {
                it->second.attract = static_cast<float>(it->second.attract * keepAttract);
                it->second.repel = static_cast<float>(it->second.repel * keepRepel);
            }
            if (it->second.attract < kPairFloor && it->second.repel < kPairFloor)
                it = propertyPairs_.erase(it);
            else
                ++it;
        }
    }
}

}  // namespace pn
