#include "io/RunLogIO.h"

#include "Version.h"
#include "engine/Json.h"
#include "io/CampaignLog.h"  // the shared UTC stamp
#include "io/MariaDb.h"
#include "io/RunLogUrl.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <sstream>
#include <system_error>
#include <utility>

namespace pn {

namespace {

constexpr int kFormatVersion = 1;
// The database layout version (v0.2.0; the migration ladder is v0.2.7). It is
// separate from the run-log JSON format: this number says which columns and
// constraints the tables have. A reader refuses a database with a larger
// number instead of discovering a missing column halfway through; a writer
// migrates an older layout forward through the statements below, then stamps
// every log with the version it has just written.
constexpr int kSchemaVersion = 2;

std::string headerLine(const std::string &fingerprint)
{
    JsonValue o = JsonValue::object();
    o.set("type", JsonValue::string("header"));
    o.set("format", JsonValue::string("eggembt-runlog"));
    o.set("version", JsonValue::number(kFormatVersion));
    o.set("graph", JsonValue::string(fingerprint));
    return o.dump() + "\n";
}

// DeepSeek V4.1 Flash: one attempt starts here (v0.1.8 item 1). The reader
// assigns the file-local number; the recorded number is documentation for a
// human and a hint for a log whose markers were merged by hand.
std::string sessionLine(unsigned long long attempt, const RunLogSession &session)
{
    JsonValue o = JsonValue::object();
    o.set("type", JsonValue::string("session"));
    o.set("attempt", JsonValue::number(static_cast<double>(attempt)));
    o.set("time", JsonValue::string(campaignLogTime()));
    o.set("tool", JsonValue::string(session.tool.empty() ? EGGEMBT_VERSION : session.tool));
    if (session.quiescenceMs > 0)
        o.set("quiescence_ms", JsonValue::number(static_cast<double>(session.quiescenceMs)));
    if (!session.command.empty())
        o.set("command", JsonValue::string(redactCommandLine(session.command)));
    return o.dump() + "\n";
}

std::string runLine(const PersistedRun &r, unsigned long long attempt,
                    bool *notesTruncated = nullptr)
{
    if (notesTruncated)
        *notesTruncated = false;
    JsonValue o = JsonValue::object();
    o.set("type", JsonValue::string("run"));
    o.set("attempt", JsonValue::number(static_cast<double>(attempt)));
    o.set("initial", JsonValue::string(r.initialMarking));

    JsonValue steps = JsonValue::array();
    for (const std::string &t : r.transitions)
        steps.push(JsonValue::string(t));
    o.set("steps", steps);

    bool anyTruncated = false;
    if (!r.events.empty()) {
        JsonValue events = JsonValue::array();
        for (const SutEvent &e : r.events) {
            JsonValue eo = JsonValue::object();
            eo.set("kind", JsonValue::string(toString(e.kind)));
            if (!e.label.empty())
                eo.set("label", JsonValue::string(e.label));
            // DeepSeek V4.1 Flash: an agent annotation travels with its event,
            // so a debugger command's output survives in the run log (v0.1.3
            // item 2). It is free text and never parsed by the tracker. The
            // stored form is bounded (v0.2.7, TODO.md item 7) so one hot
            // breakpoint cannot make the log grow without a limit.
            if (!e.note.empty()) {
                bool truncated = false;
                const std::string note = boundedEventNote(e.note, &truncated);
                eo.set("note", JsonValue::string(note));
                anyTruncated = anyTruncated || truncated;
            }
            // DeepSeek V4.1 Flash: the structured death category travels with
            // the event (v0.1.5 item 3); the label stays the readable text.
            if (!e.crashKind.empty())
                eo.set("crash_kind", JsonValue::string(e.crashKind));
            if (e.timestampMs != 0)
                eo.set("t", JsonValue::number(static_cast<double>(e.timestampMs)));
            events.push(eo);
        }
        o.set("events", events);
    }
    if (anyTruncated) {
        o.set("notes_truncated", JsonValue::boolean(true));
        if (notesTruncated)
            *notesTruncated = true;
    }

    // DeepSeek V4.1 Flash: every certainly credited transition visit, with
    // the event interval that carried it (v0.1.4 item 5). An old log has no
    // such array and still replays exactly.
    if (!r.timings.empty()) {
        JsonValue timings = JsonValue::array();
        for (const PersistedTransitionTiming &t : r.timings) {
            JsonValue to = JsonValue::object();
            to.set("transition", JsonValue::string(t.transition));
            to.set("ms", JsonValue::number(static_cast<double>(t.durationMs)));
            if (!t.measured)
                to.set("measured", JsonValue::boolean(false));
            // DeepSeek V4.1 Flash: the split intervals (v0.1.5 item 1). Only
            // measured ones are written, so an old reader ignores them and a
            // log without them still loads.
            if (t.inputToOutputMeasured) {
                to.set("in_out_ms", JsonValue::number(static_cast<double>(t.inputToOutputMs)));
                to.set("in_out_measured", JsonValue::boolean(true));
            }
            if (t.endToEndMeasured) {
                to.set("e2e_ms", JsonValue::number(static_cast<double>(t.endToEndMs)));
                to.set("e2e_measured", JsonValue::boolean(true));
            }
            timings.push(std::move(to));
        }
        o.set("timings", timings);
    }

    o.set("outcome", JsonValue::string(toString(r.outcome)));
    // DeepSeek V4.1 Flash: the termination class (v0.2.8, TODO.md item 11).
    // A capped run keeps outcome "completed"; this key says why it stopped.
    if (r.usageCap)
        o.set("termination", JsonValue::string("usage-cap"));
    // DeepSeek V4.1 Flash: the first error the run reached (v0.2.9, TODO.md
    // item 7). The key is absent in older logs and when no error occurred.
    if (r.firstError.kind != ErrorSiteKind::None) {
        JsonValue fe = JsonValue::object();
        fe.set("kind", JsonValue::string(toString(r.firstError.kind)));
        fe.set("name", JsonValue::string(r.firstError.name));
        fe.set("step", JsonValue::number(static_cast<double>(r.firstError.stepIndex)));
        o.set("first_error", std::move(fe));
    }
    if (!r.detail.empty())
        o.set("detail", JsonValue::string(r.detail));
    if (!r.note.empty())
        o.set("note", JsonValue::string(r.note));
    // GLM-5.3-Flash: which crash entry the run's spontaneous death was
    // attributed to (the rebuild cannot re-derive it from the recording).
    if (!r.crashAttribution.empty())
        o.set("crash_attribution", JsonValue::string(r.crashAttribution));
    // DeepSeek V4.1 Flash: the structured death category (v0.1.5 item 3).
    if (!r.crashKind.empty())
        o.set("crash_kind", JsonValue::string(r.crashKind));
    if (!r.crashAttempts.empty()) {
        JsonValue attempts = JsonValue::array();
        for (const std::string &k : r.crashAttempts)
            attempts.push(JsonValue::string(k));
        o.set("crash_attempts", attempts);
    }

    // GLM-5.3-Flash: the command hooks this run executed (they travel with
    // the run so the report shows the evidence of every data check after a
    // restore; the commands are NOT re-executed on restore/replay).
    if (!r.hooks.empty()) {
        JsonValue hooks = JsonValue::array();
        for (const HookRecord &h : r.hooks) {
            JsonValue hobj = JsonValue::object();
            hobj.set("transition", JsonValue::string(h.transition));
            hobj.set("label", JsonValue::string(h.label));
            hobj.set("async", JsonValue::boolean(h.async));
            hobj.set("status", JsonValue::string(h.status));
            if (h.exit != kHookNoExit)
                hobj.set("exit", JsonValue::number(h.exit));
            hobj.set("output", JsonValue::string(h.output));
            hooks.push(hobj);
        }
        o.set("hooks", hooks);
    }

    // DeepSeek V4.1 Flash: temporal property verdicts (v0.3.7, TODO.md item
    // T17). Older logs have no such key and still load.
    if (!r.temporal.empty()) {
        JsonValue properties = JsonValue::array();
        for (const TemporalResult &p : r.temporal) {
            JsonValue pobj = JsonValue::object();
            pobj.set("name", JsonValue::string(p.name));
            pobj.set("kind", JsonValue::string(toString(p.kind)));
            pobj.set("formula", JsonValue::string(p.formula));
            pobj.set("status", JsonValue::string(toString(p.status)));
            pobj.set("step", JsonValue::number(static_cast<double>(p.step)));
            // DeepSeek V4.1 Flash (T24 C.a): optional per-run residual
            // coverage facts travel as additive fields with the verdict;
            // only stable residual ids are stored, never pool indices.
            if (p.coverageRecorded) {
                JsonValue reached = JsonValue::array();
                for (const std::string &id : p.residualsReached)
                    reached.push(JsonValue::string(id));
                pobj.set("residuals_reached", std::move(reached));
                pobj.set("distinct_residuals",
                         JsonValue::number(static_cast<double>(p.residualsReached.size())));
                pobj.set("vacuous", JsonValue::boolean(p.vacuous));
                pobj.set("antecedent_applicable", JsonValue::boolean(p.antecedentApplicable));
                pobj.set("antecedent_triggered", JsonValue::boolean(p.antecedentTriggered));
            }
            properties.push(std::move(pobj));
        }
        o.set("properties", properties);
    }

    if (!r.dumps.empty()) {
        JsonValue dumps = JsonValue::array();
        for (const DumpRecord &d : r.dumps) {
            JsonValue dobj = JsonValue::object();
            dobj.set("step", JsonValue::number(d.stepIndex));
            dobj.set("marking", JsonValue::string(d.marking));
            dobj.set("mode", JsonValue::string(toString(d.mode)));
            JsonValue files = JsonValue::array();
            for (const std::string &f : d.files)
                files.push(JsonValue::string(f));
            dobj.set("files", files);
            dobj.set("stack", JsonValue::string(d.stackText));
            dumps.push(dobj);
        }
        o.set("dumps", dumps);
    }
    return o.dump() + "\n";
}

std::string stringOf(const JsonValue &o, const char *key)
{
    const JsonValue *v = o.find(key);
    return v ? v->asString() : std::string();
}

bool runFromJson(const JsonValue &o, PersistedRun &r, std::string *err)
{
    const JsonValue *initial = o.find("initial");
    if (!initial || !initial->isString()) {
        *err = "missing string \"initial\"";
        return false;
    }
    r.initialMarking = initial->asString();

    const JsonValue *steps = o.find("steps");
    if (!steps || !steps->isArray()) {
        *err = "missing array \"steps\"";
        return false;
    }
    for (const JsonValue &v : steps->items()) {
        if (!v.isString()) {
            *err = "\"steps\" must contain only strings";
            return false;
        }
        r.transitions.push_back(v.asString());
    }

    if (const JsonValue *events = o.find("events")) {
        for (const JsonValue &ev : events->items()) {
            SutEvent e;
            if (!parseEventKind(stringOf(ev, "kind"), e.kind)) {
                *err = "unknown event \"kind\"";
                return false;
            }
            e.label = stringOf(ev, "label");
            e.note = stringOf(ev, "note");  // DeepSeek V4.1 Flash: agent annotation
            e.crashKind = stringOf(ev, "crash_kind");  // DeepSeek V4.1 Flash
            if (const JsonValue *t = ev.find("t"))
                e.timestampMs = static_cast<std::int64_t>(t->asNumber());
            r.events.push_back(std::move(e));
        }
    }

    if (!parseOutcome(stringOf(o, "outcome"), r.outcome)) {
        *err = "missing or unknown \"outcome\"";
        return false;
    }
    // DeepSeek V4.1 Flash: an absent key is an ordinary run; an unknown
    // class is ignored so a newer writer can add classes without breaking
    // older readers (v0.2.8, TODO.md item 11).
    r.usageCap = stringOf(o, "termination") == "usage-cap";
    // DeepSeek V4.1 Flash: the first error the run reached (v0.2.9, TODO.md
    // item 7). An older log has no such key and an unknown kind is an error:
    // silently losing the trace-to-error site would misreport the run.
    if (const JsonValue *fe = o.find("first_error")) {
        if (!parseErrorSiteKind(stringOf(*fe, "kind"), r.firstError.kind)) {
            *err = "unknown first_error \"kind\"";
            return false;
        }
        r.firstError.name = stringOf(*fe, "name");
        if (const JsonValue *step = fe->find("step"))
            r.firstError.stepIndex = static_cast<std::uint32_t>(step->asNumber());
    }
    // DeepSeek V4.1 Flash: transition visit statistics (v0.1.4 item 5).
    if (const JsonValue *timings = o.find("timings")) {
        for (const JsonValue &tv : timings->items()) {
            PersistedTransitionTiming rec;
            rec.transition = stringOf(tv, "transition");
            if (const JsonValue *ms = tv.find("ms"))
                rec.durationMs = static_cast<std::uint64_t>(ms->asNumber());
            rec.measured = !(tv.find("measured") && !tv.find("measured")->asBool());
            // DeepSeek V4.1 Flash: the split intervals (v0.1.5 item 1); an old
            // log has neither key and keeps both flags false.
            if (const JsonValue *ms = tv.find("in_out_ms"))
                rec.inputToOutputMs = static_cast<std::uint64_t>(ms->asNumber());
            rec.inputToOutputMeasured =
                tv.find("in_out_measured") && tv.find("in_out_measured")->asBool();
            if (const JsonValue *ms = tv.find("e2e_ms"))
                rec.endToEndMs = static_cast<std::uint64_t>(ms->asNumber());
            rec.endToEndMeasured =
                tv.find("e2e_measured") && tv.find("e2e_measured")->asBool();
            r.timings.push_back(std::move(rec));
        }
    }
    r.detail = stringOf(o, "detail");
    r.note = stringOf(o, "note");
    r.crashAttribution = stringOf(o, "crash_attribution");  // GLM-5.3-Flash
    r.crashKind = stringOf(o, "crash_kind");                // DeepSeek V4.1 Flash
    if (const JsonValue *attempts = o.find("crash_attempts"))
        for (const JsonValue &k : attempts->items())
            r.crashAttempts.push_back(k.asString());

    // GLM-5.3-Flash: the command hooks this run executed (adopted into the
    // rebuilt run records; never re-executed).
    if (const JsonValue *hooks = o.find("hooks")) {
        for (const JsonValue &hv : hooks->items()) {
            HookRecord rec;
            rec.transition = stringOf(hv, "transition");
            rec.label = stringOf(hv, "label");
            rec.async = hv.find("async") ? hv.find("async")->asBool() : false;
            rec.status = stringOf(hv, "status");
            if (const JsonValue *ex = hv.find("exit"))
                rec.exit = static_cast<int>(ex->asNumber());
            rec.output = stringOf(hv, "output");
            r.hooks.push_back(std::move(rec));
        }
    }

    // DeepSeek V4.1 Flash: temporal property verdicts (v0.3.7, TODO.md item
    // T17). An unknown kind or status is an error: a report must not drop a
    // violation or invent a verdict.
    if (const JsonValue *properties = o.find("properties")) {
        for (const JsonValue &pv : properties->items()) {
            TemporalResult rec;
            rec.name = stringOf(pv, "name");
            if (!parseTemporalKind(stringOf(pv, "kind"), rec.kind)) {
                *err = "unknown property \"kind\"";
                return false;
            }
            rec.formula = stringOf(pv, "formula");
            if (!parseTemporalStatus(stringOf(pv, "status"), rec.status)) {
                *err = "unknown property \"status\"";
                return false;
            }
            if (const JsonValue *step = pv.find("step"))
                rec.step = static_cast<std::uint32_t>(step->asNumber());
            // DeepSeek V4.1 Flash (T24 C.a): an older log has none of these
            // keys and reads as a run without recorded coverage. The stable
            // id list is the marker; sort/unique keeps replay canonical.
            if (const JsonValue *reached = pv.find("residuals_reached")) {
                if (!reached->isArray()) {
                    *err = "property \"residuals_reached\" is not an array";
                    return false;
                }
                rec.coverageRecorded = true;
                for (const JsonValue &id : reached->items()) {
                    if (!id.isString()) {
                        *err = "property \"residuals_reached\" holds a non-string";
                        return false;
                    }
                    rec.residualsReached.push_back(id.asString());
                }
                std::sort(rec.residualsReached.begin(), rec.residualsReached.end());
                rec.residualsReached.erase(
                    std::unique(rec.residualsReached.begin(), rec.residualsReached.end()),
                    rec.residualsReached.end());
                if (const JsonValue *v = pv.find("vacuous"))
                    rec.vacuous = v->asBool(rec.vacuous);
                if (const JsonValue *v = pv.find("antecedent_applicable"))
                    rec.antecedentApplicable = v->asBool(rec.antecedentApplicable);
                if (const JsonValue *v = pv.find("antecedent_triggered"))
                    rec.antecedentTriggered = v->asBool(rec.antecedentTriggered);
            }
            r.temporal.push_back(std::move(rec));
        }
    }

    if (const JsonValue *dumps = o.find("dumps")) {
        for (const JsonValue &dv : dumps->items()) {
            DumpRecord rec;
            if (const JsonValue *step = dv.find("step"))
                rec.stepIndex = static_cast<std::uint32_t>(step->asNumber());
            rec.marking = stringOf(dv, "marking");
            if (!parseDumpMode(stringOf(dv, "mode"), rec.mode)) {
                *err = "unknown dump \"mode\"";
                return false;
            }
            if (const JsonValue *files = dv.find("files"))
                for (const JsonValue &f : files->items())
                    rec.files.push_back(f.asString());
            rec.stackText = stringOf(dv, "stack");
            r.dumps.push_back(std::move(rec));
        }
    }
    return true;
}

// Parses the header line; returns the fingerprint in `graph`.
bool parseHeader(const std::string &line, std::string &graph, std::string *err)
{
    JsonValue o;
    if (!JsonValue::parse(line, o) || !o.isObject()) {
        *err = "first line is not a valid header";
        return false;
    }
    // DeepSeek V4.1 Flash: logs written before the rename say "mbt-runlog"; they
    // are still readable, new logs use the new tag.
    const std::string format = stringOf(o, "format");
    if (stringOf(o, "type") != "header" || (format != "eggembt-runlog" && format != "mbt-runlog")) {
        *err = "not an eggembt run log";
        return false;
    }
    const JsonValue *version = o.find("version");
    if (!version || static_cast<int>(version->asNumber()) != kFormatVersion) {
        *err = "unsupported run log version";
        return false;
    }
    graph = stringOf(o, "graph");
    return true;
}

bool isBlank(const std::string &s)
{
    return s.find_first_not_of(" \t\r\n") == std::string::npos;
}

// DeepSeek V4.1 Flash: the attempt number recorded in a session or run line
// (v0.1.8 item 1).  A missing, non-numeric or non-positive value is 0, which
// means "not recorded"; the reader then groups by session and header
// boundaries instead.
unsigned long long recordedAttempt(const JsonValue &o)
{
    const JsonValue *v = o.find("attempt");
    if (!v || !v->isNumber())
        return 0;
    const double d = v->asNumber();
    if (d < 1 || d != static_cast<double>(static_cast<unsigned long long>(d)))
        return 0;
    return static_cast<unsigned long long>(d);
}

// DeepSeek V4.1 Flash: the quiescence timer on a session line (journal §59).
// A missing or malformed value is 0, which means "not recorded"; the report
// then has nothing to compare against and stays silent.
unsigned long long recordedQuiescence(const JsonValue &o)
{
    const JsonValue *v = o.find("quiescence_ms");
    if (!v || !v->isNumber())
        return 0;
    const double d = v->asNumber();
    if (d < 0 || d != static_cast<double>(static_cast<unsigned long long>(d)))
        return 0;
    return static_cast<unsigned long long>(d);
}

// The database stores explicit attempt numbers, so the reader can keep them.
// A run from before the column existed has 0 and joins attempt 1.  Attempt
// metadata comes from the session table; a run whose attempt has no session
// row (an upgraded database) gets an empty synthetic entry.
std::size_t ensureAttempt(RunLogContents &contents, unsigned long long id,
                          const std::string &started = std::string(),
                          const std::string &tool = std::string(),
                          const std::string &command = std::string(),
                          unsigned long long quiescenceMs = 0)
{
    for (std::size_t i = 0; i < contents.attempts.size(); ++i)
        if (contents.attempts[i].id == id)
            return i;
    RunLogAttempt attempt;
    attempt.id = id;
    attempt.started = started;
    attempt.tool = tool;
    attempt.command = command;
    attempt.quiescenceMs = quiescenceMs;
    contents.attempts.push_back(std::move(attempt));
    return contents.attempts.size() - 1;
}

bool readWhole(const std::string &path, std::string &out)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return false;
    std::ostringstream buffer;
    buffer << in.rdbuf();
    out = buffer.str();
    return true;
}

// --- the optional database backend (v0.1.2 item 3) --------------------------

// The two tables store one row per named log and one row per run. The run's
// full JSON is kept beside the queryable columns, so the database and the file
// backend feed the same reader and neither can drift from the other.
constexpr const char *kSchema[] = {
    "CREATE TABLE IF NOT EXISTS eggembt_logs ("
    " name VARCHAR(191) NOT NULL,"
    " format VARCHAR(32) NOT NULL,"
    " format_version INT NOT NULL,"
    // DeepSeek V4.1 Flash: the database layout version (v0.2.0). The writer
    // stamps it on creation; a reader refuses a larger number.
    " schema_version INT NOT NULL DEFAULT 1,"
    " graph VARCHAR(191) NOT NULL,"
    " created_at TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP,"
    " PRIMARY KEY (name)"
    ") ENGINE=InnoDB DEFAULT CHARSET=utf8mb4",

    // DeepSeek V4.1 Flash: one row per attempt (campaign invocation), the
    // database counterpart of the file log's session line (v0.1.8 item 1).
    // The stamp is kept as the same ISO-8601 UTC text the file uses, so the
    // two backends report the same metadata. A database written before this
    // table existed has no rows; its runs are attempt 1.
    "CREATE TABLE IF NOT EXISTS eggembt_sessions ("
    " log_name VARCHAR(191) NOT NULL,"
    " attempt BIGINT UNSIGNED NOT NULL,"
    " started VARCHAR(32) NOT NULL,"
    " tool VARCHAR(64) NOT NULL,"
    " command TEXT NOT NULL,"
    // DeepSeek V4.1 Flash: the timer the attempt ran with (v0.2.0); 0 means
    // that an older session did not record it.
    " quiescence_ms BIGINT UNSIGNED NOT NULL DEFAULT 0,"
    " PRIMARY KEY (log_name, attempt),"
    " CONSTRAINT eggembt_sessions_log FOREIGN KEY (log_name)"
    "   REFERENCES eggembt_logs(name) ON DELETE CASCADE"
    ") ENGINE=InnoDB DEFAULT CHARSET=utf8mb4",

    "CREATE TABLE IF NOT EXISTS eggembt_runs ("
    " log_name VARCHAR(191) NOT NULL,"
    " seq BIGINT UNSIGNED NOT NULL,"
    // DeepSeek V4.1 Flash: the file-local attempt (v0.1.8 item 1). Old rows
    // keep 0, which readers treat as attempt 1.
    " attempt BIGINT UNSIGNED NOT NULL DEFAULT 0,"
    " initial_marking VARCHAR(255) NOT NULL,"
    " outcome VARCHAR(32) NOT NULL,"
    " detail TEXT NOT NULL,"
    " note TEXT NOT NULL,"
    " crash_attribution VARCHAR(255) NOT NULL,"
    // DeepSeek V4.1 Flash: the structured death category (v0.1.5 item 3).
    " crash_kind VARCHAR(64) NOT NULL,"
    // DeepSeek V4.1 Flash: whether any event note in this run's JSON was cut
    // by the stored-note limit (v0.2.7, TODO.md items 7 and 8). The marker in
    // the note says which one and how much; this column makes the question
    // queryable in SQL.
    " note_truncated TINYINT(1) NOT NULL DEFAULT 0,"
    " run_json LONGTEXT NOT NULL,"
    " recorded_at TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP,"
    " PRIMARY KEY (log_name, seq),"
    " CONSTRAINT eggembt_runs_log FOREIGN KEY (log_name)"
    "   REFERENCES eggembt_logs(name) ON DELETE CASCADE"
    ") ENGINE=InnoDB DEFAULT CHARSET=utf8mb4",

    // DeepSeek V4.1 Flash: per-run transition statistics (v0.1.4 item 5).
    // One row per transition and run, so a weekly report is a GROUP BY over
    // visits and measured durations; deleting a run or log cascades.
    "CREATE TABLE IF NOT EXISTS eggembt_transitions ("
    " log_name VARCHAR(191) NOT NULL,"
    " seq BIGINT UNSIGNED NOT NULL,"
    " transition_id VARCHAR(255) NOT NULL,"
    " visits BIGINT UNSIGNED NOT NULL,"
    " measured BIGINT UNSIGNED NOT NULL,"
    " total_ms BIGINT UNSIGNED NOT NULL,"
    " min_ms BIGINT UNSIGNED NOT NULL,"
    " max_ms BIGINT UNSIGNED NOT NULL,"
    // DeepSeek V4.1 Flash: the split intervals (v0.1.5 item 1).
    " input_measured BIGINT UNSIGNED NOT NULL,"
    " input_total_ms BIGINT UNSIGNED NOT NULL,"
    " input_min_ms BIGINT UNSIGNED NOT NULL,"
    " input_max_ms BIGINT UNSIGNED NOT NULL,"
    " end_measured BIGINT UNSIGNED NOT NULL,"
    " end_total_ms BIGINT UNSIGNED NOT NULL,"
    " end_min_ms BIGINT UNSIGNED NOT NULL,"
    " end_max_ms BIGINT UNSIGNED NOT NULL,"
    " PRIMARY KEY (log_name, seq, transition_id),"
    " CONSTRAINT eggembt_transitions_run FOREIGN KEY (log_name, seq)"
    "   REFERENCES eggembt_runs(log_name, seq) ON DELETE CASCADE"
    ") ENGINE=InnoDB DEFAULT CHARSET=utf8mb4",

    // DeepSeek V4.1 Flash: the schema grew without a format bump (v0.1.5
    // items 1 and 3). CREATE TABLE IF NOT EXISTS cannot add columns to an
    // existing database, so the writer migrates both tables in place. The
    // clauses are idempotent on MariaDB; an old database keeps working with
    // zero values for the new aggregates until its next write.
    "ALTER TABLE eggembt_runs"
    " ADD COLUMN IF NOT EXISTS crash_kind VARCHAR(64) NOT NULL DEFAULT '',"
    " ADD COLUMN IF NOT EXISTS attempt BIGINT UNSIGNED NOT NULL DEFAULT 0",

    "ALTER TABLE eggembt_transitions"
    " ADD COLUMN IF NOT EXISTS input_measured BIGINT UNSIGNED NOT NULL DEFAULT 0,"
    " ADD COLUMN IF NOT EXISTS input_total_ms BIGINT UNSIGNED NOT NULL DEFAULT 0,"
    " ADD COLUMN IF NOT EXISTS input_min_ms BIGINT UNSIGNED NOT NULL DEFAULT 0,"
    " ADD COLUMN IF NOT EXISTS input_max_ms BIGINT UNSIGNED NOT NULL DEFAULT 0,"
    " ADD COLUMN IF NOT EXISTS end_measured BIGINT UNSIGNED NOT NULL DEFAULT 0,"
    " ADD COLUMN IF NOT EXISTS end_total_ms BIGINT UNSIGNED NOT NULL DEFAULT 0,"
    " ADD COLUMN IF NOT EXISTS end_min_ms BIGINT UNSIGNED NOT NULL DEFAULT 0,"
    " ADD COLUMN IF NOT EXISTS end_max_ms BIGINT UNSIGNED NOT NULL DEFAULT 0",

    // DeepSeek V4.1 Flash: the version marker and the per-attempt timer
    // (v0.2.0). Adding the marker with its default stamps an old database 1
    // on its next write; adding the timer leaves old sessions at 0.
    "ALTER TABLE eggembt_logs"
    " ADD COLUMN IF NOT EXISTS schema_version INT NOT NULL DEFAULT 1",

    "ALTER TABLE eggembt_sessions"
    " ADD COLUMN IF NOT EXISTS quiescence_ms BIGINT UNSIGNED NOT NULL DEFAULT 0"};

// DeepSeek V4.1 Flash: schema version 2 (v0.2.7, TODO.md item 8). Each block
// is the migration from the previous version; every statement is idempotent,
// so applying it to a fresh table or to one that already has the column is
// harmless. A future additive change appends a block and bumps
// kSchemaVersion; a change that cannot be applied in place is not attempted
// (see the manual's policy) and needs a new table or an export/recreate step.
constexpr const char *kSchemaV2[] = {
    "ALTER TABLE eggembt_runs"
    " ADD COLUMN IF NOT EXISTS note_truncated TINYINT(1) NOT NULL DEFAULT 0"};

bool connectLog(const std::string &path, RunLogUrl *url, MariaDb *db, std::string *error)
{
    *url = parseRunLogUrl(path);
    if (!url->valid) {
        *error = "invalid run log URL: " + url->error;
        return false;
    }
    MariaDbConfig config;
    config.user = url->user;
    config.password = url->password;
    config.host = url->host;
    config.port = url->port;
    config.database = url->database;
    config.socket = url->socket;
    if (!db->open(config, error)) {
        *error = url->display + ": " + *error;
        return false;
    }
    return true;
}

// DeepSeek V4.1 Flash: read the layout version this database records
// (v0.2.7, TODO.md item 8). A table without the marker column is the
// pre-versioning layout, version 0; a missing table is an empty database,
// also 0. The per-log marker is a database-wide promise because the tables
// span the logs, so the highest value wins.
bool readSchemaVersion(MariaDb &db, const RunLogUrl &url, int *version, std::string *error)
{
    *version = 0;
    std::vector<std::vector<std::string>> rows;
    std::string err;
    if (!db.select("SELECT COALESCE(MAX(schema_version), 0) FROM eggembt_logs", &rows, &err)) {
        if (db.lastErrorWasMissingTable() || db.lastErrorWasUnknownColumn())
            return true;
        if (error)
            *error = url.display + ": " + err;
        return false;
    }
    if (!rows.empty() && !rows[0].empty())
        *version = static_cast<int>(std::strtoull(rows[0][0].c_str(), nullptr, 10));
    return true;
}

// A reader may read an older layout; it must refuse a newer one instead of
// discovering a missing column halfway through. Only a writer migrates.
bool checkSchemaVersion(MariaDb &db, const RunLogUrl &url, std::string *error)
{
    int version = 0;
    if (!readSchemaVersion(db, url, &version, error))
        return false;
    if (version > kSchemaVersion) {
        if (error)
            *error = url.display + " uses database schema version " + std::to_string(version)
                     + "; this eggembt supports up to " + std::to_string(kSchemaVersion)
                     + " -- upgrade eggembt before reading it";
        return false;
    }
    return true;
}

// DeepSeek V4.1 Flash: migrate an older database forward in place (v0.2.7,
// TODO.md item 8). Version 0 has no marker and receives the base layout and
// every additive column through version 1; version 1 receives the version-2
// block. Each block is idempotent. After the last block succeeds, every log
// is stamped with the version just written, so the next reader sees one
// consistent promise. The caller has already refused a newer layout.
bool migrateSchema(MariaDb &db, const RunLogUrl &url, int from, std::string *error)
{
    if (from == kSchemaVersion)
        return true;
    const auto apply = [&](const char *const *statements, std::size_t count) {
        for (std::size_t i = 0; i < count; ++i) {
            std::string err;
            if (!db.exec(statements[i], &err)) {
                if (error)
                    *error = url.display + ": schema migration failed: " + err;
                return false;
            }
        }
        return true;
    };

    if (from < 1) {
        if (!apply(kSchema, sizeof(kSchema) / sizeof(kSchema[0])))
            return false;
        from = 1;
    }
    if (from < 2) {
        if (!apply(kSchemaV2, sizeof(kSchemaV2) / sizeof(kSchemaV2[0])))
            return false;
        from = 2;
    }
    if (from < kSchemaVersion) {
        if (error)
            *error = url.display + " uses database schema version " + std::to_string(from)
                     + ", and this eggembt has no migration step from it";
        return false;
    }
    if (from > kSchemaVersion) {
        if (error)
            *error = url.display + " uses database schema version " + std::to_string(from)
                     + "; this eggembt supports up to " + std::to_string(kSchemaVersion);
        return false;
    }

    std::string err;
    if (!db.exec("UPDATE eggembt_logs SET schema_version = " + std::to_string(kSchemaVersion),
                 &err)) {
        if (error)
            *error = url.display + ": cannot stamp the schema version: " + err;
        return false;
    }
    return true;
}

// DeepSeek V4.1 Flash: the date grammar behind --since and --until (v0.2.6,
// TODO.md item 2). A bound is a calendar date or a UTC date-time; the trailing
// Z of the session stamp is optional. A date-only upper bound covers its whole
// day, so a weekly report can name the last day without a time.
int runLogNumber(const std::string &text, std::size_t at, std::size_t count)
{
    int value = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const char c = text[at + i];
        if (c < '0' || c > '9')
            return -1;
        value = value * 10 + (c - '0');
    }
    return value;
}

bool normalizeRunLogDate(const std::string &text, bool upper, std::string *out,
                         std::string *error)
{
    std::string value = text;
    if (!value.empty() && (value.back() == 'Z' || value.back() == 'z'))
        value.pop_back();
    if (value.size() != 10 && value.size() != 19) {
        *error = "expected YYYY-MM-DD or YYYY-MM-DDTHH:MM:SS, got \"" + text + "\"";
        return false;
    }
    if (value[4] != '-' || value[7] != '-'
        || (value.size() == 19 && (value[10] != 'T' || value[13] != ':' || value[16] != ':'))) {
        *error = "expected YYYY-MM-DD or YYYY-MM-DDTHH:MM:SS, got \"" + text + "\"";
        return false;
    }
    const int year = runLogNumber(value, 0, 4);
    const int month = runLogNumber(value, 5, 2);
    const int day = runLogNumber(value, 8, 2);
    const int hour = value.size() == 19 ? runLogNumber(value, 11, 2) : (upper ? 23 : 0);
    const int minute = value.size() == 19 ? runLogNumber(value, 14, 2) : (upper ? 59 : 0);
    const int second = value.size() == 19 ? runLogNumber(value, 17, 2) : (upper ? 59 : 0);
    static const int monthDays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    const int days = month >= 1 && month <= 12
                         ? monthDays[month - 1] + (month == 2 && leap ? 1 : 0)
                         : 0;
    if (year < 1970 || month < 1 || month > 12 || day < 1 || day > days || hour < 0
        || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 59) {
        *error = "invalid date or time: \"" + text + "\"";
        return false;
    }
    char buffer[32];
    std::snprintf(buffer, sizeof buffer, "%04d-%02d-%02dT%02d:%02d:%02d", year, month, day,
                  hour, minute, second);
    *out = buffer;
    return true;
}

RunLogReadResult readDatabase(const std::string &path)
{
    RunLogReadResult result;
    RunLogUrl url;
    MariaDb db;
    std::string error;
    if (!connectLog(path, &url, &db, &error)) {
        result.error = error;
        return result;
    }
    if (!checkSchemaVersion(db, url, &error)) {
        result.error = error;
        return result;
    }
    const std::string logName = db.literal(url.log);

    std::vector<std::vector<std::string>> rows;
    if (!db.select("SELECT format, format_version, graph FROM eggembt_logs WHERE name=" + logName,
                   &rows, &error)) {
        if (db.lastErrorWasMissingTable()) {
            result.missing = true;
            result.error = "no run log named \"" + url.log + "\" in " + url.display;
        } else {
            result.error = url.display + ": " + error;
        }
        return result;
    }
    if (rows.empty() || rows[0].size() < 3) {
        result.missing = true;
        result.error = "no run log named \"" + url.log + "\" in " + url.display;
        return result;
    }
    if (rows[0][0] != "eggembt-runlog") {
        result.error = url.display + " is not an eggembt run log";
        return result;
    }
    if (std::atoi(rows[0][1].c_str()) != kFormatVersion) {
        result.error = url.display + " has an unsupported run log version";
        return result;
    }
    result.contents.fingerprint = rows[0][2];

    // DeepSeek V4.1 Flash: the session rows name the attempts (v0.1.8 item
    // 1). A database written before the table existed has none; the runs
    // then form attempt 1, exactly as in an old file log.
    std::vector<std::vector<std::string>> sessions;
    // DeepSeek V4.1 Flash: the timer column arrived in v0.2.0. A session
    // table written before it is read without the column, and its attempts
    // simply have no timer to check.
    bool haveQuiescence = true;
    if (!db.select("SELECT attempt, started, tool, command, quiescence_ms"
                   " FROM eggembt_sessions WHERE log_name=" + logName
                   + " ORDER BY attempt",
                   &sessions, &error)) {
        if (db.lastErrorWasMissingTable()) {
            sessions.clear();
        } else if (db.lastErrorWasUnknownColumn()) {
            haveQuiescence = false;
            if (!db.select("SELECT attempt, started, tool, command FROM eggembt_sessions"
                           " WHERE log_name=" + logName + " ORDER BY attempt",
                           &sessions, &error)) {
                if (!db.lastErrorWasMissingTable()) {
                    result.error = url.display + ": " + error;
                    return result;
                }
                sessions.clear();
            }
        } else {
            result.error = url.display + ": " + error;
            return result;
        }
    }
    for (const std::vector<std::string> &row : sessions) {
        if (row.size() < 4)
            continue;
        const unsigned long long id = std::strtoull(row[0].c_str(), nullptr, 10);
        const unsigned long long quiescence =
            haveQuiescence && row.size() > 4 ? std::strtoull(row[4].c_str(), nullptr, 10) : 0;
        if (id != 0)
            ensureAttempt(result.contents, id, row[1], row[2], redactCommandLine(row[3]), quiescence);
    }

    // The attempt column arrived with the session table. An old database
    // that has not been written since then still has the old shape, so fall
    // back to the run JSON alone; every row is then an unrecorded attempt.
    bool haveAttemptColumn = true;
    if (!db.select("SELECT run_json, attempt FROM eggembt_runs WHERE log_name=" + logName
                       + " ORDER BY seq",
                   &rows, &error)) {
        haveAttemptColumn = false;
        if (!db.select("SELECT run_json FROM eggembt_runs WHERE log_name=" + logName
                           + " ORDER BY seq",
                       &rows, &error)) {
            result.error = url.display + ": " + error;
            return result;
        }
    }
    for (std::size_t i = 0; i < rows.size(); ++i) {
        JsonValue o;
        if (rows[i].empty() || !JsonValue::parse(rows[i][0], o) || !o.isObject()) {
            result.error = url.display + ": run " + std::to_string(i + 1) + " is not valid JSON";
            return result;
        }
        PersistedRun run;
        std::string err;
        if (!runFromJson(o, run, &err)) {
            result.error = url.display + ": run " + std::to_string(i + 1) + ": " + err;
            return result;
        }
        unsigned long long attempt = 0;
        if (haveAttemptColumn && rows[i].size() > 1)
            attempt = std::strtoull(rows[i][1].c_str(), nullptr, 10);
        if (attempt == 0)
            attempt = 1;
        const std::size_t index = ensureAttempt(result.contents, attempt);
        run.attempt = attempt;
        result.contents.runs.push_back(std::move(run));
        ++result.contents.attempts[index].runs;
    }
    // DeepSeek V4.1 Flash: an upgraded database has old runs (attempt 1) after
    // the session rows of newer attempts, so the sessions alone are not in
    // reading order. The table and the JSON list oldest first.
    std::sort(result.contents.attempts.begin(), result.contents.attempts.end(),
              [](const RunLogAttempt &a, const RunLogAttempt &b) { return a.id < b.id; });
    result.ok = true;
    return result;
}

}  // namespace

RunLogReadResult readRunLog(const std::string &path)
{
    if (isRunLogUrl(path))
        return readDatabase(path);

    RunLogReadResult result;
    std::string data;
    if (!readWhole(path, data)) {
        result.error = "cannot open " + path;
        std::error_code ec;
        // A path that is not there is a log the writer may create; a path that
        // exists but cannot be read is a real error.
        if (!std::filesystem::exists(path, ec))
            result.missing = true;
        return result;
    }

    std::vector<std::string> lines;
    {
        std::size_t start = 0;
        while (start <= data.size()) {
            const std::size_t nl = data.find('\n', start);
            if (nl == std::string::npos) {
                lines.push_back(data.substr(start));
                break;
            }
            lines.push_back(data.substr(start, nl - start));
            start = nl + 1;
        }
    }

    // Index of the last non-empty line, the only one allowed to be truncated.
    int last = -1;
    for (int i = 0; i < static_cast<int>(lines.size()); ++i)
        if (!isBlank(lines[static_cast<std::size_t>(i)]))
            last = i;
    if (last < 0) {
        result.missing = true;  // an empty file has not been started yet
        result.error = path + " is empty";
        return result;
    }

    bool haveHeader = false;
    // DeepSeek V4.1 Flash: attempts are assigned in reading order (v0.1.8
    // item 1). A session line starts one; so does a second header (a
    // concatenated log) or a run whose recorded attempt differs from the
    // current session's. A run log without any marker becomes attempt 1.
    std::size_t current = std::string::npos;
    unsigned long long nextAttempt = 0;
    unsigned long long currentRecorded = 0;
    const auto startAttempt = [&](const std::string &started, const std::string &tool,
                                  const std::string &command, unsigned long long recorded,
                                  unsigned long long quiescenceMs) {
        RunLogAttempt attempt;
        attempt.id = ++nextAttempt;
        attempt.started = started;
        attempt.tool = tool;
        attempt.command = command;
        attempt.quiescenceMs = quiescenceMs;
        result.contents.attempts.push_back(std::move(attempt));
        current = result.contents.attempts.size() - 1;
        currentRecorded = recorded;
    };

    for (int i = 0; i <= last; ++i) {
        const std::string &line = lines[static_cast<std::size_t>(i)];
        if (isBlank(line))
            continue;
        const std::string lineNo = std::to_string(i + 1);

        if (!haveHeader) {
            std::string err;
            if (!parseHeader(line, result.contents.fingerprint, &err)) {
                result.error = "line " + lineNo + ": " + err;
                return result;
            }
            haveHeader = true;
            continue;
        }

        JsonValue o;
        if (!JsonValue::parse(line, o) || !o.isObject()) {
            if (i == last) {
                result.contents.warnings.push_back("line " + lineNo + ": ignored truncated last line");
                break;
            }
            result.error = "line " + lineNo + ": invalid JSON";
            return result;
        }
        const std::string type = stringOf(o, "type");
        if (type == "header") {
            // A second header is a concatenated log, not a damaged one. Its
            // runs start a new attempt, so the combined file is a supported
            // input. A differing graph is named, because those runs may not
            // replay against the first model.
            std::string graph;
            std::string err;
            if (!parseHeader(line, graph, &err)) {
                result.error = "line " + lineNo + ": " + err;
                return result;
            }
            if (graph != result.contents.fingerprint)
                result.contents.warnings.push_back(
                    "line " + lineNo + ": another header names a different model; its runs follow");
            current = std::string::npos;
            currentRecorded = 0;
            continue;
        }
        if (type == "session") {
            startAttempt(stringOf(o, "time"), stringOf(o, "tool"),
                         redactCommandLine(stringOf(o, "command")), recordedAttempt(o),
                         recordedQuiescence(o));
            continue;
        }
        if (type != "run") {
            result.contents.warnings.push_back("line " + lineNo + ": ignored unknown record type \"" + type + "\"");
            continue;
        }
        PersistedRun run;
        std::string err;
        if (!runFromJson(o, run, &err)) {
            result.error = "line " + lineNo + ": " + err;
            return result;
        }
        const unsigned long long recorded = recordedAttempt(o);
        if (current == std::string::npos
            || (recorded != 0 && currentRecorded != 0 && recorded != currentRecorded))
            startAttempt(std::string(), std::string(), std::string(), recorded, 0);
        run.attempt = result.contents.attempts[current].id;
        result.contents.runs.push_back(std::move(run));
        ++result.contents.attempts[current].runs;
    }
    result.ok = true;
    return result;
}

// DeepSeek V4.1 Flash: list the named logs of a database (v0.1.3 item 1.2).
// The left join counts the runs of each log without a second query per row; a
// database where the schema was never created simply has no logs.
RunLogListResult listRunLogs(const std::string &path)
{
    RunLogListResult result;
    RunLogUrl url;
    MariaDb db;
    std::string error;
    if (!connectLog(path, &url, &db, &error)) {
        result.error = error;
        return result;
    }
    if (!checkSchemaVersion(db, url, &error)) {
        result.error = error;
        return result;
    }

    std::string sql =
        "SELECT l.name, l.graph, DATE_FORMAT(l.created_at, '%Y-%m-%d %H:%i:%s'), COUNT(r.seq)"
        " FROM eggembt_logs l LEFT JOIN eggembt_runs r ON r.log_name = l.name";
    if (url.explicitLog)
        sql += " WHERE l.name=" + db.literal(url.log);
    sql += " GROUP BY l.name, l.graph, l.created_at ORDER BY l.name";

    std::vector<std::vector<std::string>> rows;
    if (!db.select(sql, &rows, &error)) {
        if (db.lastErrorWasMissingTable()) {
            result.ok = true;
            result.schemaMissing = true;
            return result;
        }
        result.error = url.display + ": " + error;
        return result;
    }
    for (const std::vector<std::string> &row : rows) {
        if (row.size() < 4)
            continue;
        RunLogInfo info;
        info.name = row[0];
        info.graph = row[1];
        info.createdAt = row[2];
        info.runs = std::strtoull(row[3].c_str(), nullptr, 10);
        result.logs.push_back(std::move(info));
    }
    result.ok = true;
    return result;
}

// DeepSeek V4.1 Flash: delete one explicitly named log (v0.1.3 item 1.2). The
// schema's ON DELETE CASCADE removes its runs with it. A dry run stops after
// the lookup and the run count, so a careful user can check the URL first
// (journal §59).
RunLogDeleteResult deleteRunLog(const std::string &path, bool dryRun)
{
    RunLogDeleteResult result;
    RunLogUrl url;
    MariaDb db;
    std::string error;
    if (!connectLog(path, &url, &db, &error)) {
        result.error = error;
        return result;
    }
    if (!url.explicitLog) {
        result.error = "a log to delete must be named in the URL, for example mariadb://HOST/DATABASE/LOG";
        return result;
    }

    const std::string logName = db.literal(url.log);
    std::vector<std::vector<std::string>> rows;
    if (!db.select("SELECT name FROM eggembt_logs WHERE name=" + logName, &rows, &error)) {
        if (db.lastErrorWasMissingTable()) {
            result.missing = true;
            result.error = "no run log named \"" + url.log + "\" in " + url.display;
            return result;
        }
        result.error = url.display + ": " + error;
        return result;
    }
    if (rows.empty()) {
        result.missing = true;
        result.error = "no run log named \"" + url.log + "\" in " + url.display;
        return result;
    }
    if (!db.select("SELECT COUNT(*) FROM eggembt_runs WHERE log_name=" + logName, &rows, &error)) {
        result.error = url.display + ": " + error;
        return result;
    }
    if (!rows.empty() && !rows[0].empty())
        result.runs = std::strtoull(rows[0][0].c_str(), nullptr, 10);

    if (dryRun) {
        result.ok = true;
        return result;
    }

    if (!db.exec("DELETE FROM eggembt_logs WHERE name=" + logName, &error)) {
        if (db.lastErrorWasMissingTable()) {
            result.missing = true;
            result.error = "no run log named \"" + url.log + "\" in " + url.display;
            return result;
        }
        result.error = url.display + ": " + error;
        return result;
    }
    result.ok = true;
    return result;
}

bool parseRunLogWindow(const std::string &since, const std::string &until,
                       RunLogWindow *window, std::string *error)
{
    if (!window) {
        if (error)
            *error = "internal: no window to fill";
        return false;
    }
    window->since.clear();
    window->until.clear();
    std::string message;
    if (!since.empty() && !normalizeRunLogDate(since, false, &window->since, &message)) {
        if (error)
            *error = message;
        return false;
    }
    if (!until.empty() && !normalizeRunLogDate(until, true, &window->until, &message)) {
        if (error)
            *error = message;
        return false;
    }
    if (!window->since.empty() && !window->until.empty() && window->since > window->until) {
        if (error)
            *error = "--since is after --until";
        return false;
    }
    return true;
}

std::vector<PersistedRun> filterRunsByWindow(const std::vector<PersistedRun> &runs,
                                             const std::vector<RunLogAttempt> &attempts,
                                             const RunLogWindow &window,
                                             RunLogWindowCut *cut)
{
    RunLogWindowCut counts;
    if (!window.active()) {
        counts.kept = runs.size();
        if (cut)
            *cut = counts;
        return runs;
    }
    std::map<unsigned long long, std::string> started;
    for (const RunLogAttempt &attempt : attempts)
        started[attempt.id] = attempt.started;
    std::vector<PersistedRun> kept;
    for (const PersistedRun &run : runs) {
        const auto it = started.find(run.attempt);
        if (it == started.end() || it->second.empty()) {
            ++counts.undated;
            continue;
        }
        std::string when = it->second;
        if (!when.empty() && (when.back() == 'Z' || when.back() == 'z'))
            when.pop_back();
        if ((!window.since.empty() && when < window.since)
            || (!window.until.empty() && when > window.until)) {
            ++counts.outside;
            continue;
        }
        ++counts.kept;
        kept.push_back(run);
    }
    if (cut)
        *cut = counts;
    return kept;
}

namespace {

// DeepSeek V4.1 Flash: a nearest-rank percentile of a small sorted sample
// (v0.2.5). `pct` is 1..100; the vector is sorted in place.
unsigned long long percentile(std::vector<unsigned long long> &values, unsigned pct)
{
    if (values.empty())
        return 0;
    std::sort(values.begin(), values.end());
    const std::size_t rank =
        std::min(values.size(), (values.size() * pct + 99) / 100);  // 1-based, ceil
    return values[rank == 0 ? 0 : rank - 1];
}

}  // namespace

TransitionStatsResult transitionStatsFromRuns(const std::vector<PersistedRun> &runs)
{
    TransitionStatsResult result;
    std::map<std::string, TransitionStat> stats;
    std::map<std::string, std::vector<unsigned long long>> samples;
    const auto add = [](unsigned long long value, unsigned long long &count,
                        unsigned long long &total, unsigned long long &min,
                        unsigned long long &max) {
        if (count == 0) {
            min = value;
            max = value;
        } else {
            min = std::min(min, value);
            max = std::max(max, value);
        }
        ++count;
        total += value;
    };
    for (const PersistedRun &run : runs) {
        for (const PersistedTransitionTiming &t : run.timings) {
            TransitionStat &s = stats[t.transition];
            s.transition = t.transition;
            ++s.visits;
            if (t.measured) {
                add(t.durationMs, s.measured, s.totalMs, s.minMs, s.maxMs);
                samples[t.transition].push_back(t.durationMs);
            }
            if (t.inputToOutputMeasured)
                add(t.inputToOutputMs, s.inputMeasured, s.inputTotalMs, s.inputMinMs,
                    s.inputMaxMs);
            if (t.endToEndMeasured)
                add(t.endToEndMs, s.endMeasured, s.endTotalMs, s.endMinMs, s.endMaxMs);
        }
    }
    for (auto &entry : stats) {
        std::vector<unsigned long long> &values = samples[entry.first];
        entry.second.p50Ms = percentile(values, 50);
        entry.second.p90Ms = percentile(values, 90);
        entry.second.p99Ms = percentile(values, 99);
        result.stats.push_back(std::move(entry.second));
    }
    std::sort(result.stats.begin(), result.stats.end(),
              [](const TransitionStat &a, const TransitionStat &b) {
                  if (a.visits != b.visits)
                      return a.visits > b.visits;
                  return a.transition < b.transition;
              });
    result.ok = true;
    return result;
}

// DeepSeek V4.1 Flash: the report's quiescence calibration (v0.2.0). Each
// attempt that recorded a timer contributes its longest measured interval; an
// end-to-end value is preferred because it includes the transport that the
// timer also sees, and an old log without the split falls back to the
// event-to-event upper bound.
std::vector<QuiescenceCheck> quiescenceChecks(const RunLogContents &contents,
                                              unsigned long long onlyAttempt)
{
    std::vector<QuiescenceCheck> checks;
    for (const RunLogAttempt &attempt : contents.attempts) {
        if (attempt.quiescenceMs == 0)
            continue;
        if (onlyAttempt != 0 && attempt.id != onlyAttempt)
            continue;
        QuiescenceCheck check;
        check.attempt = attempt.id;
        check.quiescenceMs = attempt.quiescenceMs;
        for (const PersistedRun &run : contents.runs) {
            if (run.attempt != attempt.id)
                continue;
            for (const PersistedTransitionTiming &timing : run.timings) {
                unsigned long long value = 0;
                std::string interval;
                if (timing.endToEndMeasured) {
                    value = timing.endToEndMs;
                    interval = "end-to-end";
                } else if (timing.measured) {
                    value = timing.durationMs;
                    interval = "event-to-event";
                } else {
                    continue;
                }
                if (!check.measured || value > check.maxIntervalMs) {
                    check.measured = true;
                    check.maxIntervalMs = value;
                    check.transition = timing.transition;
                    check.interval = interval;
                }
            }
        }
        if (check.measured)
            checks.push_back(std::move(check));
    }
    return checks;
}

TransitionStatsResult listTransitionStats(const std::string &path, const RunLogWindow &window,
                                          RunLogWindowCut *cut)
{
    TransitionStatsResult result;
    RunLogUrl url;
    MariaDb db;
    std::string error;
    if (!connectLog(path, &url, &db, &error)) {
        result.error = error;
        return result;
    }
    if (!checkSchemaVersion(db, url, &error)) {
        result.error = error;
        return result;
    }

    RunLogWindowCut counts;
    const std::string filter =
        url.explicitLog ? " WHERE log_name=" + db.literal(url.log) : std::string();

    // The session rows carry the UTC start that the window compares. A
    // database from before the table has no starts, so an active window then
    // keeps nothing and the cut reports every run as undated.
    std::map<std::pair<std::string, unsigned long long>, std::string> started;
    std::vector<std::vector<std::string>> sessions;
    if (!db.select("SELECT log_name, attempt, started FROM eggembt_sessions" + filter,
                   &sessions, &error)) {
        if (!db.lastErrorWasMissingTable()) {
            result.error = url.display + ": " + error;
            return result;
        }
    } else {
        for (const std::vector<std::string> &row : sessions) {
            if (row.size() < 3)
                continue;
            started[{row[0], std::strtoull(row[1].c_str(), nullptr, 10)}] = row[2];
        }
    }

    // DeepSeek V4.1 Flash: read the runs themselves rather than the per-run
    // aggregates in eggembt_transitions (v0.2.5). The aggregate row keeps only
    // one value per run, so it cannot answer a percentile; the run JSON keeps
    // every certainly credited visit, exactly as the file backend does.
    std::string sql = "SELECT run_json, attempt, log_name FROM eggembt_runs" + filter
                      + " ORDER BY log_name, seq";
    std::vector<std::vector<std::string>> rows;
    bool haveAttempt = true;
    if (!db.select(sql, &rows, &error)) {
        if (db.lastErrorWasMissingTable()) {
            result.ok = true;
            result.schemaMissing = true;
            return result;
        }
        // The attempt column arrived with the session table; an old database
        // still has the run JSON, so fall back to it alone.
        haveAttempt = false;
        std::string fallback = "SELECT run_json, log_name FROM eggembt_runs" + filter
                               + " ORDER BY log_name, seq";
        if (!db.select(fallback, &rows, &error)) {
            if (db.lastErrorWasMissingTable()) {
                result.ok = true;
                result.schemaMissing = true;
                return result;
            }
            result.error = url.display + ": " + error;
            return result;
        }
    }
    std::vector<PersistedRun> runs;
    for (const std::vector<std::string> &row : rows) {
        if (row.empty())
            continue;
        JsonValue o;
        std::string parseError;
        if (!JsonValue::parse(row[0], o, &parseError)) {
            result.error = url.display + ": " + parseError;
            return result;
        }
        PersistedRun run;
        std::string runError;
        if (!runFromJson(o, run, &runError)) {
            result.error = url.display + ": " + runError;
            return result;
        }
        if (haveAttempt && row.size() > 1) {
            const unsigned long long attempt = std::strtoull(row[1].c_str(), nullptr, 10);
            run.attempt = attempt == 0 ? 1 : attempt;
        } else {
            run.attempt = 1;
        }
        std::string log;
        if (haveAttempt && row.size() > 2)
            log = row[2];
        else if (!haveAttempt && row.size() > 1)
            log = row[1];
        if (window.active()) {
            const auto it = started.find({log, run.attempt});
            if (it == started.end() || it->second.empty()) {
                ++counts.undated;
                continue;
            }
            std::string when = it->second;
            if (!when.empty() && (when.back() == 'Z' || when.back() == 'z'))
                when.pop_back();
            if ((!window.since.empty() && when < window.since)
                || (!window.until.empty() && when > window.until)) {
                ++counts.outside;
                continue;
            }
        }
        ++counts.kept;
        runs.push_back(std::move(run));
    }
    result = transitionStatsFromRuns(runs);
    if (cut)
        *cut = counts;
    return result;
}

RunLogWriter::RunLogWriter() = default;

RunLogWriter::~RunLogWriter()
{
    close();
}

bool RunLogWriter::isOpen() const
{
    return file_.is_open() || db_ != nullptr;
}

bool RunLogWriter::open(const std::string &path, const std::string &fingerprint,
                        const RunLogSession &session, std::string *error)
{
    close();
    // DeepSeek V4.1 Flash: one switch, two backends (v0.1.2 item 3).
    if (isRunLogUrl(path))
        return openDatabase(path, fingerprint, session, error);
    return openFile(path, fingerprint, session, error);
}

bool RunLogWriter::open(const std::string &path, const std::string &fingerprint, std::string *error)
{
    return open(path, fingerprint, RunLogSession{}, error);
}

bool RunLogWriter::openFile(const std::string &path, const std::string &fingerprint,
                            const RunLogSession &session, std::string *error)
{
    std::error_code ec;
    const bool existing = std::filesystem::exists(path, ec) && std::filesystem::file_size(path, ec) > 0;
    bool needsNewline = false;
    unsigned long long nextAttempt = 0;

    if (existing) {
        std::string all;
        if (!readWhole(path, all)) {
            if (error)
                *error = "cannot read " + path;
            return false;
        }
        const std::size_t firstNl = all.find('\n');
        std::string graph;
        std::string err;
        if (!parseHeader(all.substr(0, firstNl), graph, &err)) {
            if (error)
                *error = path + ": " + err;
            return false;
        }
        if (graph != fingerprint) {
            if (error)
                *error = path + " belongs to a different model; refusing to append";
            return false;
        }
        // An interrupted append leaves a partial last line without a trailing
        // newline. That run never finished, so drop the fragment instead of
        // gluing the next run onto it.
        if (all.back() != '\n') {
            const std::size_t pos = all.rfind('\n');
            if (pos != std::string::npos) {
                std::filesystem::resize_file(path, pos + 1, ec);
                if (ec) {
                    if (error)
                        *error = "cannot repair " + path + ": " + ec.message();
                    return false;
                }
                all.resize(pos + 1);
            } else {
                needsNewline = true;  // only a header without its newline
            }
        }

        // DeepSeek V4.1 Flash: count the attempts the reader will see (v0.1.8
        // item 1). A session starts one; so does a second header or the first
        // run after one, and a run whose recorded number differs from the
        // current session's. A file written before the markers has no session
        // lines, so its runs are attempt 1 and the next one is 2; a combined
        // old log with three headers is three attempts, and appending to it
        // must continue at 4 rather than reuse a local number. A recorded
        // number that is higher than the local count is trusted, which keeps
        // a hand-merged log's numbering from colliding.
        unsigned long long localAttempts = 0;
        unsigned long long maxRecorded = 0;
        bool haveCurrent = false;
        unsigned long long currentRecorded = 0;
        std::size_t start = firstNl == std::string::npos ? all.size() : firstNl + 1;
        while (start < all.size()) {
            const std::size_t nl = all.find('\n', start);
            if (nl == std::string::npos)
                break;
            JsonValue o;
            if (JsonValue::parse(all.substr(start, nl - start), o) && o.isObject()) {
                const std::string type = stringOf(o, "type");
                const unsigned long long recorded = recordedAttempt(o);
                if (type == "header") {
                    haveCurrent = false;
                    currentRecorded = 0;
                } else if (type == "session") {
                    ++localAttempts;
                    haveCurrent = true;
                    currentRecorded = recorded;
                } else if (type == "run") {
                    if (!haveCurrent
                        || (recorded != 0 && currentRecorded != 0
                            && recorded != currentRecorded)) {
                        ++localAttempts;
                        haveCurrent = true;
                        currentRecorded = recorded;
                    }
                }
                maxRecorded = std::max(maxRecorded, recorded);
            }
            start = nl + 1;
        }
        if (maxRecorded > 0)
            nextAttempt = maxRecorded + 1;
        if (localAttempts > 0)
            nextAttempt = std::max(nextAttempt, localAttempts + 1);
        if (nextAttempt == 0)
            nextAttempt = 1;
    }

    if (nextAttempt == 0)
        nextAttempt = 1;  // a new file, or an existing header with no entries

    file_.open(path, std::ios::binary | std::ios::app);
    if (!file_) {
        if (error)
            *error = "cannot open " + path + " for writing";
        return false;
    }
    attempt_ = nextAttempt;
    if (!existing)
        file_ << headerLine(fingerprint);
    else if (needsNewline)
        file_ << '\n';
    file_ << sessionLine(attempt_, session);
    file_.flush();
    if (!file_) {
        if (error)
            *error = "cannot write " + path;
        file_.close();
        return false;
    }
    return true;
}

bool RunLogWriter::openDatabase(const std::string &path, const std::string &fingerprint,
                                const RunLogSession &session, std::string *error)
{
    RunLogUrl url;
    auto db = std::make_unique<MariaDb>();
    std::string err;
    if (!connectLog(path, &url, db.get(), &err)) {
        if (error)
            *error = err;
        return false;
    }
    // DeepSeek V4.1 Flash: read the layout before touching it, refuse a newer
    // one, and migrate an older one forward (v0.2.7, TODO.md item 8).
    int schemaVersion = 0;
    if (!readSchemaVersion(*db, url, &schemaVersion, &err)) {
        if (error)
            *error = err;
        return false;
    }
    if (schemaVersion > kSchemaVersion) {
        if (error)
            *error = url.display + " uses database schema version "
                     + std::to_string(schemaVersion) + "; this eggembt supports up to "
                     + std::to_string(kSchemaVersion) + " -- upgrade eggembt before writing it";
        return false;
    }
    if (!migrateSchema(*db, url, schemaVersion, &err)) {
        if (error)
            *error = err;
        return false;
    }

    const std::string logName = db->literal(url.log);
    std::vector<std::vector<std::string>> rows;
    if (!db->select("SELECT format, format_version, graph FROM eggembt_logs WHERE name=" + logName,
                    &rows, &err)) {
        if (error)
            *error = url.display + ": " + err;
        return false;
    }
    if (!rows.empty()) {
        if (rows[0].size() < 3 || rows[0][0] != "eggembt-runlog") {
            if (error)
                *error = url.display + " is not an eggembt run log";
            return false;
        }
        if (std::atoi(rows[0][1].c_str()) != kFormatVersion) {
            if (error)
                *error = url.display + " has an unsupported run log version";
            return false;
        }
        if (rows[0][2] != fingerprint) {
            if (error)
                *error = url.display + " belongs to a different model; refusing to append";
            return false;
        }
    } else {
        const std::string insert =
            "INSERT INTO eggembt_logs (name, format, format_version, schema_version, graph)"
            " VALUES (" + logName + ", " + db->literal("eggembt-runlog") + ", "
            + std::to_string(kFormatVersion) + ", " + std::to_string(kSchemaVersion) + ", "
            + db->literal(fingerprint) + ")";
        if (!db->exec(insert, &err)) {
            if (error)
                *error = url.display + ": " + err;
            return false;
        }
    }

    // DeepSeek V4.1 Flash: the next attempt continues the database's session
    // rows (v0.1.8 item 1). A database written before the table existed has
    // runs with attempt 0; those are attempt 1, so the new one is 2.
    unsigned long long sessions = 0;
    unsigned long long runs = 0;
    unsigned long long maxAttempt = 0;
    if (!db->select("SELECT COUNT(*), COALESCE(MAX(attempt), 0) FROM eggembt_runs"
                    " WHERE log_name=" + logName,
                    &rows, &err)) {
        if (error)
            *error = url.display + ": " + err;
        return false;
    }
    if (!rows.empty() && rows[0].size() >= 2) {
        runs = std::strtoull(rows[0][0].c_str(), nullptr, 10);
        maxAttempt = std::strtoull(rows[0][1].c_str(), nullptr, 10);
    }
    if (!db->select("SELECT COUNT(*) FROM eggembt_sessions WHERE log_name=" + logName,
                    &rows, &err)) {
        if (error)
            *error = url.display + ": " + err;
        return false;
    }
    if (!rows.empty() && !rows[0].empty())
        sessions = std::strtoull(rows[0][0].c_str(), nullptr, 10);

    unsigned long long attempt = 0;
    if (maxAttempt > 0)
        attempt = maxAttempt + 1;
    if (sessions > 0)
        attempt = std::max(attempt, sessions + 1);
    if (attempt == 0)
        attempt = runs > 0 ? 2 : 1;
    const std::string tool = session.tool.empty() ? EGGEMBT_VERSION : session.tool;
    const std::string started = campaignLogTime();
    for (const std::string *text : {&session.command, &tool, &started}) {
        if (!MariaDb::storable(*text)) {
            if (error)
                *error = url.display + ": a session value contains a NUL byte and cannot be stored";
            return false;
        }
    }
    const std::string insertSession =
        "INSERT INTO eggembt_sessions"
        " (log_name, attempt, started, tool, command, quiescence_ms) VALUES ("
        + logName + ", " + std::to_string(attempt) + ", " + db->literal(started) + ", "
        + db->literal(tool) + ", " + db->literal(session.command) + ", "
        + std::to_string(session.quiescenceMs) + ")";
    if (!db->exec(insertSession, &err)) {
        if (error)
            *error = url.display + ": " + err;
        return false;
    }

    if (!db->select("SELECT COALESCE(MAX(seq) + 1, 0) FROM eggembt_runs WHERE log_name=" + logName,
                    &rows, &err)) {
        if (error)
            *error = url.display + ": " + err;
        return false;
    }
    unsigned long long next = 0;
    if (!rows.empty() && !rows[0].empty())
        next = std::strtoull(rows[0][0].c_str(), nullptr, 10);

    db_ = std::move(db);
    dbLogName_ = url.log;
    dbDisplay_ = url.display;
    dbNextSeq_ = next;
    attempt_ = attempt;
    return true;
}

bool RunLogWriter::append(const PersistedRun &run, std::string *error)
{
    if (db_) {
        // The whole run goes in as one row; the columns beside run_json make
        // the real-world questions ("which runs crashed?") answerable in SQL.
        bool notesTruncated = false;
        const std::string line = runLine(run, attempt_, &notesTruncated);
        const std::string payload = line.substr(0, line.size() - 1);  // no line end in a row
        for (const std::string *text : {&run.initialMarking, &run.detail, &run.note,
                                        &run.crashAttribution, &run.crashKind, &payload}) {
            if (!MariaDb::storable(*text)) {
                if (error)
                    *error = dbDisplay_ + ": a run value contains a NUL byte and cannot be stored";
                return false;
            }
        }
        const std::string sql =
            "INSERT INTO eggembt_runs"
            " (log_name, seq, attempt, initial_marking, outcome, detail, note,"
            " crash_attribution, crash_kind, note_truncated, run_json)"
            " VALUES (" + db_->literal(dbLogName_) + ", " + std::to_string(dbNextSeq_) + ", "
            + std::to_string(attempt_) + ", "
            + db_->literal(run.initialMarking) + ", " + db_->literal(toString(run.outcome)) + ", "
            + db_->literal(run.detail) + ", " + db_->literal(run.note) + ", "
            + db_->literal(run.crashAttribution) + ", " + db_->literal(run.crashKind) + ", "
            + (notesTruncated ? "1" : "0") + ", " + db_->literal(payload) + ")";
        std::string err;
        if (!db_->exec(sql, &err)) {
            if (error)
                *error = dbDisplay_ + ": " + err;
            return false;
        }

        // DeepSeek V4.1 Flash: aggregate the run's certainly credited
        // transition visits into one row per transition (v0.1.4 item 5).
        // `measured` counts the visits whose event interval was known;
        // total/min/max cover only those, so an unmeasured visit never
        // pulls the average toward zero.
        struct DurationAgg {
            std::uint64_t measured = 0;
            std::uint64_t total = 0;
            std::uint64_t min = 0;
            std::uint64_t max = 0;
            void add(std::uint64_t ms)
            {
                if (measured == 0) {
                    min = ms;
                    max = ms;
                } else {
                    min = std::min(min, ms);
                    max = std::max(max, ms);
                }
                ++measured;
                total += ms;
            }
        };
        struct Agg {
            std::uint64_t visits = 0;
            DurationAgg upper;
            DurationAgg input;  // DeepSeek V4.1 Flash: v0.1.5 item 1
            DurationAgg end;
        };
        std::map<std::string, Agg> stats;
        for (const PersistedTransitionTiming &timing : run.timings) {
            if (!MariaDb::storable(timing.transition)) {
                if (error)
                    *error = dbDisplay_ + ": a transition id contains a NUL byte and cannot be stored";
                return false;
            }
            Agg &a = stats[timing.transition];
            ++a.visits;
            if (timing.measured)
                a.upper.add(timing.durationMs);
            if (timing.inputToOutputMeasured)
                a.input.add(timing.inputToOutputMs);
            if (timing.endToEndMeasured)
                a.end.add(timing.endToEndMs);
        }
        if (!stats.empty()) {
            std::string insert =
                "INSERT INTO eggembt_transitions"
                " (log_name, seq, transition_id, visits, measured, total_ms, min_ms, max_ms,"
                " input_measured, input_total_ms, input_min_ms, input_max_ms,"
                " end_measured, end_total_ms, end_min_ms, end_max_ms)"
                " VALUES ";
            bool first = true;
            for (const auto &entry : stats) {
                if (!first)
                    insert += ", ";
                first = false;
                const Agg &a = entry.second;
                insert += "(" + db_->literal(dbLogName_) + ", " + std::to_string(dbNextSeq_) + ", "
                          + db_->literal(entry.first) + ", " + std::to_string(a.visits) + ", "
                          + std::to_string(a.upper.measured) + ", "
                          + std::to_string(a.upper.total) + ", "
                          + std::to_string(a.upper.min) + ", "
                          + std::to_string(a.upper.max) + ", "
                          + std::to_string(a.input.measured) + ", "
                          + std::to_string(a.input.total) + ", "
                          + std::to_string(a.input.min) + ", "
                          + std::to_string(a.input.max) + ", "
                          + std::to_string(a.end.measured) + ", "
                          + std::to_string(a.end.total) + ", "
                          + std::to_string(a.end.min) + ", "
                          + std::to_string(a.end.max) + ")";
            }
            if (!db_->exec(insert, &err)) {
                if (error)
                    *error = dbDisplay_ + ": " + err;
                return false;
            }
        }
        ++dbNextSeq_;
        return true;
    }

    if (!file_.is_open()) {
        if (error)
            *error = "run log is not open";
        return false;
    }
    file_ << runLine(run, attempt_);
    file_.flush();
    if (!file_) {
        if (error)
            *error = "cannot write run log";
        return false;
    }
    return true;
}

void RunLogWriter::close()
{
    if (file_.is_open())
        file_.close();
    file_.clear();
    db_.reset();
    dbLogName_.clear();
    dbDisplay_.clear();
    dbNextSeq_ = 0;
    attempt_ = 0;
}

}  // namespace pn
