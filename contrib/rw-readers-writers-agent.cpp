// DeepSeek V4.1 Flash: the agent for rw-readers-writers.json (v0.2.6, TODO.md
// item 11). The model is a compact readers-writers lock: two writers and three
// readers request, are granted, and release. The same source builds one binary
// with two behaviours. `buggy` grants a queued writer while readers are active,
// which reaches the model's writer-and-reader-overlap error marking. `fixed`
// adds the missing readerActive_ == 0 guard, so the overlap is unreachable.

#include "engine/AgentServer.h"
#include "engine/SutPlugin.h"
#include "io/Transports.h"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace {

using namespace pn;

class ReadersWritersPlugin final : public ISutPlugin {
public:
    explicit ReadersWritersPlugin(bool buggy) : buggy_(buggy) {}

    PluginCapabilities capabilities() const override
    {
        PluginCapabilities caps;
        caps.restartMs = 10;  // the SUT restarts in-process, so this is nominal
        return caps;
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
            writerIdle_ = 2;
            writerQueued_ = 0;
            writerActive_ = 0;

            readerIdle_ = 3;
            readerQueued_ = 0;
            readerActive_ = 0;

            events_ = &events;
            quiescenceMs_ = options.quiescenceTimeoutMs;
            runStart_ = Clock::now();
            lastActivity_ = runStart_;
            quiescentSent_ = false;
            stopping_ = false;
        }

        worker_ = std::thread([this] { outputLoop(); });
        return true;
    }

    bool stimulate(const std::string& label, std::string* error) override
    {
        std::unique_lock<std::mutex> lock(mutex_);

        if (!events_) {
            if (error)
                *error = "no active run";
            return false;
        }

        if (label == "writer.request" && writerIdle_ > 0) {
            --writerIdle_;
            ++writerQueued_;
        } else if (label == "reader.request" && readerIdle_ > 0) {
            --readerIdle_;
            ++readerQueued_;
        } else if (label == "writer.release" && writerActive_ > 0) {
            --writerActive_;
            ++writerIdle_;
        } else if (label == "reader.release" && readerActive_ > 0) {
            --readerActive_;
            ++readerIdle_;
        } else {
            if (error)
                *error = "input is not valid in the current SUT state: " + label;
            return false;
        }

        // Acknowledge once the input has been accepted.
        push(EventKind::Stimulated, label);
        lock.unlock();
        condition_.notify_all();
        return true;
    }

    PostMortem postMortem(DumpMode) override
    {
        PostMortem result;
        result.ok = false;
        result.error = "this example agent does not support post-mortem dumps";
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

    bool grantWriter()
    {
        // BUG: the buggy version omits the check that no readers are active.
        const bool readersPermitWriter = buggy_ || readerActive_ == 0;

        if (writerQueued_ == 0 ||
            writerActive_ != 0 ||
            !readersPermitWriter) {
            return false;
        }

        --writerQueued_;
        ++writerActive_;
        push(EventKind::Observed, "lock.writer.granted");
        return true;
    }

    bool grantReader()
    {
        if (readerQueued_ == 0 || writerActive_ != 0)
            return false;

        --readerQueued_;
        ++readerActive_;
        push(EventKind::Observed, "lock.reader.granted");
        return true;
    }

    void outputLoop()
    {
        std::unique_lock<std::mutex> lock(mutex_);

        while (!stopping_) {
            // Prefer a waiting writer when it is eligible. Otherwise readers
            // may join an existing reader group, as allowed by the model.
            if (grantWriter() || grantReader())
                continue;

            const auto quietFor =
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    Clock::now() - lastActivity_)
                    .count();

            if (events_ &&
                quiescenceMs_ > 0 &&
                quietFor >= quiescenceMs_ &&
                !quiescentSent_) {
                quiescentSent_ = true;
                events_->push(SutEvent{EventKind::Quiescent, "", timestamp()});
                continue;
            }

            condition_.wait_for(lock, std::chrono::milliseconds(10));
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

    const bool buggy_;

    int writerIdle_ = 2;
    int writerQueued_ = 0;
    int writerActive_ = 0;

    int readerIdle_ = 3;
    int readerQueued_ = 0;
    int readerActive_ = 0;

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

int main(int argc, char** argv)
{
    if (argc != 2 ||
        (std::string(argv[1]) != "buggy" &&
         std::string(argv[1]) != "fixed")) {
        std::cerr << "usage: " << argv[0] << " buggy|fixed\n";
        return 2;
    }

    const bool buggy = std::string(argv[1]) == "buggy";
    ReadersWritersPlugin sut(buggy);

    std::unique_ptr<ILineTransport> link;
#ifdef MBT_POSIX_IO
    link = std::make_unique<FdTransport>(0, 1, false);
#else
    link = std::make_unique<StreamTransport>(std::cin, std::cout);
#endif

    AgentServer server(sut, *link, buggy ? "rw-lock-buggy" : "rw-lock-fixed");
    server.start();

    while (!server.waitUntilFinished(std::chrono::milliseconds(200))) {
    }

    return 0;
}
