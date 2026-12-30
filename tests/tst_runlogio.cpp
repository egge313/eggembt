#include "MiniTest.h"
#include "TempDir.h"
#include "io/CampaignLog.h"  // DeepSeek V4.1 Flash: the campaign log (doku section 42)
#include "io/RunLogIO.h"
#include "io/RunLogUrl.h"  // DeepSeek V4.1 Flash: mariadb:// run logs (v0.1.2 item 3)

#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace pn;

namespace {

PersistedRun sampleRun(const char *note, RunOutcome outcome)
{
    PersistedRun r;
    r.initialMarking = "start";
    r.transitions = {"open_cmd", "opened", "close_cmd", "jam"};
    r.outcome = outcome;
    r.detail = "jammed";
    r.note = note;
    if (outcome == RunOutcome::ErrorReached) {
        DumpRecord d;
        d.stepIndex = 4;
        d.marking = "jammed";
        d.mode = DumpMode::Snapshot;
        d.files = {"/tmp/core.1234", "/tmp/stack.txt"};
        d.stackText = "#0 jam()\n#1 main() \"quoted\" \xc3\xa4";  // newline, quotes, UTF-8
        r.dumps.push_back(d);
    }
    return r;
}

// DeepSeek V4.1 Flash: the campaign log is JSON Lines, so a test reads it
// back line by line (doku section 42).
std::vector<JsonValue> readCampaignLog(const std::string &path)
{
    std::vector<JsonValue> lines;
    std::ifstream in(path);
    std::string line;
    while (std::getline(in, line)) {
        JsonValue value;
        std::string error;
        if (!JsonValue::parse(line, value, &error))
            continue;
        lines.push_back(std::move(value));
    }
    return lines;
}

// DeepSeek V4.1 Flash: a concatenated log is built by reading two files and
// appending the second's bytes (v0.1.8 item 1).
std::string readFileText(const std::string &path)
{
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

}  // namespace

struct TstRunLogIO {
    void roundTrip()
    {
        TempDir dir;
        const std::string path = dir.filePath("runs.jsonl");

        RunLogWriter w;
        std::string err;
        T_VERIFY2(w.open(path, "0123456789abcdef", &err), minitest::cstr(err));
        T_VERIFY2(w.append(sampleRun("one", RunOutcome::Completed), &err), minitest::cstr(err));
        T_VERIFY2(w.append(sampleRun("two", RunOutcome::ErrorReached), &err), minitest::cstr(err));
        w.close();

        const RunLogReadResult r = readRunLog(path);
        T_VERIFY2(r.ok, minitest::cstr(r.error));
        T_VERIFY(r.contents.warnings.empty());
        T_COMPARE(r.contents.fingerprint, std::string("0123456789abcdef"));
        T_COMPARE(r.contents.runs.size(), std::size_t(2));

        const PersistedRun &a = r.contents.runs[0];
        T_COMPARE(a.initialMarking, std::string("start"));
        T_COMPARE(a.transitions.size(), std::size_t(4));
        T_COMPARE(a.transitions[3], std::string("jam"));
        T_COMPARE(a.outcome, RunOutcome::Completed);
        T_COMPARE(a.note, std::string("one"));
        T_VERIFY(a.dumps.empty());

        const PersistedRun &b = r.contents.runs[1];
        T_COMPARE(b.outcome, RunOutcome::ErrorReached);
        T_COMPARE(b.detail, std::string("jammed"));
        T_COMPARE(b.dumps.size(), std::size_t(1));
        T_COMPARE(b.dumps[0].stepIndex, std::uint32_t(4));
        T_COMPARE(b.dumps[0].marking, std::string("jammed"));
        T_COMPARE(b.dumps[0].mode, DumpMode::Snapshot);
        T_COMPARE(b.dumps[0].files.size(), std::size_t(2));
        T_COMPARE(b.dumps[0].files[0], std::string("/tmp/core.1234"));
        T_COMPARE(b.dumps[0].stackText, sampleRun("two", RunOutcome::ErrorReached).dumps[0].stackText);
    }

    // DeepSeek V4.1 Flash: the termination class (v0.2.8, TODO.md item 11).
    // A capped run stays completed, carries the usage-cap marker, and the
    // campaign log gives it the manager's word "stopped".
    void usageCapRoundTrip()
    {
        TempDir dir;
        const std::string path = dir.filePath("usage-cap.jsonl");
        PersistedRun run = sampleRun("cap", RunOutcome::Completed);
        run.usageCap = true;
        run.detail = "run length limit";

        RunLogWriter w;
        std::string err;
        T_VERIFY2(w.open(path, "0123456789abcdef", &err), minitest::cstr(err));
        T_VERIFY2(w.append(run, &err), minitest::cstr(err));
        w.close();

        const RunLogReadResult r = readRunLog(path);
        T_VERIFY2(r.ok, minitest::cstr(r.error));
        T_COMPARE(r.contents.runs.size(), std::size_t(1));
        T_VERIFY(r.contents.runs[0].usageCap);
        T_COMPARE(r.contents.runs[0].outcome, RunOutcome::Completed);
        T_COMPARE(r.contents.runs[0].detail, std::string("run length limit"));
        T_VERIFY(readFileText(path).find("\"termination\":\"usage-cap\"") != std::string::npos);

        // The campaign log carries the same class and the stopped verdict.
        const std::string diary = dir.filePath("usage-cap-log.jsonl");
        Net net;
        net.name = "n";
        CampaignLog log;
        T_VERIFY2(log.open(diary, net, "eggembt run a", {}, &err), minitest::cstr(err));
        RunReport report;
        report.outcome = RunOutcome::Completed;
        report.usageCap = true;
        report.detail = "run length limit";
        T_VERIFY2(log.appendRun(report, &err), minitest::cstr(err));
        CampaignReport campaign;
        campaign.runs.push_back(report);
        campaign.usageCap = true;
        campaign.usageCapReason = "time budget reached";
        campaign.stopReason = "time budget reached";
        T_VERIFY2(log.appendCampaign(campaign, &err), minitest::cstr(err));
        log.close();

        const std::vector<JsonValue> lines = readCampaignLog(diary);
        T_COMPARE(lines.size(), std::size_t(3));
        if (lines.size() == 3) {
            T_COMPARE(lines[1].find("verdict")->asString(), std::string("stopped"));
            T_COMPARE(lines[1].find("termination")->asString(), std::string("usage-cap"));
            T_COMPARE(lines[2].find("termination")->asString(), std::string("usage-cap"));
            T_COMPARE(lines[2].find("termination_reason")->asString(), std::string("time budget reached"));
        }
    }

    // DeepSeek V4.1 Flash: the first-error site travels through the log
    // (v0.2.9, TODO.md item 7). A run that continued after the error keeps
    // the site, so a trace-to-error view can cut there after a replay.
    void firstErrorRoundTrip()
    {
        TempDir dir;
        const std::string path = dir.filePath("first-error.jsonl");
        PersistedRun marking = sampleRun("marking", RunOutcome::Completed);
        marking.firstError.kind = ErrorSiteKind::Marking;
        marking.firstError.name = "warned";
        marking.firstError.stepIndex = 3;
        PersistedRun transition = sampleRun("transition", RunOutcome::Completed);
        transition.firstError.kind = ErrorSiteKind::Transition;
        transition.firstError.name = "jam";
        transition.firstError.stepIndex = 0;

        RunLogWriter w;
        std::string err;
        T_VERIFY2(w.open(path, "0123456789abcdef", &err), minitest::cstr(err));
        T_VERIFY2(w.append(marking, &err), minitest::cstr(err));
        T_VERIFY2(w.append(transition, &err), minitest::cstr(err));
        w.close();

        const std::string text = readFileText(path);
        T_VERIFY(minitest::contains(
            text, "\"first_error\":{\"kind\":\"marking\",\"name\":\"warned\",\"step\":3}"));

        const RunLogReadResult r = readRunLog(path);
        T_VERIFY2(r.ok, minitest::cstr(r.error));
        T_COMPARE(r.contents.runs.size(), std::size_t(2));
        if (r.contents.runs.size() != 2)
            return;
        T_COMPARE(r.contents.runs[0].firstError.kind, ErrorSiteKind::Marking);
        T_COMPARE(r.contents.runs[0].firstError.name, std::string("warned"));
        T_COMPARE(r.contents.runs[0].firstError.stepIndex, std::uint32_t(3));
        T_COMPARE(r.contents.runs[1].firstError.kind, ErrorSiteKind::Transition);
        T_COMPARE(r.contents.runs[1].firstError.name, std::string("jam"));
        T_COMPARE(r.contents.runs[1].firstError.stepIndex, std::uint32_t(0));

        // An old log has no key and reads as a run without an error site.
        T_COMPARE(toString(ErrorSiteKind::None), std::string("none"));
        ErrorSiteKind kind = ErrorSiteKind::Marking;
        T_VERIFY(parseErrorSiteKind("transition", kind));
        T_COMPARE(kind, ErrorSiteKind::Transition);
        T_VERIFY(!parseErrorSiteKind("crash", kind));
    }

    // DeepSeek V4.1 Flash: the stored-note policy (v0.2.7, TODO.md item 7).
    // A huge event note is cut at the limit with a marker that names the
    // original size, and the run JSON says so once.
    void eventNotesAreBounded()
    {
        TempDir dir;
        const std::string path = dir.filePath("bounded.jsonl");

        PersistedRun run;
        run.initialMarking = "start";
        run.outcome = RunOutcome::Completed;
        SutEvent shortEvent{EventKind::Observed, "short", 1, "fits"};
        const std::string huge(kMaxStoredNoteBytes + 12345, 'x');
        SutEvent longEvent{EventKind::Observed, "long", 2, huge};
        run.events = {shortEvent, longEvent};

        RunLogWriter w;
        std::string err;
        T_VERIFY2(w.open(path, "ffff", &err), minitest::cstr(err));
        T_VERIFY2(w.append(run, &err), minitest::cstr(err));
        w.close();

        const RunLogReadResult r = readRunLog(path);
        T_VERIFY2(r.ok, minitest::cstr(r.error));
        T_COMPARE(r.contents.runs.size(), std::size_t(1));
        T_COMPARE(r.contents.runs[0].events.size(), std::size_t(2));
        T_COMPARE(r.contents.runs[0].events[0].note, std::string("fits"));
        const std::string &bounded = r.contents.runs[0].events[1].note;
        const std::string marker = "\n[truncated: note was " + std::to_string(huge.size())
                                   + " bytes; the stored-note limit is "
                                   + std::to_string(kMaxStoredNoteBytes) + " bytes]";
        T_VERIFY(bounded.size() <= kMaxStoredNoteBytes);
        T_VERIFY(bounded.size() >= marker.size());
        T_COMPARE(bounded.substr(bounded.size() - marker.size()), marker);
        T_VERIFY(bounded.rfind(std::string(1000, 'x'), 0) == 0);
        T_VERIFY(readFileText(path).find("\"notes_truncated\":true") != std::string::npos);

        bool truncated = false;
        T_COMPARE(boundedEventNote(bounded, &truncated), bounded);
        T_VERIFY(!truncated);
    }

    // A UTF-8 sequence that straddles the limit is dropped whole, so the
    // stored text is still valid UTF-8 and the marker follows the last whole
    // character.
    void boundedNoteKeepsUtf8Boundary()
    {
        const std::string emoji = "\xF0\x9F\x99\x82";
        const std::string note = std::string(kMaxStoredNoteBytes - 1, 'a') + emoji + "tail";
        bool truncated = false;
        const std::string bounded = boundedEventNote(note, &truncated);
        const std::string marker = "\n[truncated: note was " + std::to_string(note.size())
                                   + " bytes; the stored-note limit is "
                                   + std::to_string(kMaxStoredNoteBytes) + " bytes]";
        T_VERIFY(truncated);
        T_VERIFY(bounded.size() <= kMaxStoredNoteBytes);
        T_VERIFY(bounded.find(emoji) == std::string::npos);
        T_COMPARE(bounded.substr(bounded.size() - marker.size()), marker);
        const std::string body = bounded.substr(0, bounded.size() - marker.size());
        T_VERIFY(body.find_first_not_of('a') == std::string::npos);
        T_COMPARE(boundedEventNote(bounded, &truncated), bounded);
        T_VERIFY(!truncated);
    }

    // GLM-5.3-Flash: the hook records travel with the run (doku section 18);
    // the commands themselves are not part of the log.
    void hookRunsRoundTrip()
    {
        TempDir dir;
        const std::string path = dir.filePath("hooks.jsonl");

        PersistedRun run;
        run.initialMarking = "start";
        run.transitions = {"collect"};
        run.outcome = RunOutcome::Completed;
        HookRecord ok;
        ok.transition = "collect";
        ok.label = "press";
        ok.status = "ok";
        ok.exit = 0;
        ok.output = "collected 42\nline two";
        run.hooks.push_back(ok);
        HookRecord bad;
        bad.transition = "collect";
        bad.label = "press";
        bad.status = "timeout";
        bad.exit = kHookNoExit;
        run.hooks.push_back(bad);
        HookRecord launched;
        launched.transition = "verify";
        launched.label = "audit";
        launched.async = true;
        launched.status = "launched";
        run.hooks.push_back(launched);

        RunLogWriter w;
        std::string err;
        T_VERIFY2(w.open(path, "hooks", &err), minitest::cstr(err));
        T_VERIFY2(w.append(run, &err), minitest::cstr(err));
        w.close();

        const RunLogReadResult r = readRunLog(path);
        T_VERIFY2(r.ok, minitest::cstr(r.error));
        T_COMPARE(r.contents.runs.size(), std::size_t(1));
        T_VERIFY(r.contents.runs[0].hooks.size() == 3);
        if (r.contents.runs[0].hooks.size() == 3) {
            const HookRecord &a = r.contents.runs[0].hooks[0];
            T_COMPARE(a.transition, std::string("collect"));
            T_COMPARE(a.label, std::string("press"));
            T_VERIFY(!a.async);
            T_COMPARE(a.status, std::string("ok"));
            T_COMPARE(a.exit, 0);
            T_COMPARE(a.output, std::string("collected 42\nline two"));
            const HookRecord &b = r.contents.runs[0].hooks[1];
            T_COMPARE(b.status, std::string("timeout"));
            T_COMPARE(b.exit, kHookNoExit);
            T_VERIFY(b.output.empty());
            const HookRecord &c = r.contents.runs[0].hooks[2];
            T_VERIFY(c.async);
            T_COMPARE(c.status, std::string("launched"));
            T_COMPARE(c.transition, std::string("verify"));
        }
    }

    void eventRunsRoundTrip()
    {
        TempDir dir;
        const std::string path = dir.filePath("events.jsonl");

        PersistedRun run;
        run.initialMarking = "start";
        run.events = {SutEvent{EventKind::Stimulated, "door.open", 0, {}},
                      SutEvent{EventKind::Observed, "door.opened", 1250, "$1 = 42\n"},
                      SutEvent{EventKind::Quiescent, {}, 9000, {}}};
        run.outcome = RunOutcome::Deviation;
        run.detail = "missing output";

        RunLogWriter w;
        std::string err;
        T_VERIFY2(w.open(path, "ffff", &err), minitest::cstr(err));
        T_VERIFY2(w.append(run, &err), minitest::cstr(err));
        w.close();

        const RunLogReadResult r = readRunLog(path);
        T_VERIFY2(r.ok, minitest::cstr(r.error));
        T_COMPARE(r.contents.runs.size(), std::size_t(1));
        const PersistedRun &back = r.contents.runs[0];
        T_VERIFY(back.transitions.empty());
        T_COMPARE(back.events.size(), std::size_t(3));
        T_COMPARE(back.events[0].kind, EventKind::Stimulated);
        T_COMPARE(back.events[0].label, std::string("door.open"));
        T_COMPARE(back.events[0].timestampMs, std::int64_t(0));
        T_COMPARE(back.events[1].timestampMs, std::int64_t(1250));
        // DeepSeek V4.1 Flash: an agent annotation survives the round trip
        // (v0.1.3 item 2); an event without one stays empty.
        T_COMPARE(back.events[1].note, std::string("$1 = 42\n"));
        T_COMPARE(back.events[0].note, std::string());
        T_COMPARE(back.events[2].timestampMs, std::int64_t(9000));
        T_COMPARE(back.events[2].kind, EventKind::Quiescent);
        T_VERIFY(back.events[2].label.empty());
        T_COMPARE(back.outcome, RunOutcome::Deviation);
    }

    // DeepSeek V4.1 Flash: the timing split and the crash category survive
    // the log (v0.1.5 items 1 and 3), and the shared aggregation counts each
    // interval with its own measured flag.
    void timingSplitAndCrashKindRoundTrip()
    {
        TempDir dir;
        const std::string path = dir.filePath("timing.jsonl");

        PersistedRun run;
        run.initialMarking = "start";
        run.transitions = {"open_cmd", "close_cmd"};
        run.outcome = RunOutcome::SutCrashed;
        run.detail = "SIGSEGV (Segmentation fault)";
        run.crashKind = "segfault";
        run.timings.push_back({"open_cmd", 120, true, 80, true, 150, true});
        run.timings.push_back({"close_cmd", 0, false, 0, false, 0, false});
        run.events = {SutEvent{EventKind::Died, "SIGSEGV (Segmentation fault)", 10, {}, "segfault"}};

        RunLogWriter w;
        std::string err;
        T_VERIFY2(w.open(path, "c0de", &err), minitest::cstr(err));
        T_VERIFY2(w.append(run, &err), minitest::cstr(err));
        w.close();

        const RunLogReadResult r = readRunLog(path);
        T_VERIFY2(r.ok, minitest::cstr(r.error));
        T_COMPARE(r.contents.runs.size(), std::size_t(1));
        const PersistedRun &back = r.contents.runs[0];
        T_COMPARE(back.crashKind, std::string("segfault"));
        T_COMPARE(back.events.size(), std::size_t(1));
        T_COMPARE(back.events[0].crashKind, std::string("segfault"));
        T_COMPARE(back.timings.size(), std::size_t(2));
        T_COMPARE(back.timings[0].durationMs, std::uint64_t(120));
        T_VERIFY(back.timings[0].measured);
        T_COMPARE(back.timings[0].inputToOutputMs, std::uint64_t(80));
        T_VERIFY(back.timings[0].inputToOutputMeasured);
        T_COMPARE(back.timings[0].endToEndMs, std::uint64_t(150));
        T_VERIFY(back.timings[0].endToEndMeasured);
        T_VERIFY(!back.timings[1].measured);
        T_VERIFY(!back.timings[1].inputToOutputMeasured);
        T_VERIFY(!back.timings[1].endToEndMeasured);

        const TransitionStatsResult stats = transitionStatsFromRuns(r.contents.runs);
        T_VERIFY2(stats.ok, minitest::cstr(stats.error));
        T_COMPARE(stats.stats.size(), std::size_t(2));
        const TransitionStat *open = nullptr;
        const TransitionStat *close = nullptr;
        for (const TransitionStat &s : stats.stats) {
            if (s.transition == "open_cmd")
                open = &s;
            if (s.transition == "close_cmd")
                close = &s;
        }
        T_VERIFY(open != nullptr && close != nullptr);
        if (open && close) {
            T_COMPARE(open->visits, 1ull);
            T_COMPARE(open->measured, 1ull);
            T_COMPARE(open->totalMs, 120ull);
            T_COMPARE(open->inputMeasured, 1ull);
            T_COMPARE(open->inputTotalMs, 80ull);
            T_COMPARE(open->endMeasured, 1ull);
            T_COMPARE(open->endTotalMs, 150ull);
            T_COMPARE(close->visits, 1ull);
            T_COMPARE(close->measured, 0ull);
            T_COMPARE(close->inputMeasured, 0ull);
            T_COMPARE(close->endMeasured, 0ull);
        }
    }

    // DeepSeek V4.1 Flash: a log written before the split (v0.1.4) has only
    // the event-to-event interval; it loads with the split unmeasured.
    void oldLogWithoutSplitFieldsLoads()
    {
        TempDir dir;
        dir.append("old.jsonl",
                   "{\"type\":\"header\",\"format\":\"eggembt-runlog\",\"version\":1,\"graph\":\"old\"}\n"
                   "{\"type\":\"run\",\"initial\":\"start\",\"steps\":[\"go\"],"
                   "\"outcome\":\"completed\",\"timings\":[{\"transition\":\"go\",\"ms\":5}]}\n");
        const RunLogReadResult r = readRunLog(dir.filePath("old.jsonl"));
        T_VERIFY2(r.ok, minitest::cstr(r.error));
        T_COMPARE(r.contents.runs.size(), std::size_t(1));
        const PersistedRun &run = r.contents.runs[0];
        T_COMPARE(run.timings.size(), std::size_t(1));
        T_COMPARE(run.timings[0].durationMs, std::uint64_t(5));
        T_VERIFY(run.timings[0].measured);
        T_VERIFY(!run.timings[0].inputToOutputMeasured);
        T_VERIFY(!run.timings[0].endToEndMeasured);
        T_COMPARE(run.crashKind, std::string());
    }

    void appendsAcrossSessions()
    {
        TempDir dir;
        const std::string path = dir.filePath("runs.jsonl");
        std::string err;
        {
            RunLogWriter w;
            T_VERIFY2(w.open(path, "aaaa", &err), minitest::cstr(err));
            T_VERIFY(w.append(sampleRun("first session", RunOutcome::Completed), &err));
        }
        {
            RunLogWriter w;
            T_VERIFY2(w.open(path, "aaaa", &err), minitest::cstr(err));
            T_VERIFY(w.append(sampleRun("second session", RunOutcome::Completed), &err));
        }
        const RunLogReadResult r = readRunLog(path);
        T_VERIFY2(r.ok, minitest::cstr(r.error));
        T_COMPARE(r.contents.runs.size(), std::size_t(2));
        T_COMPARE(r.contents.runs[1].note, std::string("second session"));
    }

    // DeepSeek V4.1 Flash: every open marks a new attempt, and a run names
    // its own (v0.1.8 item 1). The attempt list keeps the session metadata.
    void attemptsAcrossSessions()
    {
        TempDir dir;
        const std::string path = dir.filePath("runs.jsonl");
        std::string err;
        {
            RunLogWriter w;
            RunLogSession s;
            s.command = "eggembt run first.json --simulate";
            s.quiescenceMs = 500;
            T_VERIFY2(w.open(path, "aaaa", s, &err), minitest::cstr(err));
            T_COMPARE(w.attempt(), 1ull);
            T_VERIFY2(w.append(sampleRun("first", RunOutcome::Completed), &err), minitest::cstr(err));
        }
        {
            RunLogWriter w;
            RunLogSession s;
            s.command = "eggembt run second.json --simulate";
            s.quiescenceMs = 250;
            T_VERIFY2(w.open(path, "aaaa", s, &err), minitest::cstr(err));
            T_COMPARE(w.attempt(), 2ull);
            T_VERIFY2(w.append(sampleRun("second", RunOutcome::Completed), &err), minitest::cstr(err));
            T_VERIFY2(w.append(sampleRun("third", RunOutcome::Completed), &err), minitest::cstr(err));
        }

        const RunLogReadResult r = readRunLog(path);
        T_VERIFY2(r.ok, minitest::cstr(r.error));
        T_VERIFY(r.contents.warnings.empty());
        T_COMPARE(r.contents.runs.size(), std::size_t(3));
        T_COMPARE(r.contents.attempts.size(), std::size_t(2));
        if (r.contents.attempts.size() == 2) {
            T_COMPARE(r.contents.attempts[0].id, 1ull);
            T_COMPARE(r.contents.attempts[0].runs, std::size_t(1));
            T_COMPARE(r.contents.attempts[0].command,
                      std::string("eggembt run first.json --simulate"));
            T_COMPARE(r.contents.attempts[0].quiescenceMs, 500ull);
            T_VERIFY(!r.contents.attempts[0].tool.empty());
            T_VERIFY(!r.contents.attempts[0].started.empty());
            T_COMPARE(r.contents.attempts[1].id, 2ull);
            T_COMPARE(r.contents.attempts[1].runs, std::size_t(2));
            T_COMPARE(r.contents.attempts[1].command,
                      std::string("eggembt run second.json --simulate"));
            T_COMPARE(r.contents.attempts[1].quiescenceMs, 250ull);
        }
        T_COMPARE(r.contents.runs[0].attempt, 1ull);
        T_COMPARE(r.contents.runs[1].attempt, 2ull);
        T_COMPARE(r.contents.runs[2].attempt, 2ull);
    }

    // DeepSeek V4.1 Flash: the report compares each attempt's measured
    // intervals with the timer the session recorded (v0.2.0). Attempts
    // without a timer stay out of the check, and an old log without the split
    // falls back to the event-to-event upper bound.
    void quiescenceChecksFitTheTimer()
    {
        RunLogContents contents;
        RunLogAttempt slow;
        slow.id = 1;
        slow.quiescenceMs = 100;
        slow.runs = 1;
        contents.attempts.push_back(slow);
        RunLogAttempt fast;
        fast.id = 2;
        fast.quiescenceMs = 500;
        fast.runs = 1;
        contents.attempts.push_back(fast);
        RunLogAttempt old;
        old.id = 3;
        old.runs = 1;
        contents.attempts.push_back(old);

        PersistedRun first;
        first.attempt = 1;
        PersistedTransitionTiming drink;
        drink.transition = "drink";
        drink.endToEndMs = 150;
        drink.endToEndMeasured = true;
        drink.durationMs = 40;  // the preferred end-to-end value wins
        drink.measured = true;
        first.timings.push_back(drink);
        contents.runs.push_back(first);

        PersistedRun second;
        second.attempt = 2;
        PersistedTransitionTiming coin;
        coin.transition = "coin";
        coin.endToEndMs = 450;
        coin.endToEndMeasured = true;
        second.timings.push_back(coin);
        contents.runs.push_back(second);

        PersistedRun third;
        third.attempt = 3;
        PersistedTransitionTiming ignored;
        ignored.transition = "ignored";
        ignored.endToEndMs = 999;
        ignored.endToEndMeasured = true;
        third.timings.push_back(ignored);
        contents.runs.push_back(third);

        const std::vector<QuiescenceCheck> checks = quiescenceChecks(contents);
        T_COMPARE(checks.size(), std::size_t(2));
        if (checks.size() == 2) {
            T_COMPARE(checks[0].attempt, 1ull);
            T_COMPARE(checks[0].quiescenceMs, 100ull);
            T_COMPARE(checks[0].maxIntervalMs, 150ull);
            T_COMPARE(checks[0].transition, std::string("drink"));
            T_COMPARE(checks[0].interval, std::string("end-to-end"));
            T_VERIFY(checks[0].exceeds());
            T_COMPARE(checks[1].attempt, 2ull);
            T_VERIFY(!checks[1].exceeds());
        }

        const std::vector<QuiescenceCheck> only = quiescenceChecks(contents, 2);
        T_COMPARE(only.size(), std::size_t(1));
        if (only.size() == 1)
            T_COMPARE(only[0].attempt, 2ull);

        RunLogContents oldContents;
        RunLogAttempt oldAttempt;
        oldAttempt.id = 1;
        oldAttempt.quiescenceMs = 10;
        oldContents.attempts.push_back(oldAttempt);
        PersistedRun oldRun;
        oldRun.attempt = 1;
        PersistedTransitionTiming eventOnly;
        eventOnly.transition = "settle";
        eventOnly.durationMs = 20;
        eventOnly.measured = true;
        oldRun.timings.push_back(eventOnly);
        oldContents.runs.push_back(oldRun);
        const std::vector<QuiescenceCheck> fallback = quiescenceChecks(oldContents);
        T_COMPARE(fallback.size(), std::size_t(1));
        if (fallback.size() == 1) {
            T_COMPARE(fallback[0].interval, std::string("event-to-event"));
            T_COMPARE(fallback[0].maxIntervalMs, 20ull);
            T_VERIFY(fallback[0].exceeds());
        }
    }

    // DeepSeek V4.1 Flash: a log written before the markers has no session
    // line and no attempt field (v0.1.8 item 1). It reads as attempt 1, and
    // the next writer starts attempt 2 instead of reusing the number.
    void oldLogWithoutMarkersIsAttemptOne()
    {
        TempDir dir;
        const std::string path = dir.filePath("old.jsonl");
        dir.append("old.jsonl",
                   "{\"type\":\"header\",\"format\":\"eggembt-runlog\",\"version\":1,\"graph\":\"old\"}\n"
                   "{\"type\":\"run\",\"initial\":\"start\",\"steps\":[\"go\"],"
                   "\"outcome\":\"completed\",\"note\":\"one\"}\n"
                   "{\"type\":\"run\",\"initial\":\"start\",\"steps\":[\"go\"],"
                   "\"outcome\":\"completed\",\"note\":\"two\"}\n");

        const RunLogReadResult before = readRunLog(path);
        T_VERIFY2(before.ok, minitest::cstr(before.error));
        T_COMPARE(before.contents.runs.size(), std::size_t(2));
        T_COMPARE(before.contents.attempts.size(), std::size_t(1));
        if (before.contents.attempts.size() == 1) {
            T_COMPARE(before.contents.attempts[0].id, 1ull);
            T_COMPARE(before.contents.attempts[0].runs, std::size_t(2));
            T_VERIFY(before.contents.attempts[0].started.empty());
        }
        T_COMPARE(before.contents.runs[0].attempt, 1ull);
        T_COMPARE(before.contents.runs[1].attempt, 1ull);

        std::string err;
        RunLogWriter w;
        RunLogSession s;
        s.command = "eggembt run old.json --simulate";
        T_VERIFY2(w.open(path, "old", s, &err), minitest::cstr(err));
        T_COMPARE(w.attempt(), 2ull);
        T_VERIFY2(w.append(sampleRun("three", RunOutcome::Completed), &err), minitest::cstr(err));
        w.close();

        const RunLogReadResult after = readRunLog(path);
        T_VERIFY2(after.ok, minitest::cstr(after.error));
        T_COMPARE(after.contents.runs.size(), std::size_t(3));
        T_COMPARE(after.contents.attempts.size(), std::size_t(2));
        T_COMPARE(after.contents.runs[2].attempt, 2ull);
        if (after.contents.attempts.size() == 2)
            T_COMPARE(after.contents.attempts[1].runs, std::size_t(1));
    }

    // DeepSeek V4.1 Flash: concatenating two logs is supported (v0.1.8 item
    // 1). Each header ends the preceding attempt, so the runs of the second
    // file are attempt 2; a header of another model is a warning, not an
    // error.
    void concatenatedLogStartsNewAttempt()
    {
        TempDir dir;
        const std::string a = dir.filePath("a.jsonl");
        const std::string b = dir.filePath("b.jsonl");
        const std::string combined = dir.filePath("combined.jsonl");
        std::string err;
        {
            RunLogWriter w;
            T_VERIFY2(w.open(a, "aaaa", &err), minitest::cstr(err));
            T_VERIFY2(w.append(sampleRun("left", RunOutcome::Completed), &err), minitest::cstr(err));
        }
        {
            RunLogWriter w;
            T_VERIFY2(w.open(b, "aaaa", &err), minitest::cstr(err));
            T_VERIFY2(w.append(sampleRun("right", RunOutcome::Completed), &err), minitest::cstr(err));
            T_VERIFY2(w.append(sampleRun("right too", RunOutcome::Completed), &err), minitest::cstr(err));
        }
        dir.append("combined.jsonl", readFileText(a) + readFileText(b));

        const RunLogReadResult r = readRunLog(combined);
        T_VERIFY2(r.ok, minitest::cstr(r.error));
        T_VERIFY(r.contents.warnings.empty());
        T_COMPARE(r.contents.runs.size(), std::size_t(3));
        T_COMPARE(r.contents.attempts.size(), std::size_t(2));
        if (r.contents.attempts.size() == 2) {
            T_COMPARE(r.contents.attempts[0].runs, std::size_t(1));
            T_COMPARE(r.contents.attempts[1].runs, std::size_t(2));
        }
        T_COMPARE(r.contents.runs[0].attempt, 1ull);
        T_COMPARE(r.contents.runs[1].attempt, 2ull);
        T_COMPARE(r.contents.runs[2].attempt, 2ull);

        // The same with another fingerprint: the union still loads, but the
        // reader names the model change.
        const std::string other = dir.filePath("other.jsonl");
        {
            RunLogWriter w;
            T_VERIFY2(w.open(other, "bbbb", &err), minitest::cstr(err));
            T_VERIFY2(w.append(sampleRun("other", RunOutcome::Completed), &err), minitest::cstr(err));
        }
        dir.append("mixed.jsonl", readFileText(a) + readFileText(other));
        const RunLogReadResult mixed = readRunLog(dir.filePath("mixed.jsonl"));
        T_VERIFY2(mixed.ok, minitest::cstr(mixed.error));
        T_COMPARE(mixed.contents.attempts.size(), std::size_t(2));
        T_COMPARE(mixed.contents.warnings.size(), std::size_t(1));
        if (!mixed.contents.warnings.empty())
            T_VERIFY(minitest::contains(mixed.contents.warnings[0], "different model"));

        // Three old logs concatenated have no session lines: only their
        // headers mark the attempts. Appending must continue at 4, not at 2
        // as a single old log would, or the recorded number would collide.
        const std::string oldCombined = dir.filePath("old-combined.jsonl");
        const std::string oldHeader =
            "{\"type\":\"header\",\"format\":\"eggembt-runlog\",\"version\":1,"
            "\"graph\":\"aaaa\"}\n";
        const std::string oldRun =
            "{\"type\":\"run\",\"initial\":\"start\",\"steps\":[\"go\"],"
            "\"outcome\":\"completed\",\"note\":\"old\"}\n";
        const std::string oldBody = oldHeader + oldRun;
        dir.append("old-combined.jsonl", oldBody + oldBody + oldBody);
        RunLogWriter combinedWriter;
        T_VERIFY2(combinedWriter.open(oldCombined, "aaaa", &err), minitest::cstr(err));
        T_COMPARE(combinedWriter.attempt(), 4ull);
        T_VERIFY2(combinedWriter.append(sampleRun("four", RunOutcome::Completed), &err),
                  minitest::cstr(err));
        combinedWriter.close();
        const RunLogReadResult oldAfter = readRunLog(oldCombined);
        T_VERIFY2(oldAfter.ok, minitest::cstr(oldAfter.error));
        T_COMPARE(oldAfter.contents.runs.size(), std::size_t(4));
        T_COMPARE(oldAfter.contents.attempts.size(), std::size_t(4));
        T_COMPARE(oldAfter.contents.runs[3].attempt, 4ull);
    }

    void refusesLogOfAnotherModel()
    {
        TempDir dir;
        const std::string path = dir.filePath("runs.jsonl");
        std::string err;
        RunLogWriter first;
        T_VERIFY(first.open(path, "aaaa", &err));
        first.close();

        RunLogWriter other;
        T_VERIFY(!other.open(path, "bbbb", &err));
        T_VERIFY2(minitest::contains(err, "different model"), minitest::cstr(err));
        T_VERIFY(!other.isOpen());
    }

    void toleratesTruncatedLastLine()
    {
        TempDir dir;
        const std::string path = dir.filePath("runs.jsonl");
        std::string err;
        {
            RunLogWriter w;
            T_VERIFY(w.open(path, "aaaa", &err));
            T_VERIFY(w.append(sampleRun("kept", RunOutcome::Completed), &err));
        }
        dir.append("runs.jsonl", "{\"type\":\"run\",\"init");  // an interrupted append, no newline

        const RunLogReadResult r = readRunLog(path);
        T_VERIFY2(r.ok, minitest::cstr(r.error));
        T_COMPARE(r.contents.runs.size(), std::size_t(1));
        T_COMPARE(r.contents.warnings.size(), std::size_t(1));
        T_VERIFY(minitest::contains(r.contents.warnings[0], "truncated"));

        // A writer drops the unfinished fragment and resumes cleanly.
        RunLogWriter w;
        T_VERIFY2(w.open(path, "aaaa", &err), minitest::cstr(err));
        T_VERIFY(w.append(sampleRun("after", RunOutcome::Completed), &err));
        w.close();
        const RunLogReadResult again = readRunLog(path);
        T_VERIFY2(again.ok, minitest::cstr(again.error));
        T_VERIFY(again.contents.warnings.empty());
        T_COMPARE(again.contents.runs.size(), std::size_t(2));
        T_COMPARE(again.contents.runs[0].note, std::string("kept"));
        T_COMPARE(again.contents.runs[1].note, std::string("after"));
    }

    void damagedLineInTheMiddleIsAnError()
    {
        TempDir dir;
        dir.append("runs.jsonl",
                   "{\"type\":\"header\",\"format\":\"eggembt-runlog\",\"version\":1,\"graph\":\"x\"}\n"
                   "{\"type\":\"run\",\"init\n"
                   "{\"type\":\"run\",\"initial\":\"s\",\"steps\":[],\"outcome\":\"completed\"}\n");
        const RunLogReadResult r = readRunLog(dir.filePath("runs.jsonl"));
        T_VERIFY(!r.ok);
        T_VERIFY(minitest::contains(r.error, "line 2"));
    }

    // DeepSeek V4.1 Flash: temporal property verdicts (v0.3.7, TODO.md item
    // T17) travel in the run log, the campaign log and a property_violated
    // outcome; an unknown kind or status is refused rather than dropped.
    void temporalPropertiesRoundTrip()
    {
        TempDir dir;
        const std::string path = dir.filePath("temporal.jsonl");
        PersistedRun run = sampleRun("violated", RunOutcome::PropertyViolated);
        run.detail = "temporal property 'never' violated: G NOT q";
        TemporalResult a;
        a.name = "never";
        a.kind = TemporalKind::Require;
        a.formula = "G NOT q";
        a.status = TemporalStatus::Violated;
        a.step = 3;
        TemporalResult b;
        b.name = "goal";
        b.kind = TemporalKind::Seek;
        b.formula = "F q";
        b.status = TemporalStatus::Unfinished;
        b.step = 4;
        TemporalResult c;
        c.name = "safe";
        c.kind = TemporalKind::Forbid;
        c.formula = "p";
        c.status = TemporalStatus::Satisfied;
        c.step = 0;
        run.temporal = {a, b, c};

        RunLogWriter w;
        std::string err;
        T_VERIFY2(w.open(path, "0123456789abcdef", &err), minitest::cstr(err));
        T_VERIFY2(w.append(run, &err), minitest::cstr(err));
        w.close();

        const RunLogReadResult r = readRunLog(path);
        T_VERIFY2(r.ok, minitest::cstr(r.error));
        T_COMPARE(r.contents.runs.size(), std::size_t(1));
        if (r.contents.runs.size() == 1) {
            const PersistedRun &back = r.contents.runs[0];
            T_COMPARE(back.outcome, RunOutcome::PropertyViolated);
            T_COMPARE(back.temporal.size(), std::size_t(3));
            if (back.temporal.size() == 3) {
                T_COMPARE(back.temporal[0].name, std::string("never"));
                T_COMPARE(back.temporal[0].kind, TemporalKind::Require);
                T_COMPARE(back.temporal[0].formula, std::string("G NOT q"));
                T_COMPARE(back.temporal[0].status, TemporalStatus::Violated);
                T_COMPARE(back.temporal[0].step, std::uint32_t(3));
                T_COMPARE(back.temporal[1].kind, TemporalKind::Seek);
                T_COMPARE(back.temporal[1].status, TemporalStatus::Unfinished);
                T_COMPARE(back.temporal[2].kind, TemporalKind::Forbid);
                T_COMPARE(back.temporal[2].status, TemporalStatus::Satisfied);
                // A log from before coverage fields records no coverage.
                for (const TemporalResult &p : back.temporal) {
                    T_VERIFY(!p.coverageRecorded);
                    T_VERIFY(p.residualsReached.empty());
                    T_VERIFY(!p.antecedentApplicable);
                    T_VERIFY(!p.antecedentTriggered);
                }
            }
        }
        T_VERIFY(readFileText(path).find("residuals_reached") == std::string::npos);

        // The campaign log names the violation as a failure and carries the
        // same per-property verdicts in every run entry.
        const std::string diary = dir.filePath("temporal-campaign.jsonl");
        Net net;
        net.name = "n";
        CampaignLog log;
        T_VERIFY2(log.open(diary, net, "eggembt run n", {}, &err), minitest::cstr(err));
        RunReport report;
        report.outcome = RunOutcome::PropertyViolated;
        report.detail = run.detail;
        report.temporal = run.temporal;
        T_VERIFY2(log.appendRun(report, &err), minitest::cstr(err));
        CampaignReport campaign;
        campaign.runs = {report};
        campaign.complete = false;
        campaign.stopReason = "property violated";
        T_VERIFY2(log.appendCampaign(campaign, &err), minitest::cstr(err));
        log.close();

        const std::vector<JsonValue> lines = readCampaignLog(diary);
        T_COMPARE(lines.size(), std::size_t(3));
        if (lines.size() == 3) {
            const JsonValue &entry = lines[1];
            T_COMPARE(entry.find("outcome")->asString(), std::string("property_violated"));
            T_COMPARE(entry.find("verdict")->asString(), std::string("fail"));
            const JsonValue *properties = entry.find("properties");
            T_VERIFY(properties && properties->isArray());
            if (properties && properties->isArray()) {
                T_COMPARE(properties->items().size(), std::size_t(3));
                if (properties->items().size() == 3) {
                    T_COMPARE(properties->items()[0].find("name")->asString(),
                              std::string("never"));
                    T_COMPARE(properties->items()[0].find("status")->asString(),
                              std::string("violated"));
                    T_COMPARE(properties->items()[2].find("kind")->asString(),
                              std::string("forbid"));
                }
            }
            T_COMPARE(lines[2].find("faults")->asNumber(), 1.0);
        }

        // Unknown temporal verdict words are errors, not silently ignored.
        dir.append("badkind.jsonl",
                   "{\"type\":\"header\",\"format\":\"eggembt-runlog\",\"version\":1,"
                   "\"graph\":\"g\"}\n"
                   "{\"type\":\"run\",\"initial\":\"s\",\"steps\":[],"
                   "\"outcome\":\"completed\",\"properties\":["
                   "{\"name\":\"x\",\"kind\":\"want\",\"formula\":\"p\","
                   "\"status\":\"satisfied\"}]}\n");
        const RunLogReadResult badKind = readRunLog(dir.filePath("badkind.jsonl"));
        T_VERIFY(!badKind.ok);
        T_VERIFY(minitest::contains(badKind.error, "unknown property \"kind\""));

        dir.append("badstatus.jsonl",
                   "{\"type\":\"header\",\"format\":\"eggembt-runlog\",\"version\":1,"
                   "\"graph\":\"g\"}\n"
                   "{\"type\":\"run\",\"initial\":\"s\",\"steps\":[],"
                   "\"outcome\":\"completed\",\"properties\":["
                   "{\"name\":\"x\",\"kind\":\"seek\",\"formula\":\"p\","
                   "\"status\":\"maybe\"}]}\n");
        const RunLogReadResult badStatus = readRunLog(dir.filePath("badstatus.jsonl"));
        T_VERIFY(!badStatus.ok);
        T_VERIFY(minitest::contains(badStatus.error, "unknown property \"status\""));
    }

    // DeepSeek V4.1 Flash (T24 C.a): optional per-run residual coverage
    // fields survive the run log and campaign log; legacy entries without
    // them stay unrecorded, and malformed id arrays are refused.
    void temporalCoverageRoundTrip()
    {
        TempDir dir;
        const std::string path = dir.filePath("temporal-coverage.jsonl");
        PersistedRun run = sampleRun("coverage", RunOutcome::PropertyViolated);
        run.detail = "temporal property 'never' violated: G NOT q";
        TemporalResult covered;
        covered.name = "never";
        covered.kind = TemporalKind::Require;
        covered.formula = "G NOT q";
        covered.status = TemporalStatus::Violated;
        covered.step = 1;
        covered.coverageRecorded = true;
        covered.residualsReached = {"r1:a", "r1:z"};
        covered.vacuous = false;
        covered.antecedentApplicable = true;
        covered.antecedentTriggered = true;
        TemporalResult legacy;
        legacy.name = "goal";
        legacy.kind = TemporalKind::Seek;
        legacy.formula = "F q";
        legacy.status = TemporalStatus::Unfinished;
        legacy.step = 1;
        run.temporal = {covered, legacy};

        RunLogWriter w;
        std::string err;
        T_VERIFY2(w.open(path, "0123456789abcdef", &err), minitest::cstr(err));
        T_VERIFY2(w.append(run, &err), minitest::cstr(err));
        w.close();

        const RunLogReadResult r = readRunLog(path);
        T_VERIFY2(r.ok, minitest::cstr(r.error));
        T_COMPARE(r.contents.runs.size(), std::size_t(1));
        if (r.contents.runs.size() == 1) {
            const PersistedRun &back = r.contents.runs[0];
            T_COMPARE(back.temporal.size(), std::size_t(2));
            if (back.temporal.size() == 2) {
                T_VERIFY(back.temporal[0].coverageRecorded);
                T_COMPARE(back.temporal[0].residualsReached.size(), std::size_t(2));
                T_COMPARE(back.temporal[0].residualsReached[0], std::string("r1:a"));
                T_COMPARE(back.temporal[0].residualsReached[1], std::string("r1:z"));
                T_VERIFY(!back.temporal[0].vacuous);
                T_VERIFY(back.temporal[0].antecedentApplicable);
                T_VERIFY(back.temporal[0].antecedentTriggered);
                T_VERIFY(!back.temporal[1].coverageRecorded);
                T_VERIFY(back.temporal[1].residualsReached.empty());
                T_VERIFY(back.temporal[1].vacuous);
                T_VERIFY(!back.temporal[1].antecedentApplicable);
                T_VERIFY(!back.temporal[1].antecedentTriggered);
            }
        }

        // The on-disk shape is additive: the covered property has all five
        // fields, the unrecorded one has none of them.
        const std::string text = readFileText(path);
        std::istringstream lines(text);
        std::string line;
        std::getline(lines, line);  // header
        std::getline(lines, line);  // session
        std::getline(lines, line);  // run
        JsonValue entry;
        std::string parseError;
        T_VERIFY2(JsonValue::parse(line, entry, &parseError), minitest::cstr(parseError));
        const JsonValue *properties = entry.find("properties");
        T_VERIFY(properties && properties->isArray());
        if (properties && properties->isArray())
            T_COMPARE(properties->items().size(), std::size_t(2));
        if (properties && properties->items().size() == 2) {
            const JsonValue &first = properties->items()[0];
            const JsonValue *reached = first.find("residuals_reached");
            T_VERIFY(reached && reached->isArray());
            if (reached && reached->isArray()) {
                T_COMPARE(reached->items().size(), std::size_t(2));
                T_COMPARE(reached->items()[0].asString(), std::string("r1:a"));
                T_COMPARE(reached->items()[1].asString(), std::string("r1:z"));
            }
            T_COMPARE(first.find("distinct_residuals")->asNumber(), 2.0);
            T_VERIFY(!first.find("vacuous")->asBool());
            T_VERIFY(first.find("antecedent_applicable")->asBool());
            T_VERIFY(first.find("antecedent_triggered")->asBool());
            const JsonValue &second = properties->items()[1];
            T_VERIFY(second.find("residuals_reached") == nullptr);
            T_VERIFY(second.find("distinct_residuals") == nullptr);
            T_VERIFY(second.find("vacuous") == nullptr);
            T_VERIFY(second.find("antecedent_applicable") == nullptr);
            T_VERIFY(second.find("antecedent_triggered") == nullptr);
        }

        // The reader canonicalizes an unordered/duplicated id list from a
        // hand-written or future log.
        dir.append("temporal-coverage-legacy.jsonl",
                   "{\"type\":\"header\",\"format\":\"eggembt-runlog\",\"version\":1,"
                   "\"graph\":\"g\"}\n"
                   "{\"type\":\"run\",\"initial\":\"s\",\"steps\":[],\"outcome\":\"completed\","
                   "\"properties\":[{\"name\":\"p\",\"kind\":\"require\",\"formula\":\"p\","
                   "\"status\":\"satisfied\",\"step\":0,"
                   "\"residuals_reached\":[\"r1:b\",\"r1:a\",\"r1:b\"],"
                   "\"distinct_residuals\":3,\"vacuous\":false,"
                   "\"antecedent_applicable\":false,\"antecedent_triggered\":true}]}\n");
        const RunLogReadResult unsorted = readRunLog(dir.filePath("temporal-coverage-legacy.jsonl"));
        T_VERIFY2(unsorted.ok, minitest::cstr(unsorted.error));
        T_COMPARE(unsorted.contents.runs.size(), std::size_t(1));
        if (unsorted.contents.runs.size() == 1
            && unsorted.contents.runs[0].temporal.size() == 1) {
            const TemporalResult &back = unsorted.contents.runs[0].temporal[0];
            T_VERIFY(back.coverageRecorded);
            T_COMPARE(back.residualsReached.size(), std::size_t(2));
            T_COMPARE(back.residualsReached[0], std::string("r1:a"));
            T_COMPARE(back.residualsReached[1], std::string("r1:b"));
            T_VERIFY(!back.vacuous);
            T_VERIFY(!back.antecedentApplicable);
            T_VERIFY(back.antecedentTriggered);
        }

        // Malformed coverage ids are load errors, never silently dropped.
        dir.append("temporal-coverage-bad-array.jsonl",
                   "{\"type\":\"header\",\"format\":\"eggembt-runlog\",\"version\":1,"
                   "\"graph\":\"g\"}\n"
                   "{\"type\":\"run\",\"initial\":\"s\",\"steps\":[],\"outcome\":\"completed\","
                   "\"properties\":[{\"name\":\"p\",\"kind\":\"require\",\"formula\":\"p\","
                   "\"status\":\"satisfied\",\"residuals_reached\":\"r1:a\"}]}\n");
        const RunLogReadResult badArray =
            readRunLog(dir.filePath("temporal-coverage-bad-array.jsonl"));
        T_VERIFY(!badArray.ok);
        T_VERIFY(minitest::contains(badArray.error, "residuals_reached"));
        dir.append("temporal-coverage-bad-id.jsonl",
                   "{\"type\":\"header\",\"format\":\"eggembt-runlog\",\"version\":1,"
                   "\"graph\":\"g\"}\n"
                   "{\"type\":\"run\",\"initial\":\"s\",\"steps\":[],\"outcome\":\"completed\","
                   "\"properties\":[{\"name\":\"p\",\"kind\":\"require\",\"formula\":\"p\","
                   "\"status\":\"satisfied\",\"residuals_reached\":[42]}]}\n");
        const RunLogReadResult badId =
            readRunLog(dir.filePath("temporal-coverage-bad-id.jsonl"));
        T_VERIFY(!badId.ok);
        T_VERIFY(minitest::contains(badId.error, "residuals_reached"));

        // The campaign log carries the same additive fields per run.
        const std::string diary = dir.filePath("temporal-coverage-campaign.jsonl");
        Net net;
        net.name = "n";
        CampaignLog log;
        T_VERIFY2(log.open(diary, net, "eggembt run n", {}, &err), minitest::cstr(err));
        RunReport report;
        report.outcome = RunOutcome::PropertyViolated;
        report.detail = run.detail;
        report.temporal = run.temporal;
        T_VERIFY2(log.appendRun(report, &err), minitest::cstr(err));
        log.close();

        const std::vector<JsonValue> campaignLines = readCampaignLog(diary);
        T_COMPARE(campaignLines.size(), std::size_t(2));
        if (campaignLines.size() == 2) {
            const JsonValue *props = campaignLines[1].find("properties");
            T_VERIFY(props && props->isArray());
            if (props && props->isArray())
                T_COMPARE(props->items().size(), std::size_t(2));
            if (props && props->items().size() == 2) {
                const JsonValue *reached = props->items()[0].find("residuals_reached");
                T_VERIFY(reached && reached->isArray());
                if (reached && reached->isArray()) {
                    T_COMPARE(reached->items().size(), std::size_t(2));
                    T_COMPARE(reached->items()[0].asString(), std::string("r1:a"));
                    T_COMPARE(reached->items()[1].asString(), std::string("r1:z"));
                }
                T_COMPARE(props->items()[0].find("distinct_residuals")->asNumber(), 2.0);
                T_VERIFY(!props->items()[0].find("vacuous")->asBool());
                T_VERIFY(props->items()[0].find("antecedent_triggered")->asBool());
                T_VERIFY(props->items()[1].find("residuals_reached") == nullptr);
                T_VERIFY(props->items()[1].find("vacuous") == nullptr);
            }
        }
    }

    void rejectsGarbageAndUnknownOutcome()
    {
        TempDir dir;
        dir.append("garbage.jsonl", "hello\n");
        T_VERIFY(!readRunLog(dir.filePath("garbage.jsonl")).ok);

        dir.append("bad.jsonl",
                   "{\"type\":\"header\",\"format\":\"eggembt-runlog\",\"version\":1,\"graph\":\"x\"}\n"
                   "{\"type\":\"run\",\"initial\":\"s\",\"steps\":[],\"outcome\":\"open\"}\n"
                   "{\"type\":\"run\",\"initial\":\"s\",\"steps\":[],\"outcome\":\"completed\"}\n");
        const RunLogReadResult r = readRunLog(dir.filePath("bad.jsonl"));
        T_VERIFY(!r.ok);
        T_VERIFY(minitest::contains(r.error, "line 2"));

        T_VERIFY(!readRunLog(dir.filePath("missing.jsonl")).ok);
        // DeepSeek V4.1 Flash: a missing file is a log the writer may create,
        // not a read error (v0.1.2 item 3).
        T_VERIFY(readRunLog(dir.filePath("missing.jsonl")).missing);
    }

    // DeepSeek V4.1 Flash: the mariadb:// grammar (v0.1.2 item 3). The parser
    // is pure, so it is tested without a server; the database round trip is a
    // separate guarded CLI test.
    void mariaDbUrlParsing()
    {
        T_VERIFY(isRunLogUrl("mariadb://localhost/specs"));
        T_VERIFY(isRunLogUrl("MARIADB://localhost/specs"));
        T_VERIFY(!isRunLogUrl("runs.jsonl"));
        T_VERIFY(!isRunLogUrl("mariadb:/localhost/specs"));

        RunLogUrl u = parseRunLogUrl(
            "mariadb://alice:s3cr%40t@db.example:3307/specs/nightly/runs?socket=%2Ftmp%2Fmy.sock");
        T_VERIFY2(u.valid, minitest::cstr(u.error));
        T_COMPARE(u.user, std::string("alice"));
        T_COMPARE(u.password, std::string("s3cr@t"));
        T_COMPARE(u.host, std::string("db.example"));
        T_COMPARE(u.port, 3307u);
        T_COMPARE(u.database, std::string("specs"));
        T_COMPARE(u.log, std::string("nightly/runs"));
        // DeepSeek V4.1 Flash: the URL named its log, so maintenance may
        // delete it (v0.1.3 item 1.2).
        T_VERIFY(u.explicitLog);
        T_COMPARE(u.socket, std::string("/tmp/my.sock"));
        // The password never appears in the display name.
        T_VERIFY(u.display.find("s3cr") == std::string::npos);
        T_COMPARE(u.display,
                  std::string("mariadb://alice@db.example:3307/specs/nightly/runs?socket=/tmp/my.sock"));
        T_COMPARE(runLogDisplayName(
                      "mariadb://alice:s3cr%40t@db.example:3307/specs/nightly/runs?socket=%2Ftmp%2Fmy.sock"),
                  u.display);

        u = parseRunLogUrl("mariadb://localhost/specs");
        T_VERIFY2(u.valid, minitest::cstr(u.error));
        T_COMPARE(u.host, std::string("localhost"));
        T_COMPARE(u.port, 3306u);
        T_COMPARE(u.database, std::string("specs"));
        T_COMPARE(u.log, std::string("default"));
        // DeepSeek V4.1 Flash: no log was named, so "default" is implicit and
        // must never be deleted by a URL that merely omits the log.
        T_VERIFY(!u.explicitLog);
        T_COMPARE(u.display, std::string("mariadb://localhost/specs/default"));

        u = parseRunLogUrl("mariadb://localhost/specs/");
        T_VERIFY2(u.valid, minitest::cstr(u.error));
        T_COMPARE(u.log, std::string("default"));
        T_VERIFY(!u.explicitLog);

        u = parseRunLogUrl("mariadb://[::1]:3307/db/log");
        T_VERIFY2(u.valid, minitest::cstr(u.error));
        T_COMPARE(u.host, std::string("::1"));
        T_COMPARE(u.port, 3307u);
        T_COMPARE(u.display, std::string("mariadb://[::1]:3307/db/log"));

        T_VERIFY(!parseRunLogUrl("mariadb://host").valid);         // no database
        T_VERIFY(!parseRunLogUrl("mariadb://host/").valid);        // empty database
        T_VERIFY(!parseRunLogUrl("mariadb://host:0/db").valid);    // bad port
        T_VERIFY(!parseRunLogUrl("mariadb://host:70000/db").valid);
        T_VERIFY(!parseRunLogUrl("mariadb://host/db/log?bogus=1").valid);
        T_VERIFY(!parseRunLogUrl("mariadb://host/db/log?socket=%zz").valid);
        T_VERIFY(!parseRunLogUrl("mariadb://host/db/log?socket=").valid);

        // Even a malformed URL is printed without its password.
        T_VERIFY(runLogDisplayName("mariadb://u:secret@host").find("secret") == std::string::npos);
    }

    // DeepSeek V4.1 Flash: a command line kept for the record must not keep a
    // database password (v0.2.2). Only the password component changes, and a
    // malformed or passwordless URL stays readable.
    void redactsDatabasePasswords()
    {
        T_COMPARE(redactCommandLine("eggembt run spec.json --simulate"),
                  std::string("eggembt run spec.json --simulate"));
        T_COMPARE(redactCommandLine("eggembt run spec.json --log mariadb://alice:secret@db/specs"),
                  std::string("eggembt run spec.json --log mariadb://alice:***@db/specs"));
        T_COMPARE(redactCommandLine("eggembt report spec.json --log mariadb://alice@db/specs"),
                  std::string("eggembt report spec.json --log mariadb://alice@db/specs"));
        T_COMPARE(redactCommandLine(
                      "eggembt report spec.json --log 'mariadb://alice:s3cr%40t@db:3307/specs?x=1'"),
                  std::string("eggembt report spec.json --log 'mariadb://alice:***@db:3307/specs?x=1'"));
        // Two logs in one command line are two places to redact.
        T_COMPARE(redactCommandLine(
                      "eggembt compare m mariadb://a:one@db/x mariadb://b:two@db/y"),
                  std::string("eggembt compare m mariadb://a:***@db/x mariadb://b:***@db/y"));
        // A colon after the @ belongs to the host and port, not to a password.
        T_COMPARE(redactCommandLine("mariadb://host:3306/specs"), std::string("mariadb://host:3306/specs"));

        // The writer and the reader both redact, so a hand-written session
        // line cannot smuggle a password into the report either.
        TempDir dir;
        const std::string path = dir.filePath("redacted.jsonl");
        std::string err;
        RunLogWriter w;
        RunLogSession s;
        s.command = "eggembt campaign spec.json --log mariadb://alice:secret@db/specs";
        T_VERIFY2(w.open(path, "aaaa", s, &err), minitest::cstr(err));
        T_VERIFY2(w.append(sampleRun("run", RunOutcome::Completed), &err), minitest::cstr(err));
        std::ifstream in(path);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        T_VERIFY(text.find("secret") == std::string::npos);
        T_VERIFY(minitest::contains(text, "mariadb://alice:***@db/specs"));
        const RunLogReadResult r = readRunLog(path);
        T_VERIFY2(r.ok, minitest::cstr(r.error));
        T_COMPARE(r.contents.attempts.size(), std::size_t(1));
        if (r.contents.attempts.size() == 1)
            T_COMPARE(r.contents.attempts[0].command,
                      std::string("eggembt campaign spec.json --log mariadb://alice:***@db/specs"));
    }

    // DeepSeek V4.1 Flash: the campaign log's header, run and campaign
    // entries (doku section 42). Every entry repeats the specification and SUT
    // versions, so a line stays meaningful when the file spans versions.
    void campaignLogWritesHeaderRunAndCampaign()
    {
        TempDir dir;
        const std::string path = dir.filePath("campaign.jsonl");
        Net net;
        net.name = "drink-machine";
        net.specVersion = "2.1.0";
        net.sutVersion = "sut-4711";

        CampaignLog log;
        std::string err;
        T_VERIFY2(log.open(path, net, "eggembt run drink-machine.json --simulate",
                           {"Test Manager: Phase 7 complete", "new SUT build"}, &err),
                  minitest::cstr(err));

        RunReport pass;
        pass.id = 0;
        pass.outcome = RunOutcome::Completed;
        pass.detail = "covered";
        pass.events = 12;
        pass.stimuli = 4;
        pass.dumps = 1;
        pass.newStates = 3;
        pass.newEdges = 5;
        pass.durationMs = 250;
        pass.coverageDone = true;
        pass.milestonesReached = {"drink"};
        pass.notes = {"a note"};
        T_VERIFY2(log.appendRun(pass, &err), minitest::cstr(err));

        RunReport finding;
        finding.id = 1;
        finding.outcome = RunOutcome::ErrorReached;
        finding.detail = "no cup";
        finding.errorsReached = {"overflow"};
        T_VERIFY2(log.appendRun(finding, &err), minitest::cstr(err));

        CampaignReport campaign;
        campaign.runs = {pass, finding};
        campaign.complete = false;
        campaign.stopReason = "max runs";
        campaign.wallMs = 1234;
        campaign.summary.statesKnown = 9;
        campaign.summary.statesCovered = 7;
        campaign.warnings = {"a warning"};
        T_VERIFY2(log.appendCampaign(campaign, &err), minitest::cstr(err));
        log.close();

        const std::vector<JsonValue> lines = readCampaignLog(path);
        T_COMPARE(lines.size(), std::size_t(4));
        if (lines.size() != 4)
            return;

        const JsonValue &header = lines[0];
        T_COMPARE(header.find("type")->asString(), std::string("header"));
        T_COMPARE(header.find("format")->asString(), std::string("eggembt-log"));
        T_COMPARE(header.find("version")->asNumber(), 1.0);
        T_VERIFY(!header.find("tool")->asString().empty());
        T_VERIFY(!header.find("time")->asString().empty());
        T_COMPARE(header.find("spec")->asString(), std::string("drink-machine"));
        T_COMPARE(header.find("spec_version")->asString(), std::string("2.1.0"));
        T_COMPARE(header.find("sut_version")->asString(), std::string("sut-4711"));
        T_COMPARE(header.find("command")->asString(),
                  std::string("eggembt run drink-machine.json --simulate"));
        T_COMPARE(header.find("notes")->items().size(), std::size_t(2));
        T_COMPARE(header.find("notes")->items()[0].asString(),
                  std::string("Test Manager: Phase 7 complete"));

        const JsonValue &run = lines[1];
        T_COMPARE(run.find("type")->asString(), std::string("run"));
        T_COMPARE(run.find("run")->asNumber(), 1.0);
        T_COMPARE(run.find("outcome")->asString(), std::string("completed"));
        T_COMPARE(run.find("verdict")->asString(), std::string("pass"));
        T_COMPARE(run.find("detail")->asString(), std::string("covered"));
        T_COMPARE(run.find("events")->asNumber(), 12.0);
        T_COMPARE(run.find("inputs")->asNumber(), 4.0);
        T_COMPARE(run.find("new_states")->asNumber(), 3.0);
        T_COMPARE(run.find("new_edges")->asNumber(), 5.0);
        T_COMPARE(run.find("duration_ms")->asNumber(), 250.0);
        T_VERIFY(run.find("coverage_done")->asBool());
        T_COMPARE(run.find("milestones_reached")->items()[0].asString(), std::string("drink"));
        T_COMPARE(run.find("notes")->items()[0].asString(), std::string("a note"));
        T_COMPARE(run.find("spec_version")->asString(), std::string("2.1.0"));
        T_COMPARE(run.find("sut_version")->asString(), std::string("sut-4711"));
        T_COMPARE(run.find("command")->asString(),
                  std::string("eggembt run drink-machine.json --simulate"));

        const JsonValue &found = lines[2];
        T_COMPARE(found.find("verdict")->asString(), std::string("finding"));
        T_COMPARE(found.find("errors_reached")->items()[0].asString(), std::string("overflow"));

        const JsonValue &summary = lines[3];
        T_COMPARE(summary.find("type")->asString(), std::string("campaign"));
        T_VERIFY(!summary.find("complete")->asBool());
        T_COMPARE(summary.find("verdict")->asString(), std::string("incomplete"));
        T_COMPARE(summary.find("stop_reason")->asString(), std::string("max runs"));
        T_COMPARE(summary.find("runs")->asNumber(), 2.0);
        T_COMPARE(summary.find("crashes")->asNumber(), 0.0);
        T_COMPARE(summary.find("wall_ms")->asNumber(), 1234.0);
        T_COMPARE(summary.find("coverage")->find("states_known")->asNumber(), 9.0);
        T_COMPARE(summary.find("coverage")->find("states_covered")->asNumber(), 7.0);
        T_COMPARE(summary.find("warnings")->items()[0].asString(), std::string("a warning"));
        T_COMPARE(summary.find("notes")->items().size(), std::size_t(2));
    }

    void campaignLogVerdictWords()
    {
        T_COMPARE(std::string(CampaignLog::runVerdict(RunOutcome::Completed)), std::string("pass"));
        T_COMPARE(std::string(CampaignLog::runVerdict(RunOutcome::ErrorReached)), std::string("finding"));
        T_COMPARE(std::string(CampaignLog::runVerdict(RunOutcome::SutCrashed)), std::string("crash"));
        T_COMPARE(std::string(CampaignLog::runVerdict(RunOutcome::Aborted)), std::string("aborted"));
        T_COMPARE(std::string(CampaignLog::runVerdict(RunOutcome::Deviation)), std::string("fail"));
        T_COMPARE(std::string(CampaignLog::runVerdict(RunOutcome::Quiescence)), std::string("fail"));
        T_COMPARE(std::string(CampaignLog::runVerdict(RunOutcome::Livelock)), std::string("fail"));
        T_COMPARE(std::string(CampaignLog::runVerdict(RunOutcome::PropertyViolated)),
                  std::string("fail"));
    }

    // DeepSeek V4.1 Flash: the campaign log appends across sessions and keeps
    // one header; a foreign file is refused instead of corrupted (doku
    // section 42).
    void campaignLogAppendsAndRefusesForeignFiles()
    {
        TempDir dir;
        const std::string path = dir.filePath("campaign.jsonl");
        Net net;
        net.name = "n";
        net.specVersion = "1";

        CampaignLog first;
        std::string err;
        T_VERIFY2(first.open(path, net, "eggembt run a", {}, &err), minitest::cstr(err));
        RunReport run;
        run.id = 0;
        run.outcome = RunOutcome::Completed;
        T_VERIFY2(first.appendRun(run, &err), minitest::cstr(err));
        first.close();

        CampaignLog second;
        T_VERIFY2(second.open(path, net, "eggembt run b", {}, &err), minitest::cstr(err));
        run.id = 1;
        T_VERIFY2(second.appendRun(run, &err), minitest::cstr(err));
        second.close();

        const std::vector<JsonValue> lines = readCampaignLog(path);
        T_COMPARE(lines.size(), std::size_t(3));
        if (lines.size() == 3) {
            T_COMPARE(lines[0].find("type")->asString(), std::string("header"));
            T_COMPARE(lines[1].find("command")->asString(), std::string("eggembt run a"));
            T_COMPARE(lines[2].find("command")->asString(), std::string("eggembt run b"));
        }

        const std::string foreign = dir.filePath("foreign.jsonl");
        dir.append("foreign.jsonl", "hello\n");
        CampaignLog refused;
        T_VERIFY(!refused.open(foreign, net, "eggembt run c", {}, &err));
        T_VERIFY(minitest::contains(err, "not an eggembt campaign log"));
        T_VERIFY(!refused.isOpen());
    }

    // DeepSeek V4.1 Flash: a campaign id marks the attempt in the campaign
    // log too (v0.1.8 item 2). Every open counts up, and the id is on the
    // header and on every run and campaign entry.
    void campaignLogCampaignIdsAcrossOpens()
    {
        TempDir dir;
        const std::string path = dir.filePath("campaign.jsonl");
        Net net;
        net.name = "drink-machine";
        net.specVersion = "1";

        CampaignLog first;
        std::string err;
        T_VERIFY2(first.open(path, net, "eggembt run a", {}, &err), minitest::cstr(err));
        T_COMPARE(first.campaign(), 1ull);
        RunReport run;
        run.outcome = RunOutcome::Completed;
        T_VERIFY2(first.appendRun(run, &err), minitest::cstr(err));
        CampaignReport campaign;
        campaign.complete = true;
        campaign.stopReason = "covered";
        T_VERIFY2(first.appendCampaign(campaign, &err), minitest::cstr(err));
        first.close();

        CampaignLog second;
        T_VERIFY2(second.open(path, net, "eggembt run b", {}, &err), minitest::cstr(err));
        T_COMPARE(second.campaign(), 2ull);
        run.outcome = RunOutcome::ErrorReached;
        T_VERIFY2(second.appendRun(run, &err), minitest::cstr(err));
        T_VERIFY2(second.appendCampaign(campaign, &err), minitest::cstr(err));
        second.close();

        const std::vector<JsonValue> lines = readCampaignLog(path);
        T_COMPARE(lines.size(), std::size_t(5));
        if (lines.size() != 5)
            return;
        T_COMPARE(lines[0].find("campaign")->asNumber(), 1.0);  // header
        T_COMPARE(lines[1].find("campaign")->asNumber(), 1.0);  // first run
        T_COMPARE(lines[2].find("campaign")->asNumber(), 1.0);  // first campaign
        T_COMPARE(lines[3].find("campaign")->asNumber(), 2.0);  // second run
        T_COMPARE(lines[4].find("campaign")->asNumber(), 2.0);  // second campaign
    }

    // DeepSeek V4.1 Flash: entries written before the id existed are assigned
    // one in memory, in file order (v0.1.8 item 2). Runs before a campaign
    // entry belong to it; the next run opens the next attempt. The file is
    // not rewritten.
    void campaignLogOldEntriesGetImplicitCampaigns()
    {
        TempDir dir;
        const std::string path = dir.filePath("old.jsonl");
        const std::string text =
            "{\"type\":\"header\",\"format\":\"eggembt-log\",\"version\":1,"
            "\"spec\":\"n\",\"spec_version\":\"1\"}\n"
            "{\"type\":\"run\",\"run\":1,\"outcome\":\"completed\"}\n"
            "{\"type\":\"run\",\"run\":2,\"outcome\":\"completed\"}\n"
            "{\"type\":\"campaign\",\"runs\":2,\"complete\":true}\n"
            "{\"type\":\"run\",\"run\":1,\"outcome\":\"completed\"}\n";
        dir.append("old.jsonl", text);

        CampaignLogContents contents;
        std::string err;
        T_VERIFY2(readCampaignLog(path, contents, err), minitest::cstr(err));
        T_VERIFY(contents.warnings.empty());
        T_COMPARE(contents.runs.size(), std::size_t(3));
        T_COMPARE(contents.campaigns.size(), std::size_t(1));
        if (contents.runs.size() != 3 || contents.campaigns.size() != 1)
            return;
        T_COMPARE(contents.runs[0].find("campaign")->asNumber(), 1.0);
        T_COMPARE(contents.runs[1].find("campaign")->asNumber(), 1.0);
        T_COMPARE(contents.campaigns[0].find("campaign")->asNumber(), 1.0);
        T_COMPARE(contents.runs[2].find("campaign")->asNumber(), 2.0);

        // The reader only annotates its copy: the file keeps its old shape,
        // and the next writer continues at the next free id.
        T_COMPARE(readFileText(path), text);
        Net net;
        net.name = "n";
        CampaignLog next;
        T_VERIFY2(next.open(path, net, "eggembt run c", {}, &err), minitest::cstr(err));
        T_COMPARE(next.campaign(), 3ull);
        RunReport run;
        run.outcome = RunOutcome::Completed;
        T_VERIFY2(next.appendRun(run, &err), minitest::cstr(err));
        next.close();
        const std::vector<JsonValue> lines = readCampaignLog(path);
        T_COMPARE(lines.size(), std::size_t(6));
        if (lines.size() == 6)
            T_COMPARE(lines[5].find("campaign")->asNumber(), 3.0);
    }

    // DeepSeek V4.1 Flash: a killed append leaves a partial last line (v0.1.8
    // item 2). The reader reports it and keeps the finished entries; the next
    // writer drops the fragment before appending, so the file stays JSON.
    void campaignLogRepairsTruncatedAppend()
    {
        TempDir dir;
        const std::string path = dir.filePath("campaign.jsonl");
        Net net;
        net.name = "n";
        std::string err;
        {
            CampaignLog log;
            T_VERIFY2(log.open(path, net, "eggembt run a", {}, &err), minitest::cstr(err));
            RunReport run;
            run.outcome = RunOutcome::Completed;
            T_VERIFY2(log.appendRun(run, &err), minitest::cstr(err));
        }
        dir.append("campaign.jsonl", "{\"type\":\"run\",\"run\":");

        CampaignLogContents broken;
        T_VERIFY2(readCampaignLog(path, broken, err), minitest::cstr(err));
        T_COMPARE(broken.runs.size(), std::size_t(1));
        T_COMPARE(broken.warnings.size(), std::size_t(1));
        if (!broken.warnings.empty())
            T_VERIFY(minitest::contains(broken.warnings[0], "truncated"));

        CampaignLog log;
        T_VERIFY2(log.open(path, net, "eggembt run b", {}, &err), minitest::cstr(err));
        T_COMPARE(log.campaign(), 2ull);
        RunReport run;
        run.outcome = RunOutcome::Completed;
        T_VERIFY2(log.appendRun(run, &err), minitest::cstr(err));
        log.close();

        CampaignLogContents repaired;
        T_VERIFY2(readCampaignLog(path, repaired, err), minitest::cstr(err));
        T_VERIFY(repaired.warnings.empty());
        T_COMPARE(repaired.runs.size(), std::size_t(2));
        if (repaired.runs.size() == 2) {
            T_COMPARE(repaired.runs[0].find("campaign")->asNumber(), 1.0);
            T_COMPARE(repaired.runs[1].find("campaign")->asNumber(), 2.0);
        }
        // Every line parses now; the fragment is gone.
        const std::vector<JsonValue> lines = readCampaignLog(path);
        T_COMPARE(lines.size(), std::size_t(3));  // header and two runs
    }
};

int main()
{
    T_RUN(TstRunLogIO, roundTrip);
    T_RUN(TstRunLogIO, usageCapRoundTrip);  // DeepSeek V4.1 Flash
    T_RUN(TstRunLogIO, firstErrorRoundTrip);  // DeepSeek V4.1 Flash
    T_RUN(TstRunLogIO, hookRunsRoundTrip);  // GLM-5.3-Flash
    T_RUN(TstRunLogIO, eventRunsRoundTrip);
    T_RUN(TstRunLogIO, eventNotesAreBounded);  // DeepSeek V4.1 Flash
    T_RUN(TstRunLogIO, boundedNoteKeepsUtf8Boundary);  // DeepSeek V4.1 Flash
    T_RUN(TstRunLogIO, timingSplitAndCrashKindRoundTrip);  // DeepSeek V4.1 Flash
    T_RUN(TstRunLogIO, oldLogWithoutSplitFieldsLoads);     // DeepSeek V4.1 Flash
    T_RUN(TstRunLogIO, appendsAcrossSessions);
    T_RUN(TstRunLogIO, attemptsAcrossSessions);  // DeepSeek V4.1 Flash
    T_RUN(TstRunLogIO, quiescenceChecksFitTheTimer);  // DeepSeek V4.1 Flash
    T_RUN(TstRunLogIO, oldLogWithoutMarkersIsAttemptOne);  // DeepSeek V4.1 Flash
    T_RUN(TstRunLogIO, concatenatedLogStartsNewAttempt);  // DeepSeek V4.1 Flash
    T_RUN(TstRunLogIO, refusesLogOfAnotherModel);
    T_RUN(TstRunLogIO, toleratesTruncatedLastLine);
    T_RUN(TstRunLogIO, damagedLineInTheMiddleIsAnError);
    T_RUN(TstRunLogIO, temporalPropertiesRoundTrip);  // DeepSeek V4.1 Flash
    T_RUN(TstRunLogIO, temporalCoverageRoundTrip);  // DeepSeek V4.1 Flash (T24 C.a)
    T_RUN(TstRunLogIO, rejectsGarbageAndUnknownOutcome);
    T_RUN(TstRunLogIO, mariaDbUrlParsing);  // DeepSeek V4.1 Flash
    T_RUN(TstRunLogIO, redactsDatabasePasswords);  // DeepSeek V4.1 Flash
    T_RUN(TstRunLogIO, campaignLogWritesHeaderRunAndCampaign);  // DeepSeek V4.1 Flash
    T_RUN(TstRunLogIO, campaignLogVerdictWords);  // DeepSeek V4.1 Flash
    T_RUN(TstRunLogIO, campaignLogAppendsAndRefusesForeignFiles);  // DeepSeek V4.1 Flash
    T_RUN(TstRunLogIO, campaignLogCampaignIdsAcrossOpens);  // DeepSeek V4.1 Flash
    T_RUN(TstRunLogIO, campaignLogOldEntriesGetImplicitCampaigns);  // DeepSeek V4.1 Flash
    T_RUN(TstRunLogIO, campaignLogRepairsTruncatedAppend);  // DeepSeek V4.1 Flash
    return T_SUMMARY();
}
