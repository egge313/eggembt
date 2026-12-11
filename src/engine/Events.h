// Events the plug-in reports about the live SUT.
//
//  Observed    the SUT did something visible: an output (observable
//              transition) or a traced internal step (an internal transition
//              that carries a label).
//  Stimulated  the tester sent an input (controllable transition).
//  Quiescent   the quiescence timeout elapsed without any output.
//  Died        the SUT died on its own (it crashed, its process exited, the
//              connection broke): the plug-in pushes exactly one Died event,
//              with whatever reason it knows in the label, and no further
//              events for the run. GLM-5.3-Flash: the missing surface for
//              spontaneous SUT deaths -- until now only the tester-induced
//              post-mortem crash could end a SUT.
//
// Internal transitions WITHOUT a label are silent: they are never reported
// and the tracker has to reason about them (see BeliefTracker).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace pn {

enum class EventKind { Observed, Stimulated, Quiescent, Died };  // GLM-5.3-Flash: Died

struct SutEvent {
    EventKind kind = EventKind::Observed;
    std::string label;  // empty for Quiescent; for Died, the death reason if known
    // When it happened, in milliseconds on any monotonic clock (typically since
    // the start of the run). Only differences matter; they drive the run-time
    // livelock timeout. Recorded in the run log so replays are deterministic.
    std::int64_t timestampMs = 0;
    // DeepSeek V4.1 Flash: an optional annotation from the agent, recorded with
    // the event but never interpreted by the tracker (v0.1.3 item 2). The gdb
    // agent puts the stdout/stderr of its breakpoint commands here, so the run
    // log keeps the debugger's evidence beside the observation that caused it.
    std::string note{};
    // DeepSeek V4.1 Flash: a structured category for a Died event (v0.1.5
    // item 3): "segfault", "abort", "bus-error", "illegal-instruction",
    // "floating-point-exception", "bad-system-call", "signal", "normal-exit",
    // or "other". Empty for every other event kind, and for an agent that
    // does not classify its deaths. The human label stays the readable text.
    std::string crashKind{};
};

inline const char *toString(EventKind k)
{
    switch (k) {
    case EventKind::Observed:   return "observed";
    case EventKind::Stimulated: return "stimulated";
    case EventKind::Quiescent:  return "quiescent";
    case EventKind::Died:       return "died";
    }
    return "observed";
}

inline bool parseEventKind(const std::string &s, EventKind &out)
{
    for (EventKind k : {EventKind::Observed, EventKind::Stimulated, EventKind::Quiescent,
                        EventKind::Died}) {
        if (s == toString(k)) {
            out = k;
            return true;
        }
    }
    return false;
}

// DeepSeek V4.1 Flash: the stored-note policy (v0.2.7, TODO.md item 7). A gdb
// command such as "bt full" can put megabytes into one event note, and both
// the file backend and MariaDB keep the note in one JSON record. The stored
// form is therefore bounded; the marker names the original size and the limit,
// so a reader can see that evidence was cut. The console trace view is shorter
// still (1000 characters), but the log keeps these 64 KiB.
constexpr std::size_t kMaxStoredNoteBytes = 64 * 1024;

// Returns `note` unchanged when it fits. Otherwise returns a note of at most
// kMaxStoredNoteBytes bytes: as much of the original as fits beside a newline
// and "[truncated: note was N bytes; the stored-note limit is M bytes]",
// backed off to a UTF-8 boundary. The marker is part of the limit. An
// already-bounded note is returned unchanged, so a writer may apply this
// twice. `truncated`, when given, reports whether this call cut the note.
std::string boundedEventNote(const std::string &note, bool *truncated = nullptr);

}  // namespace pn
