/*

This is a self-contained SUT plugin for the repository’s C++
ISutPlugin/AgentServer interface. It models file ownership, grants
waiting locks when a file is released, and produces autonomous write
completions. A write has a 2% timeout chance; timeout leaves the locks
held and sets fs_hung, as in the specification.

Build it using the same include paths and engine/I/O library setup as
the repository’s ref-agent target, then run it as an agent, for
example: sh

mbt run file-server-locks.json --agent "./file-server-agent"

This is a model-conforming demonstration SUT, not a wrapper around a
real file server. Its autonomous outputs and timeout timing are
intentionally nondeterministic, so a campaign can explore different
interleavings.

 */

#include "engine/AgentServer.h"
#include "engine/SutPlugin.h"
#include "io/Transports.h"

#include <chrono>
#include <condition_variable>
#include <iostream>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace pn;

enum class ActorState {
    Idle,
    HoldsF1,
    HoldsF2,
    WaitsF2,
    WaitsF1,
    Writing,
    Finished,
    TimedOut
};

enum class Output {
    GrantAF2,
    GrantBF1,
    WriteA,
    WriteB,
    WriteA1,
    WriteB2,
    TimeoutA,
    TimeoutB
};

struct Choice {
    Output output;
    double weight;
};

class FileServerPlugin final : public ISutPlugin {
public:
    PluginCapabilities capabilities() const override
    {
        // This example does not produce snapshot or crash dumps.
        return {false, false, 10};
    }

    bool startRun(const std::string& initialMarking,
                  const PluginRunOptions& options,
                  EventQueue& events,
                  std::string* error) override
    {
        halt();

        if (initialMarking != "start") {
            if (error)
                *error = "the file-server SUT only supports initial marking \"start\"";
            return false;
        }

        {
            const std::lock_guard<std::mutex> lock(mutex_);
            a_ = ActorState::Idle;
            b_ = ActorState::Idle;
            f1Free_ = true;
            f2Free_ = true;
            fsHung_ = false;

            events_ = &events;
            quiescenceMs_ = options.quiescenceTimeoutMs;
            runStart_ = std::chrono::steady_clock::now();
            lastActivity_ = runStart_;
            quiescentSent_ = false;
            stopping_ = false;
        }

        worker_ = std::thread([this] { outputLoop(); });
        return true;
    }

    bool stimulate(const std::string& label, std::string* error) override
    {
        const std::lock_guard<std::mutex> lock(mutex_);

        bool accepted = false;

        if (label == "a.request.lock.f1" &&
            a_ == ActorState::Idle && f1Free_) {
            f1Free_ = false;
            a_ = ActorState::HoldsF1;
            accepted = true;
        } else if (label == "b.request.lock.f2" &&
                   b_ == ActorState::Idle && f2Free_) {
            f2Free_ = false;
            b_ = ActorState::HoldsF2;
            accepted = true;
        } else if (label == "a.request.lock.f2" &&
                   a_ == ActorState::HoldsF1) {
            a_ = ActorState::WaitsF2;
            accepted = true;
        } else if (label == "b.request.lock.f1" &&
                   b_ == ActorState::HoldsF2) {
            b_ = ActorState::WaitsF1;
            accepted = true;
        }

        if (!accepted) {
            if (error)
                *error = "input is not valid in the file-server's current state: " + label;
            return false;
        }

        // Acknowledge the controllable input after accepting it.
        push(EventKind::Stimulated, label);
        return true;
    }

    PostMortem postMortem(DumpMode) override
    {
        PostMortem result;
        result.ok = false;
        result.error = "this example SUT does not support post-mortem dumps";
        return result;
    }

    void stopRun(StopReason) override
    {
        halt();
    }

private:
    using Clock = std::chrono::steady_clock;

    std::int64_t timestamp() const
    {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   Clock::now() - runStart_)
            .count();
    }

    void push(EventKind kind, const std::string& label)
    {
        if (!events_)
            return;

        events_->push(SutEvent{kind, label, timestamp()});
        lastActivity_ = Clock::now();
        quiescentSent_ = false;
    }

    std::vector<Choice> enabledOutputs() const
    {
        std::vector<Choice> choices;

        if (a_ == ActorState::WaitsF2 && f2Free_)
            choices.push_back({Output::GrantAF2, 1.0});

        if (b_ == ActorState::WaitsF1 && f1Free_)
            choices.push_back({Output::GrantBF1, 1.0});

        // A client may write while holding its first lock, or after receiving
        // the second lock. A timeout is a rare alternative to a normal write.
        if (a_ == ActorState::HoldsF1)
            choices.push_back({Output::WriteA1, 1.0});

        if (b_ == ActorState::HoldsF2)
            choices.push_back({Output::WriteB2, 1.0});

        if (a_ == ActorState::Writing) {
            choices.push_back({Output::WriteA, 0.98});
            choices.push_back({Output::TimeoutA, 0.02});
        }

        if (b_ == ActorState::Writing) {
            choices.push_back({Output::WriteB, 0.98});
            choices.push_back({Output::TimeoutB, 0.02});
        }

        return choices;
    }

    void fire(Output output)
    {
        switch (output) {
        case Output::GrantAF2:
            f2Free_ = false;
            a_ = ActorState::Writing;
            push(EventKind::Observed, "lock.f2.granted.a");
            break;

        case Output::GrantBF1:
            f1Free_ = false;
            b_ = ActorState::Writing;
            push(EventKind::Observed, "lock.f1.granted.b");
            break;

        case Output::WriteA:
            a_ = ActorState::Finished;
            f1Free_ = true;
            f2Free_ = true;
            push(EventKind::Observed, "fs.write.complete.a");
            break;

        case Output::WriteB:
            b_ = ActorState::Finished;
            f1Free_ = true;
            f2Free_ = true;
            push(EventKind::Observed, "fs.write.complete.b");
            break;

        case Output::WriteA1:
            a_ = ActorState::Finished;
            f1Free_ = true;
            push(EventKind::Observed, "fs.write.f1.complete.a");
            break;

        case Output::WriteB2:
            b_ = ActorState::Finished;
            f2Free_ = true;
            push(EventKind::Observed, "fs.write.f2.complete.b");
            break;

        case Output::TimeoutA:
            a_ = ActorState::TimedOut;
            fsHung_ = true;
            // The specification does not release either lock on timeout.
            push(EventKind::Observed, "fs.write.timeout.a");
            break;

        case Output::TimeoutB:
            b_ = ActorState::TimedOut;
            fsHung_ = true;
            // The specification does not release either lock on timeout.
            push(EventKind::Observed, "fs.write.timeout.b");
            break;
        }
    }

    void outputLoop()
    {
        for (;;) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));

            std::unique_lock<std::mutex> lock(mutex_);
            if (stopping_ || !events_)
                return;

            auto choices = enabledOutputs();
            if (!choices.empty()) {
                std::vector<double> weights;
                weights.reserve(choices.size());
                for (const auto& choice : choices)
                    weights.push_back(choice.weight);

                std::discrete_distribution<std::size_t> pick(
                    weights.begin(), weights.end());
                fire(choices[pick(random_)].output);
                continue;
            }

            const auto quietFor =
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    Clock::now() - lastActivity_)
                    .count();

            if (quiescenceMs_ > 0 &&
                quietFor >= quiescenceMs_ &&
                !quiescentSent_) {
                quiescentSent_ = true;
                events_->push(SutEvent{EventKind::Quiescent, "", timestamp()});
            }
        }
    }

    void halt()
    {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            stopping_ = true;
        }

        if (worker_.joinable())
            worker_.join();

        const std::lock_guard<std::mutex> lock(mutex_);
        events_ = nullptr;
    }

    ActorState a_ = ActorState::Idle;
    ActorState b_ = ActorState::Idle;
    bool f1Free_ = true;
    bool f2Free_ = true;
    bool fsHung_ = false;

    EventQueue* events_ = nullptr;
    std::int64_t quiescenceMs_ = 500;
    Clock::time_point runStart_{};
    Clock::time_point lastActivity_{};
    bool quiescentSent_ = false;
    bool stopping_ = false;

    std::mutex mutex_;
    std::thread worker_;
    std::mt19937 random_{std::random_device{}()};
};

} // namespace

int main()
{
    FileServerPlugin sut;
    std::unique_ptr<ILineTransport> link;

#ifdef MBT_POSIX_IO
    link = std::make_unique<FdTransport>(0, 1, false);
#else
    link = std::make_unique<StreamTransport>(std::cin, std::cout);
#endif

    AgentServer server(sut, *link, "file-server-agent");
    server.start();

    while (!server.waitUntilFinished(std::chrono::milliseconds(200))) {
    }

    return 0;
}
