/*
  eggembt run t-trace-deep-route.json --agent "./t-trace-deep-route-agent" --tlist 2
 */

#include "engine/AgentServer.h"
#include "engine/SutPlugin.h"
#include "io/Transports.h"

#include <chrono>
#include <cstdint>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace {

using namespace pn;

enum class State {
    Start,
    RouteB1,
    RouteB2,
    RouteBReady,
    Hub,
    Fault,
    Done
};

class DeepRouteSut final : public ISutPlugin {
public:
    PluginCapabilities capabilities() const override
    {
        return {false, false, 10}; // No post-mortem support.
    }

    bool startRun(const std::string& initialMarking,
                  const PluginRunOptions& options,
                  EventQueue& events,
                  std::string* error) override
    {
        halt();

        if (initialMarking != "start") {
            if (error)
                *error = "unsupported initial marking: " + initialMarking;
            return false;
        }

        {
            const std::lock_guard<std::mutex> lock(mutex_);
            state_ = State::Start;
            events_ = &events;
            quiescenceMs_ = options.quiescenceTimeoutMs;
            runStart_ = Clock::now();
            lastActivity_ = runStart_;
            quiescentSent_ = false;
            stopping_ = false;
        }

        worker_ = std::thread([this] { watchQuiescence(); });
        return true;
    }

    bool stimulate(const std::string& label, std::string* error) override
    {
        const std::lock_guard<std::mutex> lock(mutex_);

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

        // All transitions in this model are controllable. There are no
        // autonomous outputs, so acknowledge the accepted input only.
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

    bool advance(const std::string& label)
    {
        switch (state_) {
        case State::Start:
            if (label == "route.a") {
                state_ = State::Hub;
                return true;
            }
            if (label == "route.b") {
                state_ = State::RouteB1;
                return true;
            }
            break;

        case State::RouteB1:
            if (label == "route.b.deep.step1") {
                state_ = State::RouteB2;
                return true;
            }
            break;

        case State::RouteB2:
            if (label == "route.b.deep.step2") {
                state_ = State::RouteBReady;
                return true;
            }
            break;

        case State::RouteBReady:
            if (label == "route.b.arrive") {
                state_ = State::Hub;
                return true;
            }
            break;

        case State::Hub:
            if (label == "operation.execute") {
                state_ = State::Fault;
                return true;
            }
            if (label == "operation.finish") {
                state_ = State::Done;
                return true;
            }
            break;

        case State::Fault:
        case State::Done:
            // These are terminal states in this example.
            break;
        }

        return false;
    }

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

    void watchQuiescence()
    {
        std::unique_lock<std::mutex> lock(mutex_);

        while (!stopping_) {
            const auto quietFor =
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    Clock::now() - lastActivity_)
                    .count();

            if (events_ && quiescenceMs_ > 0 &&
                quietFor >= quiescenceMs_ && !quiescentSent_) {
                quiescentSent_ = true;
                events_->push(SutEvent{EventKind::Quiescent, "", timestamp()});
            }

            condition_.wait_for(lock, std::chrono::milliseconds(5));
        }
    }

    void halt()
    {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            stopping_ = true;
        }

        condition_.notify_all();

        if (worker_.joinable())
            worker_.join();

        const std::lock_guard<std::mutex> lock(mutex_);
        events_ = nullptr;
    }

    State state_ = State::Start;
    EventQueue* events_ = nullptr;
    std::int64_t quiescenceMs_ = 500;
    Clock::time_point runStart_{};
    Clock::time_point lastActivity_{};
    bool quiescentSent_ = false;
    bool stopping_ = false;

    std::mutex mutex_;
    std::condition_variable condition_;
    std::thread worker_;
};

} // namespace

int main()
{
    DeepRouteSut sut;
    std::unique_ptr<ILineTransport> link;

#ifdef MBT_POSIX_IO
    link = std::make_unique<FdTransport>(0, 1, false);
#else
    link = std::make_unique<StreamTransport>(std::cin, std::cout);
#endif

    AgentServer server(sut, *link, "t-trace-deep-route-agent");
    server.start();

    while (!server.waitUntilFinished(std::chrono::milliseconds(200))) {
    }

    return 0;
}
