// Ant colony guidance over the reachability graph.
//
// Ants walk the MODEL (never the SUT) and leave pheromone on RG edges. Two
// channels, with separate evaporation:
//
//   attract   "there is something worth reaching down this way"
//   repel     "there is a catastrophe down this way"; evaporates more slowly,
//             so the memory of a costly mistake outlives the attraction to a goal
//
// WHAT AN ANT MEETS, on arriving in a state:
//   a Forbidden state     a satisfied target (error marking, deadlock, terminal
//                         cycle: see TargetBoard) is a CATASTROPHE: the ant dies
//                         and marks the way in as repellent
//   a Seeking state       a target still being sought: the ant marks the way in
//                         as attractive and stops
//   unexplored territory  an unexpanded state, or a state with an edge that has
//                         not been definitely covered: attractive, stop
//   an off-target region    GLM-5.3-Flash (doku section 12 item 5): a state from
//                         which no target marking is reachable is a REPELLENT
//                         REGION -- whatever goes in there can never come out
//                         to a legitimate end, so a run that wanders in has to
//                         be restarted. The way in carries STATIC repel: the
//                         colony sets it whenever the graph grows, it never
//                         accumulates and never evaporates, and it stays
//                         modest so uncovered behaviour inside the region can
//                         still win when the campaign needs it. States the
//                         board is still seeking (error markings, deadlocks,
//                         livelocks) are excused -- the campaign goes there on
//                         purpose -- and so is everything that can still
//                         reach unknown territory. An ant that walks into the
//                         region is not killed: it may still cover what lies
//                         there.
// Anything else, the ant walks on. Edges whose coverage reached the threshold
// are SATURATED: ants no longer find them interesting and their attractive
// pheromone is wiped, so the colony moves on to other regions.
//
// BACK-PROPAGATION. A deposit is not laid only along the ant's own path. From
// the state where the event happened, the colony walks the reverse edges of the
// graph (ReverseIndex) to a depth of at least 5 previous RG nodes and marks
// every edge it meets with amount * depthDecay^d, d being how far behind the
// event the edge's target lies. So predecessors the ant never visited learn
// too, and an event shapes the colony's view of everything that leads to it.
// In a cycle the signal also reaches edges that merely lead back to the place
// where the event can happen, weaker the further they are; the direct way in
// always carries the most.
//
// HOW AN ANT CHOOSES. At a state, the SUT's own moves (outputs, internal steps)
// and the tester's inputs compete. With probability pEnvironment the ant takes
// an environment move (drawn by `environmentWeight`, uniform by default),
// otherwise one of the inputs, drawn with weight
//     (attract + 0.1)^alpha * novelty^beta * exp(-lambda * (repel + region))
// where novelty = 1/(1 + hits), or 0.01 for a saturated edge, and `region` is
// the static off-target region above (GLM-5.3-Flash). The tester can
// only choose inputs, hence the two-step draw. With the T-suffix layer on
// (GLM-5.3-Flash, doku section 16), the input weight gains the (marking,
// T-suffix) pair pheromone of the arrival context the edge would create: the
// pair attraction joins the base of the power, the pair repulsion joins the
// exponent of the decay, and the ant's own cascade -- fresh at its start, one
// step pushed per edge it walks -- is the trace. Environment moves are
// untouched by the layer.
//
// Runs are deterministic for a given seed (own uniform generator on top of
// std::mt19937_64, so results do not depend on the standard library).
//
// Pheromone is NOT persisted: edge ids belong to one session's graph. The
// colony re-learns quickly from the coverage that the run log restores.
//
// Not thread-safe. iterate() refreshes its TargetBoard, which is O(states).
#pragma once

#include "engine/CoverageDb.h"
#include "engine/LivelockAnalysis.h"
#include "engine/ReachabilityGraph.h"
#include "engine/ReverseIndex.h"
#include "engine/TSuffix.h"
#include "engine/TargetBoard.h"
#include "model/Temporal.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <random>
#include <unordered_map>
#include <vector>

namespace pn {

// CoPilot (finished by DeepSeek V4.1 Flash): the colony's trail rule. The
// classic rule is the historical one: both channels start at zero and only
// deposits raise them. MMAS adds Max-Min Ant System's optimistic start and
// bounds to the attractive channel: every edge starts at tauMax, evaporation
// never takes it below tauMin = mmasTauMinRatio * tauMax, and deposits clamp
// to [tauMin, tauMax]. PACS adds a population of elite walks whose edges
// compete with the learned channels. GACS adds the MMAS bounds to PACS's
// candidate-list choice, an adaptive deposit weight, and stagnation
// smoothing. The repellent channel keeps its historical [0, tauMax] range,
// because its floor is zero by meaning: an edge that taught nothing bad must
// stay unrepellent. The sparse (marking, T-suffix) pair store keeps its own
// [0, tauMax] rule as well; a tauMin floor there would retain every pair ever
// deposited and make the store grow without bound.
enum class AntAlgorithm {
    ClassicACO,
    MMAS,
    PACS,
    GACS,
    Scratch,
    Persistent,
    Tabu
};

inline const char *toString(AntAlgorithm algorithm)
{
    switch (algorithm) {
    case AntAlgorithm::MMAS:
        return "mmas";
    case AntAlgorithm::PACS:
        return "pacs";
    case AntAlgorithm::GACS:
        return "gacs";
    case AntAlgorithm::Scratch:
        return "scratch";
    case AntAlgorithm::Persistent:
        return "persistent";
    case AntAlgorithm::Tabu:
        return "tabu";
    case AntAlgorithm::ClassicACO:
        break;
    }
    return "classic";
}

// DeepSeek V4.1 Flash (T12, v0.3.4): Scratch and Persistent use the
// count-based novelty and the local update of docs/question-egge-claude.md.
inline bool localUpdateRule(AntAlgorithm algorithm)
{
    return algorithm == AntAlgorithm::Scratch || algorithm == AntAlgorithm::Persistent;
}

// DeepSeek V4.1 Flash (T23, 26 December 2026): what the pair layer keys on.
// Trace is the historical T-suffix/P-tail: the stable hashes of the last N
// transitions. Property keys the pair store on the normalized tuple of stable
// temporal residual identifiers instead (Phase 4 of
// docs/eggembt_temporal_logic_plan.md); it needs no --tsuffix/--ptail and uses
// its own store, so the trace layer stays available as the default.
enum class SuffixKind { Trace, Property };

inline const char *toString(SuffixKind kind)
{
    switch (kind) {
    case SuffixKind::Trace:    return "trace";
    case SuffixKind::Property: return "property";
    }
    return "trace";
}

inline bool parseSuffixKind(const std::string &text, SuffixKind &out)
{
    if (text == "trace") {
        out = SuffixKind::Trace;
        return true;
    }
    if (text == "property") {
        out = SuffixKind::Property;
        return true;
    }
    return false;
}

// DeepSeek V4.1 Flash (T23): one residual per declared TemporalProperty, in
// the model's declared order. Invalid/parse-failed slots hold an invalid
// placeholder so the tuple's declared propertyIndex stays aligned with
// net.properties. The context advances by observing exact reachability-graph
// markings (minTokens == maxTokens == tokens, empty == false), and tuple()
// applies T22's normalizeResidualTuple(): invalid residuals, definite
// constants and memoryless safety residuals drop out; pending, ordinary
// Unknown and capped Unknown stay with their stable ids. With no remaining
// obligation the tuple is empty, so the property pair key reduces to the
// marking. A memoryless property such as `G NOT q` never contributes a slot,
// which is why it cannot distinguish routes -- exactly the marking-only key.
struct PropertyResidualContext {
    PropertyResidualContext() = default;
    explicit PropertyResidualContext(const Net &net) { reset(net); }

    void reset(const Net &net)
    {
        residuals_.clear();
        residuals_.reserve(net.properties.size());
        for (const TemporalProperty &p : net.properties) {
            TemporalFormula formula;
            std::string canonical;
            std::string error;
            if (!parseTemporalFormula(net, p.formula, formula, canonical, error)) {
                residuals_.emplace_back();
                continue;
            }
            TemporalResidual residual(formula);
            if (!residual.valid()) {
                residuals_.emplace_back();
                continue;
            }
            residuals_.push_back(std::move(residual));
        }
    }

    void reset(const std::vector<TemporalResidual> &initial) { residuals_ = initial; }

    void observe(const TemporalValuation &valuation)
    {
        for (TemporalResidual &residual : residuals_)
            if (residual.valid())
                residual.observe(valuation);
    }

    void observeState(const ReachabilityGraph &rg, StateId s)
    {
        if (s >= rg.numStates())
            return;
        TemporalValuation valuation;
        const PlaceIndex places = static_cast<PlaceIndex>(rg.net().places.size());
        const TokenCount *tokens = rg.tokens(s);
        valuation.minTokens.assign(tokens, tokens + places);
        valuation.maxTokens = valuation.minTokens;
        valuation.empty = false;
        observe(valuation);
    }

    TemporalResidualTuple tuple(const Net &net) const
    {
        return normalizeResidualTuple(residuals_, net);
    }

    const std::vector<TemporalResidual> &residuals() const { return residuals_; }
    std::size_t size() const { return residuals_.size(); }
    bool empty() const { return residuals_.empty(); }

    bool operator==(const PropertyResidualContext &other) const
    {
        return residuals_ == other.residuals_;
    }
    bool operator!=(const PropertyResidualContext &other) const { return !(*this == other); }

private:
    std::vector<TemporalResidual> residuals_;
};

// The bounded rules keep the attractive channel in [tauMin, tauMax]. PACS is
// deliberately outside this set: its population is an extra signal over the
// same classic channels, not a bounded trail.
inline bool boundedTrail(AntAlgorithm algorithm)
{
    return algorithm == AntAlgorithm::MMAS || algorithm == AntAlgorithm::GACS;
}

struct AntConfig {
    std::uint64_t seed = 1;
    std::size_t antsPerIteration = 20;
    std::size_t maxSteps = 40;           // steps an ant may take
    std::size_t expansionBudget = 200;   // states the ants may expand per iteration

    // CoPilot: the original colony is the classic ACO (the default): both
    // channels start at zero and are learned by deposits and evaporation.
    // MMAS is the bounded variant described above the enum.
    AntAlgorithm algorithm = AntAlgorithm::ClassicACO;
    double mmasTauMinRatio = 0.05;
    double tauMin() const
    {
        const double ratio = std::clamp(mmasTauMinRatio, 0.0, 1.0);
        return tauMax * ratio;
    }

    // DeepSeek V4.1 Flash (T2, v0.3.3): PACS keeps a small population of the
    // best ant walks seen so far. An edge that occurs in the population gains
    // up to pacsAttraction of extra attractive weight (scaled by its frequency
    // in the population), so a route that repeatedly pays is preferred without
    // waiting for the edge channels to evaporate into the same shape.
    std::size_t pacsPopulation = 10;
    double pacsAttraction = 1.0;

    // DeepSeek V4.1 Flash (T2, v0.3.3): GACS, after Wang, Zhang and Li (2026).
    // The candidate list keeps the K strongest input edges at a branching
    // marking (0 disables it); the adaptive weight scales ant deposits from
    // omegaMin toward omegaMax as iterations accumulate; and a stagnation run
    // of gacsStagnation iterations smooths the attractive channel toward
    // tauMax by gacsSmoothing. The paper's default K is 25, its stagnation
    // threshold 15, its smoothing 0.3, and its weight range [1, 3].
    std::size_t gacsCandidates = 25;
    std::size_t gacsStagnation = 15;
    double gacsSmoothing = 0.3;
    double gacsOmegaMin = 1.0;
    double gacsOmegaMax = 3.0;
    std::size_t gacsOmegaHorizon = 500;

    // DeepSeek V4.1 Flash (T12, v0.3.4): Scratch and Persistent
    // (docs/question-egge-claude.md). Both replace the old saturating
    // novelty with (1 + n_cov + eta * n_ant)^(-kappa), where n_cov is the
    // edge's definite real-run coverage count and n_ant counts its virtual
    // ant visits within the current colony iteration. PERSISTENT also pulls
    // the attractive channel toward a0 after every input traversal:
    // a(e) <- (1 - xi) * a(e) + xi * a0. SCRATCH leaves the learned channels
    // untouched. q0 is the probability of greedy exploitation (0 = pure
    // sampling); a0 defaults to zero.
    double xi = 0.1;
    double a0 = 0.0;
    double q0 = 0.3;
    double kappa = 1.0;
    double eta = 0.5;

    // DeepSeek V4.1 Flash (T9, v0.3.5): Tabu-guided colony, following the
    // short-term-memory adaptation in docs/tabu-search-egge-claude.md. An ant
    // remembers the last tabuTenure edge ids it traversed; a remembered input
    // edge has its weight multiplied by tabuPenalty unless it aspires (its
    // target is a still-sought target or unexpanded, or it is uncovered or
    // leads to an uncovered edge). 0 tenure or penalty 1 turns the penalty
    // off. Environment moves are never penalised. There is no local search:
    // coverage has no tour to improve, so only the memory and aspiration
    // transfer.
    std::size_t tabuTenure = 5;
    double tabuPenalty = 0.15;

    // DeepSeek V4.1 Flash (T3, v0.3.3): the forward view. With N > 0 an ant
    // looks N steps into the model from the state an edge would enter. A
    // frontier or still-sought target within those steps adds
    // lookaheadAttraction to the edge's weight; a forbidden state adds
    // lookaheadRepulsion to its repel. 0 switches the view off.
    std::size_t lookaheadSteps = 0;
    double lookaheadAttraction = 1.0;
    double lookaheadRepulsion = 1.0;

    unsigned backpropDepth = 5;          // previous RG nodes marked per event; never below 5
    double depthDecay = 0.7;             // pheromone factor per step of distance

    double alpha = 1.0;                  // weight of attractive pheromone
    double beta = 1.0;                   // weight of novelty
    double lambda = 1.0;                 // weight of repellent pheromone

    double evaporationAttract = 0.10;    // fraction lost per iteration
    double evaporationRepel = 0.02;
    double depositUnexplored = 1.0;
    // DeepSeek V4.1 Flash (T2, v0.3.1): the attract an ant lays when it
    // reaches a still-sought target. Lowering it lets a catastrophe's repel
    // compete on an edge the two share; raising it makes the campaign hunt
    // the target harder. 2.0 is the historical value.
    double depositTarget = 2.0;
    double depositCatastrophe = 3.0;
    double tauMax = 10.0;                // pheromone is capped here

    // GLM-5.3-Flash: a catastrophe deserves worse pheromones the more time it
    // takes to reach the error state. A repeat visit pays the way in again,
    // and for a given SUT the wall-clock time of that way grows with the
    // number of inputs on it -- the quantity a run can measure reproducibly.
    // The Session therefore prices its real-run deposits (a crashed SUT, a run
    // stranded in a deadlock) with catastropheDeposit() below: the base
    // deposit grows with the inputs the run spent getting there, so a crash
    // one input away is marked lightly while a crash deep in the model is
    // marked hard (tauMax remains the ceiling). The colony's own deposits --
    // ants that die in a Forbidden state -- stay flat: an ant's walk through
    // the model costs the campaign nothing.
    double catastropheTimeWeight = 0.25;  // extra base deposits per input on the way in
    std::size_t catastropheTimeCap = 8;   // inputs counted at most, however long the run was

    // GLM-5.3-Flash: the deposit for a catastrophe reached after `stimuli`
    // inputs. With catastropheTimeWeight = 0 this is the flat
    // depositCatastrophe again.
    double catastropheDeposit(std::size_t stimuli) const
    {
        const std::size_t way = std::min(stimuli, catastropheTimeCap);
        return depositCatastrophe * (1.0 + catastropheTimeWeight * static_cast<double>(way));
    }

    // GLM-5.3-Flash: the deposit for certainly reaching a MILESTONE
    // transition. Rank 1 sits just under the ant's deposit for a target
    // (depositTarget = 2.0): a milestone is not the campaign's purpose -- that
    // is the target marking -- but reaching one is a success worth advertising
    // almost as loudly. The rank multiplies: a rank-3 milestone counts three
    // times as much. The way-in is NOT priced here (unlike catastrophes): a
    // success is a success, however long the way to it was, and a deposit
    // that grew with the way in would make deep milestones paradoxically more
    // attractive than shallow ones of the same rank. tauMax remains the
    // ceiling.
    double depositMilestone = 1.5;

    double milestoneDeposit(std::uint32_t rank) const
    {
        return depositMilestone * static_cast<double>(rank);
    }

    // GLM-5.3-Flash: the deposit for the off-target region (doku section 12
    // item 5). States from which no target marking is reachable form a further
    // repellent region: whatever goes in there can never come out to a
    // legitimate end, so a run that wanders in has to be restarted. Unlike
    // the catastrophe repel (learned from events, subject to evaporation) the
    // region is STATIC knowledge about the explored model: the colony SETS
    // this amount on every edge into the region each time the graph grows,
    // it never accumulates and never evaporates, and it is deliberately
    // modest (half a milestone deposit) so uncovered behaviour inside the
    // region can still win when the campaign needs it. Three kinds of states
    // are excused: states the board is still SEEKING (an error marking, a
    // deadlock, a livelock -- the campaign goes there on purpose), and states
    // that can still reach an unexpanded or incomplete state (a target marking
    // might lie beyond what is not known yet). 0 switches the region off.
    // DeepSeek V4.1 Flash: renamed to `off-target` in journal §36; the value,
    // the computation and every consumer are unchanged.
    double offTargetRepel = 1.0;

    double pEnvironment = 0.5;           // chance of an environment move when both kinds are possible
    std::function<double(EdgeId)> environmentWeight;  // e.g. observed frequencies; empty: uniform

    // GLM-5.3-Flash: the T-suffix layer (doku section 16). With N > 0, every
    // marking carries a T-suffix -- the mini-hashes of the run trace's last N
    // steps (a suffix cascade; engine/TSuffix.h) -- and the (marking, T-suffix)
    // pairs become a second, finer basis for pheromone generation beside the
    // edge channels: the session's milestone and catastrophe deposits also
    // land in a per-pair store, and ants and suggester weigh an edge under
    // the pair of the arrival context it would create. A catastrophe suffered
    // via one route no longer condemns the same marking reached via another.
    // 0 switches the layer off (the default, so the pinned pheromone amounts
    // keep their exact values).
    std::size_t tsuffixLength = 0;

    // DeepSeek V4.1 Flash (T3, v0.3.1): the P-tail layer. Instead of storing
    // and matching only the complete N-step suffix, a P-tail stores every
    // suffix length 1..N under its own key and the lookup takes the strongest
    // matching one. A lesson therefore transfers to an arrival that shares
    // only the last one or two steps, not just to one that repeats the whole
    // window. The trace is the same bounded cascade as the T-suffix; only the
    // store and the lookup differ. 0 switches the layer off. Mutually
    // exclusive with tsuffixLength, which the command line enforces.
    std::size_t ptailLength = 0;

    // DeepSeek V4.1 Flash (T23, 26 December 2026): the property suffix
    // (--suffix-kind property). It keys the pair layer on the normalized
    // stable residual tuple instead of the trace cascade. Trace is the
    // default; property mode ignores tsuffixLength/ptailLength (the CLI
    // refuses combining them), enables the pair layer on its own, and keeps
    // its entries in a separate store so a trace-mode run is unchanged.
    SuffixKind suffixKind = SuffixKind::Trace;

    // The trace pair layer (T-suffix/P-tail) is the historical layer and uses
    // a TraceCascade key; the property pair layer uses residual tuples.
    bool tracePairLayerOn() const
    {
        return suffixKind == SuffixKind::Trace && (tsuffixLength > 0 || ptailLength > 0);
    }
    bool propertyPairLayerOn() const { return suffixKind == SuffixKind::Property; }
    bool pairLayerOn() const { return tracePairLayerOn() || propertyPairLayerOn(); }

    // DeepSeek V4.1 Flash (T19, v0.3.8): ants as temporally aware predictors.
    // When true and the model declares temporal properties, each ant carries
    // one TemporalResidual per property along its virtual walk over the exact
    // reachability-graph markings. A definite violated require/forbid deposits
    // repel (depositCatastrophe) and ends that ant; a definite satisfied
    // require, forbid or seek deposits attract (depositTarget). The residual
    // is carried but is not yet a pheromone memory key (item 1 of the
    // suggestion). False is the ants-without-monitor control of the first
    // experiment. Off means no temporal verdict is computed by the ants.
    bool temporalMonitor = true;

    // DeepSeek V4.1 Flash (T20 lane C, --property-coverage): record per-run
    // residual coverage and use the count of (edge, normalized residual
    // tuple) pairs instead of edge visits in the Scratch/Persistent
    // count-based novelty. Off keeps the historical edge term.
    bool propertyCoverage = false;

    // DeepSeek V4.1 Flash (T2, v0.3.1): the transitions whose incoming edge
    // channels are watched for saturation. The command line fills this from
    // --edge-channel-saturation-detection; the report names the transitions.
    std::vector<TransitionIndex> saturationWatch;

    TargetPolicies targets;              // deadlock / livelock policies (error markings come from the model)
};

struct AntStats {
    std::uint64_t iterations = 0;
    std::uint64_t ants = 0;
    std::uint64_t died = 0;              // met a catastrophe
    std::uint64_t foundTarget = 0;
    std::uint64_t foundUnexplored = 0;
    std::uint64_t exhausted = 0;         // ran out of steps, expansion budget or edges
    // DeepSeek V4.1 Flash (T2, v0.3.3): PACS and GACS activity, so a campaign
    // can say whether the variant actually did anything on this model.
    std::uint64_t populationReplacements = 0;
    std::uint64_t smoothingEvents = 0;
    std::uint64_t lookaheadChecks = 0;
    // DeepSeek V4.1 Flash (T12, v0.3.4): input traversals that ran the
    // Scratch/Persistent local update (the ant's virtual visits).
    std::uint64_t localUpdates = 0;
    // DeepSeek V4.1 Flash (T9, v0.3.5): candidate input edges penalised by
    // the recent-edge memory, and candidates let through by aspiration.
    std::uint64_t tabuPenalties = 0;
    std::uint64_t tabuAspirations = 0;
    // DeepSeek V4.1 Flash (T19, v0.3.8): definite temporal verdicts the ants
    // met along their virtual walks, and residuals that hit the growth cap.
    std::uint64_t temporalSatisfied = 0;
    std::uint64_t temporalViolated = 0;
    std::uint64_t temporalResidualCaps = 0;
};

class AntColony {
public:
    static constexpr unsigned kMinBackpropDepth = 5;

    AntColony(ReachabilityGraph &rg, const CoverageDb &db, AntConfig config = {});

    // Certain terminal cycles of a static analysis become livelock targets.
    void setLivelockFindings(const std::vector<LivelockFinding> &findings);

    // One iteration: antsPerIteration ants start from `starts` (e.g. the
    // tracker's belief). With evaporate (the default) both channels then
    // evaporate and saturated edges lose their attraction; with it false the
    // ants walk but nothing ages -- the caller ages the pheromone at its own
    // boundary with age() (DeepSeek V4.1 Flash: evaporation between runs,
    // doku section 27). With no starting states it only ages the pheromone.
    void iterate(const std::vector<StateId> &starts, bool evaporate = true);

    // DeepSeek V4.1 Flash: ONE evaporation step of both channels and of the
    // (marking, T-suffix) pair store, plus the saturation rule. Session calls
    // it once per run when evaporation happens between runs instead of at
    // every suggestion. With `spareMatureTargets` the evaporation is skipped
    // for deposits that lead into a state the TargetBoard classifies as
    // Forbidden -- a target, error, deadlock or livelock whose phase is
    // Satisfied (its visited-N criterion is reached). Such a state's incoming
    // edge channels keep their pheromone and its pair entries are not aged;
    // the saturation rule still wipes the attract of a saturated edge. This
    // is the merge-time exception for matured findings
    // (--evaporate-restored-pheromones); the default ages everything, exactly
    // as before.
    void age(bool spareMatureTargets = false);

    // Back-propagating deposits, for the ants and for callers with their own
    // knowledge (e.g. a catastrophe seen in a real run).
    void depositAttract(StateId at, double amount);
    void depositRepel(StateId at, double amount);

    // CoPilot: the trail rule this colony was built with, for the console and
    // JSON views. tauMin() is the MMAS floor; it is meaningless under the
    // classic rule, where the attract channel may reach zero.
    AntAlgorithm algorithm() const { return cfg_.algorithm; }
    double tauMin() const { return cfg_.tauMin(); }

    double attract(EdgeId e) const { return e < attract_.size() ? attract_[e] : 0.0; }
    double repel(EdgeId e) const { return e < repel_.size() ? repel_[e] : 0.0; }
    // GLM-5.3-Flash: the static off-target region (doku section 12 item 5). Set,
    // not accumulated; recomputed when the graph grows, by iterate().
    double region(EdgeId e) const { return e < region_.size() ? region_[e] : 0.0; }
    // DeepSeek V4.1 Flash (T12, v0.3.4): the virtual visits the current
    // Scratch/Persistent novelty sees; reset at the start of each iterate().
    std::uint32_t antVisits(EdgeId e) const
    {
        return e < antVisits_.size() ? antVisits_[e] : 0;
    }
    // DeepSeek V4.1 Flash (T9, v0.3.5): the tabu-adjusted input weight. With
    // the Tabu rule, an edge whose id occurs in the ant's recent list is
    // multiplied by tabuPenalty unless the aspiration criterion excuses it;
    // every other rule, and an edge not in the list, returns baseWeight.
    double tabuWeight(EdgeId e, double baseWeight, const std::vector<EdgeId> &recent) const;
    double tauMax() const { return cfg_.tauMax; }
    unsigned backpropDepth() const { return cfg_.backpropDepth; }

    // The weight an ant gives to taking input edge `e`.
    double inputWeight(EdgeId e) const;

    // GLM-5.3-Flash: the same weight under the (marking, T-suffix) pair layer
    // (doku section 16): the pair pheromone of the arrival context `trace`
    // extended by this edge's step rides on top of the edge channels. With
    // the trace layer off (including when the property suffix is selected)
    // this is inputWeight(e).
    double inputWeight(EdgeId e, const TraceCascade &trace) const;

    // DeepSeek V4.1 Flash (T23): the same weight under the property pair
    // layer. `context` is the residual context of the current departure
    // point; the arrival context observes the candidate edge's target
    // marking, and its normalized stable residual tuple keys the pair store.
    // With the property layer off this is inputWeight(e). Prelude/interlude
    // targets are observed too: the residual state advances on every visited
    // marking, including suppressed steps.
    double inputWeight(EdgeId e, const PropertyResidualContext &context) const;

    // DeepSeek V4.1 Flash (T20 lane C): record one definite real-run visit of
    // `e` arriving with the normalized residual tuple. Empty tuples carry no
    // nontrivial obligation and are ignored (the weight falls back to the
    // ordinary edge count, which is identical). The colony also counts its
    // own virtual visits per iteration; both maps are bounded.
    void notePropertyCoverageVisit(EdgeId e, const TemporalResidualTuple &residuals);
    std::uint64_t propertyCoverageVisits(EdgeId e, const TemporalResidualTuple &residuals) const;
    std::uint32_t propertyCoverageAntVisits(EdgeId e, const TemporalResidualTuple &residuals) const;
    bool propertyCoverageOn() const { return cfg_.propertyCoverage; }
    // Upper bound on distinct (edge, residual tuple) keys in each coverage map.
    static constexpr std::size_t kMaxPropertyCoveragePairs = 65536;

    // GLM-5.3-Flash: the pair store (doku section 16). Deposits are flat at
    // the arrival pair -- no back-propagation, the edge channels still do the
    // propagating -- and capped at tauMax like every deposit. With the trace
    // layer off (including under --suffix-kind property) they do nothing.
    void depositPairAttract(StateId at, const TraceCascade &arrival, double amount);
    void depositPairRepel(StateId at, const TraceCascade &arrival, double amount);
    double pairAttract(StateId at, const TraceCascade &arrival) const;
    double pairRepel(StateId at, const TraceCascade &arrival) const;

    // DeepSeek V4.1 Flash (T23): the property pair store. Same flat deposit
    // and [0, tauMax] cap as the trace store; keys are (state, normalized
    // stable residual tuple). A no-op when suffixKind is not Property. The
    // context overloads derive the tuple from the context's current residuals
    // (the caller has observed the arrival marking); the tuple overloads take
    // normalizeResidualTuple() output directly. Empty tuples are valid keys
    // and reduce the key to the marking.
    void depositPairAttract(StateId at, const PropertyResidualContext &context, double amount);
    void depositPairRepel(StateId at, const PropertyResidualContext &context, double amount);
    double pairAttract(StateId at, const PropertyResidualContext &context) const;
    double pairRepel(StateId at, const PropertyResidualContext &context) const;
    void depositPropertyPairAttract(StateId at, const TemporalResidualTuple &residuals, double amount);
    void depositPropertyPairRepel(StateId at, const TemporalResidualTuple &residuals, double amount);
    double propertyPairAttract(StateId at, const TemporalResidualTuple &residuals) const;
    double propertyPairRepel(StateId at, const TemporalResidualTuple &residuals) const;
    std::size_t tsuffixLength() const { return cfg_.tsuffixLength; }
    std::size_t ptailLength() const { return cfg_.ptailLength; }
    SuffixKind suffixKind() const { return cfg_.suffixKind; }
    // DeepSeek V4.1 Flash (T23): the aligned initial residuals (invalid
    // placeholders for invalid formulas), so the Session can start each run's
    // property residual context from the same parse the ants use.
    const std::vector<TemporalResidual> &propertyInitialResiduals() const
    {
        return propertyInitials_;
    }
    bool tracePairLayerOn() const { return cfg_.tracePairLayerOn(); }
    bool propertyPairLayerOn() const { return cfg_.propertyPairLayerOn(); }
    // DeepSeek V4.1 Flash (T3): the trace length the live run and the ants
    // keep. Both layers use the same bounded cascade; only the store differs.
    std::size_t traceLength() const
    {
        // DeepSeek V4.1 Flash (T23): the property suffix ignores the trace
        // lengths; only the historical trace pair layer keeps a cascade.
        if (!cfg_.tracePairLayerOn())
            return 0;
        return cfg_.ptailLength > 0 ? cfg_.ptailLength : cfg_.tsuffixLength;
    }
    bool pairLayerOn() const { return cfg_.pairLayerOn(); }
    std::size_t pairCount() const { return pairs_.size() + propertyPairs_.size(); }

    // DeepSeek V4.1 Flash: erase the teaching a transition carries (v0.2.5).
    // The edge channels of every edge this transition fires are zeroed, and
    // the (marking, T-suffix) pair entries whose most recent step is this
    // transition are dropped. The graph, the coverage and the static region
    // are untouched: this removes a lesson, not a test result. Used after a
    // bug fix, when an old campaign's pheromone has been merged but the path
    // to the fixed site must be re-learned rather than trusted.
    struct EraseResult {
        std::size_t edges = 0;  // edge-channel entries that carried pheromone
        std::size_t pairs = 0;  // pair entries dropped
    };
    EraseResult eraseTransition(TransitionIndex t);

    // DeepSeek V4.1 Flash: the pair store as readable rows, for the pheromone dump
    // (--dump-pheromone, doku section 21). Sorted by (state, list), so the
    // file does not depend on the hash order. `tsuffix` is the key in full; only
    // the first tsuffixLength() elements are meaningful. Property rows set
    // `kind` to Property, leave the trace fields zero, and carry `residuals`.
    struct PairEntry {
        SuffixKind kind = SuffixKind::Trace;
        StateId state = kNoState;
        std::size_t length = 0;
        std::array<std::uint32_t, kMaxTSuffix> tsuffix{};
        TemporalResidualTuple residuals;
        double attract = 0.0;
        double repel = 0.0;
    };
    std::vector<PairEntry> pairEntries() const;

    // DeepSeek V4.1 Flash (T2, v0.3.1): what the watched edge channels did.
    // `attractCapped` and `repelCapped` count edges on which a deposit
    // reached tauMax at least once; `bothCapped` is the diagnostic for the
    // conflict in which a sought target's attract and a catastrophe's repel
    // saturate the same edge. The maxima are the current channel values.
    struct SaturationRow {
        TransitionIndex transition = kNoTransition;
        std::size_t edges = 0;
        std::size_t attractCapped = 0;
        std::size_t repelCapped = 0;
        std::size_t bothCapped = 0;
        double maxAttract = 0.0;
        double maxRepel = 0.0;
    };
    std::vector<SaturationRow> saturationReport() const;

    const AntStats &stats() const { return stats_; }
    const TargetBoard &targets() const { return board_; }

    // GLM-5.3-Flash: the configuration this colony was built with (read-only).
    // Tests use it to verify what the session wired into it (e.g. the
    // environment feed, doku section 12 item 3).
    const AntConfig &config() const { return cfg_; }

private:
    // DeepSeek V4.1 Flash (T2, v0.3.3): one elite PACS walk. The score is the
    // sum of the arrival rewards the walk earned; the path is the sequence of
    // edges, not markings, because the population bonus is per edge.
    struct EliteWalk {
        std::vector<EdgeId> edges;
        double score = 0.0;
    };
    // GLM-5.3-Flash: one (marking, T-suffix) pair (doku section 16). The key
    // carries the whole raw element array; entries at or beyond the configured
    // length stay kTraceSeed, so the key is determined by the length alone.
    struct PairKey {
        PairKey(StateId s, std::size_t n, const std::array<std::uint32_t, kMaxTSuffix> &elements)
            : state(s), length(n), tsuffix(elements)
        {
            // A shorter suffix is padded with the empty-suffix seed, so a
            // P-tail entry at length k is not accidentally the full key.
            if (length < kMaxTSuffix)
                std::fill(tsuffix.begin() + static_cast<std::ptrdiff_t>(length), tsuffix.end(), kTraceSeed);
        }
        StateId state;
        std::size_t length;  // meaningful elements of tsuffix; a P-tail stores 1..N
        std::array<std::uint32_t, kMaxTSuffix> tsuffix;
        bool operator==(const PairKey &o) const
        {
            return state == o.state && length == o.length && tsuffix == o.tsuffix;
        }
    };
    struct PairKeyHash {
        std::size_t operator()(const PairKey &k) const
        {
            // Order-independent fold over the key's words; no std::hash.
            std::uint64_t h = k.state ^ (static_cast<std::uint64_t>(k.length) << 32);
            for (const std::uint32_t w : k.tsuffix) {
                h ^= w;
                h *= 0x9E3779B97F4A7C15ull;  // golden ratio, 64-bit
                h ^= h >> 29;
            }
            return static_cast<std::size_t>(h);
        }
    };
    // DeepSeek V4.1 Flash (T23): property pair key. The residual tuple is
    // already normalized (stable ids, declared property indices), so it is
    // independent of interning and survives replay/rebuild.
    struct PropertyPairKey {
        StateId state = kNoState;
        TemporalResidualTuple residuals;

        bool operator==(const PropertyPairKey &other) const
        {
            return state == other.state && residuals == other.residuals;
        }
    };
    struct PropertyPairKeyHash {
        std::size_t operator()(const PropertyPairKey &key) const
        {
            // FNV-1a over a deterministic encoding; no std::hash and no
            // interning index, so two processes hash the same key alike.
            std::uint64_t h = 1469598103934665603ull;
            const auto feed = [&](unsigned char b) {
                h ^= b;
                h *= 1099511628211ull;
            };
            for (unsigned shift = 0; shift < 64; shift += 8)
                feed(static_cast<unsigned char>((static_cast<std::uint64_t>(key.state) >> shift) & 0xFFu));
            for (const TemporalResidualEntry &entry : key.residuals) {
                feed(0xFFu);
                for (unsigned shift = 0; shift < 64; shift += 8)
                    feed(static_cast<unsigned char>(
                        (static_cast<std::uint64_t>(entry.propertyIndex) >> shift) & 0xFFu));
                feed(0xFEu);
                for (const char c : entry.id)
                    feed(static_cast<unsigned char>(c));
            }
            return static_cast<std::size_t>(h);
        }
    };
    struct PairPheromone {
        float attract = 0.0f;
        float repel = 0.0f;
    };
    // DeepSeek V4.1 Flash (T20 lane C): count key for the optional
    // (edge, residual tuple) novelty. Same deterministic encoding as the
    // property pair key, with the edge replacing the marking.
    struct CoveragePairKey {
        EdgeId edge = kNoEdge;
        TemporalResidualTuple residuals;
        bool operator==(const CoveragePairKey &other) const
        {
            return edge == other.edge && residuals == other.residuals;
        }
    };
    struct CoveragePairKeyHash {
        std::size_t operator()(const CoveragePairKey &key) const
        {
            std::uint64_t h = 1469598103934665603ull;
            const auto feed = [&](unsigned char b) {
                h ^= b;
                h *= 1099511628211ull;
            };
            for (unsigned shift = 0; shift < 64; shift += 8)
                feed(static_cast<unsigned char>((static_cast<std::uint64_t>(key.edge) >> shift) & 0xFFu));
            for (const TemporalResidualEntry &entry : key.residuals) {
                feed(0xFFu);
                for (unsigned shift = 0; shift < 64; shift += 8)
                    feed(static_cast<unsigned char>(
                        (static_cast<std::uint64_t>(entry.propertyIndex) >> shift) & 0xFFu));
                feed(0xFEu);
                for (const char c : entry.id)
                    feed(static_cast<unsigned char>(c));
            }
            return static_cast<std::size_t>(h);
        }
    };

    // CoPilot: `attractive` selects the MMAS floor for an attractive deposit;
    // a repellent deposit is always bounded by [0, tauMax].
    void deposit(StateId at, double amount, std::vector<float> &channel, bool attractive);

    // DeepSeek V4.1 Flash: whether this edge may carry pheromone (doku section
    // 45). A prelude or interlude transition is transparent: ants walk it,
    // but no deposit lands on it and its step does not extend the T-suffix.
    bool pheromoneEdge(EdgeId e) const;
    void ensure();
    void refreshOffTargetRegionIfGrown();  // GLM-5.3-Flash: doku section 12 item 5
    void runAnt(StateId start);
    bool arrive(StateId s, double *reward = nullptr);
    EdgeId choose(StateId at, const TraceCascade &trace, const PropertyResidualContext *propertyContext,
                  const std::vector<EdgeId> &recent);
    void localUpdate(EdgeId e, const TemporalResidualTuple *arrivalResiduals = nullptr);
    bool tabuAspires(EdgeId e) const;
    double weight(EdgeId e, double extraAttract, double extraRepel,
                  const TemporalResidualTuple *arrivalResiduals = nullptr) const;
    std::uint32_t edgeStepHash(EdgeId e) const;
    double uniform01();

    // DeepSeek V4.1 Flash (T2, v0.3.3): PACS population management, the GACS
    // adaptive weight and stagnation rule, and the T3 forward view.
    double populationBonus(EdgeId e) const;
    void considerElite(const std::vector<EdgeId> &edges, double score);
    void rebuildPopulationBonus();
    double adaptiveOmega() const;
    void maybeSmoothForStagnation();
    double choiceWeight(EdgeId e, const TraceCascade &trace,
                        const PropertyResidualContext *propertyContext);
    void forwardView(StateId start, bool &good, bool &bad);

    // DeepSeek V4.1 Flash (T19, v0.3.8): the parsed temporal properties the
    // ants carry as residuals. Each ant copies the initial residual state;
    // the copy shares the canonical residual node pool with its template.
    struct TemporalPropertyResidual {
        std::string name;
        TemporalKind kind = TemporalKind::Require;
        TemporalResidual initial;
    };
    std::vector<TemporalPropertyResidual> temporalProps_;
    // DeepSeek V4.1 Flash (T23): aligned initial residuals for the property
    // suffix; parsed when the monitor is on OR the property pair layer is on.
    std::vector<TemporalResidual> propertyInitials_;

    ReachabilityGraph &rg_;
    const CoverageDb &db_;
    AntConfig cfg_;
    TargetBoard board_;
    ReverseIndex reverse_;
    std::mt19937_64 rng_;

    std::vector<float> attract_;
    std::vector<float> repel_;
    // DeepSeek V4.1 Flash (T2): per-edge watch/saturation bits. Bit 0 says
    // the edge's transition is watched; bits 1 and 2 say an attract or repel
    // deposit reached the cap at least once.
    std::vector<unsigned char> satFlags_;
    std::vector<unsigned char> satWatched_;  // per transition, 1 when watched
    std::vector<float> region_;         // GLM-5.3-Flash: the static off-target region
    std::vector<std::uint32_t> antVisits_;  // DeepSeek V4.1 Flash (T12): n_ant(e), reset per iteration
    // DeepSeek V4.1 Flash (T20 lane C): real-run and per-iteration virtual
    // visit counts keyed by (edge, normalized residual tuple).
    std::unordered_map<CoveragePairKey, std::uint64_t, CoveragePairKeyHash> propertyCoverageVisits_;
    std::unordered_map<CoveragePairKey, std::uint32_t, CoveragePairKeyHash> propertyCoverageAntVisits_;
    std::size_t regionStatesSeen_ = 0;  // graph size at the last region refresh
    std::size_t regionEdgesSeen_ = 0;
    std::size_t expansionsLeft_ = 0;
    std::unordered_map<PairKey, PairPheromone, PairKeyHash> pairs_;  // GLM-5.3-Flash
    std::unordered_map<PropertyPairKey, PairPheromone, PropertyPairKeyHash> propertyPairs_;  // T23
    std::vector<std::uint32_t> stepHashes_;  // GLM-5.3-Flash: per transition, see ensure()
    AntStats stats_;

    // DeepSeek V4.1 Flash (T2, v0.3.3): PACS and GACS state.
    std::vector<EliteWalk> population_;
    std::vector<float> populationBonus_;
    double iterationScore_ = 0.0;
    double bestIterationScore_ = 0.0;
    std::size_t stagnantIterations_ = 0;
    // DeepSeek V4.1 Flash (T3, v0.3.3): a per-call visited set for the
    // bounded forward view, stamped by lookEpoch_ instead of cleared.
    std::vector<std::uint32_t> lookSeen_;
    std::uint32_t lookEpoch_ = 0;
    std::vector<StateId> lookQueue_;
};

}  // namespace pn
