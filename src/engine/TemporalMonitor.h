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

#include <cstdint>
#include <string>
#include <vector>

namespace pn {

struct RunStep;

class TemporalMonitor {
public:
    TemporalMonitor(const Net &net, const ReachabilityGraph &rg);

    bool active() const { return active_; }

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

    const Net &net_;
    const ReachabilityGraph &rg_;
    std::vector<TemporalFormula> formulas_;
    std::vector<TemporalResult> results_;
    std::vector<TemporalValuation> trace_;
    std::uint32_t steps_ = 0;
    bool active_ = false;
};

}  // namespace pn
