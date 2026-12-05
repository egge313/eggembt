#include "MiniTest.h"
#include "TempDir.h"
#include "io/CampaignLog.h"  // DeepSeek V4.1 Flash: the campaign log (doku section 42)
#include "io/RunLogIO.h"
#include "io/RunLogUrl.h"  // DeepSeek V4.1 Flash: mariadb:// run logs (v0.1.2 item 3)

#include <fstream>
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
};

int main()
{
    T_RUN(TstRunLogIO, roundTrip);
    T_RUN(TstRunLogIO, hookRunsRoundTrip);  // GLM-5.3-Flash
    T_RUN(TstRunLogIO, eventRunsRoundTrip);
    T_RUN(TstRunLogIO, timingSplitAndCrashKindRoundTrip);  // DeepSeek V4.1 Flash
    T_RUN(TstRunLogIO, oldLogWithoutSplitFieldsLoads);     // DeepSeek V4.1 Flash
    T_RUN(TstRunLogIO, appendsAcrossSessions);
    T_RUN(TstRunLogIO, refusesLogOfAnotherModel);
    T_RUN(TstRunLogIO, toleratesTruncatedLastLine);
    T_RUN(TstRunLogIO, damagedLineInTheMiddleIsAnError);
    T_RUN(TstRunLogIO, rejectsGarbageAndUnknownOutcome);
    T_RUN(TstRunLogIO, mariaDbUrlParsing);  // DeepSeek V4.1 Flash
    T_RUN(TstRunLogIO, campaignLogWritesHeaderRunAndCampaign);  // DeepSeek V4.1 Flash
    T_RUN(TstRunLogIO, campaignLogVerdictWords);  // DeepSeek V4.1 Flash
    T_RUN(TstRunLogIO, campaignLogAppendsAndRefusesForeignFiles);  // DeepSeek V4.1 Flash
    return T_SUMMARY();
}
