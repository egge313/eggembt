/*
eggembt run long-running.json --agent "./long-running-agent both-crashes"
eggembt run long-running.json --agent "./long-running-agent v1-fixed"
eggembt run long-running.json --agent "./long-running-agent both-fixed"
*/

#include "engine/AgentServer.h"
#include "engine/SutPlugin.h"
#include "io/Transports.h"

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace pn;

enum class FixLevel {
    BothCrashes,
    V1Fixed,
    BothFixed
};

class LongRunningSut final : public ISutPlugin {
public:
    explicit LongRunningSut(FixLevel fixes) : fixes_(fixes)
    {
        simulateCrashEnterV1_ =
            fixes_ != FixLevel::BothFixed &&
            fixes_ != FixLevel::V1Fixed;

        simulateCrashEnterV2_ =
            fixes_ == FixLevel::BothCrashes;
    }

    PluginCapabilities capabilities() const override
    {
        PluginCapabilities caps;
        caps.snapshot = true;
        caps.crash = true;
        caps.restartMs = 2000;
        return caps;
    }

    bool startRun(const std::string& initial,
                  const PluginRunOptions&,
                  EventQueue& events,
                  std::string* error) override
    {
        if (initial != "start") {
            if (error)
                *error = "unsupported initial marking: " + initial;
            return false;
        }

        died_ = false;
        events_ = &events;
        ++runNumber_;
        phase_ = "st_ingest";
        return true;
    }

    bool stimulate(const std::string& label, std::string* error) override
    {
        const std::lock_guard<std::mutex> lock(mutex_);

        if (died_)
            return false;

        if (!events_) {
            if (error)
                *error = "SUT has no active event queue";
            return false;
        }

        events_->push(SutEvent{EventKind::Stimulated, label, stamp()});

        if (label == "maintenance.deep_scan.start") {
            if (simulateCrashEnterV1_) {
                crash("v1 crash");
                return true;
            }
            phase_ = "st_scan1";
        } else if (label == "reconcile.start") {
            if (simulateCrashEnterV2_) {
                crash("v2 crash");
                return true;
            }
            phase_ = "st_recon1";
        } else if (label == "scan.complete") {
            phase_ = "fa";
        } else if (label == "reconcile.skip") {
            phase_ = "done";
        } else if (label == "reconcile.complete") {
            phase_ = "done";
        }

        return true;
    }

    void stopRun(StopReason) override
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        events_ = nullptr;
    }

    PostMortem postMortem(DumpMode mode) override
    {
        PostMortem result;
        result.ok = true;
        result.files = {"/tmp/long-running.snapshot"};
        result.stackText = "fix level=" +
                       std::string(fixName()) +
                       "; mode=" +
                       std::string(mode == DumpMode::Crash ? "crash" : "snapshot");
        return result;
    }

private:
    using Clock = std::chrono::steady_clock;

    std::int64_t stamp() const
    {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   Clock::now() - runStart_)
            .count();
    }

    void crash(const char* reason)
    {
        died_ = true;

        // crash() models a process that will be restarted by the next start_run.
        // Snapshot/crash post-mortems are handled by postMortem().
        events_->push(SutEvent{
            EventKind::Died,
            reason,
            stamp()
        });
    }

    const char* fixName() const
    {
        switch (fixes_) {
        case FixLevel::BothCrashes:
            return "both-crashes";
        case FixLevel::V1Fixed:
            return "v1-fixed";
        case FixLevel::BothFixed:
            return "both-fixed";
        }
        return "unknown";
    }

    FixLevel fixes_;
    bool simulateCrashEnterV1_;
    bool simulateCrashEnterV2_;

    bool died_ = false;
    int runNumber_ = 0;
    std::string phase_ = "st_ingest";
    EventQueue* events_ = nullptr;
    std::mutex mutex_;
    Clock::time_point runStart_ = Clock::now();
};

} // namespace

int main(int argc, char** argv)
{
    FixLevel fixes = FixLevel::BothFixed;

    if (argc > 1) {
        const std::string mode = argv[1];
        if (mode == "both-crashes")
            fixes = FixLevel::BothCrashes;
        else if (mode == "v1-fixed")
            fixes = FixLevel::V1Fixed;
        else if (mode == "both-fixed")
            fixes = FixLevel::BothFixed;
        else {
            std::cerr
                << "usage: " << argv[0]
                << " both-crashes|v1-fixed|both-fixed\n";
            return 2;
        }
    }

    LongRunningSut sut(fixes);

    std::unique_ptr<ILineTransport> link;
#ifdef MBT_POSIX_IO
    link = std::make_unique<FdTransport>(0, 1, false);
#else
    link = std::make_unique<StreamTransport>(std::cin, std::cout);
#endif

    AgentServer server(sut, *link, "long-running-agent");
    server.start();

    while (!server.waitUntilFinished(std::chrono::milliseconds(200))) {
    }

    return 0;
}
