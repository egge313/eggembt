#include "engine/EventQueue.h"

#include <utility>

namespace pn {

EventQueue::EventQueue(std::size_t capacity) : capacity_(capacity == 0 ? 1 : capacity) {}

EventQueue::PushResult EventQueue::push(SutEvent event, std::uint64_t *seq, bool needsAck)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (closed_)
            return PushResult::Closed;
        if (queue_.size() >= capacity_) {
            overflowed_ = true;
            return PushResult::Full;
        }
        SequencedEvent se;
        se.seq = nextSeq_++;
        se.event = std::move(event);
        se.needsAck = needsAck;  // DeepSeek V4.1 Flash: the producer holds the SUT
        if (seq)
            *seq = se.seq;
        queue_.push_back(std::move(se));
    }
    available_.notify_one();
    return PushResult::Ok;
}

EventQueue::PushResult EventQueue::pushBatch(const std::vector<BatchEvent> &events,
                                             std::vector<std::uint64_t> *seqs)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (closed_)
            return PushResult::Closed;
        if (events.size() > capacity_ - std::min(capacity_, queue_.size())) {
            overflowed_ = true;
            return PushResult::Full;
        }
        if (seqs)
            seqs->clear();
        for (const BatchEvent &in : events) {
            SequencedEvent se;
            se.seq = nextSeq_++;
            se.event = in.event;
            se.needsAck = in.needsAck;
            if (seqs)
                seqs->push_back(se.seq);
            queue_.push_back(std::move(se));
        }
    }
    if (!events.empty())
        available_.notify_all();
    return PushResult::Ok;
}

EventQueue::PushResult EventQueue::pushBatch(const std::vector<SutEvent> &events)
{
    std::vector<BatchEvent> batch;
    batch.reserve(events.size());
    for (const SutEvent &event : events)
        batch.push_back(BatchEvent{event, false});
    return pushBatch(batch);
}

bool EventQueue::tryPop(SequencedEvent &out)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (queue_.empty())
        return false;
    out = std::move(queue_.front());
    queue_.pop_front();
    return true;
}

bool EventQueue::waitForEvents(std::chrono::milliseconds timeout)
{
    std::unique_lock<std::mutex> lock(mutex_);
    available_.wait_for(lock, timeout, [this] { return !queue_.empty() || closed_; });
    return !queue_.empty();
}

void EventQueue::close()
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        closed_ = true;
    }
    available_.notify_all();
}

bool EventQueue::closed() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return closed_;
}

bool EventQueue::overflowed() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return overflowed_;
}

std::size_t EventQueue::size() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return queue_.size();
}

std::uint64_t EventQueue::pushed() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return nextSeq_;
}

void EventQueue::reset()
{
    std::lock_guard<std::mutex> lock(mutex_);
    queue_.clear();
    nextSeq_ = 0;
    closed_ = false;
    overflowed_ = false;
}

PumpResult pumpOne(BeliefTracker &tracker, const SequencedEvent &e, std::int64_t receivedAtMs)
{
    PumpResult result;
    result.processed = 1;
    result.last = tracker.onEvent(e.event, receivedAtMs);
    result.lastSeq = e.seq;
    result.lastKind = e.event.kind;    // GLM-5.3-Flash
    result.lastLabel = e.event.label;  // GLM-5.3-Flash
    result.lastCrashKind = e.event.crashKind;  // DeepSeek V4.1 Flash
    // DeepSeek V4.1 Flash: one event at a time and the producer is waiting: the
    // caller must react and acknowledge before anything else is pumped.
    result.lastNeedsAck = e.needsAck;
    result.lastAckSeq = e.seq;
    if (e.event.kind == EventKind::Stimulated)
        ++result.stimulated;
    const StepStatus st = result.last.status;
    if (st == StepStatus::Deviation || st == StepStatus::Quiescence || st == StepStatus::Livelock)
        result.runEnded = true;
    return result;
}

PumpResult pumpEvents(EventQueue &queue, BeliefTracker &tracker, std::size_t max,
                      std::int64_t receivedAtMs)
{
    PumpResult result;
    SequencedEvent e;
    while (result.processed < max && queue.tryPop(e)) {
        const PumpResult one = pumpOne(tracker, e, receivedAtMs);
        result.processed += one.processed;
        result.stimulated += one.stimulated;
        result.runEnded = one.runEnded;
        result.last = one.last;
        result.lastSeq = one.lastSeq;
        result.lastKind = one.lastKind;
        result.lastLabel = one.lastLabel;
        result.lastCrashKind = one.lastCrashKind;
        result.lastNeedsAck = one.lastNeedsAck;
        result.lastAckSeq = one.lastAckSeq;
        if (one.runEnded)
            break;
    }
    return result;
}

}  // namespace pn
