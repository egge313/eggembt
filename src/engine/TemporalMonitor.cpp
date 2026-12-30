#include "engine/TemporalMonitor.h"

#include "engine/CoverageDb.h"

#include <algorithm>
#include <limits>
#include <set>

namespace pn {

TemporalMonitor::TemporalMonitor(const Net &net, const ReachabilityGraph &rg,
                                 bool propertyCoverage)
    : net_(net), rg_(rg), active_(!net.properties.empty()),
      coverage_(propertyCoverage && !net.properties.empty())
{
    formulas_.reserve(net.properties.size());
    results_.reserve(net.properties.size());
    if (coverage_) {
        initials_.reserve(net.properties.size());
        antecedents_.reserve(net.properties.size());
        antecedentApplicable_.reserve(net.properties.size());
    }
    for (const TemporalProperty &p : net.properties) {
        TemporalFormula formula;
        std::string canonical;
        std::string error;
        if (!parseTemporalFormula(net, p.formula, formula, canonical, error))
            formula = TemporalFormula{};
        if (coverage_) {
            TemporalResidual initial;
            if (!formula.nodes.empty())
                initial = TemporalResidual(formula);
            TemporalFormula antecedent;
            const bool applicable = extractTemporalAntecedent(formula, antecedent);
            initials_.push_back(std::move(initial));
            antecedents_.push_back(applicable ? std::move(antecedent) : TemporalFormula{});
            antecedentApplicable_.push_back(applicable ? 1 : 0);
        }
        formulas_.push_back(std::move(formula));
        TemporalResult r;
        r.name = p.name;
        r.kind = p.kind;
        r.formula = canonical.empty() ? p.formula : canonical;
        r.status = TemporalStatus::Pending;
        results_.push_back(std::move(r));
    }
}

TemporalValuation TemporalMonitor::valuation(const std::vector<StateId> &belief) const
{
    TemporalValuation v;
    const std::size_t places = net_.places.size();
    v.minTokens.assign(places, 0);
    v.maxTokens.assign(places, 0);
    if (belief.empty()) {
        v.empty = true;
        return v;
    }
    v.empty = false;
    v.minTokens.assign(places, std::numeric_limits<TokenCount>::max());
    for (const StateId s : belief) {
        const TokenCount *tokens = rg_.tokens(s);
        if (!tokens)
            continue;
        for (std::size_t p = 0; p < places; ++p) {
            v.minTokens[p] = std::min(v.minTokens[p], tokens[p]);
            v.maxTokens[p] = std::max(v.maxTokens[p], tokens[p]);
        }
    }
    for (std::size_t p = 0; p < places; ++p)
        if (v.minTokens[p] == std::numeric_limits<TokenCount>::max())
            v.minTokens[p] = 0;
    return v;
}

TemporalValuation TemporalMonitor::valuationOfState(StateId s) const
{
    TemporalValuation v;
    const TokenCount *tokens = rg_.tokens(s);
    v.minTokens.assign(tokens, tokens + net_.places.size());
    v.maxTokens = v.minTokens;
    v.empty = false;
    return v;
}

void TemporalMonitor::syncCoverage()
{
    if (!coverage_)
        return;
    const auto resetProgression = [&] {
        progression_.clear();
        progression_.reserve(initials_.size());
        for (const TemporalResidual &initial : initials_)
            progression_.push_back(std::vector<TemporalResidual>{initial});
        coverageConsumed_ = 0;
    };
    if (progression_.size() != initials_.size())
        resetProgression();
    if (trace_.size() < coverageConsumed_)
        resetProgression();
    if (trace_.size() > coverageConsumed_) {
        for (std::size_t k = coverageConsumed_; k < trace_.size(); ++k) {
            for (std::size_t i = 0; i < progression_.size(); ++i) {
                TemporalResidual next = progression_[i].back();
                if (next.valid())
                    next.observe(trace_[k]);
                progression_[i].push_back(std::move(next));
            }
        }
        coverageConsumed_ = trace_.size();
    } else if (trace_.size() == coverageConsumed_ && coverageConsumed_ > 0) {
        // A same-step settle replaces the last trace position, so recompute
        // its residual from the cached prefix before it.
        for (std::size_t i = 0; i < progression_.size(); ++i) {
            std::vector<TemporalResidual> &states = progression_[i];
            if (states.size() < 2)
                continue;
            TemporalResidual next = states[states.size() - 2];
            if (next.valid())
                next.observe(trace_.back());
            states.back() = std::move(next);
        }
    }
}

void TemporalMonitor::refreshCoverageResults()
{
    if (!coverage_)
        return;
    // Bounded distinct-residual record per property. A formula's residual
    // pool has its own cap (Temporal.cpp); this cap also bounds the persisted
    // set when many different residuals appear over a long campaign.
    for (std::size_t i = 0; i < results_.size(); ++i) {
        TemporalResult &r = results_[i];
        r.coverageRecorded = true;
        r.antecedentApplicable = i < antecedentApplicable_.size() && antecedentApplicable_[i] != 0;
        const std::vector<TemporalResidual> &states =
            i < progression_.size() ? progression_[i] : std::vector<TemporalResidual>{};
        std::set<std::string> ids;
        TemporalVacuityTracker vacuity(i < initials_.size() ? initials_[i] : TemporalResidual{});
        for (std::size_t k = 0; k < states.size(); ++k) {
            // DeepSeek V4.1 Flash (T24 C.a): an invalid formula has no
            // residual; its placeholder is not a reached residual id.
            if (states[k].valid()) {
                const std::string id = states[k].stableId(net_);
                if (ids.size() < kMaxCoverageResiduals || ids.find(id) != ids.end())
                    ids.insert(id);
            }
            if (k > 0)
                vacuity.observe(states[k]);
        }
        r.residualsReached.assign(ids.begin(), ids.end());
        r.vacuous = vacuity.vacuous();
        bool triggered = false;
        if (r.antecedentApplicable && i < antecedents_.size()) {
            for (const TemporalValuation &value : trace_) {
                if (evaluateTemporalAntecedent(antecedents_[i], value) == TemporalTruth::True) {
                    triggered = true;
                    break;
                }
            }
        }
        r.antecedentTriggered = triggered;
    }
}

void TemporalMonitor::beginRun(const std::vector<StateId> &belief)
{
    trace_.clear();
    steps_ = 0;
    for (TemporalResult &r : results_) {
        r.status = TemporalStatus::Pending;
        r.step = 0;
        r.coverageRecorded = false;
        r.residualsReached.clear();
        r.vacuous = true;
        r.antecedentApplicable = false;
        r.antecedentTriggered = false;
    }
    if (coverage_) {
        progression_.clear();
        coverageConsumed_ = 0;
    }
    if (active_)
        trace_.push_back(valuation(belief));
    if (coverage_) {
        syncCoverage();
        refreshCoverageResults();
    }
}

void TemporalMonitor::observe(const std::vector<RunStep> &steps, const std::vector<StateId> &belief)
{
    if (!active_)
        return;
    if (trace_.empty())
        trace_.push_back(valuation(belief));
    while (trace_.size() < steps.size() + 1) {
        // Position k is the target of credited step k (steps[k - 1]).
        const std::size_t k = trace_.size();
        trace_.push_back(valuationOfState(steps[k - 1].target));
    }
    trace_.resize(steps.size() + 1);
    trace_.back() = valuation(belief);
    steps_ = static_cast<std::uint32_t>(steps.size());
    if (coverage_) {
        syncCoverage();
        refreshCoverageResults();
    }
}

TemporalMonitor::Update TemporalMonitor::check(bool atEnd)
{
    Update u;
    if (!active_) {
        u.results = results_;
        return u;
    }
    if (trace_.empty())
        trace_.push_back(TemporalValuation{});
    if (coverage_) {
        syncCoverage();
        refreshCoverageResults();
    }
    for (std::size_t i = 0; i < results_.size(); ++i) {
        TemporalResult &r = results_[i];
        if (r.status != TemporalStatus::Pending)
            continue;
        const TemporalTruth truth = evaluateTemporal(formulas_[i], trace_, 0, atEnd);
        if (r.kind == TemporalKind::Seek) {
            if (truth == TemporalTruth::True) {
                r.status = TemporalStatus::Satisfied;
                r.step = steps_;
                u.satisfied.push_back(r.name);
                // A test goal that is definitely false early stays open: on
                // a finite trace only the end can rule it out, and then it is
                // reported as unfinished, never as an error.
            } else if (atEnd) {
                r.status = TemporalStatus::Unfinished;
                r.step = steps_;
            }
        } else {
            // `require` wants the formula to hold; `forbid` wants it not to.
            const bool want = r.kind == TemporalKind::Require;
            const bool satisfied = truth == (want ? TemporalTruth::True : TemporalTruth::False);
            const bool violated = truth == (want ? TemporalTruth::False : TemporalTruth::True);
            if (satisfied) {
                r.status = TemporalStatus::Satisfied;
                r.step = steps_;
                u.satisfied.push_back(r.name);
            } else if (violated) {
                r.status = TemporalStatus::Violated;
                r.step = steps_;
                if (!u.violated) {
                    u.violated = true;
                    u.violatedName = r.name;
                    u.violatedFormula = r.formula;
                }
            } else if (atEnd) {
                r.status = TemporalStatus::Unfinished;
                r.step = steps_;
            }
        }
    }
    u.results = results_;
    return u;
}

}  // namespace pn
