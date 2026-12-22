#include "engine/TemporalMonitor.h"

#include "engine/CoverageDb.h"

#include <algorithm>
#include <limits>

namespace pn {

TemporalMonitor::TemporalMonitor(const Net &net, const ReachabilityGraph &rg)
    : net_(net), rg_(rg), active_(!net.properties.empty())
{
    formulas_.reserve(net.properties.size());
    results_.reserve(net.properties.size());
    for (const TemporalProperty &p : net.properties) {
        TemporalFormula formula;
        std::string canonical;
        std::string error;
        if (!parseTemporalFormula(net, p.formula, formula, canonical, error))
            formula = TemporalFormula{};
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

void TemporalMonitor::beginRun(const std::vector<StateId> &belief)
{
    trace_.clear();
    steps_ = 0;
    for (TemporalResult &r : results_) {
        r.status = TemporalStatus::Pending;
        r.step = 0;
    }
    if (active_)
        trace_.push_back(valuation(belief));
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
