// DeepSeek V4.1 Flash: the run-time monitor for temporal properties
// (v0.3.7, TODO.md item T17; journal.md section 35).
//
// The monitor follows one run's belief after every credited step and keeps
// the sequence of three-valued place valuations. After every observation it
// checks each still-pending property against the prefix; a definite verdict
// latches, so a satisfied goal or a violated obligation is reported at the
// step where it became certain.
#pragma once

#include "engine/ReachabilityGraph.h"
#include "model/Temporal.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace pn {

struct RunStep;

class TemporalMonitor {
public:
    TemporalMonitor(const Net &net, const ReachabilityGraph &rg,
                    bool propertyCoverage = false);

    bool active() const { return active_; }
    bool propertyCoverage() const { return coverage_; }

    // DeepSeek V4.1 Flash (T20 lane C / T24 C.a): bound on the persisted
    // distinct-residual set per property. Together with the residual pool cap
    // it keeps additive coverage data finite on long campaigns.
    static constexpr std::size_t kMaxCoverageResiduals = 4096;

    void beginRun(const std::vector<StateId> &belief);

    // Aligns the trace with the run's credited steps: position k is the
    // marking after k credited steps. Newly credited steps carry the exact
    // target marking they reached; the latest position then takes the
    // tracker's (possibly wider) current belief. A settle that did not
    // advance the step count refines that latest position instead.
    void observe(const std::vector<RunStep> &steps, const std::vector<StateId> &belief);

    struct Update {
        bool violated = false;
        std::string violatedName;
        std::string violatedFormula;
        std::vector<std::string> satisfied;
        std::vector<TemporalResult> results;
    };

    // Evaluates every still-pending property. `atEnd` true closes the finite
    // run (LTLf): unresolved formulas become Unfinished, while a definitely
    // false `require` or definitely true `forbid` is Violated.
    Update check(bool atEnd);

    const std::vector<TemporalResult> &results() const { return results_; }

private:
    TemporalValuation valuation(const std::vector<StateId> &belief) const;
    TemporalValuation valuationOfState(StateId s) const;
    void syncCoverage();
    void refreshCoverageResults();

    const Net &net_;
    const ReachabilityGraph &rg_;
    std::vector<TemporalFormula> formulas_;
    std::vector<TemporalResult> results_;
    std::vector<TemporalValuation> trace_;
    std::uint32_t steps_ = 0;
    bool active_ = false;

    // DeepSeek V4.1 Flash (T20 lane C): residual coverage tracking, active
    // only when --property-coverage is on. progression_[i] holds the residual
    // after consuming trace positions 0..k-1 at index k, so index 0 is the
    // initial residual. coverageConsumed_ counts trace positions already
    // consumed into every progression_ vector.
    bool coverage_ = false;
    std::vector<TemporalResidual> initials_;
    std::vector<TemporalFormula> antecedents_;
    std::vector<char> antecedentApplicable_;
    std::vector<std::vector<TemporalResidual>> progression_;
    std::size_t coverageConsumed_ = 0;
};

}  // namespace pn
