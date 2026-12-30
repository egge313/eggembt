// DeepSeek V4.1 Flash: the campaign log (doku section 42). See CampaignLog.h.
#include "io/CampaignLog.h"

#include "Version.h"
#include "engine/RunLog.h"  // toString(RunOutcome)

#include <algorithm>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <sstream>
#include <string>

namespace pn {

namespace {

// DeepSeek V4.1 Flash: the campaign id on an entry (v0.1.8 item 2). A missing
// or malformed value is 0 and is assigned by the reader.
unsigned long long campaignNumberOf(const JsonValue &entry)
{
    const JsonValue *v = entry.find("campaign");
    if (!v || !v->isNumber())
        return 0;
    const double d = v->asNumber();
    if (d < 1 || d != static_cast<double>(static_cast<unsigned long long>(d)))
        return 0;
    return static_cast<unsigned long long>(d);
}

JsonValue stringArray(const std::vector<std::string> &values)
{
    JsonValue array = JsonValue::array();
    for (const std::string &value : values)
        array.push(JsonValue::string(value));
    return array;
}

JsonValue coverageJson(const CoverageSummary &s)
{
    JsonValue coverage = JsonValue::object();
    coverage.set("states_known", JsonValue::number(static_cast<double>(s.statesKnown)));
    coverage.set("states_covered", JsonValue::number(static_cast<double>(s.statesCovered)));
    coverage.set("edges_known", JsonValue::number(static_cast<double>(s.edgesKnown)));
    coverage.set("edges_covered", JsonValue::number(static_cast<double>(s.edgesCovered)));
    coverage.set("transitions_total", JsonValue::number(static_cast<double>(s.transitionsTotal)));
    coverage.set("transitions_covered", JsonValue::number(static_cast<double>(s.transitionsCovered)));
    coverage.set("places_total", JsonValue::number(static_cast<double>(s.placesTotal)));
    coverage.set("places_covered", JsonValue::number(static_cast<double>(s.placesCovered)));
    return coverage;
}

}  // namespace

std::string campaignLogTime()
{
    const std::time_t now = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm, &now);
#else
    gmtime_r(&now, &tm);
#endif
    char buffer[32];
    if (std::strftime(buffer, sizeof buffer, "%Y-%m-%dT%H:%M:%SZ", &tm) == 0)
        return "1970-01-01T00:00:00Z";
    return buffer;
}

const char *CampaignLog::runVerdict(RunOutcome outcome)
{
    switch (outcome) {
    case RunOutcome::Completed:    return "pass";
    case RunOutcome::ErrorReached: return "finding";
    case RunOutcome::SutCrashed:   return "crash";
    case RunOutcome::Aborted:      return "aborted";
    case RunOutcome::Deviation:
    case RunOutcome::Quiescence:
    case RunOutcome::Livelock:
    case RunOutcome::PropertyViolated:
    case RunOutcome::Open:         return "fail";
    }
    return "fail";
}

bool CampaignLog::open(const std::string &path, const Net &net, const std::string &commandLine,
                       const std::vector<std::string> &notes, std::string *error)
{
    close();
    commandLine_ = commandLine;
    notes_ = notes;
    specName_ = net.name;
    specVersion_ = net.specVersion;
    sutVersion_ = net.sutVersion;
    campaign_ = 1;

    std::error_code ec;
    bool hadContent = false;
    if (std::filesystem::exists(path, ec) && !ec) {
        const std::uintmax_t size = std::filesystem::file_size(path, ec);
        if (ec) {
            *error = "cannot read the size of " + path + ": " + ec.message();
            return false;
        }
        hadContent = size > 0;
    }

    bool needsNewline = false;
    if (hadContent) {
        std::ifstream in(path, std::ios::binary);
        if (!in) {
            *error = path + " is not readable";
            return false;
        }
        std::ostringstream buffer;
        buffer << in.rdbuf();
        std::string all = buffer.str();
        if (!all.empty() && all.back() != '\n') {
            // DeepSeek V4.1 Flash: like the run log, drop an interrupted
            // append instead of gluing the next entry onto its fragment
            // (v0.1.8 item 2). A complete object that only lacks its line
            // end is kept.
            const std::size_t pos = all.rfind('\n');
            JsonValue fragment;
            std::string parseError;
            const bool complete = JsonValue::parse(
                                      pos == std::string::npos ? all : all.substr(pos + 1),
                                      fragment, &parseError)
                                  && fragment.isObject();
            if (complete) {
                needsNewline = true;
            } else if (pos != std::string::npos) {
                std::filesystem::resize_file(path, pos + 1, ec);
                if (ec) {
                    *error = "cannot repair " + path + ": " + ec.message();
                    return false;
                }
            } else {
                *error = path + " does not end with a complete campaign-log line";
                return false;
            }
        }

        CampaignLogContents contents;
        std::string err;
        if (!readCampaignLog(path, contents, err)) {
            *error = err;
            return false;
        }
        unsigned long long highest = 0;
        for (const JsonValue &entry : contents.runs)
            highest = std::max(highest, campaignNumberOf(entry));
        for (const JsonValue &entry : contents.campaigns)
            highest = std::max(highest, campaignNumberOf(entry));
        campaign_ = highest + 1;
    }

    file_.open(path, std::ios::app);
    if (!file_) {
        *error = "cannot open " + path;
        return false;
    }

    if (hadContent) {
        if (needsNewline) {
            file_ << '\n';
            file_.flush();
        }
        return true;
    }

    JsonValue header = JsonValue::object();
    header.set("type", JsonValue::string("header"));
    header.set("format", JsonValue::string("eggembt-log"));
    header.set("version", JsonValue::number(1));
    header.set("campaign", JsonValue::number(1));
    header.set("tool", JsonValue::string(EGGEMBT_VERSION));
    header.set("time", JsonValue::string(campaignLogTime()));
    header.set("spec", JsonValue::string(net.name));
    header.set("spec_version", JsonValue::string(net.specVersion));
    header.set("sut_version", JsonValue::string(net.sutVersion));
    header.set("command", JsonValue::string(commandLine_));
    header.set("notes", stringArray(notes_));
    if (!append(header, error)) {
        close();
        return false;
    }
    return true;
}

bool CampaignLog::appendRun(const RunReport &run, std::string *error)
{
    JsonValue entry = JsonValue::object();
    entry.set("type", JsonValue::string("run"));
    entry.set("campaign", JsonValue::number(static_cast<double>(campaign_)));
    entry.set("time", JsonValue::string(campaignLogTime()));
    entry.set("spec", JsonValue::string(specName_));
    entry.set("spec_version", JsonValue::string(specVersion_));
    entry.set("sut_version", JsonValue::string(sutVersion_));
    entry.set("run", JsonValue::number(static_cast<double>(run.id == kNoRun ? 0 : run.id + 1)));
    entry.set("outcome", JsonValue::string(toString(run.outcome)));
    // DeepSeek V4.1 Flash: a usage-cap run is the manager's "stopped", not a
    // pass (v0.2.8, TODO.md item 11).
    entry.set("verdict", JsonValue::string(run.usageCap ? "stopped" : runVerdict(run.outcome)));
    if (run.usageCap)
        entry.set("termination", JsonValue::string("usage-cap"));
    entry.set("detail", JsonValue::string(run.detail));
    entry.set("events", JsonValue::number(static_cast<double>(run.events)));
    entry.set("inputs", JsonValue::number(static_cast<double>(run.stimuli)));
    entry.set("dumps", JsonValue::number(static_cast<double>(run.dumps)));
    entry.set("new_states", JsonValue::number(static_cast<double>(run.newStates)));
    entry.set("new_edges", JsonValue::number(static_cast<double>(run.newEdges)));
    entry.set("duration_ms", JsonValue::number(static_cast<double>(run.durationMs)));
    entry.set("budget_reached", JsonValue::boolean(run.budgetReached));
    entry.set("coverage_done", JsonValue::boolean(run.coverageDone));
    entry.set("stuck", JsonValue::boolean(run.stuck));
    entry.set("errors_reached", stringArray(run.errorsReached));
    entry.set("milestones_reached", stringArray(run.milestonesReached));
    // DeepSeek V4.1 Flash: the fixed claims a spontaneous crash disproved
    // (doku section 46). Always present, so the per-run schema is stable.
    JsonValue disproved = JsonValue::array();
    for (const FixedDisproof &d : run.fixedDisproved) {
        JsonValue f = JsonValue::object();
        f.set("transition", JsonValue::string(d.transition));
        if (!d.label.empty())
            f.set("label", JsonValue::string(d.label));
        f.set("fixed", JsonValue::boolean(d.plain));
        JsonValue references = JsonValue::array();
        for (const std::string &reference : d.references)
            references.push(JsonValue::string(reference));
        f.set("references", std::move(references));
        disproved.push(std::move(f));
    }
    entry.set("fixed_disproved", std::move(disproved));
    // DeepSeek V4.1 Flash: temporal property verdicts (v0.3.7, TODO.md item
    // T17). Always emitted, so the per-run schema does not depend on whether
    // the model declares temporal properties.
    JsonValue properties = JsonValue::array();
    for (const TemporalResult &p : run.temporal) {
        JsonValue po = JsonValue::object();
        po.set("name", JsonValue::string(p.name));
        po.set("kind", JsonValue::string(toString(p.kind)));
        po.set("formula", JsonValue::string(p.formula));
        po.set("status", JsonValue::string(toString(p.status)));
        po.set("step", JsonValue::number(static_cast<double>(p.step)));
        // DeepSeek V4.1 Flash (T24 C.a): additive per-run residual coverage
        // facts, present only when the run recorded coverage.
        if (p.coverageRecorded) {
            JsonValue reached = JsonValue::array();
            for (const std::string &id : p.residualsReached)
                reached.push(JsonValue::string(id));
            po.set("residuals_reached", std::move(reached));
            po.set("distinct_residuals",
                   JsonValue::number(static_cast<double>(p.residualsReached.size())));
            po.set("vacuous", JsonValue::boolean(p.vacuous));
            po.set("antecedent_applicable", JsonValue::boolean(p.antecedentApplicable));
            po.set("antecedent_triggered", JsonValue::boolean(p.antecedentTriggered));
        }
        properties.push(std::move(po));
    }
    entry.set("properties", std::move(properties));
    if (!run.goodTarget.empty())
        entry.set("good_target", JsonValue::string(run.goodTarget));
    entry.set("notes", stringArray(run.notes));
    entry.set("command", JsonValue::string(commandLine_));
    return append(entry, error);
}

bool CampaignLog::appendCampaign(const CampaignReport &campaign, std::string *error)
{
    std::size_t faults = 0;
    std::size_t crashes = 0;
    std::size_t fixedDisproved = 0;
    for (const RunReport &run : campaign.runs) {
        fixedDisproved += run.fixedDisproved.size();
        if (run.outcome == RunOutcome::SutCrashed)
            ++crashes;
        else if (run.outcome == RunOutcome::Deviation || run.outcome == RunOutcome::Quiescence
                 || run.outcome == RunOutcome::Livelock || run.outcome == RunOutcome::PropertyViolated)
            ++faults;
    }

    JsonValue entry = JsonValue::object();
    entry.set("type", JsonValue::string("campaign"));
    entry.set("campaign", JsonValue::number(static_cast<double>(campaign_)));
    entry.set("time", JsonValue::string(campaignLogTime()));
    entry.set("spec", JsonValue::string(specName_));
    entry.set("spec_version", JsonValue::string(specVersion_));
    entry.set("sut_version", JsonValue::string(sutVersion_));
    entry.set("complete", JsonValue::boolean(campaign.complete));
    entry.set("verdict", JsonValue::string(campaign.complete ? "complete" : "incomplete"));
    entry.set("stop_reason", JsonValue::string(campaign.stopReason));
    // DeepSeek V4.1 Flash: the termination class (v0.2.8, TODO.md item 11).
    if (campaign.usageCap) {
        entry.set("termination", JsonValue::string("usage-cap"));
        entry.set("termination_reason", JsonValue::string(campaign.usageCapReason));
    }
    entry.set("runs", JsonValue::number(static_cast<double>(campaign.runs.size())));
    entry.set("faults", JsonValue::number(static_cast<double>(faults)));
    entry.set("crashes", JsonValue::number(static_cast<double>(crashes)));
    entry.set("fixed_disproved_count", JsonValue::number(static_cast<double>(fixedDisproved)));
    entry.set("wall_ms", JsonValue::number(static_cast<double>(campaign.wallMs)));
    // DeepSeek V4.1 Flash (T5, v0.3.3): process CPU time, user + system.
    entry.set("cpu_ms", JsonValue::number(static_cast<double>(campaign.cpuMs)));
    // DeepSeek V4.1 Flash (T4, v0.3.3): the marking cap and its count.
    entry.set("new_markings", JsonValue::number(static_cast<double>(campaign.newMarkings)));
    entry.set("max_markings", JsonValue::number(static_cast<double>(campaign.markingLimit)));
    entry.set("coverage", coverageJson(campaign.summary));
    entry.set("warnings", stringArray(campaign.warnings));
    entry.set("notes", stringArray(notes_));
    entry.set("command", JsonValue::string(commandLine_));
    return append(entry, error);
}

void CampaignLog::close()
{
    if (file_.is_open())
        file_.close();
}

bool CampaignLog::append(const JsonValue &entry, std::string *error)
{
    if (!file_.is_open()) {
        *error = "the campaign log is not open";
        return false;
    }
    file_ << entry.dump() << "\n";
    file_.flush();
    if (!file_) {
        *error = "cannot write the campaign log";
        return false;
    }
    return true;
}

bool readCampaignLog(const std::string &path, CampaignLogContents &contents, std::string &error)
{
    contents = CampaignLogContents{};
    std::ifstream in(path);
    if (!in) {
        error = "cannot open " + path;
        return false;
    }
    std::vector<std::string> lines;
    std::string line;
    while (std::getline(in, line))
        lines.push_back(line);
    if (!in.eof()) {
        error = "cannot read " + path;
        return false;
    }
    std::size_t lastContent = std::string::npos;
    for (std::size_t i = 0; i < lines.size(); ++i)
        if (lines[i].find_first_not_of(" \t\r") != std::string::npos)
            lastContent = i;
    if (lastContent == std::string::npos) {
        error = path + " is not an eggembt campaign log (it is empty)";
        return false;
    }

    bool haveHeader = false;
    // DeepSeek V4.1 Flash: old entries have no campaign id (v0.1.8 item 2).
    // Assign one in file order: runs before a campaign entry belong to it,
    // the campaign entry closes the attempt, and the next run opens the next.
    // Explicit ids win, and the reader adds the field to its in-memory copy
    // only -- the file on disk is never changed.
    unsigned long long implicitCampaign = 1;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (lines[i].find_first_not_of(" \t\r") == std::string::npos)
            continue;
        JsonValue entry;
        std::string parseError;
        if (!JsonValue::parse(lines[i], entry, &parseError)) {
            if (!haveHeader) {
                error = path + " is not an eggembt campaign log (the first line is not a JSON header)";
                return false;
            }
            if (i == lastContent) {
                contents.warnings.push_back("line " + std::to_string(i + 1) + ": ignored a truncated last line");
                break;
            }
            error = path + ":" + std::to_string(i + 1) + ": " + parseError;
            return false;
        }
        if (!entry.isObject()) {
            error = path + ":" + std::to_string(i + 1) + ": every line must be a JSON object";
            return false;
        }
        if (!haveHeader) {
            const JsonValue *format = entry.find("format");
            if (!format || !format->isString() || format->asString() != "eggembt-log") {
                error = path + " is not an eggembt campaign log (format is not \"eggembt-log\")";
                return false;
            }
            const JsonValue *version = entry.find("version");
            if (!version || !version->isNumber() || version->asNumber() != 1.0) {
                error = path + " has an unsupported campaign-log version";
                return false;
            }
            contents.header = std::move(entry);
            haveHeader = true;
            continue;
        }
        const JsonValue *type = entry.find("type");
        if (!type || !type->isString() || type->asString().empty()) {
            error = path + ":" + std::to_string(i + 1) + ": the entry has no type";
            return false;
        }
        if (type->asString() == "run" || type->asString() == "campaign") {
            unsigned long long campaign = campaignNumberOf(entry);
            if (campaign == 0) {
                campaign = implicitCampaign;
                entry.set("campaign", JsonValue::number(static_cast<double>(campaign)));
            }
            if (type->asString() == "campaign")
                implicitCampaign = std::max(implicitCampaign, campaign + 1);
            else
                implicitCampaign = std::max(implicitCampaign, campaign);
            if (type->asString() == "run")
                contents.runs.push_back(std::move(entry));
            else
                contents.campaigns.push_back(std::move(entry));
        } else if (type->asString() == "header") {
            contents.warnings.push_back("line " + std::to_string(i + 1) + ": ignored a second header");
        } else {
            contents.warnings.push_back("line " + std::to_string(i + 1) + ": ignored entry type \""
                                        + type->asString() + "\"");
        }
    }
    if (!haveHeader) {
        error = path + " is not an eggembt campaign log (the first line is not a JSON header)";
        return false;
    }
    return true;
}

}  // namespace pn
