// DeepSeek V4.1 Flash: the fork benchmark as a stand-alone runnable agent.
//
// contrib/t-suffix-fork.json is the same shape as the benchmark in
// tests/tst_pheromone.cpp: a five-step corridor leads to a fork.  The
// one-step branch, 'mine', kills this SUT; the two-step branch, safe1 then
// safe2, reaches the same inner place alive.  Behind it lies a ring of 200
// places with a jump of 9.  Every run starts in the corridor, so every run
// meets the fork again with the same pheromone memory.
//
// The constants here mirror the model.  Run it with
//
//   eggembt campaign contrib/t-suffix-fork.json \
//       --agent build/t-suffix-fork-agent \
//       --max-runs 6 --max-events 200 --crash-attempts 2 \
//       --goal-priority coverage --poll 1 --quiescence 40 \
//       --seed 1 --ant-seed 1 --tsuffix 0
//
// and again with --tsuffix 4.  The first campaign crashes five times, keeps
// one long run, and covers 201 of 410 edges; the second crashes three times,
// keeps two long runs, and covers all 410.  The crash is implicit: the model
// does not predict it, so the colony first seeks the reproduction and only
// the (marking, T-suffix) pair can hold the catastrophe lesson against the
// attract of the sought crash.  The edge channel alone is saturated.
//
// The SUT is synchronous: stimulate() applies the input, pushes the events,
// and returns.  There are no autonomous outputs, so no quiescence watcher is
// needed.  The agent is built by CMake and exercised by cli_test.sh.

#include "engine/AgentServer.h"
#include "engine/SutPlugin.h"
#include "io/Transports.h"

#include <chrono>
#include <cstdint>
#include <iostream>
#include <memory>
#include <string>

namespace {

using namespace pn;

constexpr int kCorridor = 5;
constexpr int kRegion = 200;
constexpr int kSkip = 9;

enum class State {
    Corridor,
    Fork,
    SafeWay,
    Inner,
    Region,
    Fault
};

class ForkSut final : public ISutPlugin {
public:
    PluginCapabilities capabilities() const override
    {
        return {false, true, 10}; // The shortcut crashes the SUT.
    }

    bool startRun(const std::string &initialMarking, const PluginRunOptions &,
                  EventQueue &events, std::string *error) override
    {
        if (initialMarking != "start") {
            if (error)
                *error = "unsupported initial marking: " + initialMarking;
            return false;
        }
        state_ = State::Corridor;
        corridor_ = 0;
        region_ = 0;
        events_ = &events;
        return true;
    }

    bool stimulate(const std::string &label, std::string *error) override
    {
        if (!events_) {
            if (error)
                *error = "no active run";
            return false;
        }
        if (!advance(label)) {
            if (error)
                *error = "input is not valid in the current SUT state: " + label;
            return false;
        }
        // All transitions in this model are controllable; there are no
        // autonomous outputs, so acknowledge the accepted input only.
        if (label == "mine") {
            // The crash happens after the acknowledgement, like a real SUT
            // that dies while handling the stimulus. The acknowledgement and
            // the death travel as one batch: if the tracker saw the
            // acknowledgement alone, it could send the next input into a SUT
            // that is already dying -- the model still expects one.
            state_ = State::Fault;
            std::vector<SutEvent> batch;
            batch.push_back(makeEvent(EventKind::Stimulated, label));
            batch.push_back(makeEvent(EventKind::Died, "crashed while handling stimulus 'mine'"));
            events_->pushBatch(batch);
        } else {
            push(EventKind::Stimulated, label);
        }
        return true;
    }

    PostMortem postMortem(DumpMode) override
    {
        PostMortem result;
        result.ok = false;
        result.error = "this example SUT does not support post-mortem dumps";
        return result;
    }

    void stopRun(StopReason) override { events_ = nullptr; }

private:
    bool advance(const std::string &label)
    {
        switch (state_) {
        case State::Corridor:
            if (label == "corr" + std::to_string(corridor_)) {
                ++corridor_;
                if (corridor_ == kCorridor)
                    state_ = State::Fork;
                return true;
            }
            break;

        case State::Fork:
            if (label == "mine") {
                state_ = State::Fault;
                return true;
            }
            if (label == "safe1") {
                state_ = State::SafeWay;
                return true;
            }
            break;

        case State::SafeWay:
            if (label == "safe2") {
                state_ = State::Inner;
                return true;
            }
            break;

        case State::Inner:
            if (label == "in0") {
                state_ = State::Region;
                region_ = 0;
                return true;
            }
            if (label == "in1") {
                state_ = State::Region;
                region_ = 1;
                return true;
            }
            break;

        case State::Region: {
            // The region's moves are r<i>_ring and r<i>_skip; only the place
            // the SUT currently occupies accepts one.
            const std::size_t ring = label.rfind("_ring");
            const std::size_t skip = label.rfind("_skip");
            if (ring == std::string::npos && skip == std::string::npos)
                break;
            const std::size_t end = ring != std::string::npos ? ring : skip;
            if (label.compare(0, 1, "r") != 0 || end <= 1)
                break;
            int index = -1;
            try {
                index = std::stoi(label.substr(1, end - 1));
            } catch (...) {
                break;
            }
            if (index != region_)
                break;
            region_ = (region_ + (ring != std::string::npos ? 1 : kSkip)) % kRegion;
            return true;
        }

        case State::Fault:
            // The crash is terminal; the run ends on the Died event.
            break;
        }
        return false;
    }

    static SutEvent makeEvent(EventKind kind, const std::string &label)
    {
        const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now().time_since_epoch())
                             .count();
        return SutEvent{kind, label, now};
    }

    void push(EventKind kind, const std::string &label)
    {
        if (!events_)
            return;
        events_->push(makeEvent(kind, label));
    }

    State state_ = State::Corridor;
    int corridor_ = 0;
    int region_ = 0;
    EventQueue *events_ = nullptr;
};

} // namespace

int main()
{
    ForkSut sut;
    std::unique_ptr<ILineTransport> link;

#ifdef MBT_POSIX_IO
    link = std::make_unique<FdTransport>(0, 1, false);
#else
    link = std::make_unique<StreamTransport>(std::cin, std::cout);
#endif

    AgentServer server(sut, *link, "t-suffix-fork-agent");
    server.start();

    while (!server.waitUntilFinished(std::chrono::milliseconds(200))) {
    }

    return 0;
}
