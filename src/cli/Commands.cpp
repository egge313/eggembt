#include "cli/Commands.h"

#include "Version.h"  // DeepSeek V4.1 Flash: the version header
#include "cli/Args.h"
#include "cli/Report.h"
#include "engine/AgentServer.h"
#include "engine/OverlapAnalysis.h"
#include "engine/Session.h"
#include "engine/SimulatedSut.h"
#include "io/CampaignLog.h"    // DeepSeek V4.1 Flash: the campaign log (doku section 42)
#include "io/JsonNetLoader.h"
#include "io/JsonNetWriter.h"  // DeepSeek V4.1 Flash: JSON import/annotation path (doku section 40)
#include "io/PnmlLoader.h"     // GLM-5.3-Flash
#include "io/PnmlWriter.h"     // DeepSeek V4.1 Flash: PNML export (doku section 27)
#include "io/RunLogIO.h"
#include "io/RunLogUrl.h"  // DeepSeek V4.1 Flash: mariadb:// run logs (v0.1.2 item 3)
#include "io/Transports.h"
#include "model/Fingerprint.h"
#include "model/NetDiff.h"  // DeepSeek V4.1 Flash: specification comparison (doku section 43)

#include <algorithm>  // DeepSeek V4.1 Flash: the logs table width
#include <atomic>
#include <chrono>
#include <cctype>  // GLM-5.3-Flash: PNML sniffing
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <sstream>
#include <thread>

#if defined(__unix__) || defined(__APPLE__)
#include <unistd.h>
#endif

namespace cli {

using namespace pn;

namespace {

volatile std::sig_atomic_t g_interrupted = 0;
void onSignal(int) { g_interrupted = 1; }

bool colorWanted(const Args &args)
{
    if (args.has("no-color") || std::getenv("NO_COLOR"))
        return false;
#if defined(__unix__) || defined(__APPLE__)
    return ::isatty(STDOUT_FILENO) != 0;
#else
    return false;
#endif
}

Console makeConsole(const Args &args, std::ostream &out, std::ostream &err)
{
    Console con{out, err};
    con.color = colorWanted(args);
    con.quiet = args.has("quiet");
    return con;
}

int usageError(const Console &con, const std::string &message, const char *command)
{
    con.err << "eggembt " << command << ": " << message << "\n"
            << "Try: eggembt " << command << " --help\n";
    return kExitUsage;
}

// DeepSeek V4.1 Flash (T3, v0.3.1): --ptail takes an optional length. With no
// value it is the documented default 3; an explicit value must be 1..8.
bool parsePTail(const Args &args, long long &out, std::string *error)
{
    if (!args.given("ptail"))
        return true;
    const std::string text = args.get("ptail");
    if (text.empty()) {
        out = 3;
        return true;
    }
    char *end = nullptr;
    errno = 0;
    const long long v = std::strtoll(text.c_str(), &end, 10);
    if (*end != '\0' || errno != 0 || v < 1 || v > 8) {
        if (error)
            *error = "--ptail needs a whole number from 1 to 8, not \"" + text + "\"";
        return false;
    }
    out = v;
    return true;
}

// DeepSeek V4.1 Flash: the command line as the campaign log records it (doku
// section 42). Quoting is the POSIX shell's, so the line can be copied back
// into a terminal; the log is for humans and for the record, not for re-parsing.
std::string shellQuote(const std::string &text)
{
    if (text.empty())
        return "''";
    bool plain = true;
    for (char c : text) {
        const auto u = static_cast<unsigned char>(c);
        if (!(std::isalnum(u) || c == '_' || c == '-' || c == '.' || c == '/' || c == ':' || c == '=' ||
              c == '+' || c == '@' || c == '%' || c == ',')) {
            plain = false;
            break;
        }
    }
    if (plain)
        return text;
    std::string out = "'";
    for (char c : text) {
        if (c == '\'')
            out += "'\\''";
        else
            out += c;
    }
    out += "'";
    return out;
}

std::string commandLineText(const char *command, const std::vector<std::string> &argv)
{
    std::string line = std::string("eggembt ") + command;
    for (const std::string &arg : argv)
        line += " " + shellQuote(arg);
    // DeepSeek V4.1 Flash: the command line is kept in the session line, the
    // campaign log, and the report, so a `mariadb://user:password@...` run
    // log must not leak its password into any of them.
    return redactCommandLine(line);
}

// DeepSeek V4.1 Flash: a relative path declared by the model is relative to
// the model file, so a specification can keep its campaign log next to itself
// regardless of the directory the tester is started from (doku section 42).
std::string modelRelativePath(const std::string &modelPath, const std::string &path)
{
    const std::filesystem::path p(path);
    if (p.is_absolute())
        return path;
    const std::filesystem::path parent = std::filesystem::path(modelPath).parent_path();
    if (parent.empty())
        return path;
    return (parent / p).string();
}

// Loads and validates a model; prints the findings. Null if it cannot be used.
// GLM-5.3-Flash: PNML import (doku section 12, item 6). The format is
// recognised by the first non-space byte: '<' means XML, i.e. PNML; anything
// else (and an unreadable file) goes to the JSON loader, whose error
// reporting stays the fallback.
std::optional<Net> loadModel(const std::string &path, const Console &con, bool strict)
{
    char first = 0;
    {
        std::ifstream in(path);
        if (in) {
            while (in.get(first) && std::isspace(static_cast<unsigned char>(first))) {
            }
        }
    }
    const LoadResult r = first == '<' ? PnmlLoader::loadFile(path) : JsonNetLoader::loadFile(path);
    for (const LoadIssue &i : r.issues) {
        const bool isError = i.severity == LoadIssue::Severity::Error;
        const std::string where = i.path == path ? path : path + ": " + i.path;
        con.err << (isError ? con.red("error") : con.yellow("warning")) << " " << where << ": " << i.message << "\n";
    }
    if (!r.ok()) {
        con.err << "The model has errors.\n";
        return std::nullopt;
    }
    if (strict && r.hasWarnings()) {
        con.err << "The model has warnings and --strict was given.\n";
        return std::nullopt;
    }
    return *r.net;
}

// DeepSeek V4.1 Flash: --budget takes a wall-clock duration (doku section 27).
// A bare number is seconds; ms, s, m and h are accepted (500ms, 90s, 10m,
// 2h). Zero and anything negative or absurd are refused.
bool parseDuration(const std::string &text, std::chrono::milliseconds &out)
{
    std::size_t i = 0;
    while (i < text.size() && std::isdigit(static_cast<unsigned char>(text[i])))
        ++i;
    if (i == 0 || i > 10)
        return false;
    const long long value = std::stoll(text.substr(0, i));
    const std::string unit = text.substr(i);
    long long ms = 0;
    if (unit.empty() || unit == "s")
        ms = value * 1000;
    else if (unit == "ms")
        ms = value;
    else if (unit == "m")
        ms = value * 60 * 1000;
    else if (unit == "h")
        ms = value * 3600 * 1000;
    else
        return false;
    if (ms <= 0 || ms > 30LL * 24 * 3600 * 1000)  // at most 30 days
        return false;
    out = std::chrono::milliseconds(ms);
    return true;
}

bool parsePolicy(const std::string &s, TargetPolicy &out)
{
    if (s == "until_covered") { out = TargetPolicy::UntilCovered; return true; }
    if (s == "once")          { out = TargetPolicy::Once;         return true; }
    if (s == "avoid")         { out = TargetPolicy::Avoid;        return true; }
    return false;
}

// DeepSeek V4.1 Flash (T1, v0.3.3): the colony's trail rule. `classic` is the
// historical rule's canonical name; v0.3.1 briefly called it `primitive`.
// The old spelling is not accepted: it was a development-cycle name, and no
// committed log or report depends on it.
bool parseAntAlgorithm(const std::string &s, AntAlgorithm &out)
{
    if (s == "classic") { out = AntAlgorithm::ClassicACO; return true; }
    if (s == "mmas")    { out = AntAlgorithm::MMAS;       return true; }
    if (s == "pacs")    { out = AntAlgorithm::PACS;       return true; }
    if (s == "gacs")    { out = AntAlgorithm::GACS;       return true; }
    // DeepSeek V4.1 Flash (T12, v0.3.4): the count-based novelty and local
    // update variants of docs/question-egge-claude.md.
    if (s == "scratch") { out = AntAlgorithm::Scratch;    return true; }
    if (s == "persistent") { out = AntAlgorithm::Persistent; return true; }
    // DeepSeek V4.1 Flash (T9, v0.3.5): the tabu-guided colony.
    if (s == "tabu") { out = AntAlgorithm::Tabu; return true; }
    return false;
}

// DeepSeek V4.1 Flash: --satisfied-target-policy (doku section 28).
bool parseSatisfiedTargetPolicy(const std::string &s, SatisfiedTargetPolicy &out)
{
    if (s == "veto")     { out = SatisfiedTargetPolicy::Veto;     return true; }
    if (s == "penalise") { out = SatisfiedTargetPolicy::Penalise; return true; }
    if (s == "ignore")   { out = SatisfiedTargetPolicy::Ignore;   return true; }
    return false;
}

bool parseDump(const std::string &s, DumpMode &out)
{
    return parseDumpMode(s, out);
}

std::string kindCounts(const Net &net)
{
    int inputs = 0, outputs = 0, traced = 0, silent = 0;
    for (const Transition &t : net.transitions) {
        switch (t.kind) {
        case TransitionKind::Controllable: ++inputs; break;
        case TransitionKind::Observable:   ++outputs; break;
        case TransitionKind::Internal:     (t.traced ? traced : silent)++; break;  // GLM-5.3-Flash
        }
    }
    return std::to_string(inputs) + " inputs, " + std::to_string(outputs) + " outputs, " + std::to_string(traced) +
           " traced and " + std::to_string(silent) + " silent internal";
}

std::string policyName(TargetPolicy p)
{
    return p == TargetPolicy::Once ? "once" : p == TargetPolicy::Avoid ? "avoid" : "until_covered";
}

// GLM-5.3-Flash: mean over all cells of a (non-square) overlap matrix.
double meanOfMatrix(const std::vector<double> &m)
{
    if (m.empty())
        return 0.0;
    double sum = 0.0;
    for (double v : m)
        sum += v;
    return sum / static_cast<double>(m.size());
}

// --- options shared by several commands -----------------------------------------------------

void addCommonSpec(ArgSpec &spec)
{
    spec.flags.insert({"help", "no-color", "quiet"});
}

void addSimSpec(ArgSpec &spec)
{
    spec.valued.insert({"sim-seed", "sim-weight", "sim-ack-delay", "sim-step-delay", "sim-deviate-after",
                        "sim-deviation-label", "sim-crash-after"});  // GLM-5.3-Flash
    spec.flags.insert({"sim-no-snapshot", "sim-no-crash"});
}

bool buildSimOptions(const Args &args, SimulatedSutOptions &o, const Net &net, std::string *error)
{
    long long v = 0;
    if (args.given("sim-seed")) {
        v = 1;
        if (!args.getInt("sim-seed", v, 0, 1LL << 62, error))
            return false;
        o.seed = static_cast<std::uint64_t>(v);
    }
    v = o.ackDelayMs;
    if (!args.getInt("sim-ack-delay", v, 0, 3600000, error))
        return false;
    o.ackDelayMs = static_cast<int>(v);
    v = o.stepDelayMs;
    if (!args.getInt("sim-step-delay", v, 0, 3600000, error))
        return false;
    o.stepDelayMs = static_cast<int>(v);
    v = o.deviateAfterEvents;
    if (!args.getInt("sim-deviate-after", v, 0, 1000000000, error))
        return false;
    o.deviateAfterEvents = static_cast<int>(v);
    o.deviationLabel = args.get("sim-deviation-label", "eggembt.simulated.deviation");
    o.snapshot = !args.has("sim-no-snapshot");
    o.crash = !args.has("sim-no-crash");
    for (const std::string &w : args.all("sim-weight")) {
        const std::size_t eq = w.find('=');
        char *end = nullptr;
        const double value = eq == std::string::npos ? 0 : std::strtod(w.c_str() + eq + 1, &end);
        if (eq == std::string::npos || eq == 0 || end == w.c_str() + eq + 1 || *end != '\0' || value < 0) {
            *error = "--sim-weight needs TRANSITION=NUMBER, not \"" + w + "\"";
            return false;
        }
        const std::string id = w.substr(0, eq);
        if (!net.findTransition(id)) {
            *error = "--sim-weight: the model has no transition \"" + id + "\"";
            return false;
        }
        o.weight[id] = value;
    }
    // GLM-5.3-Flash: --sim-crash-after N ends the simulated SUT once N events
    // were pushed, wherever it is (0 = never): a death nobody predicted, the
    // seed of an implicit crash entry.
    v = 0;
    if (!args.getInt("sim-crash-after", v, 0, 1000000000, error))
        return false;
    o.crashAfterEvents = v > 0 ? static_cast<int>(v) : -1;
    // GLM-5.3-Flash: seed the predicted crashes the model declares on
    // CONTROLLABLE transitions: handling that stimulus kills the SUT with the
    // prediction's prior mean (the class word's, or the explicit "p"). The
    // credibility experiment then has something to observe, seeded
    // reproducibly by --sim-seed. Marking predictions and the SUT's own moves
    // cannot be seeded this way: the simulator only dies at a stimulus it
    // handles.
    for (const Transition &t : net.transitions) {
        if (t.kind != TransitionKind::Controllable || !t.crashPrediction || t.label.empty())
            continue;
        CrashCalibration cal = classCalibration(t.crashPrediction->crashClass);
        if (t.crashPrediction->p)
            cal.priorP = *t.crashPrediction->p;
        o.crashAt[t.label] = cal.priorP;
    }
    return true;
}

bool splitHostPort(const std::string &text, std::string &host, int &port, bool hostOptional)
{
    const std::size_t colon = text.rfind(':');
    const std::string portText = colon == std::string::npos ? text : text.substr(colon + 1);
    host = colon == std::string::npos ? (hostOptional ? "127.0.0.1" : "") : text.substr(0, colon);
    char *end = nullptr;
    const long p = std::strtol(portText.c_str(), &end, 10);
    if (portText.empty() || *end != '\0' || p < 0 || p > 65535 || (host.empty() && !hostOptional))
        return false;
    port = static_cast<int>(p);
    return true;
}

// DeepSeek V4.1 Flash: every help line must fit a 79-column terminal
// (v0.1.4 item 9). The buffer wraps prose and option lines as they are written,
// preserving the option column as the hanging indent, so the help sources can
// stay readable without counting characters by hand.
class TerminalWrapBuffer : public std::streambuf {
public:
    explicit TerminalWrapBuffer(std::streambuf *dest) : dest_(dest) {}
    ~TerminalWrapBuffer() override { emit(); }

protected:
    int_type overflow(int_type ch) override
    {
        if (traits_type::eq_int_type(ch, traits_type::eof()))
            return traits_type::not_eof(ch);
        text_ += static_cast<char>(ch);
        return ch;
    }
    std::streamsize xsputn(const char *s, std::streamsize n) override
    {
        text_.append(s, static_cast<std::size_t>(n));
        return n;
    }

private:
    static constexpr std::size_t kWidth = 79;

    static std::size_t indentOf(const std::string &line)
    {
        return line.find_first_not_of(' ');
    }

    static std::string trim(const std::string &line)
    {
        const std::size_t first = line.find_first_not_of(' ');
        const std::size_t last = line.find_last_not_of(' ');
        return first == std::string::npos ? std::string() : line.substr(first, last - first + 1);
    }

    static bool isContinuation(const std::string &previous, const std::string &line)
    {
        if (previous.empty() || line.empty())
            return false;
        const std::string beforeText = trim(previous);
        if (beforeText.empty() || beforeText.back() == ':')
            return false;  // a heading opens the lines under it; it does not continue
        const std::size_t before = indentOf(previous);
        const std::size_t now = indentOf(line);
        if (now > before)
            return trim(line).rfind("--", 0) != 0;
        if (now == before && now == 0) {
            const std::string text = trim(line);
            return previous.size() > 60 && text.rfind("--", 0) != 0
                   && text.rfind("eggembt ", 0) != 0 && text.rfind("Usage:", 0) != 0
                   && text.rfind("Exit codes:", 0) != 0;
        }
        return false;
    }

    static std::string wrap(const std::string &line)
    {
        if (line.size() <= kWidth)
            return line;
        const std::size_t body = indentOf(line);
        if (body == std::string::npos)
            return line;
        std::size_t hang = body;  // prose: continue at the margin
        if (body == 0 && line.rfind("eggembt ", 0) == 0)
            hang = 2;  // the usage synopsis
        const std::size_t gap = line.find("  ", body);
        if (gap != std::string::npos) {
            const std::size_t text = line.find_first_not_of(' ', gap);
            if (text != std::string::npos && text <= 40)
                hang = text;  // an option column: align the description under it
        }

        // DeepSeek V4.1 Flash: break at the last space that fits and keep the
        // line's own spacing, so option columns stay aligned.
        std::string out;
        std::size_t pos = 0;
        while (pos < line.size()) {
            const std::size_t margin = (pos == 0) ? kWidth : kWidth - hang;
            if (line.size() - pos <= margin) {
                if (pos != 0)
                    out += std::string(hang, ' ');
                out += line.substr(pos);
                break;
            }
            std::size_t br = line.rfind(' ', pos + margin);
            if (br == std::string::npos || br <= pos)
                br = pos + margin;
            if (pos != 0)
                out += std::string(hang, ' ');
            out += line.substr(pos, br - pos);
            out += '\n';
            pos = br;
            while (pos < line.size() && line[pos] == ' ')
                ++pos;
        }
        return out;
    }

    void emit()
    {
        if (text_.empty())
            return;
        std::vector<std::string> physical;
        std::size_t start = 0;
        for (std::size_t i = 0; i < text_.size(); ++i) {
            if (text_[i] == '\n') {
                physical.push_back(text_.substr(start, i - start));
                start = i + 1;
            }
        }
        if (start < text_.size())
            physical.push_back(text_.substr(start));
        text_.clear();

        std::string logical;
        for (const std::string &line : physical) {
            if (line.find_first_not_of(' ') == std::string::npos) {
                if (!logical.empty()) {
                    const std::string wrapped = wrap(logical);
                    dest_->sputn(wrapped.data(), static_cast<std::streamsize>(wrapped.size()));
                    dest_->sputc('\n');
                    logical.clear();
                }
                dest_->sputc('\n');
                continue;
            }
            if (isContinuation(logical, line)) {
                logical += ' ';
                logical += trim(line);
                continue;
            }
            if (!logical.empty()) {
                const std::string wrapped = wrap(logical);
                dest_->sputn(wrapped.data(), static_cast<std::streamsize>(wrapped.size()));
                dest_->sputc('\n');
            }
            logical = line;
        }
        if (!logical.empty()) {
            const std::string wrapped = wrap(logical);
            dest_->sputn(wrapped.data(), static_cast<std::streamsize>(wrapped.size()));
            dest_->sputc('\n');
        }
    }

    std::streambuf *dest_;
    std::string text_;
};

const char *kSimHelp =
    "  Simulated SUT options:\n"
    "    --sim-seed N              seed of the SUT's random choices (default 1)\n"
    "    --sim-weight ID=W         weight of the SUT's own transition ID (0 = never); repeatable\n"
    "    --sim-ack-delay MS        inputs take effect this long after they were sent\n"
    "    --sim-step-delay MS       pause between the SUT's own steps (default 1)\n"
    "    --sim-deviate-after N     after N events emit an event the model does not know\n"
    "    --sim-deviation-label L   label of that event\n"
    "    --sim-crash-after N       the simulated SUT dies after N events, wherever it is\n"
    "                              (0 = never); predicted stimuli crash it as the model says\n"
    "    --sim-no-snapshot         the simulated agent cannot take snapshots\n"
    "    --sim-no-crash            ... nor crash dumps\n";

// DeepSeek V4.1 Flash: small readers for campaign-log entries (v0.1.7 item 3).
std::string logText(const JsonValue &entry, const char *key)
{
    const JsonValue *value = entry.find(key);
    return value && value->isString() ? value->asString() : std::string();
}

double logNumber(const JsonValue &entry, const char *key, double fallback = 0.0)
{
    const JsonValue *value = entry.find(key);
    return value && value->isNumber() ? value->asNumber() : fallback;
}

std::string logList(const JsonValue &entry, const char *key, const char *separator)
{
    const JsonValue *value = entry.find(key);
    if (!value || !value->isArray())
        return {};
    std::string out;
    for (const JsonValue &item : value->items()) {
        if (!item.isString())
            continue;
        if (!out.empty())
            out += separator;
        out += item.asString();
    }
    return out;
}

std::string logSpec(const JsonValue &entry)
{
    std::string text = logText(entry, "spec");
    const std::string specVersion = logText(entry, "spec_version");
    const std::string sutVersion = logText(entry, "sut_version");
    if (!specVersion.empty())
        text += (text.empty() ? "" : " ") + std::string("specification ") + specVersion;
    if (!sutVersion.empty())
        text += (text.empty() ? "" : ", ") + std::string("SUT ") + sutVersion;
    return text;
}

// DeepSeek V4.1 Flash: the campaign-log view shared by `campaign-log` and
// `report --campaign-log` (v0.2.7, TODO.md item 6). Keeping one printer means
// the diary looks the same in both commands and neither can drift.
JsonValue campaignLogJsonValue(const std::string &path, const CampaignLogContents &contents)
{
    JsonValue runs = JsonValue::array();
    for (const JsonValue &run : contents.runs)
        runs.push(run);
    JsonValue campaigns = JsonValue::array();
    for (const JsonValue &campaign : contents.campaigns)
        campaigns.push(campaign);
    JsonValue warnings = JsonValue::array();
    for (const std::string &warning : contents.warnings)
        warnings.push(JsonValue::string(warning));
    JsonValue j = JsonValue::object();
    j.set("file", JsonValue::string(path));
    j.set("header", contents.header);
    j.set("runs", std::move(runs));
    j.set("campaigns", std::move(campaigns));
    j.set("warnings", std::move(warnings));
    return j;
}

void printCampaignLogBody(const Console &con, std::ostream &out, const std::string &path,
                          const CampaignLogContents &contents, long long campaignFilter,
                          long long lastCount, std::size_t campaignCount,
                          std::size_t selectedCount, bool showRuns)
{
    const JsonValue &header = contents.header;
    out << con.bold("Campaign log") << "  " << path << "\n";
    out << "  format " << logText(header, "format") << " "
        << static_cast<long long>(logNumber(header, "version")) << ", tool "
        << logText(header, "tool") << ", created " << logText(header, "time") << "\n";
    const std::string loggedSpec = logSpec(header);
    if (!loggedSpec.empty())
        out << "  spec " << truncate(loggedSpec, 69) << "\n";
    const std::string command = logText(header, "command");
    if (!command.empty())
        out << "  command " << truncate(command, 67) << "\n";
    out << "  entries " << contents.campaigns.size() << " campaign(s), "
        << contents.runs.size() << " run(s)";
    if (campaignFilter > 0)
        out << "  (campaign " << campaignFilter << " of " << campaignCount << ")";
    else if (lastCount > 0)
        out << "  (last " << selectedCount << " of " << campaignCount << ")";
    out << "\n";

    if (contents.campaigns.empty() && contents.runs.empty()) {
        out << "  (no entries yet)\n";
        return;
    }

    for (const JsonValue &campaign : contents.campaigns) {
        const long long id = static_cast<long long>(logNumber(campaign, "campaign"));
        const std::string verdict = logText(campaign, "verdict");
        const std::string stop = logText(campaign, "stop_reason");
        // DeepSeek V4.1 Flash: the termination class the diary recorded
        // (v0.2.8, TODO.md item 11); the stop line names the cap.
        const bool usageCap = logText(campaign, "termination") == "usage-cap";
        out << "\n  " << con.bold("campaign " + std::to_string(id)) << "  "
            << logText(campaign, "time") << "  " << (verdict.empty() ? "?" : verdict)
            << (usageCap ? ", stopped" : "") << "\n";
        if (!stop.empty())
            out << "    stop " << truncate(stop, 67) << "\n";
        const std::string campaignSpec = logSpec(campaign);
        if (!campaignSpec.empty() && campaignSpec != loggedSpec)
            out << "    spec " << truncate(campaignSpec, 68) << "\n";
        out << "    runs " << static_cast<long long>(logNumber(campaign, "runs"))
            << " (" << static_cast<long long>(logNumber(campaign, "faults")) << " faults, "
            << static_cast<long long>(logNumber(campaign, "crashes")) << " crashes), fixed disproved "
            << static_cast<long long>(logNumber(campaign, "fixed_disproved_count")) << "\n";
        const JsonValue *coverage = campaign.find("coverage");
        if (coverage && coverage->isObject()) {
            const auto part = [&](const char *covered, const char *known) {
                return std::to_string(static_cast<long long>(logNumber(*coverage, covered))) + "/"
                       + std::to_string(static_cast<long long>(logNumber(*coverage, known)));
            };
            out << "    coverage  states " << part("states_covered", "states_known") << ", edges "
                << part("edges_covered", "edges_known") << ", transitions "
                << part("transitions_covered", "transitions_total") << "\n";
        }
        out << "    wall " << formatMillis(logNumber(campaign, "wall_ms"));
        const double cpu = logNumber(campaign, "cpu_ms");
        if (cpu > 0.0)
            out << ", CPU " << formatMillis(cpu);
        out << "\n";
        const double markingCap = logNumber(campaign, "max_markings");
        if (markingCap > 0.0)
            out << "    markings " << static_cast<long long>(logNumber(campaign, "new_markings"))
                << " new of cap " << static_cast<long long>(markingCap) << "\n";
        const std::string note = logList(campaign, "notes", "; ");
        if (!note.empty())
            out << "    note " << truncate(note, 68) << "\n";
        const std::string campaignCommand = logText(campaign, "command");
        if (!campaignCommand.empty() && campaignCommand != command)
            out << "    command " << truncate(campaignCommand, 65) << "\n";
    }

    if (!showRuns)
        return;
    out << "\n  " << con.bold("Runs") << "  (" << contents.runs.size() << ", oldest first)\n";
    std::size_t runIndex = 0;
    for (const JsonValue &run : contents.runs) {
        ++runIndex;
        const long long number =
            static_cast<long long>(logNumber(run, "run", static_cast<double>(runIndex)));
        const long long campaign = static_cast<long long>(logNumber(run, "campaign"));
        const std::string verdict = logText(run, "verdict");
        const std::string outcome = logText(run, "outcome");
        // DeepSeek V4.1 Flash: a usage-cap run shows as stopped, with "usage
        // cap" in the outcome column (v0.2.8, TODO.md item 11).
        const bool usageCap = logText(run, "termination") == "usage-cap";
        out << "  c" << campaign << " run " << padRight(std::to_string(number), 4)
            << padRight(verdict, 10) << padRight(usageCap ? "usage cap" : outcome, 14)
            << padRight(std::to_string(static_cast<long long>(logNumber(run, "events"))) + " ev", 8)
            << "+" << static_cast<long long>(logNumber(run, "new_states")) << " states  +"
            << static_cast<long long>(logNumber(run, "new_edges")) << " edges  "
            << formatMillis(logNumber(run, "duration_ms")) << "\n";
        const std::string detail = logText(run, "detail");
        if (!detail.empty())
            out << "    " << truncate(detail, 72) << "\n";
        const std::string note = logList(run, "notes", "; ");
        if (!note.empty())
            out << "    note " << truncate(note, 67) << "\n";
    }
}

}  // namespace

// ===========================================================================
// help
// ===========================================================================

void printUsage(std::ostream &out)
{
    // DeepSeek V4.1 Flash: the usage text is written through the width buffer,
    // so no terminal line exceeds 79 columns (v0.1.4 item 9).
    TerminalWrapBuffer buffer(out.rdbuf());
    std::ostream wrapped(&buffer);
    wrapped << "eggembt " << EGGEMBT_VERSION << " - model-based testing with Petri-net specifications\n\n"
        << "Usage: eggembt <command> [options]\n\n"
        << "Commands:\n"
        << "  check MODEL      validate a model and show what it describes\n"
        << "  explore MODEL    explore the reachability graph: deadlocks, livelocks, Graphviz output\n"
        << "  run MODEL        one test run against a system (an agent, or the built-in simulator)\n"
        << "  campaign MODEL   test runs until everything explored is covered or a limit is hit\n"
        << "  report MODEL     replay a run log, or one attempt, and show the coverage\n"
        << "                   reached so far; --campaign-log adds the diary, or shows it\n"
        << "                   alone\n"
        << "  logs URL         list the named run logs in a MariaDB database, or delete one\n"  // DeepSeek V4.1 Flash
        << "  campaign-log FILE  read the --log-file campaign diary, attempt by attempt\n"
        << "  diff OLD NEW     compare two specification versions and report what changed\n"  // DeepSeek V4.1 Flash
        << "  compare MODEL    mutual overlap of two run logs' coverage (Jaccard, CSV for plots)\n"
        << "  export MODEL     write the model as standard PNML, with the eggembt extras as comments\n"  // DeepSeek V4.1 Flash
        << "  import MODEL     convert PNML or JSON to the eggembt JSON model, ready for annotation\n"  // DeepSeek V4.1 Flash
        << "  agent-sim MODEL  serve a simulated SUT over standard input/output (an agent for 'run')\n"
        << "  version          print the version\n"
        << "  credits          print the credits\n"  // GLM-5.3-Flash
        << "  help [COMMAND]   this text, or help for one command\n\n"
        << "Exit codes: 0 ok, 1 faults found (deviation, quiescence, livelock),\n"
        << "            2 usage or model error, 3 infrastructure problems (agent, connection),\n"
        << "            4 coverage incomplete (--require-complete).\n";
}

static void printCommandHelp(std::ostream &dest, const std::string &command)
{
    // DeepSeek V4.1 Flash: every command's help is wrapped at 79 columns
    // (v0.1.4 item 9). The rest of this function keeps writing to `out`.
    TerminalWrapBuffer buffer(dest.rdbuf());
    std::ostream out(&buffer);
    if (command == "check") {
        out << "eggembt check MODEL [--strict] [--max-states N] [--no-explore] [--no-color]\n\n"
            << "Validates the model file (all problems are reported at once, with JSON paths), summarises\n"
            // GLM-5.3-Flash: PNML files are accepted, too (doku section 12, item 6).
            << "it, and explores the reachability graph (up to --max-states, default 100000) to report\n"
            << "deadlocks and livelocks of the specification. The model is JSON, or PNML when the file\n"
            << "starts with '<'.\n\n"
            << "  --strict       treat warnings as errors (exit 2)\n"
            << "  --no-explore   only validate\n";
    } else if (command == "explore") {
        out << "eggembt explore MODEL [--max-states N] [--list N] [--internal-cycles] [--dot FILE]\n"
            << "                 [--net-dot FILE] [--no-color]\n\n"
            << "Explores the reachability graph and reports its size, deadlocks, terminal cycles (livelocks)\n"
            << "and error markings.\n\n"
            << "  --max-states N      stop creating states beyond N (default 1000000)\n"
            << "  --list N            show at most N states per kind of finding (default 10)\n"
            << "  --internal-cycles   also report cycles of internal transitions only (divergence)\n"
            << "  --dot FILE          write the reachability graph for Graphviz (at most 5000 states)\n"
            // DeepSeek V4.1 Flash: the Petri net itself (doku section 50).
            << "  --net-dot FILE      write the Petri net itself for Graphviz: places, transitions and arcs\n";
    } else if (command == "export") {
        // DeepSeek V4.1 Flash: PNML export (doku section 27).
        out << "eggembt export MODEL [--output FILE] [--strict] [--no-color]\n\n"
            << "Converts the model to standard PNML (ISO/IEC 15909-2). Places, transitions, arcs and\n"
            << "the first initial marking are standard PNML; everything PNML cannot express (the\n"
            << "other initial markings, target and error markings, policies, place bounds,\n"
            << "transition tags, crash predictions and the testing strategy) is written as XML\n"
            << "comments and as one machine-readable <toolspecific> block. Those annotations do\n"
            << "not survive a PNML import -- the JSON model remains the complete specification.\n\n"
            << "  --output FILE   write to FILE instead of standard output\n"
            << "  --strict        treat warnings as errors (exit 2)\n";
    } else if (command == "import") {
        // DeepSeek V4.1 Flash: PNML/JSON -> eggembt JSON (doku section 40).
        out << "eggembt import MODEL [--output FILE] [--strict] [--no-color]\n\n"
            << "Converts a model to the eggembt JSON format. PNML is read through the same\n"
            << "validating loader as check and run: places, transitions, normal and inhibitor\n"
            << "arcs, weights, the unioned initial marking and the eggembt toolspecific\n"
            << "kind/label/milestone conventions survive. Everything PNML cannot express --\n"
            << "target and error markings, place bounds, crash predictions, the testing\n"
            << "strategy -- is absent from the result and must be added to the JSON model.\n\n"
            << "  --output FILE   write to FILE instead of standard output\n"
            << "  --strict        treat warnings as errors (exit 2)\n";
    } else if (command == "run" || command == "campaign") {
        // DeepSeek V4.1 Flash: one implementation, two command names
        // (v0.1.4 item 3). `run` is exactly one run; `campaign` repeats.
        const bool single = command == "run";
        out << "eggembt " << command
            << " MODEL (--simulate | --agent \"CMD ARGS\" | --connect HOST:PORT"
               " | --listen [ADDR:]PORT | --stdio) [options]\n\n"
            << (single ? "Runs exactly one test run against a system (an agent, or the built-in simulator).\n\n"
                       : "Runs test runs against a system until everything explored is covered or a limit is hit.\n"
                         "`eggembt run` is the one-run form of this command.\n\n")
            << "  Where the SUT is:\n"
            << "    --simulate            the built-in simulated SUT (conforms to the model; try it first)\n"
            << "    --agent \"CMD ARGS\"    start an agent program; it speaks the protocol on stdin/stdout\n"
            << "    --connect HOST:PORT   connect to an agent that listens\n"
            << "    --listen [ADDR:]PORT  wait for an agent to connect (--accept-timeout SEC, default 60)\n"
            << "    --stdio               speak the protocol on this tool's stdin/stdout (messages go to stderr)\n\n"
            << (single ? "  The run:\n" : "  Campaign:\n");
        if (single)
            out << "    --max-runs N          must be 1; use `eggembt campaign` for repeated runs\n";
        else
            out << "    --max-runs N          stop after N runs (default 20)\n"
                << "    --max-markings N      stop after N newly covered markings in this campaign\n"
                << "                          (default 0, off); --max-states bounds the graph instead\n";
        out << "    --max-events N        events per run (default 10000)\n"
            << "    --quiescence MS       silence before the agent reports it (default 500);\n"
            << "                          recorded in the run log for report's calibration check\n"
            << "    --transition-quiescence TRANSITION=MS\n"
            << "                          a longer local wait for one slow transition: hold the\n"
            << "                          SUT's quiescence report until MS has passed since the\n"
            << "                          last event; repeatable, 0 is not accepted\n"
            << "    --livelock-timeout MS run-time livelock detection, 0 = off (default 0)\n"
            << "    --livelock-min-events N  default 3\n"
            << "    --idle-timeout MS     abort a run if the SUT is silent while it owes output (default 10000)\n"
            << "    --ack-timeout MS      abort if an input is never reported back (default 5000)\n"
            << "    --poll MS             longest idle wait for events per loop (default 20);\n"
            << "                          an arriving event wakes the wait at once, so a lower\n"
            << "                          value only rechecks the loop's own timers sooner, at\n"
            << "                          the cost of more timeout wake-ups\n"
            << "    --threshold N         visits after which a state/edge counts as covered (default 1)\n"
            << "    --initial NAME        start only from this initial marking; repeatable\n"
            // GLM-5.3-Flash: seed for the suggester's tie-breaks.
            << "    --seed N              seed for random tie-breaks in the input choice; 0 keeps the\n"
            << "                          deterministic order, the same seed reproduces a campaign\n"
            << "    --no-ants             no ant-colony guidance\n"
            << "    --no-ant-monitor      let the ants ignore temporal properties\n"
            << "                          (default: each ant carries the property\n"
            << "                          residuals and deposits definite predictions)\n"
            << "    --property-coverage   record per-property residual coverage on real\n"
            << "                          runs (default off)\n"
            << "    --suggest-property-goals  let the suggester treat accepting temporal\n"
            << "                          property product states as goals (default off;\n"
            << "                          bounded per query, falling back to marking-only\n"
            << "                          goals when the product-state cap is hit)\n"
            << "    --ant-seed N          seed of the ants' random choices\n"
            << "    --ant-algorithm A     classic | mmas | pacs | gacs | scratch |\n"
            << "                          persistent | tabu: the colony's rule; mmas\n"
            << "                          bounds the attractive channel, pacs adds a\n"
            << "                          population of elite walks, gacs adds\n"
            << "                          candidate lists, adaptive deposits and\n"
            << "                          smoothing, scratch/persistent use a\n"
            << "                          count-based novelty and local update, and\n"
            << "                          tabu adds a short-term tabu list with\n"
            << "                          aspiration (default classic)\n"
            << "    --mmas-tau-min-ratio R  the mmas/gacs floor as a fraction of the\n"
            << "                          maximum, 0..1 (default 0.05)\n"
            << "    --xi R                scratch/persistent local-update rate, 0..1\n"
            << "                          (default 0.1)\n"
            << "    --a0 R                scratch/persistent local-update baseline\n"
            << "                          (default 0)\n"
            << "    --q0 R                scratch/persistent greedy-exploitation\n"
            << "                          probability, 0..1 (default 0.3; 0 = pure\n"
            << "                          proportional sampling)\n"
            << "    --kappa R             scratch/persistent novelty exponent (default\n"
            << "                          1.0)\n"
            << "    --eta R               scratch/persistent virtual-visit weight in\n"
            << "                          the novelty (default 0.5)\n"
            << "    --tabu-tenure N       tabu: recent edges an ant remembers (default 5;\n"
            << "                          0 = off)\n"
            << "    --tabu-penalty R      tabu: weight multiplier for a remembered\n"
            << "                          non-aspiring input edge, 0..1 (default 0.15;\n"
            << "                          0 = hard ban)\n"
            << "    --ant-population N    PACS/GACS elite walks (default 10)\n"
            << "    --gacs-candidates N   GACS's candidate-list size, 0 = off (default 25)\n"
            << "    --gacs-stagnation N   GACS's non-improving iterations before smoothing\n"
            << "                          (default 15)\n"
            << "    --gacs-smoothing R    GACS's smoothing fraction toward tauMax, 0..1\n"
            << "                          (default 0.3)\n"
            << "    --lookahead N         let an ant look N steps ahead for a frontier or\n"
            << "                          a catastrophe (default 0, off)\n"
            << "    --unexplored-attraction N  the ants' deposit when they reach an\n"
            << "                          unexplored marking or an uncovered edge (default\n"
            << "                          1.0, or the model's strategy.frontier_deposit);\n"
            << "                          higher values push the campaign toward the\n"
            << "                          unresolved coverage frontier\n"
            // DeepSeek V4.1 Flash (T2): the sought target's own weight.
            << "    --target-attraction N  the ants' deposit when they reach a still-sought\n"
            << "                          target (default 2.0); it changes how soon the\n"
            << "                          cap arrives, not the balance once both channels\n"
            << "                          are saturated (see the detection below)\n"
            << "    --edge-channel-saturation-detection T...\n"
            << "                          watch the incoming edges of the named transitions\n"
            << "                          and report how often their attract or repel\n"
            << "                          reached tauMax; 'both' marks the conflict in which\n"
            << "                          a sought target outshouts a catastrophe\n"
            // GLM-5.3-Flash: switch the time-priced catastrophe pheromones off.
            << "    --flat-catastrophe    catastrophe pheromones stay flat instead of growing with the\n"
            << "                          way into the error state (the wall-clock pricing)\n"
            << "    --evaporate-between-runs  age the pheromone once per finished run instead\n"
            << "                          of at every suggestion, so a lesson survives a long run\n"
            << "                          and is still there when the next run needs it\n"
            // DeepSeek V4.1 Flash: the evaporation rates themselves (v0.2.4).
            << "    --evaporation-attract R  fraction of the attract channel lost per aging\n"
            << "                          step, 0..1 (default 0.10)\n"
            << "    --evaporation-repel R  the same for the repel channel (default 0.02);\n"
            << "                          a lower value keeps a lesson longer, and also keeps\n"
            << "                          a stale lesson longer\n"
            // GLM-5.3-Flash: the T-suffix layer (doku section 16).
            << "    --tsuffix N             make the (marking, T-suffix) pairs a finer pheromone basis\n"
            << "                          beside the markings: pheromones also remember the recent\n"
            << "                          trace history they were learned under; N is the list\n"
            << "                          length, 0..8 (default 0 = off)\n"
            // DeepSeek V4.1 Flash (T3): the P-tail alternative.
            << "    --ptail N               the P-tail alternative: learn under every suffix\n"
            << "                          length 1..N and match the strongest one, so a\n"
            << "                          lesson survives a partly different trace; 1..8,\n"
            << "                          mutually exclusive with --tsuffix (default 3)\n"
            // DeepSeek V4.1 Flash (T23): property suffix (Phase 4).
            << "    --suffix-kind K        pair-store key kind: trace (default; the T-suffix/P-tail\n"
            << "                          history) or property (normalized stable temporal residual\n"
            << "                          ids; no --tsuffix/--ptail needed, incompatible with them)\n"
            // GLM-5.3-Flash: the carry-over factor of the inherited pheromones.
            << "    --restored-pheromones N  when continuing from a run log, start with N\n"
            << "                          percent of the earlier rounds' pheromone strength\n"
            << "                          (default 50; 100 = full strength, 0 = ignore their\n"
            << "                          teaching)\n"
            // DeepSeek V4.1 Flash: merge-time evaporation for restored runs.
            << "    --evaporate-restored-pheromones  when continuing from a run log, age\n"
            << "                          the rebuilt pheromone once between restored runs;\n"
            << "                          deposits into matured targets and errors are spared\n"
            << "                          (default off)\n"
            // DeepSeek V4.1 Flash: merge only one pheromone channel (doku section 44).
            << "    --merge-good-only     when continuing from a run log, rebuild only the good\n"
            << "                          channel (milestones and sought targets), not the\n"
            << "                          catastrophe repel (default: both channels)\n"
            << "    --merge-bad-only      rebuild only the bad channel (the catastrophe repel),\n"
            << "                          not the milestones and sought targets\n"
            << "    --erase-pheromone TRANSITION\n"
            << "                          after --log or --reuse-log rebuilds the old\n"
            << "                          pheromone, erase the teaching on this transition;\n"
            << "                          repeatable (use it on a fixed bug and its path)\n"
            // DeepSeek V4.1 Flash: the testing strategy (doku section 27).
            << "    --goal-priority P     balanced | targets | coverage: whether fresh coverage and\n"
            << "                          targets matter equally, targets and milestones matter more,\n"
            << "                          or fresh coverage matters more\n"
            << "                          (default: the model's \"strategy\", else balanced)\n"
            << "    --error-priority P    balanced | seek | avoid: how much risk on the way into an\n"
            << "                          error is accepted and how hard an already satisfied error is\n"
            << "                          avoided (default: the model's \"strategy\", else balanced)\n"
            << "    --budget DURATION     wall-clock budget for the whole campaign: a bare number is\n"
            << "                          seconds, or use ms, s, m, h (e.g. 500ms, 90s, 10m, 2h).\n"
            << "                          The campaign stops at the next run boundary or in the\n"
            << "                          running run; 0 (the default) means no limit\n"
            << "    --max-states N        limit of the reachability graph (default 1000000);\n"
            << "                          not a marking cap, use --max-markings for that\n"
            << "    --no-analyze          skip the static analysis of the model\n"
            << "    --deadlock-policy P   until_covered | once | avoid: how a specification\n"
            << "                          deadlock is treated (default once)\n"
            << "    --livelock-policy P   until_covered | once | avoid: the same for a static\n"
            << "                          livelock (default once)\n"
            // DeepSeek V4.1 Flash: the phase veto is optional (doku section 28).
            << "    --satisfied-target-policy P  veto | penalise | ignore: what a satisfied\n"
            << "                          target means to the suggester (default veto = never\n"
            << "                          plan into one; penalise = allow it but keep the\n"
            << "                          hazard; ignore = treat it as an ordinary state)\n"
            // DeepSeek V4.1 Flash: the rare hunt (doku section 30).
            << "    --hunt-rare           hunt transitions the model marks \"rare\": they outrank\n"
            << "                          every other goal, an enabled rare move of the SUT is\n"
            << "                          given its \"wait-for\" as a dwell, and the campaign does\n"
            << "                          not call itself complete while one is unseen with\n"
            << "                          attempts left (the run/event/state limits still hold)\n"
            << "    --dump-on-deviation M   none | snapshot | crash (default none)\n"
            << "    --dump-on-quiescence M  none | snapshot | crash (default none)\n"
            << "                          --dump-on-deadlock is an accepted alias\n"
            << "    --dump-on-livelock M    none | snapshot | crash (default none)\n"
            // GLM-5.3-Flash: the crash-prediction experiment's knobs (doku section 17).
            << "    --crash-level L       credibility level for \"certain deterministic\" crash\n"
            << "                          predictions, 0.5..1 (default 0.95; 1 = never certain)\n"
            << "    --crash-attempts N    give-up budget for crashes nobody predicted (default 6);\n"
            << "                          predictions bring their class's own budget unless they say \"attempts\"\n"
            // GLM-5.3-Flash: the command hooks' bound (doku section 18).
            << "    --hook-timeout S      bound for a synchronous command hook in seconds (default 60);\n"
            << "                          a child still running past it is killed and counts as failed\n"
            // DeepSeek V4.1 Flash: synchronized events (doku section 19).
            << "    --sync-events         hold the SUT at the model's \"sync\" events until the tracker\n"
            << "                          handled the event; needs a plug-in that can acknowledge\n\n"
            // DeepSeek V4.1 Flash: specification evolution (doku section 43).
            << "  A new specification version:\n"
            << "    --previous OLD        compare MODEL with the older specification OLD before\n"
            << "                          testing and print what changed\n"
            << "    --reuse-log FILE      with --previous, replay the runs of FILE (recorded against\n"
            << "                          OLD) and reuse their pheromone where a run still fits\n"
            << "                          MODEL; coverage is not inherited (--restored-pheromones\n"
            << "                          still sets the carry-over strength)\n\n"
            << "  Output:\n"
            << "    --log FILE            append every run to FILE; if it exists, continue from it\n"
            << "                          and start a new attempt, which report --attempt N\n"
            << "                          can replay alone\n"
            // DeepSeek V4.1 Flash: the database backend (v0.1.2 item 3).
            << "                          FILE may be a mariadb:// URL:\n"
            << "                          mariadb://[user[:password]@]host[:port]/\n"
            << "                          database[/log]?socket=PATH selects a Unix socket;\n"
            << "                          the log defaults to\n"
            << "                          \"default\". The same URL works with report, compare and\n"
            << "                          --reuse-log.\n"
            // DeepSeek V4.1 Flash: the management-facing campaign log (doku section 42).
            << "    --log-file FILE       append a campaign-log entry per run and per campaign to FILE\n"
            << "                          (JSON Lines); overrides the model's \"log_file\"\n"
            << "    --log-note TEXT       add TEXT to the campaign log and the JSON notes array;\n"
            << "                          repeatable, e.g. \"Test Manager: Phase 7 complete\"\n"
            << "    --json FILE           write a machine-readable report\n"
            // DeepSeek V4.1 Flash: the inspection views (doku section 21).
            << "    --coverage-elements   add every known state and edge with its hits to the --json report\n"
            << "    --dump-pheromone FILE write the colony's pheromone (per edge and T-suffix pair) as JSON\n"
            << "    --require-complete    exit 4 if coverage is not complete\n"
            << "    --quiet               only the final report      --no-color\n\n"
            << kSimHelp;
    } else if (command == "report") {
        out << "eggembt report MODEL --log FILE [--attempt N] [--json FILE]\n"
            << "              [--runs | --trace N | --trace-to-error] [--campaign-log FILE]\n"
            << "              [--no-color]\n"
            << "              [--dot FILE] [--net-dot FILE] [--net-coverage FILE]\n"
            << "              [--coverage-elements]\n"
            << "              [--transitions] [--dump-pheromone FILE] [--tsuffix N]\n"
            << "              [--ptail N] [--suffix-kind K] [--ant-algorithm A]\n"
            << "              [--mmas-tau-min-ratio R] [--property-coverage]\n"
            << "              [--edge-channel-saturation-detection T...]\n\n"
            << "Replays the run log into the model and shows the coverage reached, what is still uncovered,\n"
            << "the error markings with their budgets, the crash kinds, and the findings of the recorded\n"
            << "runs. A multi-run log also gets the cumulative equal-run coverage curve.\n"
            // DeepSeek V4.1 Flash: the database backend (v0.1.2 item 3).
            << "The log may also be a mariadb:// URL (see `eggembt help run`).\n\n"
            // DeepSeek V4.1 Flash: the campaign-log view (v0.2.7, TODO.md item 6).
            << "The campaign log is the management diary beside the run log. Its view is read-only and\n"
            << "separate from the step reconstruction: --campaign-log FILE adds the header, the campaign\n"
            << "entries and the run entries to this report, and with no --log it shows only the diary.\n\n"
            // DeepSeek V4.1 Flash: attempts in one file (v0.1.8 item 1).
            << "A campaign that appends to an existing log starts a new attempt. The log marks\n"
            << "each attempt's start, so a restarted campaign and a concatenated log are one\n"
            << "supported input; without --attempt every attempt is replayed, oldest first.\n\n"
            << "The session line also records the campaign's --quiescence. If a measured\n"
            << "end-to-end interval exceeds that timer, report warns: the silence may have\n"
            << "been read as quiescence before a slow SUT answered.\n\n"
            // DeepSeek V4.1 Flash: the inspection views (doku section 21).
            << "  --attempt N          replay only attempt N (1 counts from the oldest)\n"
            << "  --runs               print every run's recorded steps (a long one keeps its last 20)\n"
            << "  --trace N            print run N's recorded steps in full\n"
            << "  --trace-to-error     cut each run at its first error (else all steps)\n"
            << "                       with --trace N, that run alone\n"
            << "  --dot FILE           write the reachability graph for Graphviz, coloured by coverage\n"
            // DeepSeek V4.1 Flash: the Petri net itself (doku section 50).
            << "  --net-dot FILE       write the Petri net itself for Graphviz, coloured by which places\n"
            << "                       and transitions the campaign reached\n"
            // DeepSeek V4.1 Flash: the numbers behind that picture (v0.2.8).
            << "  --net-coverage FILE  write every place's visit count and every transition's hit\n"
            << "                       count as JSON, for other drawing tools and for tests\n"
            << "  --coverage-elements  add every known state and edge with its hits to --json FILE\n"
            // DeepSeek V4.1 Flash: the file-log counterpart of logs --transitions.
            << "  --transitions        print each transition's visits and firing intervals from the log,\n"
            << "                       without a database (the same table as `logs --transitions`)\n"
            << "  --since DATE         with --transitions, keep the attempts whose session line\n"
            << "  --until DATE         started inside the window; DATE is YYYY-MM-DD (the whole\n"
            << "                       day) or YYYY-MM-DDTHH:MM:SS UTC. A date-only --until\n"
            << "                       includes that day. Undated runs are left out and counted.\n"
            << "  --dump-pheromone FILE  write the colony's pheromone (per edge and T-suffix pair) as JSON\n"
            << "  --tsuffix N            rebuild the (marking, T-suffix) pairs at length N;\n"
            << "                         give the campaign's --tsuffix\n"
            << "  --ptail N              rebuild the (marking, P-tail) pairs at length N;\n"
            << "                         give the campaign's --ptail (default 3)\n"
            << "  --suffix-kind K        rebuild property pairs (property) instead of trace\n"
            << "                         pairs (trace, default); give the campaign's choice\n"
            << "  --property-coverage    rebuild the colony with the campaign's opt-in\n"
            << "                         per-property residual coverage (default off)\n"
            << "  --ant-algorithm A      rebuild the edge channels with classic (default),\n"
            << "                         mmas, pacs, gacs, scratch, persistent or tabu; give\n"
            << "                         the campaign's rule\n"
            << "  --mmas-tau-min-ratio R the mmas/gacs floor as a fraction of the maximum, 0..1\n"
            << "  --edge-channel-saturation-detection T...\n"
            << "                         watch the named transitions' incoming edges and report\n"
            << "                         their reach of tauMax (give the campaign's list)\n"
            << "  --campaign-log FILE    add the --log-file diary (header, campaigns, runs); alone, show only it\n";
    } else if (command == "logs") {
        // DeepSeek V4.1 Flash: database maintenance (v0.1.3 item 1.2).
        out << "eggembt logs URL [--delete [--dry-run] | --transitions]\n"
            << "             [--since DATE] [--until DATE] [--json FILE] [--no-color]\n\n"
            << "Lists the named run logs of a MariaDB database without an SQL client: each name,\n"
            << "its number of runs, when it was created and the graph fingerprint it belongs to.\n"
            << "The URL is mariadb://[user[:password]@]host[:port]/database[/log][?socket=PATH];\n"
            << "a log in the path limits the listing to that log.\n\n"
            << "  --delete       delete the log named in the URL and all of its runs; the log\n"
            << "                 must be named explicitly, so \"default\" is never implicit\n"
            << "  --dry-run      with --delete, show the log and its run count and stop before\n"
            << "                 the irreversible call; scripts can check the URL first\n"
            << "  --since DATE   with --transitions, keep the attempts whose session line\n"
            << "  --until DATE   started inside the window; DATE is YYYY-MM-DD (the whole\n"
            << "                 day) or YYYY-MM-DDTHH:MM:SS UTC. A date-only --until\n"
            << "                 includes that day. Undated runs are left out and counted.\n"
            << "  --transitions  sum each transition's visits and measured firing intervals;\n"
            << "                 a log in the URL limits the sums to that log, otherwise every\n"
            << "                 log in the database contributes (a weekly report is a GROUP BY)\n"
            << "  --json FILE    write the listing, the deletion or the statistics as JSON\n";
    } else if (command == "campaign-log") {
        // DeepSeek V4.1 Flash: reading the campaign log back (v0.1.7 item 3;
        // campaign ids in v0.1.8 item 2).
        out << "eggembt campaign-log FILE [--campaign N | --last N] [--runs]\n"
            << "                  [--json FILE] [--no-color]\n\n"
            << "Reads the management-facing diary that a campaign writes with --log-file (or the\n"
            << "model's log_file key): the header, one entry per campaign attempt and one per\n"
            << "finished run, each with the campaign id, the command line, the specification and\n"
            << "SUT versions, the verdict, the coverage and the timing. The default view shows\n"
            << "the header and every campaign; --runs adds every run entry, oldest first.\n\n"
            << "  --campaign N   show only campaign attempt N (the id, oldest first)\n"
            << "  --last N       show only the last N campaign attempts\n"
            << "  --runs         list the run entries too\n"
            << "  --json FILE    write the header, runs, campaigns and warnings as one JSON object\n\n"
            << "A malformed last line is a warning, not an error: it is the truncated append of\n"
            << "a killed writer, and the next open drops it. The file itself is unchanged.\n";
    } else if (command == "diff") {
        // DeepSeek V4.1 Flash: specification comparison (doku section 43).
        out << "eggembt diff OLD NEW [--json FILE] [--strict] [--no-color]\n"
            << "                    [--require-identical] [--strict-annotations]\n\n"
            << "Compares two versions of a specification and reports every place, transition, arc,\n"
            << "marking, strategy and metadata difference. Declaration order is irrelevant. The\n"
            << "reachability graph is compared by fingerprint: when it is unchanged, pheromone from\n"
            << "a campaign against OLD is structurally compatible, though `run` still checks each\n"
            << "old run event by event. When it changed, `run NEW --previous OLD --reuse-log LOG`\n"
            << "replays each old run and reuses only the pheromone of those that still fit NEW.\n"
            << "Differences are a result, not a failure: the exit code is 0. With\n"
            << "--require-identical a difference exits 1, for a CI job that rejects an\n"
            << "unreviewed specification edit.\n\n"
            << "  --json FILE   write the comparison as JSON\n"
            << "  --require-identical  exit 1 when the specifications differ\n"
            << "  --strict-annotations exit 1 when an \"added\"/\"modified\" declaration\n"
            << "                       contradicts the comparison (unchanged but modified,\n"
            << "                       changed but undeclared, and so on)\n"
            << "  --strict      treat warnings as errors (exit 2)\n";
    } else if (command == "compare") {
        // GLM-5.3-Flash: the overlap of two campaigns' coverage.
        out << "eggembt compare MODEL LOG_A LOG_B [--csv FILE] [--json FILE] [--no-color]\n\n"
            << "Replays both run logs into the model and measures how much their coverage overlaps,\n"
            << "per element kind as the Jaccard index (1 = the same coverage, 0 = nothing in common):\n"
            << "the campaigns as a whole, the runs within each campaign, and every run of A against\n"
            << "every run of B. Use it to see whether e.g. different --seed values really test\n"
            << "differently, and how much. Either log may be a mariadb:// URL (see `eggembt help run`).\n"
            << "The session lines print the tool version and command line of each log, and a timing\n"
            << "split shows the upper, in-out, and end-to-end means side by side; a password in a\n"
            << "recorded mariadb:// command line is printed as ***.\n\n"
            << "  --csv FILE   every pairwise index as CSV rows (group,i,j,transitions,states,edges)\n"
            << "               for plots; the matrices in full are also in --json FILE\n";
    } else if (command == "agent-sim") {
        out << "eggembt agent-sim MODEL [--connect HOST:PORT | --listen [ADDR:]PORT] [options]\n\n"
            << "A simulated SUT that speaks the plug-in protocol, so that\n"
            << "  eggembt run MODEL --agent \"eggembt agent-sim MODEL\"\n"
            << "tests it over the real protocol. It also serves as a reference for agent authors.\n"
            << "By default the protocol runs on standard input and output; with --connect the agent dials a\n"
            << "waiting `eggembt run --listen`, with --listen it waits for `eggembt run --connect` (--accept-timeout SEC,\n"
            << "default 60). Logs go to standard error.\n\n"
            << kSimHelp;
    } else {
        printUsage(out);
    }
}

// DeepSeek V4.1 Flash: the named-marking list with the non-default match
// mode (v0.2.8, TODO.md item 12), so a reader sees that `done` is
// `incomplete` and not silently assumed exact.
static std::string namedMarkingList(const std::vector<NamedMarking> &markings, bool withMatch)
{
    std::string text;
    for (const NamedMarking &m : markings) {
        text += (text.empty() ? "" : ", ") + m.name;
        if (withMatch && m.match != MatchMode::Exact)
            text += std::string(" (") + toString(m.match) + ")";
    }
    return text.empty() ? std::string("none") : text;
}

// ===========================================================================
// check
// ===========================================================================

int cmdCheck(const std::vector<std::string> &argv, std::ostream &out, std::ostream &err)
{
    ArgSpec spec;
    addCommonSpec(spec);
    spec.flags.insert({"strict", "no-explore"});
    spec.valued.insert("max-states");
    Args args;
    std::string error;
    Console plain{out, err};
    if (!parseArgs(argv, spec, args, &error))
        return usageError(plain, error, "check");
    const Console con = makeConsole(args, out, err);
    if (args.has("help")) {
        printCommandHelp(out, "check");
        return kExitOk;
    }
    if (args.positional.size() != 1)
        return usageError(con, "expected exactly one model file", "check");
    long long maxStates = 100000;
    if (!args.getInt("max-states", maxStates, 1, 100000000, &error))
        return usageError(con, error, "check");

    const std::optional<Net> net = loadModel(args.positional[0], con, args.has("strict"));
    if (!net)
        return kExitUsage;

    out << con.bold("Model") << "  " << (net->name.empty() ? args.positional[0] : net->name)
        << modelVersionSuffix(*net) << "\n";
    out << "  " << net->places.size() << " places, " << net->transitions.size() << " transitions (" << kindCounts(*net)
        << ")\n";
    out << "  initial markings: " << namedMarkingList(net->initialMarkings, false) << "\n";
    out << "  target markings:  " << namedMarkingList(net->targetMarkings, true) << "\n";
    out << "  error markings:   " << namedMarkingList(net->errorMarkings, true) << "\n";
    for (const NamedMarking &m : net->errorMarkings) {
        out << "    " << m.name << ": " << policyName(m.policy);
        if (m.policy == TargetPolicy::UntilCovered && m.targetHits)
            out << ", " << *m.targetHits << " hits";
        if (m.crashDump != DumpMode::None)
            out << ", post-mortem " << toString(m.crashDump) << " (at most " << m.maxDumps << ")";
        out << "\n";
    }
    // DeepSeek V4.1 Flash: the model's testing advice (doku section 27).
    out << "  strategy: goals " << toString(net->strategy.goals) << ", errors " << toString(net->strategy.errors) << "\n";
    // DeepSeek V4.1 Flash: the model's campaign-log destination (doku section
    // 42). Silent when the model does not declare one.
    if (!net->logFile.empty())
        out << "  campaign log: " << net->logFile << "\n";

    // DeepSeek V4.1 Flash: the rare transitions and their hunting contract
    // (doku section 30). Silent when the model declares none.
    std::size_t rareCount = 0;
    for (const Transition &t : net->transitions)
        if (t.rare)
            ++rareCount;
    if (rareCount > 0) {
        out << "  rare transitions: " << rareCount << " (";
        bool first = true;
        for (const Transition &t : net->transitions) {
            if (!t.rare)
                continue;
            out << (first ? "" : ", ") << t.id << ": p " << t.rare->p << ", " << t.rare->attempts
                << " attempts, wait " << t.rare->waitForMs << " ms";
            first = false;
        }
        out << ")\n";
    }

    if (!args.has("no-explore")) {
        SessionConfig cfg;
        cfg.graph.maxStates = static_cast<std::size_t>(maxStates);
        Session session(*net, cfg);
        const LivelockReport &report = session.analyzeModel();
        const ReachabilityGraph &g = session.graph();
        out << "\n" << con.bold("Reachability graph") << "\n";
        out << "  " << g.numStates() << " states, " << g.numEdges() << " edges";
        out << (report.graphComplete ? " (explored completely)" : con.yellow(" (NOT explored completely: limit or bounds)"))
            << "\n";
        if (!g.boundViolations().empty())
            out << "  " << con.yellow(std::to_string(g.boundViolations().size()) + " firing(s) would exceed a place bound and were not followed") << "\n";
        const std::size_t deadlocks = g.deadlocks().size();
        out << "  deadlocks: " << (deadlocks ? con.red(std::to_string(deadlocks)) : std::string("0")) << "\n";
        std::size_t cycles = 0;
        for (const LivelockFinding &f : report.findings)
            if (f.kind == LivelockKind::TerminalCycle)
                ++cycles;
        out << "  terminal cycles without a target marking (livelocks): " << (cycles ? con.red(std::to_string(cycles)) : std::string("0")) << "\n";
        for (const std::string &w : session.warnings())
            out << con.yellow("warning") << " " << w << "\n";
    }
    return kExitOk;
}

// ===========================================================================
// explore
// ===========================================================================

static std::string dotEscape(const std::string &s)
{
    std::string out;
    for (char c : s) {
        if (c == '"' || c == '\\')
            out += '\\';
        out += c;
    }
    return out;
}

// DeepSeek V4.1 Flash: one element's Graphviz colour, from its counters (doku
// section 21): dark green and thick at the threshold, light green below it,
// orange when only possibly visited, grey when never visited.
static std::string coverageAttrs(const ElementCoverage &c, std::size_t threshold)
{
    std::string colour = "#9e9e9e";
    int width = 1;
    if (c.definite >= threshold) {
        colour = "#2e7d32";
        width = 3;
    } else if (c.definite > 0) {
        colour = "#66bb6a";
    } else if (c.ambiguous > 0) {
        colour = "#f0a000";
    }
    return ", color=\"" + colour + "\", penwidth=" + std::to_string(width);
}

// DeepSeek V4.1 Flash: with a coverage database the drawing is coloured by what the
// campaign reached (doku section 21): green = certainly visited, bold = at or
// past the threshold, orange = possible only (an ambiguous stretch), grey =
// never visited. `db` is null for `explore`, which runs before any campaign.
static bool writeDot(const std::string &path, const Net &net, const ReachabilityGraph &g, const CoverageDb *db,
                     std::string *error)
{
    if (g.numStates() > 5000) {
        *error = "the graph has " + std::to_string(g.numStates()) + " states; --dot writes at most 5000 (lower --max-states)";
        return false;
    }
    std::ofstream f(path);
    if (!f) {
        *error = "cannot write " + path;
        return false;
    }
    f << "digraph \"" << dotEscape(net.name.empty() ? "model" : net.name) << "\" {\n"
      << "  rankdir=LR;\n  node [shape=box, fontname=monospace, fontsize=10, style=filled, fillcolor=white];\n"
      << "  edge [fontname=monospace, fontsize=9];\n";
    if (db)
        f << "  label=\"coverage: green = visited, bold = threshold reached, orange = possible only, grey = never\";\n"
          << "  labelloc=\"t\";\n";
    for (StateId s = 0; s < g.numStates(); ++s) {
        std::string attrs;
        if (g.kind(s) == StateKind::Target)
            attrs = ", fillcolor=\"#d5e8d4\"";
        else if (g.kind(s) == StateKind::Error)
            attrs = ", fillcolor=\"#f8cecc\"";
        else if (g.isDeadlock(s))
            attrs = ", fillcolor=\"#ffe6cc\"";
        else if (!g.isExpanded(s))
            attrs = ", style=\"filled,dashed\"";
        for (StateId i : g.initialStates())
            if (i == s)
                attrs += ", peripheries=2";
        if (db)
            attrs += coverageAttrs(db->state(s), db->config().threshold);
        f << "  s" << s << " [label=\"" << dotEscape(formatMarking(net, g.marking(s))) << "\"" << attrs << "];\n";
    }
    for (StateId s = 0; s < g.numStates(); ++s) {
        if (!g.isExpanded(s))
            continue;
        const EdgeRange range = g.successors(s);
        for (std::size_t i = 0; i < range.size(); ++i) {
            const Edge &e = range.begin()[i];
            const Transition &t = net.transitions[e.transition];
            const char *style = t.kind == TransitionKind::Controllable ? "solid" : t.kind == TransitionKind::Observable ? "dashed" : "dotted";
            std::string extra;
            if (db) {
                const EdgeId eid = g.firstEdge(s) + static_cast<EdgeId>(i);
                extra = coverageAttrs(db->edge(eid), db->config().threshold);
            }
            f << "  s" << s << " -> s" << e.target << " [label=\"" << dotEscape(t.id) << "\", style=" << style
              << extra << "];\n";
        }
    }
    f << "}\n";
    return static_cast<bool>(f);
}

// DeepSeek V4.1 Flash: TODO.md item 5 (doku section 50). The reachability
// graph drawing answers "which states did the campaign reach?"; this one draws
// the Petri net itself, so a reader can see which places and transitions the
// campaign touched and which stayed untouched. With a coverage database the
// nodes are coloured (green = reached, grey = never visited); without one
// (explore) they stay white. Edges carry their weight; inhibitor arcs are
// dashed with the circle arrowhead of PNML.
static bool writeNetDot(const std::string &path, const Net &net, const CoverageDb *db, std::string *error)
{
    std::ofstream f(path);
    if (!f) {
        *error = "cannot write " + path;
        return false;
    }
    f << "digraph \"" << dotEscape(net.name.empty() ? "model" : net.name) << "\" {\n"
      << "  rankdir=LR;\n"
      << "  node [fontname=monospace, fontsize=10, style=filled];\n"
      << "  edge [fontname=monospace, fontsize=9];\n";
    if (db) {
        f << "  label=\"model coverage: green = reached, grey = never visited; "
             "dashed border = observable, dotted = internal\";\n"
          << "  labelloc=\"t\";\n";
    }
    for (std::size_t i = 0; i < net.places.size(); ++i) {
        const Place &p = net.places[i];
        // Escape the pieces, not the whole label: the "\\n" line breaks must
        // stay single Graphviz escapes.
        std::string label = dotEscape(p.id);
        if (p.bound)
            label += "\\n<= " + std::to_string(*p.bound);
        if (p.changeMark != ChangeMark::None)
            label += std::string("\\n(") + toString(p.changeMark) + ")";
        std::string attrs = ", shape=circle";
        if (db) {
            const std::uint64_t visits = db->placeVisits(static_cast<PlaceIndex>(i));
            attrs += visits > 0 ? ", fillcolor=\"#2e7d32\", fontcolor=white, penwidth=2"
                                : ", fillcolor=\"#9e9e9e\"";
            attrs += ", tooltip=\"" + std::to_string(visits) + " visited marking(s) held a token\"";
        } else {
            attrs += ", fillcolor=white";
        }
        f << "  p" << i << " [label=\"" << label << "\"" << attrs << "];\n";
    }
    for (std::size_t i = 0; i < net.transitions.size(); ++i) {
        const Transition &t = net.transitions[i];
        std::string label = dotEscape(t.id);
        if (!t.label.empty() && t.label != t.id)
            label += "\\n" + dotEscape(t.label);
        if (t.changeMark != ChangeMark::None)
            label += std::string("\\n(") + toString(t.changeMark) + ")";
        const char *border = t.kind == TransitionKind::Observable   ? "dashed"
                             : t.kind == TransitionKind::Internal   ? "dotted"
                                                                    : "solid";
        std::string attrs = std::string(", shape=box, style=\"filled,") + border + "\"";
        if (db) {
            const std::uint64_t hits = db->transitionHits(static_cast<TransitionIndex>(i));
            attrs += hits > 0 ? ", fillcolor=\"#2e7d32\", fontcolor=white, penwidth=2"
                              : ", fillcolor=\"#9e9e9e\"";
            attrs += ", tooltip=\"" + std::to_string(hits) + " definite step(s)\"";
        } else {
            attrs += ", fillcolor=white";
        }
        f << "  t" << i << " [label=\"" << label << "\"" << attrs << "];\n";
    }
    const auto arcColour = [&](TransitionIndex ti) {
        if (!db)
            return std::string("#455a64");
        return db->transitionHits(ti) > 0 ? std::string("#2e7d32") : std::string("#9e9e9e");
    };
    const auto writeArc = [&](const std::string &from, const std::string &to, const WeightedArc &a,
                              TransitionIndex ti, bool inhibitor) {
        f << "  " << from << " -> " << to << " [";
        if (a.weight != 1)
            f << "label=\"" << a.weight << "\", ";
        f << "color=\"" << arcColour(ti) << "\"";
        if (inhibitor)
            f << ", style=dashed, arrowhead=odot";
        f << "];\n";
    };
    for (std::size_t i = 0; i < net.transitions.size(); ++i) {
        const TransitionIndex ti = static_cast<TransitionIndex>(i);
        const Transition &t = net.transitions[i];
        for (const WeightedArc &a : t.pre)
            writeArc("p" + std::to_string(a.place), "t" + std::to_string(ti), a, ti, false);
        for (const WeightedArc &a : t.post)
            writeArc("t" + std::to_string(ti), "p" + std::to_string(a.place), a, ti, false);
        for (const WeightedArc &a : t.inhibit)
            writeArc("p" + std::to_string(a.place), "t" + std::to_string(ti), a, ti, true);
    }
    f << "}\n";
    return static_cast<bool>(f);
}

int cmdExplore(const std::vector<std::string> &argv, std::ostream &out, std::ostream &err)
{
    ArgSpec spec;
    addCommonSpec(spec);
    spec.flags.insert("internal-cycles");
    spec.valued.insert({"max-states", "list", "dot", "net-dot"});
    Args args;
    std::string error;
    Console plain{out, err};
    if (!parseArgs(argv, spec, args, &error))
        return usageError(plain, error, "explore");
    const Console con = makeConsole(args, out, err);
    if (args.has("help")) {
        printCommandHelp(out, "explore");
        return kExitOk;
    }
    if (args.positional.size() != 1)
        return usageError(con, "expected exactly one model file", "explore");
    long long maxStates = 1000000, list = 10;
    if (!args.getInt("max-states", maxStates, 1, 100000000, &error) || !args.getInt("list", list, 0, 1000000, &error))
        return usageError(con, error, "explore");

    const std::optional<Net> net = loadModel(args.positional[0], con, false);
    if (!net)
        return kExitUsage;

    SessionConfig cfg;
    cfg.graph.maxStates = static_cast<std::size_t>(maxStates);
    cfg.livelock.internalCycles = args.has("internal-cycles");
    Session session(*net, cfg);
    const LivelockReport &report = session.analyzeModel();
    const ReachabilityGraph &g = session.graph();

    out << con.bold("Reachability graph") << "\n";
    out << "  " << g.numStates() << " states, " << g.numEdges() << " edges, " << g.numExpanded() << " expanded";
    out << (report.graphComplete ? "" : con.yellow("  (incomplete: state limit or place bounds)")) << "\n";
    out << "  " << g.statesOfKind(StateKind::Target).size() << " target, " << g.statesOfKind(StateKind::Error).size()
        << " error states; " << report.components << " strongly connected components, " << report.cyclicComponents
        << " with a cycle\n";
    // DeepSeek V4.1 Flash: the names and their match modes accompany the
    // state counts (v0.2.8, TODO.md item 12).
    out << "  target markings: " << namedMarkingList(net->targetMarkings, true) << "\n";
    out << "  error markings:  " << namedMarkingList(net->errorMarkings, true) << "\n";

    const auto showStates = [&](const std::vector<StateId> &states) {
        std::size_t shown = 0;
        for (StateId s : states) {
            if (shown++ >= static_cast<std::size_t>(list)) {
                out << "    ... and " << (states.size() - shown + 1) << " more\n";
                break;
            }
            out << "    " << formatMarking(*net, g.marking(s)) << "\n";
        }
    };

    const std::vector<StateId> dead = g.deadlocks();
    out << "\n" << con.bold("Deadlocks") << "  " << (dead.empty() ? "none" : con.red(std::to_string(dead.size()))) << "\n";
    showStates(dead);

    out << "\n" << con.bold("Livelocks") << "  ";
    if (report.findings.empty()) {
        out << "none\n";
    } else {
        out << con.red(std::to_string(report.findings.size())) << "\n";
        for (const LivelockFinding &f : report.findings) {
            out << "  " << (f.kind == LivelockKind::TerminalCycle ? "terminal cycle" : "internal cycle") << ", "
                << f.states.size() << " state(s)" << (f.certain ? "" : ", not certain: exploration was incomplete") << "\n";
            showStates(f.states);
        }
    }
    for (const std::string &w : session.warnings())
        out << "\n" << con.yellow("warning") << " " << w << "\n";

    if (args.given("dot")) {
        if (!writeDot(args.get("dot"), *net, g, nullptr, &error)) {
            err << "eggembt explore: " << error << "\n";
            return kExitUsage;
        }
        out << "\nGraph written to " << args.get("dot") << "\n";
    }
    if (args.given("net-dot")) {
        if (!writeNetDot(args.get("net-dot"), *net, nullptr, &error)) {
            err << "eggembt explore: " << error << "\n";
            return kExitUsage;
        }
        out << "\nPetri net written to " << args.get("net-dot") << "\n";
    }
    return kExitOk;
}

// ===========================================================================
// export
// ===========================================================================

// DeepSeek V4.1 Flash: PNML export (doku section 27). Without --output the
// document is the only thing on standard output, so it can be redirected; the
// model loader's warnings still go to standard error.
int cmdExport(const std::vector<std::string> &argv, std::ostream &out, std::ostream &err)
{
    ArgSpec spec;
    addCommonSpec(spec);
    spec.flags.insert("strict");
    spec.valued.insert("output");
    Args args;
    std::string error;
    Console plain{out, err};
    if (!parseArgs(argv, spec, args, &error))
        return usageError(plain, error, "export");
    const Console con = makeConsole(args, out, err);
    if (args.has("help")) {
        printCommandHelp(out, "export");
        return kExitOk;
    }
    if (args.positional.size() != 1)
        return usageError(con, "expected exactly one model file", "export");

    const std::optional<Net> net = loadModel(args.positional[0], con, args.has("strict"));
    if (!net)
        return kExitUsage;

    const std::string document = toPnml(*net);
    if (!args.given("output")) {
        out << document;
        return kExitOk;
    }
    std::ofstream f(args.get("output"), std::ios::binary);
    if (f)
        f << document;
    if (!f) {
        err << "eggembt export: cannot write " << args.get("output") << "\n";
        return kExitUsage;
    }
    out << "PNML written to " << args.get("output") << " (" << net->places.size() << " places, "
        << net->transitions.size() << " transitions)\n";
    return kExitOk;
}

// ===========================================================================
// import
// ===========================================================================

// DeepSeek V4.1 Flash: the annotation path for PNML (doku section 40). PNML
// is loaded through the same validating path as every other command and then
// written as the complete eggembt JSON model; the user adds targets, errors,
// bounds, crash predictions and the strategy there. Without --output the
// document is the only thing on standard output, so it can be redirected.
int cmdImport(const std::vector<std::string> &argv, std::ostream &out, std::ostream &err)
{
    ArgSpec spec;
    addCommonSpec(spec);
    spec.flags.insert("strict");
    spec.valued.insert("output");
    Args args;
    std::string error;
    Console plain{out, err};
    if (!parseArgs(argv, spec, args, &error))
        return usageError(plain, error, "import");
    const Console con = makeConsole(args, out, err);
    if (args.has("help")) {
        printCommandHelp(out, "import");
        return kExitOk;
    }
    if (args.positional.size() != 1)
        return usageError(con, "expected exactly one model file", "import");

    const std::optional<Net> net = loadModel(args.positional[0], con, args.has("strict"));
    if (!net)
        return kExitUsage;

    const std::string document = toJsonModel(*net);
    if (!args.given("output")) {
        out << document;
        return kExitOk;
    }
    std::ofstream f(args.get("output"), std::ios::binary);
    if (f)
        f << document;
    if (!f) {
        err << "eggembt import: cannot write " << args.get("output") << "\n";
        return kExitUsage;
    }
    out << "JSON model written to " << args.get("output") << " (" << net->places.size() << " places, "
        << net->transitions.size() << " transitions)\n";
    return kExitOk;
}

// ===========================================================================
// DeepSeek V4.1 Flash: logs -- database maintenance (v0.1.3 item 1.2)
// ===========================================================================

int cmdLogs(const std::vector<std::string> &argv, std::ostream &out, std::ostream &err)
{
    ArgSpec spec;
    addCommonSpec(spec);
    spec.flags.insert({"delete", "transitions", "dry-run"});
    spec.valued.insert({"json", "since", "until"});
    Args args;
    std::string error;
    Console plain{out, err};
    if (!parseArgs(argv, spec, args, &error))
        return usageError(plain, error, "logs");
    const Console con = makeConsole(args, out, err);
    if (args.has("help")) {
        printCommandHelp(out, "logs");
        return kExitOk;
    }
    if (args.positional.size() != 1)
        return usageError(con, "expected exactly one mariadb:// URL", "logs");
    const std::string location = args.positional[0];
    if (!isRunLogUrl(location))
        return usageError(con, "logs works only on a mariadb:// URL", "logs");
    const RunLogUrl url = parseRunLogUrl(location);
    if (!url.valid)
        return usageError(con, "invalid run log URL: " + url.error, "logs");

    if (args.has("delete") && args.has("transitions"))
        return usageError(con, "--delete and --transitions are mutually exclusive", "logs");
    if (args.has("dry-run") && !args.has("delete"))
        return usageError(con, "--dry-run needs --delete", "logs");
    if ((args.given("since") || args.given("until")) && !args.has("transitions"))
        return usageError(con, "--since and --until need --transitions", "logs");
    RunLogWindow window;
    if (!parseRunLogWindow(args.given("since") ? args.get("since") : std::string(),
                           args.given("until") ? args.get("until") : std::string(), &window,
                           &error))
        return usageError(con, error, "logs");

    if (args.has("delete")) {
        if (!url.explicitLog)
            return usageError(con, "to delete a log, name it in the URL: mariadb://HOST/DATABASE/LOG", "logs");
        const bool dryRun = args.has("dry-run");
        const RunLogDeleteResult r = deleteRunLog(location, dryRun);
        if (!r.ok) {
            err << "eggembt logs: " << r.error << "\n";
            return r.missing ? kExitUsage : kExitInfra;
        }
        if (dryRun)
            out << con.bold("Would delete run log") << "  " << url.log << " from "
                << url.display << " (" << r.runs << " run(s))\n";
        else
            out << con.bold("Deleted run log") << "  " << url.log << " from " << url.display
                << " (" << r.runs << " run(s))\n";
        if (args.given("json")) {
            JsonValue j = JsonValue::object();
            j.set("url", JsonValue::string(url.display));
            j.set("database", JsonValue::string(url.database));
            if (dryRun) {
                j.set("dry_run", JsonValue::boolean(true));
                j.set("log", JsonValue::string(url.log));
            } else {
                j.set("deleted", JsonValue::string(url.log));
            }
            j.set("runs", JsonValue::number(static_cast<double>(r.runs)));
            std::ofstream f(args.get("json"));
            f << j.dump() << "\n";
            if (!f) {
                err << "eggembt logs: cannot write " << args.get("json") << "\n";
                return kExitUsage;
            }
        }
        return kExitOk;
    }

    // DeepSeek V4.1 Flash: transition visit and duration statistics
    // (v0.1.4 item 5). The database aggregates them per run; this view sums
    // the named log, or every log in the database.
    if (args.has("transitions")) {
        if (url.explicitLog) {
            const RunLogListResult check = listRunLogs(location);
            if (!check.ok) {
                err << "eggembt logs: " << check.error << "\n";
                return kExitInfra;
            }
            if (check.logs.empty()) {
                err << "eggembt logs: no run log named \"" << url.log << "\" in " << url.display << "\n";
                return kExitUsage;
            }
        }
        RunLogWindowCut cut;
        const TransitionStatsResult stats = listTransitionStats(location, window, &cut);
        if (!stats.ok) {
            err << "eggembt logs: " << stats.error << "\n";
            return kExitInfra;
        }
        if (args.given("json")) {
            JsonValue j = JsonValue::object();
            j.set("url", JsonValue::string(url.display));
            j.set("log", JsonValue::string(url.explicitLog ? url.log : std::string()));
            j.set("transitions", transitionStatsJson(stats));
            if (window.active())
                j.set("transition_window",
                      transitionWindowJson(window, cut, cut.kept + cut.outside + cut.undated));
            std::ofstream f(args.get("json"));
            f << j.dump() << "\n";
            if (!f) {
                err << "eggembt logs: cannot write " << args.get("json") << "\n";
                return kExitUsage;
            }
        }
        if (window.active())
            printTransitionWindow(con, window, cut, cut.kept + cut.outside + cut.undated);
        printTransitionStats(con, stats,
                             url.display
                                 + (url.explicitLog ? "  log " + url.log : "  all logs"));
        return kExitOk;
    }

    const RunLogListResult r = listRunLogs(location);
    if (!r.ok) {
        err << "eggembt logs: " << r.error << "\n";
        return kExitInfra;
    }
    if (url.explicitLog && r.logs.empty()) {
        err << "eggembt logs: no run log named \"" << url.log << "\" in " << url.display << "\n";
        return kExitUsage;
    }

    if (args.given("json")) {
        JsonValue logs = JsonValue::array();
        for (const RunLogInfo &info : r.logs) {
            JsonValue o = JsonValue::object();
            o.set("name", JsonValue::string(info.name));
            o.set("runs", JsonValue::number(static_cast<double>(info.runs)));
            o.set("created", JsonValue::string(info.createdAt));
            o.set("graph", JsonValue::string(info.graph));
            logs.push(JsonValue(std::move(o)));
        }
        JsonValue j = JsonValue::object();
        j.set("url", JsonValue::string(url.display));
        j.set("database", JsonValue::string(url.database));
        j.set("logs", std::move(logs));
        std::ofstream f(args.get("json"));
        f << j.dump() << "\n";
        if (!f) {
            err << "eggembt logs: cannot write " << args.get("json") << "\n";
            return kExitUsage;
        }
    }

    if (r.logs.empty()) {
        out << con.bold("Run logs") << "  " << url.display << "  (none)\n";
        return kExitOk;
    }
    std::size_t width = 4;
    for (const RunLogInfo &info : r.logs)
        width = std::max(width, info.name.size());
    out << con.bold("Run logs") << "  " << url.display << "  (" << r.logs.size() << " log(s))\n";
    for (const RunLogInfo &info : r.logs)
        out << "  " << info.name << std::string(width - info.name.size(), ' ') << "  " << info.runs
            << " run(s)  created " << info.createdAt << "  graph " << info.graph << "\n";
    return kExitOk;
}

// ===========================================================================
// DeepSeek V4.1 Flash: campaign-log -- read the --log-file diary (v0.1.7 item 3)
// ===========================================================================

int cmdCampaignLog(const std::vector<std::string> &argv, std::ostream &out, std::ostream &err)
{
    ArgSpec spec;
    addCommonSpec(spec);
    spec.flags.insert("runs");
    spec.valued.insert({"json", "campaign", "last"});
    Args args;
    std::string error;
    Console plain{out, err};
    if (!parseArgs(argv, spec, args, &error))
        return usageError(plain, error, "campaign-log");
    const Console con = makeConsole(args, out, err);
    if (args.has("help")) {
        printCommandHelp(out, "campaign-log");
        return kExitOk;
    }
    if (args.positional.size() != 1)
        return usageError(con, "expected exactly one campaign-log file", "campaign-log");

    long long campaignFilter = 0;
    long long lastCount = 0;
    if (args.given("campaign") && !args.getInt("campaign", campaignFilter, 1, 1000000, &error))
        return usageError(con, error, "campaign-log");
    if (args.given("last") && !args.getInt("last", lastCount, 1, 1000000, &error))
        return usageError(con, error, "campaign-log");
    if (campaignFilter > 0 && lastCount > 0)
        return usageError(con, "--campaign and --last select one or the other", "campaign-log");

    const std::string path = args.positional[0];
    CampaignLogContents contents;
    if (!readCampaignLog(path, contents, error)) {
        err << "eggembt campaign-log: " << error << "\n";
        return kExitUsage;
    }
    for (const std::string &warning : contents.warnings)
        err << con.yellow("warning") << " " << path << ": " << warning << "\n";

    // DeepSeek V4.1 Flash: the attempts present in the diary (v0.1.8 item 2).
    // The ids come from the entries, so a killed campaign with runs but no
    // closing campaign entry is still selectable. The reader has assigned an
    // id to every old entry.
    std::vector<unsigned long long> ids;
    const auto noteId = [&ids](const JsonValue &entry) {
        const unsigned long long id = static_cast<unsigned long long>(logNumber(entry, "campaign"));
        if (id != 0 && std::find(ids.begin(), ids.end(), id) == ids.end())
            ids.push_back(id);
    };
    for (const JsonValue &entry : contents.campaigns)
        noteId(entry);
    for (const JsonValue &entry : contents.runs)
        noteId(entry);
    std::sort(ids.begin(), ids.end());

    std::vector<unsigned long long> selected;
    if (campaignFilter > 0) {
        const auto wanted = static_cast<unsigned long long>(campaignFilter);
        if (std::find(ids.begin(), ids.end(), wanted) == ids.end())
            return usageError(con, "the campaign log has no campaign " + std::to_string(campaignFilter),
                              "campaign-log");
        selected.push_back(wanted);
    } else if (lastCount > 0) {
        const std::size_t take = std::min(static_cast<std::size_t>(lastCount), ids.size());
        selected.assign(ids.end() - take, ids.end());
    }
    const auto keep = [&selected](const JsonValue &entry) {
        if (selected.empty())
            return true;
        const unsigned long long id = static_cast<unsigned long long>(logNumber(entry, "campaign"));
        return std::find(selected.begin(), selected.end(), id) != selected.end();
    };
    if (!selected.empty()) {
        contents.runs.erase(std::remove_if(contents.runs.begin(), contents.runs.end(),
                                           [&keep](const JsonValue &entry) { return !keep(entry); }),
                            contents.runs.end());
        contents.campaigns.erase(
            std::remove_if(contents.campaigns.begin(), contents.campaigns.end(),
                           [&keep](const JsonValue &entry) { return !keep(entry); }),
            contents.campaigns.end());
    }

    if (args.given("json")) {
        std::ofstream f(args.get("json"));
        f << campaignLogJsonValue(path, contents).dump() << "\n";
        if (!f) {
            err << "eggembt campaign-log: cannot write " << args.get("json") << "\n";
            return kExitUsage;
        }
    }

    printCampaignLogBody(con, out, path, contents, campaignFilter, lastCount, ids.size(),
                         selected.size(), args.has("runs"));
    return kExitOk;
}

// ===========================================================================
// report
// ===========================================================================

int cmdReport(const std::vector<std::string> &argv, std::ostream &out, std::ostream &err)
{
    ArgSpec spec;
    addCommonSpec(spec);
    // DeepSeek V4.1 Flash: the inspection views (doku section 21).
    // `--transitions` shows the file log's timings without MariaDB (v0.1.5
    // item 1, the file-log statistics suggestion).
    spec.flags.insert({"runs", "trace-to-error", "coverage-elements", "transitions",
                       "property-coverage"});  // DeepSeek V4.1 Flash (T24 C.a)
    spec.valued.insert({"log", "campaign-log", "json", "trace", "dot", "net-dot", "net-coverage",
                        "dump-pheromone", "tsuffix", "suffix-kind", "ant-algorithm",
                        "mmas-tau-min-ratio", "attempt", "since", "until"});
    spec.optionalValued.insert("ptail");
    spec.multiValued.insert("edge-channel-saturation-detection");
    Args args;
    std::string error;
    Console plain{out, err};
    if (!parseArgs(argv, spec, args, &error))
        return usageError(plain, error, "report");
    const Console con = makeConsole(args, out, err);
    if (args.has("help")) {
        printCommandHelp(out, "report");
        return kExitOk;
    }
    const bool haveLog = args.given("log");
    const bool haveCampaignLog = args.given("campaign-log");
    if (args.positional.size() != 1 || (!haveLog && !haveCampaignLog))
        return usageError(con, "expected a model file and --log FILE or --campaign-log FILE",
                          "report");
    if (!haveLog) {
        // The campaign-log view is read-only and needs no replayed steps. The
        // run-log views still require the log they read.
        for (const char *option : {"attempt", "since", "until", "transitions", "runs", "trace",
                                   "trace-to-error", "coverage-elements", "dot", "net-dot",
                                   "net-coverage", "dump-pheromone", "tsuffix", "ptail",
                                   "suffix-kind", "ant-algorithm", "mmas-tau-min-ratio",
                                   "edge-channel-saturation-detection"}) {
            if (args.given(option))
                return usageError(con, std::string("--") + option + " needs --log", "report");
        }
        if (args.has("property-coverage"))
            return usageError(con, "--property-coverage needs --log", "report");
    }
    if ((args.given("since") || args.given("until")) && !args.has("transitions"))
        return usageError(con, "--since and --until need --transitions", "report");
    RunLogWindow window;
    if (!parseRunLogWindow(args.given("since") ? args.get("since") : std::string(),
                           args.given("until") ? args.get("until") : std::string(), &window,
                           &error))
        return usageError(con, error, "report");

    const std::optional<Net> net = loadModel(args.positional[0], con, false);
    if (!net)
        return kExitUsage;

    // DeepSeek V4.1 Flash: the campaign-log view (v0.2.7, TODO.md item 6).
    // It is read-only, keeps the diary's own entries apart from the replayed
    // steps, and can stand alone or accompany a run-log report.
    CampaignLogContents campaignContents;
    if (haveCampaignLog) {
        const std::string campaignPath = args.get("campaign-log");
        if (!readCampaignLog(campaignPath, campaignContents, error)) {
            err << "eggembt report: " << error << "\n";
            return kExitUsage;
        }
        for (const std::string &warning : campaignContents.warnings)
            err << con.yellow("warning") << " " << campaignPath << ": " << warning << "\n";
        const std::string namedSpec = logText(campaignContents.header, "spec");
        if (!namedSpec.empty() && namedSpec != net->name)
            err << con.yellow("warning") << " the campaign log names specification \""
                << namedSpec << "\", not \"" << net->name << "\"\n";
    }

    if (!haveLog) {
        printCampaignLogBody(con, out, args.get("campaign-log"), campaignContents, 0, 0, 0, 0,
                             true);
        if (args.given("json")) {
            JsonValue j = JsonValue::object();
            j.set("model", JsonValue::string(net->name));
            j.set("campaign_log",
                  campaignLogJsonValue(args.get("campaign-log"), campaignContents));
            std::ofstream f(args.get("json"));
            f << j.dump() << "\n";
            if (!f) {
                err << "eggembt report: cannot write " << args.get("json") << "\n";
                return kExitUsage;
            }
        }
        return kExitOk;
    }

    const std::string logName = runLogDisplayName(args.get("log"));
    const RunLogReadResult log = readRunLog(args.get("log"));
    if (!log.ok) {
        err << "eggembt report: " << log.error << "\n";
        return kExitUsage;
    }
    if (log.contents.fingerprint != graphFingerprint(*net)) {
        err << "eggembt report: " << logName << " was recorded for a different model (the graph changed)\n";
        return kExitUsage;
    }
    for (const std::string &w : log.contents.warnings)
        err << con.yellow("warning") << " " << logName << ": " << w << "\n";

    // DeepSeek V4.1 Flash: the log records the steps, not the colony's settings, so
    // a rebuilt pair store needs the campaign's own --tsuffix (doku section 21).
    long long tsuffix = 0;
    if (args.given("tsuffix") && !args.getInt("tsuffix", tsuffix, 0, 8, &error))
        return usageError(con, error, "report");
    long long ptail = 0;
    if (!parsePTail(args, ptail, &error))
        return usageError(con, error, "report");
    if (args.given("tsuffix") && args.given("ptail"))
        return usageError(con, "--tsuffix and --ptail are mutually exclusive", "report");
    SuffixKind suffixKind = SuffixKind::Trace;
    if (args.given("suffix-kind") && !parseSuffixKind(args.get("suffix-kind"), suffixKind))
        return usageError(con, "--suffix-kind needs trace or property, not \""
                                   + args.get("suffix-kind") + "\"",
                          "report");
    if (suffixKind == SuffixKind::Property && (args.given("tsuffix") || args.given("ptail")))
        return usageError(con, "--suffix-kind property cannot be combined with --tsuffix or --ptail",
                          "report");
    // CoPilot (T0, v0.3.0): the rebuilt edge channels need the campaign's
    // trail rule, exactly as the pair store needs its --tsuffix.
    AntAlgorithm antAlgorithm = AntAlgorithm::ClassicACO;
    if (args.given("ant-algorithm")
        && !parseAntAlgorithm(args.get("ant-algorithm"), antAlgorithm))
        return usageError(con, "--ant-algorithm needs classic, mmas, pacs, gacs, scratch, persistent or tabu, not \""
                                   + args.get("ant-algorithm") + "\"",
                          "report");
    double mmasTauMinRatio = 0.05;
    if (args.given("mmas-tau-min-ratio")
        && !args.getDouble("mmas-tau-min-ratio", mmasTauMinRatio, 0.0, 1.0, &error))
        return usageError(con, error, "report");
    // DeepSeek V4.1 Flash (T2, v0.3.1): the replay rebuilds the same watched
    // channels, so a report from a log can show the saturation too.
    std::vector<TransitionIndex> saturationWatch;
    for (const std::string &id : args.all("edge-channel-saturation-detection")) {
        const std::optional<TransitionIndex> t = net->findTransition(id);
        if (!t)
            return usageError(con, "the model has no transition \"" + id + "\"", "report");
        if (std::find(saturationWatch.begin(), saturationWatch.end(), *t)
            == saturationWatch.end())
            saturationWatch.push_back(*t);
    }

    // DeepSeek V4.1 Flash: one attempt, or all of them (v0.1.8 item 1). The
    // default keeps the old union view; the option selects the runs of one
    // campaign invocation, including one section of a concatenated log.
    long long attempt = 0;
    if (args.given("attempt") && !args.getInt("attempt", attempt, 1, 1000000, &error))
        return usageError(con, error, "report");
    std::vector<PersistedRun> runs = log.contents.runs;
    if (attempt > 0) {
        bool found = false;
        for (const RunLogAttempt &a : log.contents.attempts)
            found = found || a.id == static_cast<unsigned long long>(attempt);
        if (!found)
            return usageError(con, "the log has no attempt " + std::to_string(attempt), "report");
        runs.clear();
        for (const PersistedRun &run : log.contents.runs)
            if (run.attempt == static_cast<unsigned long long>(attempt))
                runs.push_back(run);
    }

    // DeepSeek V4.1 Flash: the timer each attempt ran with, and its longest
    // measured interval (v0.2.0). The warning below is the practical guard
    // against a quiescence timer that fired before a slow SUT answered.
    const std::vector<QuiescenceCheck> qChecks =
        quiescenceChecks(log.contents, attempt > 0 ? static_cast<unsigned long long>(attempt) : 0);

    SessionConfig cfg;
    cfg.ants.tsuffixLength = static_cast<std::size_t>(tsuffix);
    cfg.ants.ptailLength = static_cast<std::size_t>(ptail);
    cfg.ants.suffixKind = suffixKind;
    cfg.ants.algorithm = antAlgorithm;
    cfg.ants.mmasTauMinRatio = mmasTauMinRatio;
    cfg.ants.saturationWatch = saturationWatch;
    // DeepSeek V4.1 Flash (T24 C.a): report adopts recorded per-run coverage
    // from the log regardless; the switch rebuilds the colony's opt-in
    // configuration (and its pheromone-dump echo) on replay.
    cfg.propertyCoverage = args.has("property-coverage");
    Session session(*net, cfg);
    // DeepSeek V4.1 Flash: the report's static findings (v0.2.9, TODO.md item
    // 9) need the whole graph. Expanding it before the replay also makes the
    // coverage percentages describe the full RG when the model is finite.
    session.analyzeModel();
    std::size_t replayed = 0;
    for (std::size_t i = 0; i < runs.size(); ++i) {
        const ReplayResult r = session.restore(runs[i]);
        if (r.ok)
            ++replayed;
        else
            err << con.yellow("warning") << " run " << (i + 1) << " of the log no longer fits the model and was skipped: "
                << r.error << "\n";
    }
    out << con.bold("Run log") << "  " << logName << ": " << replayed << " of " << runs.size()
        << " runs replayed";
    if (attempt > 0)
        out << "  (attempt " << attempt << " of " << log.contents.attempts.size() << ")";
    out << "\n";
    if (attempt == 0 && log.contents.attempts.size() > 1) {
        out << con.bold("Attempts") << "  " << log.contents.attempts.size()
            << " in the log (--attempt N replays one)\n";
        for (const RunLogAttempt &a : log.contents.attempts) {
            out << "  attempt " << padRight(std::to_string(a.id), 4)
                << padRight(std::to_string(a.runs) + " run(s)", 10);
            if (!a.started.empty())
                out << " started " << a.started;
            out << "\n";
        }
    }
    for (const QuiescenceCheck &qc : qChecks) {
        if (!qc.exceeds())
            continue;
        err << con.yellow("warning") << "  attempt " << qc.attempt << ": " << qc.maxIntervalMs
            << " ms on '" << qc.transition << "' exceeds the " << qc.quiescenceMs
            << " ms quiescence\n"
            << "         a silence longer than the timer can be a false quiescence\n";
    }
    out << "\n";
    printCoverage(con, *net, session.coverage());
    // DeepSeek V4.1 Flash (T2, v0.3.1): the watched channels of the replay.
    printEdgeChannelSaturation(con, *net, session.ants().saturationReport());
    printBacktraces(con, *net, session.graph(), session.coverage());  // GLM-5.3-Flash
    printRunsAndFindings(con, session.coverage());
    printSpecificationFindings(con, session);  // DeepSeek V4.1 Flash: v0.2.9, TODO.md item 9
    printFixedDisproofs(con, *net, session.coverage());  // DeepSeek V4.1 Flash: doku section 46
    printCrashPredictions(con, session.coverage());  // GLM-5.3-Flash
    printHookRuns(con, session.coverage());  // GLM-5.3-Flash

    // DeepSeek V4.1 Flash: the file-log counterpart of `logs --transitions`
    // (v0.1.5 item 1). The aggregation reads the log's own timings, so it
    // works for a JSON-lines file and for a mariadb:// log alike.
    TransitionStatsResult transitionStats;
    RunLogWindowCut transitionCut;
    if (args.has("transitions")) {
        std::vector<PersistedRun> statsRuns = runs;
        if (window.active()) {
            statsRuns = filterRunsByWindow(runs, log.contents.attempts, window, &transitionCut);
            printTransitionWindow(con, window, transitionCut, runs.size());
        }
        transitionStats = transitionStatsFromRuns(statsRuns);
        printTransitionStats(con, transitionStats, logName);
    }

    // DeepSeek V4.1 Flash: the inspection views (doku section 21). Traces come from
    // the log's own steps, so they show what was recorded, not a re-derivation.
    long long traceRun = 0;
    if (args.given("trace") && !args.getInt("trace", traceRun, 1, 1000000, &error))
        return usageError(con, error, "report");
    const bool traceToError = args.has("trace-to-error");
    if (traceRun > 0)
        printTraces(con, *net, runs, static_cast<int>(traceRun), true, traceToError);
    else if (args.has("runs"))
        printTraces(con, *net, runs, 0, false, traceToError);
    else if (traceToError)
        printTraces(con, *net, runs, 0, true, true);

    if (haveCampaignLog) {
        out << "\n";
        printCampaignLogBody(con, out, args.get("campaign-log"), campaignContents, 0, 0, 0, 0,
                             true);
    }

    if (args.given("dot")) {
        if (!writeDot(args.get("dot"), *net, session.graph(), &session.coverage(), &error)) {
            err << "eggembt report: " << error << "\n";
            return kExitUsage;
        }
        out << "\nGraph written to " << args.get("dot") << "\n";
    }
    if (args.given("net-dot")) {
        if (!writeNetDot(args.get("net-dot"), *net, &session.coverage(), &error)) {
            err << "eggembt report: " << error << "\n";
            return kExitUsage;
        }
        out << "\nPetri net written to " << args.get("net-dot") << "\n";
    }
    if (args.given("net-coverage")) {
        // DeepSeek V4.1 Flash: the numbers the net drawing colours by
        // (v0.2.8, TODO.md item 12).
        std::ofstream f(args.get("net-coverage"));
        f << netCoverageJson(*net, session.coverage()).dump() << "\n";
        if (!f) {
            err << "eggembt report: cannot write " << args.get("net-coverage") << "\n";
            return kExitUsage;
        }
        out << "\nNet coverage written to " << args.get("net-coverage") << "\n";
    }
    if (args.given("dump-pheromone")) {
        std::ofstream f(args.get("dump-pheromone"));
        f << pheromoneJson(*net, session).dump() << "\n";
        if (!f)
            err << "eggembt report: cannot write " << args.get("dump-pheromone") << "\n";
        else
            out << "Pheromone written to " << args.get("dump-pheromone") << "\n";
    }

    if (args.given("json")) {
        JsonValue j = JsonValue::object();
        j.set("model", JsonValue::string(net->name));
        j.set("runs_replayed", JsonValue::number(static_cast<double>(replayed)));
        // DeepSeek V4.1 Flash: the attempts and the selected one (v0.1.8
        // item 1), so a script can see the boundary a concatenated log lost.
        JsonValue attempts = JsonValue::array();
        for (const RunLogAttempt &a : log.contents.attempts) {
            JsonValue ao = JsonValue::object();
            ao.set("attempt", JsonValue::number(static_cast<double>(a.id)));
            ao.set("runs", JsonValue::number(static_cast<double>(a.runs)));
            ao.set("started", JsonValue::string(a.started));
            ao.set("tool", JsonValue::string(a.tool));
            ao.set("quiescence_ms", JsonValue::number(static_cast<double>(a.quiescenceMs)));
            ao.set("command", JsonValue::string(a.command));
            attempts.push(std::move(ao));
        }
        j.set("attempts", std::move(attempts));
        // DeepSeek V4.1 Flash: the first error of every replayed run
        // (v0.2.9, TODO.md item 7), so a script can select the trace to it.
        JsonValue firstErrors = JsonValue::array();
        for (RunId i = 0; i < session.coverage().numRuns(); ++i) {
            const FirstError &fe = session.coverage().run(i).firstError;
            if (fe.kind == ErrorSiteKind::None)
                continue;
            JsonValue e = JsonValue::object();
            e.set("run", JsonValue::number(static_cast<double>(i) + 1));
            e.set("kind", JsonValue::string(toString(fe.kind)));
            e.set("name", JsonValue::string(fe.name));
            e.set("step", JsonValue::number(static_cast<double>(fe.stepIndex)));
            firstErrors.push(std::move(e));
        }
        j.set("first_errors", std::move(firstErrors));
        // DeepSeek V4.1 Flash: the quiescence calibration data (v0.2.0), so a
        // script can see the same warning the console prints.
        JsonValue qJson = JsonValue::array();
        for (const QuiescenceCheck &qc : qChecks) {
            JsonValue qo = JsonValue::object();
            qo.set("attempt", JsonValue::number(static_cast<double>(qc.attempt)));
            qo.set("quiescence_ms", JsonValue::number(static_cast<double>(qc.quiescenceMs)));
            qo.set("max_interval_ms", JsonValue::number(static_cast<double>(qc.maxIntervalMs)));
            qo.set("transition", JsonValue::string(qc.transition));
            qo.set("interval", JsonValue::string(qc.interval));
            qo.set("exceeds", JsonValue::boolean(qc.exceeds()));
            qJson.push(std::move(qo));
        }
        j.set("quiescence_checks", std::move(qJson));
        if (attempt > 0)
            j.set("attempt", JsonValue::number(static_cast<double>(attempt)));
        j.set("coverage", coverageJson(*net, session.coverage(), args.has("coverage-elements")));
        // DeepSeek V4.1 Flash (T2, v0.3.1): the watched channels, rebuilt from
        // the log when the option named transitions.
        j.set("edge_channel_saturation",
              edgeChannelSaturationJson(*net, session.ants().saturationReport()));
        // DeepSeek V4.1 Flash: the static findings and their SUT hits
        // (v0.2.9, TODO.md item 9), even when the report is rebuilt from a log.
        j.set("specification_findings", specificationFindingsJson(session));
        // DeepSeek V4.1 Flash: the diary travels beside the replay when the
        // report was asked for it, without feeding the step reconstruction.
        if (haveCampaignLog)
            j.set("campaign_log",
                  campaignLogJsonValue(args.get("campaign-log"), campaignContents));
        // DeepSeek V4.1 Flash: the same equal-run views as the live campaign
        // report: deaths grouped by structured kind, and the cumulative
        // first-visit curve. A report rebuilt from a log therefore answers
        // the questions a live campaign does.
        j.set("crash_kinds", crashKindsJson(session.coverage()));
        j.set("coverage_curve", coverageCurveJson(session.coverage()));
        // DeepSeek V4.1 Flash: temporal property verdicts (v0.3.7, TODO.md
        // item T17), including unfinished equations.
        j.set("temporal_properties", temporalPropertiesJson(session.coverage()));
        j.set("temporal_runs", temporalRunsJson(session.coverage()));
        // DeepSeek V4.1 Flash: the fixed claims the recorded crashes disproved
        // (doku section 46), re-derived from the run log's attributions.
        j.set("fixed_disproved", fixedDisproofsJson(*net, session.coverage()));
        // DeepSeek V4.1 Flash: the transition table for scripts (v0.1.5 item 1).
        if (args.has("transitions")) {
            j.set("transitions", transitionStatsJson(transitionStats));
            if (window.active())
                j.set("transition_window",
                      transitionWindowJson(window, transitionCut, runs.size()));
        }
        std::ofstream f(args.get("json"));
        f << j.dump() << "\n";
        if (!f) {
            err << "eggembt report: cannot write " << args.get("json") << "\n";
            return kExitUsage;
        }
    }
    return kExitOk;
}

// ===========================================================================
// GLM-5.3-Flash: compare - the mutual overlap of two campaigns' coverage
// ===========================================================================

// DeepSeek V4.1 Flash: compare two specification versions (doku section 43).
// The comparison is successful whenever both models load; differences are a
// result, not a failure, so the exit code stays 0. --require-identical turns
// the difference into exit 1 for CI (v0.2.4).
int cmdDiff(const std::vector<std::string> &argv, std::ostream &out, std::ostream &err)
{
    ArgSpec spec;
    addCommonSpec(spec);
    spec.flags.insert({"strict", "require-identical", "strict-annotations"});
    spec.valued.insert("json");
    Args args;
    std::string error;
    Console plain{out, err};
    if (!parseArgs(argv, spec, args, &error))
        return usageError(plain, error, "diff");
    const Console con = makeConsole(args, out, err);
    if (args.has("help")) {
        printCommandHelp(out, "diff");
        return kExitOk;
    }
    if (args.positional.size() != 2)
        return usageError(con, "expected two model files: OLD NEW", "diff");

    const std::optional<Net> oldNet = loadModel(args.positional[0], con, args.has("strict"));
    if (!oldNet)
        return kExitUsage;
    const std::optional<Net> newNet = loadModel(args.positional[1], con, args.has("strict"));
    if (!newNet)
        return kExitUsage;

    const NetDiff diff = diffNets(*oldNet, *newNet);
    printNetDiff(con, diff);
    if (args.given("json")) {
        std::ofstream f(args.get("json"));
        f << netDiffJson(diff).dump() << "\n";
        if (!f) {
            err << "eggembt diff: cannot write " << args.get("json") << "\n";
            return kExitUsage;
        }
        if (!con.quiet)
            out << "\nComparison written to " << args.get("json") << "\n";
    }
    // DeepSeek V4.1 Flash: the CI gate (v0.2.4). Exit 1 means "the files are
    // not identical", not "the comparison failed"; a load or write error has
    // already returned 2 above.
    if (args.has("require-identical") && !diff.identical())
        return kExitFailures;
    // DeepSeek V4.1 Flash: a CI gate for the review declarations (v0.2.9,
    // TODO.md item 11). The comparison itself still succeeds.
    if (args.has("strict-annotations") && diff.hasAnnotationIssues())
        return kExitFailures;
    return kExitOk;
}

int cmdCompare(const std::vector<std::string> &argv, std::ostream &out, std::ostream &err)
{
    ArgSpec spec;
    addCommonSpec(spec);
    spec.valued.insert({"csv", "json"});
    Args args;
    std::string error;
    Console plain{out, err};
    if (!parseArgs(argv, spec, args, &error))
        return usageError(plain, error, "compare");
    const Console con = makeConsole(args, out, err);
    if (args.has("help")) {
        printCommandHelp(out, "compare");
        return kExitOk;
    }
    if (args.positional.size() != 3)
        return usageError(con, "expected a model file and two run logs", "compare");

    const std::optional<Net> net = loadModel(args.positional[0], con, false);
    if (!net)
        return kExitUsage;
    const std::string fingerprint = graphFingerprint(*net);

    // DeepSeek V4.1 Flash: the timing split is the right view for comparing
    // two agents or two SUT builds, because it excludes tester transport.
    // Keep the replayed runs beside the session so the split can be rebuilt
    // from exactly the runs that fitted this model.
    struct CompareSide {
        std::size_t total = 0;
        std::size_t replayed = 0;
        std::vector<RunLogAttempt> attempts;
        std::vector<PersistedRun> runs;
    };

    // Replays one log into its own session; the per-run coverage attribution
    // of a replayed run is exactly the one the live run recorded.
    const auto replayLog = [&](const std::string &path, Session &session, CompareSide &side) -> bool {
        const std::string shown = runLogDisplayName(path);
        const RunLogReadResult log = readRunLog(path);
        if (!log.ok) {
            err << "eggembt compare: " << log.error << "\n";
            return false;
        }
        if (log.contents.fingerprint != fingerprint) {
            err << "eggembt compare: " << shown << " was recorded for a different model (the graph changed)\n";
            return false;
        }
        for (const std::string &w : log.contents.warnings)
            err << con.yellow("warning") << " " << shown << ": " << w << "\n";
        side.total = log.contents.runs.size();
        side.attempts = log.contents.attempts;
        for (std::size_t i = 0; i < log.contents.runs.size(); ++i) {
            const ReplayResult r = session.restore(log.contents.runs[i]);
            if (r.ok) {
                ++side.replayed;
                side.runs.push_back(log.contents.runs[i]);
            } else {
                err << con.yellow("warning") << " run " << (i + 1) << " of " << shown
                    << " no longer fits the model and was skipped: " << r.error << "\n";
            }
        }
        out << con.bold("Run log") << "  " << shown << ": " << side.replayed << " of " << side.total
            << " runs replayed\n";
        // The session line keeps the tool and the command line, so the
        // comparison names the build and the agent without a separate field.
        // Older logs have no session line; then there is nothing to print.
        const bool manyAttempts = side.attempts.size() > 1;
        for (const RunLogAttempt &attempt : side.attempts) {
            if (attempt.tool.empty() && attempt.command.empty())
                continue;
            if (manyAttempts)
                out << "  attempt " << attempt.id << ":\n";
            const std::string indent = manyAttempts ? "    " : "  ";
            if (!attempt.tool.empty())
                out << indent << "tool " << attempt.tool << "\n";
            if (!attempt.command.empty())
                out << indent << "command " << redactCommandLine(attempt.command) << "\n";
        }
        return true;
    };

    SessionConfig cfg;
    Session a(*net, cfg);
    Session b(*net, cfg);
    CompareSide sideA;
    CompareSide sideB;
    if (!replayLog(args.positional[1], a, sideA) || !replayLog(args.positional[2], b, sideB))
        return kExitUsage;

    const CampaignCoverage ca = campaignCoverage(a.coverage());
    const CampaignCoverage cb = campaignCoverage(b.coverage());
    const double campaignTr = jaccardIndex(ca.transitions, cb.transitions);
    const double campaignSt = jaccardIndex(ca.states, cb.states);
    const double campaignEd = jaccardIndex(ca.edges, cb.edges);

    const OverlapMatrix ma = runOverlapMatrix(a.coverage());
    const OverlapMatrix mb = runOverlapMatrix(b.coverage());

    // DeepSeek V4.1 Flash: aggregate the three intervals over every measured
    // visit of the replayed runs. The upper bound stays visible next to the
    // split, so a reader can see how much of it was tester transport.
    struct TimingSplit {
        unsigned long long upperMeasured = 0;
        unsigned long long upperTotalMs = 0;
        unsigned long long inputMeasured = 0;
        unsigned long long inputTotalMs = 0;
        unsigned long long endMeasured = 0;
        unsigned long long endTotalMs = 0;
    };
    const auto summarizeTiming = [](const std::vector<PersistedRun> &runs) {
        const TransitionStatsResult stats = transitionStatsFromRuns(runs);
        TimingSplit split;
        for (const TransitionStat &s : stats.stats) {
            split.upperMeasured += s.measured;
            split.upperTotalMs += s.totalMs;
            split.inputMeasured += s.inputMeasured;
            split.inputTotalMs += s.inputTotalMs;
            split.endMeasured += s.endMeasured;
            split.endTotalMs += s.endTotalMs;
        }
        return split;
    };
    const TimingSplit timingA = summarizeTiming(sideA.runs);
    const TimingSplit timingB = summarizeTiming(sideB.runs);

    const std::size_t na = a.coverage().numRuns();
    const std::size_t nb = b.coverage().numRuns();
    std::vector<RunCoverage> ra, rb;
    for (RunId i = 0; i < na; ++i)
        ra.push_back(runCoverage(a.coverage(), i));
    for (RunId i = 0; i < nb; ++i)
        rb.push_back(runCoverage(b.coverage(), i));
    OverlapMatrix cross;
    cross.n = na;
    cross.transitions.assign(na * nb, 0.0);
    cross.states.assign(na * nb, 0.0);
    cross.edges.assign(na * nb, 0.0);
    for (std::size_t i = 0; i < na; ++i)
        for (std::size_t j = 0; j < nb; ++j) {
            cross.transitions[i * nb + j] = jaccardIndex(ra[i].transitions, rb[j].transitions);
            cross.states[i * nb + j] = jaccardIndex(ra[i].states, rb[j].states);
            cross.edges[i * nb + j] = jaccardIndex(ra[i].edges, rb[j].edges);
        }

    const auto pct = [](double v) {
        char buf[16];
        std::snprintf(buf, sizeof buf, "%.0f%%", v * 100.0);
        return std::string(buf);
    };

    out << "\n" << con.bold("Overlap") << "  (Jaccard index, 100% = the same coverage)\n";
    out << "  campaigns as a whole: transitions " << pct(campaignTr) << ", states " << pct(campaignSt) << ", edges "
        << pct(campaignEd) << "\n";
    if (ma.n >= 2)
        out << "  within " << args.positional[1] << ": transitions " << pct(ma.meanPairwise(ma.transitions))
            << ", states " << pct(ma.meanPairwise(ma.states)) << ", edges " << pct(ma.meanPairwise(ma.edges)) << "\n";
    if (mb.n >= 2)
        out << "  within " << args.positional[2] << ": transitions " << pct(mb.meanPairwise(mb.transitions))
            << ", states " << pct(mb.meanPairwise(mb.states)) << ", edges " << pct(mb.meanPairwise(mb.edges)) << "\n";
    if (na >= 1 && nb >= 1)
        out << "  run against run (" << na << " x " << nb << " pairs), cross means: transitions "
            << pct(meanOfMatrix(cross.transitions)) << ", states " << pct(meanOfMatrix(cross.states))
            << ", edges " << pct(meanOfMatrix(cross.edges)) << "\n";

    // The cross matrix as a small graphic, while it fits on a terminal.
    if (na > 0 && nb > 0 && na * nb <= 64) {
        out << "\n  transition overlap, " << args.positional[1] << " runs (rows) against " << args.positional[2]
            << " runs (columns), percent:\n\n";
        out << "        ";
        for (std::size_t j = 0; j < nb; ++j)
            out << padRight("r" + std::to_string(j), 5);
        out << "\n";
        for (std::size_t i = 0; i < na; ++i) {
            out << "  " << padRight("r" + std::to_string(i), 7);
            for (std::size_t j = 0; j < nb; ++j)
                out << padRight(pct(cross.transitions[i * nb + j]), 5);
            out << "\n";
        }
    }

    // DeepSeek V4.1 Flash: the split means side by side -- the number to use
    // when two agents or two SUT builds are compared. The upper bound (the
    // v0.1.4 interval) stays the first column for continuity.
    const auto splitText = [](unsigned long long total, unsigned long long measured) {
        if (measured == 0)
            return std::string("-");
        return formatMillis(static_cast<double>(total) / static_cast<double>(measured)) + " ("
               + std::to_string(measured) + ")";
    };
    out << "\n" << con.bold("Timing split") << "  mean over measured intervals; upper includes transport\n";
    {
        std::vector<std::vector<std::string>> rows = {{"log", "upper", "in-out", "e2e"}};
        rows.push_back({args.positional[1], splitText(timingA.upperTotalMs, timingA.upperMeasured),
                        splitText(timingA.inputTotalMs, timingA.inputMeasured),
                        splitText(timingA.endTotalMs, timingA.endMeasured)});
        rows.push_back({args.positional[2], splitText(timingB.upperTotalMs, timingB.upperMeasured),
                        splitText(timingB.inputTotalMs, timingB.inputMeasured),
                        splitText(timingB.endTotalMs, timingB.endMeasured)});
        printTable(con, rows);
    }

    if (args.given("csv")) {
        std::ofstream f(args.get("csv"));
        f << "group,i,j,transitions,states,edges\n";
        const auto row = [&](const char *group, std::size_t i, std::size_t j, double tr, double st, double ed) {
            char trs[32], sts[32], eds[32];
            std::snprintf(trs, sizeof trs, "%.6g", tr);
            std::snprintf(sts, sizeof sts, "%.6g", st);
            std::snprintf(eds, sizeof eds, "%.6g", ed);
            f << group << ',' << i << ',' << j << ',' << trs << ',' << sts << ',' << eds << "\n";
        };
        for (std::size_t i = 0; i < ma.n; ++i)
            for (std::size_t j = i + 1; j < ma.n; ++j)
                row("within-a", i, j, ma.at(ma.transitions, i, j), ma.at(ma.states, i, j), ma.at(ma.edges, i, j));
        for (std::size_t i = 0; i < mb.n; ++i)
            for (std::size_t j = i + 1; j < mb.n; ++j)
                row("within-b", i, j, mb.at(mb.transitions, i, j), mb.at(mb.states, i, j), mb.at(mb.edges, i, j));
        for (std::size_t i = 0; i < na; ++i)
            for (std::size_t j = 0; j < nb; ++j)
                row("cross", i, j, cross.transitions[i * nb + j], cross.states[i * nb + j],
                    cross.edges[i * nb + j]);
        if (!f) {
            err << "eggembt compare: cannot write " << args.get("csv") << "\n";
            return kExitUsage;
        }
        out << "  pairwise indices written to " << args.get("csv") << "\n";
    }

    if (args.given("json")) {
        JsonValue j = JsonValue::object();
        j.set("model", JsonValue::string(net->name));
        const auto side = [&](const Session &s, const CampaignCoverage &c, const OverlapMatrix &m,
                              const CompareSide &meta, const TimingSplit &timing) {
            JsonValue v = JsonValue::object();
            v.set("runs", JsonValue::number(static_cast<double>(s.coverage().numRuns())));
            JsonValue cov = JsonValue::object();
            cov.set("transitions", JsonValue::number(static_cast<double>(c.transitions.size())));
            cov.set("states", JsonValue::number(static_cast<double>(c.states.size())));
            cov.set("edges", JsonValue::number(static_cast<double>(c.edges.size())));
            v.set("covered", cov);
            v.set("overlap", overlapJson(m));
            // The session metadata and the timing split, so a script can see
            // which build and agent produced the numbers (v0.2.2).
            JsonValue attempts = JsonValue::array();
            for (const RunLogAttempt &attempt : meta.attempts) {
                JsonValue ao = JsonValue::object();
                ao.set("attempt", JsonValue::number(static_cast<double>(attempt.id)));
                ao.set("runs", JsonValue::number(static_cast<double>(attempt.runs)));
                ao.set("tool", JsonValue::string(attempt.tool));
                ao.set("command", JsonValue::string(redactCommandLine(attempt.command)));
                attempts.push(std::move(ao));
            }
            v.set("attempts", attempts);
            const auto interval = [](unsigned long long total, unsigned long long measured) {
                JsonValue o = JsonValue::object();
                o.set("measured", JsonValue::number(static_cast<double>(measured)));
                o.set("total_ms", JsonValue::number(static_cast<double>(total)));
                o.set("mean_ms", JsonValue::number(measured == 0
                                                       ? 0.0
                                                       : static_cast<double>(total) / static_cast<double>(measured)));
                return o;
            };
            JsonValue t = JsonValue::object();
            t.set("upper", interval(timing.upperTotalMs, timing.upperMeasured));
            t.set("in_out", interval(timing.inputTotalMs, timing.inputMeasured));
            t.set("e2e", interval(timing.endTotalMs, timing.endMeasured));
            v.set("timing", t);
            return v;
        };
        j.set("a", side(a, ca, ma, sideA, timingA));
        j.set("b", side(b, cb, mb, sideB, timingB));
        JsonValue campaign = JsonValue::object();
        campaign.set("transitions", JsonValue::number(campaignTr));
        campaign.set("states", JsonValue::number(campaignSt));
        campaign.set("edges", JsonValue::number(campaignEd));
        j.set("campaign_overlap", campaign);
        JsonValue c = JsonValue::object();
        c.set("a_runs", JsonValue::number(static_cast<double>(na)));
        c.set("b_runs", JsonValue::number(static_cast<double>(nb)));
        const auto matrix = [&](const std::vector<double> &v) {
            JsonValue rows = JsonValue::array();
            for (std::size_t i = 0; i < na; ++i) {
                JsonValue r = JsonValue::array();
                for (std::size_t j2 = 0; j2 < nb; ++j2)
                    r.push(JsonValue::number(v[i * nb + j2]));
                rows.push(r);
            }
            return rows;
        };
        c.set("transitions", matrix(cross.transitions));
        c.set("states", matrix(cross.states));
        c.set("edges", matrix(cross.edges));
        j.set("cross", c);
        std::ofstream f(args.get("json"));
        f << j.dump() << "\n";
        if (!f) {
            err << "eggembt compare: cannot write " << args.get("json") << "\n";
            return kExitUsage;
        }
    }
    return kExitOk;
}

// ===========================================================================
// agent-sim
// ===========================================================================

int cmdAgentSim(const std::vector<std::string> &argv, std::ostream &out, std::ostream &err)
{
    ArgSpec spec;
    addCommonSpec(spec);
    addSimSpec(spec);
    spec.valued.insert({"connect", "listen", "accept-timeout"});
    Args args;
    std::string error;
    Console con{out, err};
    if (!parseArgs(argv, spec, args, &error))
        return usageError(con, error, "agent-sim");
    if (args.has("help")) {
        printCommandHelp(out, "agent-sim");
        return kExitOk;
    }
    if (args.positional.size() != 1)
        return usageError(con, "expected exactly one model file", "agent-sim");

    Console quietCon{err, err};
    const std::optional<Net> net = loadModel(args.positional[0], quietCon, false);
    if (!net)
        return kExitUsage;
    SimulatedSutOptions options;
    if (!buildSimOptions(args, options, *net, &error))
        return usageError(quietCon, error, "agent-sim");

    long long acceptTimeout = 60;
    if (!args.getInt("accept-timeout", acceptTimeout, 1, 86400, &error))
        return usageError(quietCon, error, "agent-sim");

    SimulatedSut sut(*net, options);
    std::unique_ptr<ILineTransport> link;
#ifdef MBT_POSIX_IO
    if (args.given("connect") && args.given("listen"))
        return usageError(quietCon, "choose --connect or --listen, not both", "agent-sim");
    if (args.given("connect")) {
        std::string host;
        int port = 0;
        if (!splitHostPort(args.get("connect"), host, port, false))
            return usageError(quietCon, "--connect needs HOST:PORT", "agent-sim");
        link = tcpConnect(host, port, 10000, &error);
        if (!link) {
            err << "eggembt agent-sim: " << error << "\n";
            return kExitInfra;
        }
    } else if (args.given("listen")) {
        std::string host;
        int port = 0;
        if (!splitHostPort(args.get("listen"), host, port, true))
            return usageError(quietCon, "--listen needs [ADDR:]PORT", "agent-sim");
        TcpListener listener;
        if (!listener.open(host, port, &error)) {
            err << "eggembt agent-sim: " << error << "\n";
            return kExitInfra;
        }
        err << "eggembt agent-sim: listening on " << host << ":" << listener.port() << "\n";
        link = listener.accept(static_cast<int>(acceptTimeout) * 1000, &error);
        if (!link) {
            err << "eggembt agent-sim: " << error << "\n";
            return kExitInfra;
        }
    }
#else
    if (args.given("connect") || args.given("listen"))
        return usageError(quietCon, "--connect and --listen need POSIX sockets; this build only has standard input/output", "agent-sim");
#endif
    if (!link) {
#ifdef MBT_POSIX_IO
        // FdTransport, not StreamTransport: its reader polls and can be stopped
        // cleanly, so this process can still exit while the tracker keeps the
        // pipe open. A getline blocked in std::cin cannot be woken, and it holds
        // the stdio lock that exit() needs to flush all streams.
        link = std::make_unique<FdTransport>(0, 1, false);
#else
        link = std::make_unique<StreamTransport>(std::cin, out);  // the protocol owns standard output here
#endif
    }
    AgentServer server(sut, *link, "eggembt-agent-sim");
    server.start();
    err << "eggembt agent-sim: serving \"" << (net->name.empty() ? args.positional[0] : net->name) << "\"\n";
    while (!server.waitUntilFinished(std::chrono::milliseconds(200))) {
    }
    return kExitOk;
}

// ===========================================================================
// run
// ===========================================================================

namespace {

struct Endpoint {
    std::unique_ptr<ILineTransport> transport;
    std::unique_ptr<RemotePlugin> remote;
    std::unique_ptr<SimulatedSut> sim;
    ISutPlugin *plugin = nullptr;
    std::string description;
};

std::string outcomeWord(const Console &con, RunOutcome o)
{
    const std::string word = toString(o);
    if (isFailure(o) || o == RunOutcome::Aborted)
        return con.red(word);
    if (o == RunOutcome::ErrorReached || o == RunOutcome::SutCrashed)
        return con.yellow(word);
    return con.green(word);
}

// DeepSeek V4.1 Flash: a usage-cap run is displayed as "stopped" (v0.2.8,
// TODO.md item 11). Its outcome stays completed; the detail names the cap.
std::string runWord(const Console &con, const RunReport &run)
{
    return run.usageCap ? con.yellow("stopped") : outcomeWord(con, run.outcome);
}

}  // namespace

namespace {

// DeepSeek V4.1 Flash: `run` and `campaign` share one implementation
// (v0.1.4 item 3). `run` allows exactly one run; `campaign` runs until the
// model is covered or a limit stops it.
int runCommand(const std::vector<std::string> &argv, std::ostream &stdoutStream,
               std::ostream &stderrStream, const char *command, bool singleRun)
{
    const std::string commandName(command);
    const std::string prefix = "eggembt " + commandName + ": ";
    ArgSpec spec;
    addCommonSpec(spec);
    addSimSpec(spec);
    spec.flags.insert({"simulate", "stdio", "no-ants", "no-analyze", "no-ant-monitor",
                       "require-complete", "strict",
                       "flat-catastrophe", "sync-events", "coverage-elements",
                       "evaporate-between-runs", "evaporate-restored-pheromones", "hunt-rare",
                       "property-coverage", "suggest-property-goals",
                       "merge-good-only", "merge-bad-only"});  // DeepSeek V4.1 Flash
    // DeepSeek V4.1 Flash (T2): one option, one or more transition ids.
    spec.multiValued.insert("edge-channel-saturation-detection");
    // DeepSeek V4.1 Flash (T3): --ptail alone means the default 3.
    spec.optionalValued.insert("ptail");
    spec.valued.insert({"agent", "connect", "listen", "accept-timeout", "hello-timeout", "max-runs", "max-events",
                        "quiescence", "livelock-timeout", "livelock-min-events", "idle-timeout", "ack-timeout", "poll",
                        "threshold", "initial", "seed", "ant-seed", "ant-algorithm", "mmas-tau-min-ratio",
                        "ant-population", "gacs-candidates", "gacs-stagnation", "gacs-smoothing", "lookahead",
                        "xi", "a0", "q0", "kappa", "eta",
                        "tabu-tenure", "tabu-penalty",
                        "max-markings",
                        "unexplored-attraction", "target-attraction", "max-states",
                        "evaporation-attract", "evaporation-repel",  // DeepSeek V4.1 Flash: the rates (v0.2.4)
                        "deadlock-policy", "livelock-policy",
                        "satisfied-target-policy",  // DeepSeek V4.1 Flash: the phase veto (doku section 28)
                        "dump-on-deviation", "dump-on-quiescence", "dump-on-deadlock", "dump-on-livelock",
                        "log", "json",
                        // DeepSeek V4.1 Flash: the campaign log and the previous specification (doku sections 42, 43).
                        "log-file", "log-note", "previous", "reuse-log",
                        "tsuffix", "suffix-kind", "restored-pheromones",
                        // DeepSeek V4.1 Flash: local waits and post-fix erasure (v0.2.5).
                        "transition-quiescence", "erase-pheromone",
                        "crash-level", "crash-attempts", "hook-timeout",
                        "goal-priority", "error-priority",  // DeepSeek V4.1 Flash: the testing strategy
                        "budget",  // DeepSeek V4.1 Flash: the wall-clock budget
                        "dump-pheromone"});  // DeepSeek V4.1 Flash
    Args args;
    std::string error;
    Console con = makeConsole(args, stdoutStream, stderrStream);
    if (!parseArgs(argv, spec, args, &error))
        return usageError(con, error, command);
    if (args.has("help")) {
        printCommandHelp(stdoutStream, command);
        return kExitOk;
    }
    if (args.positional.size() != 1)
        return usageError(con, "expected exactly one model file", command);

    const int modes = int(args.has("simulate")) + int(args.given("agent")) + int(args.given("connect")) +
                      int(args.given("listen")) + int(args.has("stdio"));
    if (modes != 1)
        return usageError(con, "choose exactly one of --simulate, --agent, --connect, --listen, --stdio", command);
    // DeepSeek V4.1 Flash: a merge rebuilds one channel or both, never neither
    // (doku section 44).
    if (args.has("merge-good-only") && args.has("merge-bad-only"))
        return usageError(con, "--merge-good-only and --merge-bad-only are mutually exclusive", command);

    // With --stdio the protocol owns standard output: everything for humans goes to standard error.
    Console log = makeConsole(args, args.has("stdio") ? stderrStream : stdoutStream, stderrStream);
    if (args.has("stdio"))
        log.color = false;

    std::optional<Net> netOpt = loadModel(args.positional[0], log, args.has("strict"));
    if (!netOpt)
        return kExitUsage;
    // DeepSeek V4.1 Flash: the command line may override per-transition
    // waits (v0.2.5); the loaded model is the working copy, not the file.
    Net &net = *netOpt;

    // --- configuration ---------------------------------------------------------------------
    SessionConfig cfg;
    long long maxRuns = singleRun ? 1 : 20, maxEvents = 10000, quiescence = 500, livelock = 0, minEvents = 3, idle = 10000,
              ack = 5000, poll = 20, threshold = 1, antSeed = 1, maxStates = 1000000, helloTimeout = 10000,
              acceptTimeout = 60, seed = 0, tsuffix = 0, ptail = 0, restoredPheromones = 50, crashAttempts = 6,
              hookTimeout = 60, maxMarkings = 0, antPopulation = 10, gacsCandidates = 25, gacsStagnation = 15,
              lookahead = 0;  // GLM-5.3-Flash: synchronous command hooks
    double crashLevel = 0.95;  // GLM-5.3-Flash
    double unexploredAttraction = 1.0;  // DeepSeek V4.1 Flash: the ants' frontier deposit
    double targetAttraction = 2.0;      // DeepSeek V4.1 Flash (T2): a sought target's deposit
    double gacsSmoothing = 0.3;         // DeepSeek V4.1 Flash (T2, v0.3.3)
    // DeepSeek V4.1 Flash (T12, v0.3.4): Scratch/Persistent parameters from
    // docs/question-egge-claude.md.
    double xi = 0.1, a0 = 0.0, q0 = 0.3, kappa = 1.0, eta = 0.5;
    // DeepSeek V4.1 Flash (T9, v0.3.5): the within-walk Tabu memory.
    long long tabuTenure = 5;
    double tabuPenalty = 0.15;
    // DeepSeek V4.1 Flash: the evaporation rates themselves (v0.2.4), in the
    // same fraction-per-aging-step form as AntConfig.
    double evaporationAttract = 0.10, evaporationRepel = 0.02;
    // CoPilot: the trail rule and its MMAS floor (T0, v0.3.0).
    double mmasTauMinRatio = 0.05;
    bool ok = args.getInt("max-runs", maxRuns, 1, 100000000, &error) &&
              args.getInt("max-markings", maxMarkings, 0, 100000000, &error) &&
              args.getInt("max-events", maxEvents, 1, 1000000000, &error) &&
              args.getInt("quiescence", quiescence, 1, 3600000, &error) &&
              args.getInt("livelock-timeout", livelock, 0, 86400000, &error) &&
              args.getInt("livelock-min-events", minEvents, 1, 1000000, &error) &&
              args.getInt("idle-timeout", idle, 0, 86400000, &error) &&
              args.getInt("ack-timeout", ack, 0, 86400000, &error) &&
              args.getInt("poll", poll, 1, 10000, &error) &&
              args.getInt("threshold", threshold, 1, 1000000, &error) &&
              args.getInt("ant-seed", antSeed, 0, 1LL << 62, &error) &&
              args.getInt("seed", seed, 0, 1LL << 62, &error) &&
              args.getInt("max-states", maxStates, 1, 100000000, &error) &&
              args.getInt("hello-timeout", helloTimeout, 1, 3600000, &error) &&
              args.getInt("accept-timeout", acceptTimeout, 1, 86400, &error) &&
              args.getInt("tsuffix", tsuffix, 0, 8, &error) &&  // GLM-5.3-Flash
              parsePTail(args, ptail, &error) &&  // DeepSeek V4.1 Flash: T3
              args.getInt("restored-pheromones", restoredPheromones, 0, 100, &error) &&  // GLM-5.3-Flash
              args.getInt("ant-population", antPopulation, 1, 10000, &error) &&
              args.getInt("gacs-candidates", gacsCandidates, 0, 10000, &error) &&
              args.getInt("gacs-stagnation", gacsStagnation, 1, 1000000, &error) &&
              args.getInt("lookahead", lookahead, 0, 8, &error) &&
              args.getDouble("gacs-smoothing", gacsSmoothing, 0.0, 1.0, &error) &&
              args.getDouble("xi", xi, 0.0, 1.0, &error) &&
              args.getDouble("a0", a0, 0.0, 100.0, &error) &&
              args.getDouble("q0", q0, 0.0, 1.0, &error) &&
              args.getDouble("kappa", kappa, 0.0, 100.0, &error) &&
              args.getDouble("eta", eta, 0.0, 100.0, &error) &&
              args.getInt("tabu-tenure", tabuTenure, 0, 1000000, &error) &&
              args.getDouble("tabu-penalty", tabuPenalty, 0.0, 1.0, &error) &&
              args.getDouble("crash-level", crashLevel, 0.5, 1.0, &error) &&  // GLM-5.3-Flash
              args.getDouble("unexplored-attraction", unexploredAttraction, 0.0, 1000.0, &error) &&
              args.getDouble("target-attraction", targetAttraction, 0.0, 1000.0, &error) &&
              args.getDouble("evaporation-attract", evaporationAttract, 0.0, 1.0, &error) &&
              args.getDouble("evaporation-repel", evaporationRepel, 0.0, 1.0, &error) &&
              args.getDouble("mmas-tau-min-ratio", mmasTauMinRatio, 0.0, 1.0, &error) &&
              args.getInt("crash-attempts", crashAttempts, 1, 1000000, &error) &&  // GLM-5.3-Flash
              args.getInt("hook-timeout", hookTimeout, 1, 3600, &error);  // GLM-5.3-Flash
    if (!ok)
        return usageError(log, error, command);
    // DeepSeek V4.1 Flash (T3): the T-suffix and the P-tail are two
    // descriptions of the same trace history; a campaign uses one or neither.
    if (args.given("tsuffix") && args.given("ptail"))
        return usageError(log, "--tsuffix and --ptail are mutually exclusive", command);
    // DeepSeek V4.1 Flash (T23): the property suffix keys the pair store by
    // residual tuples instead of trace history, so the trace lengths do not
    // apply to it (default remains trace).
    SuffixKind suffixKind = SuffixKind::Trace;
    if (args.given("suffix-kind") && !parseSuffixKind(args.get("suffix-kind"), suffixKind))
        return usageError(log, "--suffix-kind needs trace or property, not \""
                                   + args.get("suffix-kind") + "\"",
                          command);
    if (suffixKind == SuffixKind::Property && (args.given("tsuffix") || args.given("ptail")))
        return usageError(log, "--suffix-kind property cannot be combined with --tsuffix or --ptail",
                          command);
    // CoPilot: the classic rule is the historical default.
    AntAlgorithm antAlgorithm = AntAlgorithm::ClassicACO;
    if (args.given("ant-algorithm")
        && !parseAntAlgorithm(args.get("ant-algorithm"), antAlgorithm))
        return usageError(log, "--ant-algorithm needs classic, mmas, pacs, gacs, scratch, persistent or tabu, not \""
                                   + args.get("ant-algorithm") + "\"",
                          command);
    // DeepSeek V4.1 Flash: keep the file's own model for `--previous`; a
    // command-line wait override is a campaign setting, not a specification
    // edit (v0.2.5).
    const Net specNet = net;
    // DeepSeek V4.1 Flash: per-transition local waits (v0.2.5). The model
    // declares them with "quiescence_ms"; this repeatable option overrides a
    // declaration without editing the file.
    for (const std::string &assignment : args.all("transition-quiescence")) {
        const std::size_t eq = assignment.rfind('=');
        if (eq == std::string::npos || eq == 0 || eq + 1 == assignment.size())
            return usageError(log, "--transition-quiescence needs TRANSITION=MS, not \"" + assignment + "\"",
                              command);
        const std::string id = assignment.substr(0, eq);
        const std::string msText = assignment.substr(eq + 1);
        char *end = nullptr;
        errno = 0;
        const long long ms = std::strtoll(msText.c_str(), &end, 10);
        if (msText.empty() || *end != '\0' || errno != 0 || ms < 1 || ms > 3600000)
            return usageError(log, "--transition-quiescence " + id
                                       + " needs a whole number of ms from 1 to 3600000, not \""
                                       + msText + "\"",
                              command);
        const std::optional<TransitionIndex> t = net.findTransition(id);
        if (!t)
            return usageError(log, "the model has no transition \"" + id + "\"", command);
        net.transitions[*t].quiescenceMs = static_cast<std::uint32_t>(ms);
    }
    // DeepSeek V4.1 Flash: erase the teaching of chosen transitions after the
    // old pheromone is rebuilt (v0.2.5). Resolve the ids now, so a typo is a
    // usage error rather than a silent no-op.
    std::vector<TransitionIndex> eraseTargets;
    for (const std::string &id : args.all("erase-pheromone")) {
        const std::optional<TransitionIndex> t = net.findTransition(id);
        if (!t)
            return usageError(log, "the model has no transition \"" + id + "\"", command);
        if (std::find(eraseTargets.begin(), eraseTargets.end(), *t) == eraseTargets.end())
            eraseTargets.push_back(*t);
    }
    // DeepSeek V4.1 Flash (T2, v0.3.1): resolve the transitions whose edge
    // channels the report should watch. A typo is a usage error, not a silent
    // empty section.
    for (const std::string &id : args.all("edge-channel-saturation-detection")) {
        const std::optional<TransitionIndex> t = net.findTransition(id);
        if (!t)
            return usageError(log, "the model has no transition \"" + id + "\"", command);
        if (std::find(cfg.ants.saturationWatch.begin(), cfg.ants.saturationWatch.end(), *t)
            == cfg.ants.saturationWatch.end())
            cfg.ants.saturationWatch.push_back(*t);
    }
    // DeepSeek V4.1 Flash: the model's strategy may carry the frontier deposit
    // (v0.2.5); an explicit option is the stronger statement.
    if (!args.given("unexplored-attraction") && net.strategy.frontierDeposit)
        unexploredAttraction = *net.strategy.frontierDeposit;
    // DeepSeek V4.1 Flash: `run` is exactly one run (v0.1.4 item 3); a repeat is
    // a campaign, and the user should say so.
    if (singleRun && maxRuns != 1)
        return usageError(log, "--max-runs must be 1: eggembt run is a single run; use eggembt campaign for a campaign",
                          command);
    cfg.maxRuns = static_cast<std::size_t>(maxRuns);
    cfg.maxEventsPerRun = static_cast<std::size_t>(maxEvents);
    cfg.plugin.quiescenceTimeoutMs = quiescence;
    cfg.tracker.livelockTimeoutMs = livelock;
    cfg.tracker.livelockMinEvents = static_cast<std::size_t>(minEvents);
    cfg.idleTimeout = std::chrono::milliseconds(idle);
    cfg.stimulusAckTimeout = std::chrono::milliseconds(ack);
    cfg.poll = std::chrono::milliseconds(poll);
    cfg.coverage.threshold = static_cast<std::uint32_t>(threshold);
    cfg.ants.seed = static_cast<std::uint64_t>(antSeed);
    cfg.selectionSeed = static_cast<std::uint64_t>(seed);  // GLM-5.3-Flash
    // GLM-5.3-Flash: the T-suffix layer (doku section 16). 0 (the default)
    // switches it off; N > 0 makes the (marking, T-suffix) pairs a finer
    // pheromone basis beside the edge channels.
    cfg.ants.tsuffixLength = static_cast<std::size_t>(tsuffix);
    cfg.ants.ptailLength = static_cast<std::size_t>(ptail);
    cfg.ants.suffixKind = suffixKind;
    // DeepSeek V4.1 Flash: how loudly an ant advertises an unresolved piece
    // of coverage -- an unexplored marking or an uncovered edge (v0.2.3).
    cfg.ants.depositUnexplored = unexploredAttraction;
    cfg.ants.depositTarget = targetAttraction;
    // DeepSeek V4.1 Flash: the per-aging-step loss of each channel (v0.2.4).
    // The defaults are the historical 10% and 2%; the same rates apply whether
    // the aging happens per suggestion or at the run boundary.
    cfg.ants.evaporationAttract = evaporationAttract;
    cfg.ants.evaporationRepel = evaporationRepel;
    // CoPilot: the trail rule (T0, v0.3.0). The default is the historical
    // classic colony; MMAS, PACS and GACS are opt-in.
    cfg.ants.algorithm = antAlgorithm;
    cfg.ants.mmasTauMinRatio = mmasTauMinRatio;
    // DeepSeek V4.1 Flash (T2, v0.3.3): the PACS population and GACS's
    // candidate list, stagnation threshold and smoothing.
    cfg.ants.pacsPopulation = static_cast<std::size_t>(antPopulation);
    cfg.ants.gacsCandidates = static_cast<std::size_t>(gacsCandidates);
    cfg.ants.gacsStagnation = static_cast<std::size_t>(gacsStagnation);
    cfg.ants.gacsSmoothing = gacsSmoothing;
    cfg.ants.lookaheadSteps = static_cast<std::size_t>(lookahead);
    // DeepSeek V4.1 Flash (T12, v0.3.4): Scratch/Persistent knobs.
    cfg.ants.xi = xi;
    cfg.ants.a0 = a0;
    cfg.ants.q0 = q0;
    cfg.ants.kappa = kappa;
    cfg.ants.eta = eta;
    // DeepSeek V4.1 Flash (T9, v0.3.5): Tabu memory knobs.
    cfg.ants.tabuTenure = static_cast<std::size_t>(tabuTenure);
    cfg.ants.tabuPenalty = tabuPenalty;
    // DeepSeek V4.1 Flash (T19, v0.3.8): ants as temporal predictors; the
    // flag is the ants-without-monitor control of the first experiment.
    cfg.ants.temporalMonitor = !args.has("no-ant-monitor");
    // DeepSeek V4.1 Flash (T20 lane C / T24 C.a): record per-run residual
    // coverage when asked; normalized() also copies it to the colony.
    cfg.propertyCoverage = args.has("property-coverage");
    // DeepSeek V4.1 Flash (T28): accepting temporal product states as a
    // suggester goal tier; normalized() copies it to the suggester.
    cfg.suggestPropertyGoals = args.has("suggest-property-goals");
    // DeepSeek V4.1 Flash (T4, v0.3.3): a marking cap counts fresh markings,
    // not graph size (--max-states).
    cfg.maxMarkings = static_cast<std::size_t>(maxMarkings);
    // GLM-5.3-Flash: how much of the inherited pheromone teaching a continued
    // campaign starts with (doku section 16). 100 keeps the old full
    // strength, 0 ignores it; the merge of the earlier runs is unchanged.
    cfg.restoredPheromonePercent = static_cast<unsigned>(restoredPheromones);
    // GLM-5.3-Flash: the crash-prediction experiment's knobs (doku section 17).
    cfg.coverage.crashLevel = crashLevel;
    cfg.coverage.crashAttempts = static_cast<std::uint32_t>(crashAttempts);
    // GLM-5.3-Flash: the command hooks (doku section 18). The open run log's
    // path travels to every hook as EGGEMBT_LOG.
    cfg.hookTimeoutSeconds = static_cast<std::uint32_t>(hookTimeout);
    cfg.logPath = runLogDisplayName(args.get("log"));
    cfg.graph.maxStates = static_cast<std::size_t>(maxStates);
    cfg.useAnts = !args.has("no-ants");
    cfg.analyzeModel = !args.has("no-analyze");
    // GLM-5.3-Flash: --flat-catastrophe switches the time pricing of the
    // catastrophe pheromones off (deposits stay at the base level).
    cfg.catastropheTimePricing = !args.has("flat-catastrophe");
    // DeepSeek V4.1 Flash: --sync-events holds the SUT at the model's "sync" events
    // until the tracker acknowledged them (doku section 19).
    cfg.syncEvents = args.has("sync-events");
    // DeepSeek V4.1 Flash: evaporate the pheromone at run boundaries instead
    // of at every suggestion (doku section 27).
    cfg.evaporateBetweenRuns = args.has("evaporate-between-runs");
    // DeepSeek V4.1 Flash: age the rebuilt teaching between restored runs,
    // sparing matured targets and errors (doku section 34).
    cfg.evaporateRestoredPheromones = args.has("evaporate-restored-pheromones");
    // DeepSeek V4.1 Flash: a merge can rebuild only one pheromone channel
    // (doku section 44).
    cfg.restoreAttract = !args.has("merge-bad-only");
    cfg.restoreRepel = !args.has("merge-good-only");
    // DeepSeek V4.1 Flash: hunt the model's rare transitions (doku section 30).
    cfg.huntRare = args.has("hunt-rare");

    // DeepSeek V4.1 Flash: the testing strategy (doku section 27). Unset means
    // the model's own "strategy" block, or Balanced when it has none.
    if (args.given("goal-priority")) {
        GoalPriority priority;
        if (!parseGoalPriority(args.get("goal-priority"), priority))
            return usageError(log, "--goal-priority must be balanced, targets or coverage", command);
        cfg.goalPriority = priority;
    }
    if (args.given("error-priority")) {
        ErrorPriority priority;
        if (!parseErrorPriority(args.get("error-priority"), priority))
            return usageError(log, "--error-priority must be balanced, seek or avoid", command);
        cfg.errorPriority = priority;
    }
    // DeepSeek V4.1 Flash: the campaign's wall-clock budget (doku section 27).
    if (args.given("budget") && !parseDuration(args.get("budget"), cfg.timeBudget))
        return usageError(log, "--budget must be a positive duration: bare seconds, or ms/s/m/h (e.g. 500ms, 90s, 10m)",
                          command);
    if (args.given("deadlock-policy") && !parsePolicy(args.get("deadlock-policy"), cfg.targets.deadlock))
        return usageError(log, "--deadlock-policy must be until_covered, once or avoid", command);
    if (args.given("livelock-policy") && !parsePolicy(args.get("livelock-policy"), cfg.targets.livelock))
        return usageError(log, "--livelock-policy must be until_covered, once or avoid", command);
    // DeepSeek V4.1 Flash: --satisfied-target-policy (doku section 28).
    if (args.given("satisfied-target-policy")
        && !parseSatisfiedTargetPolicy(args.get("satisfied-target-policy"), cfg.suggester.satisfiedTargets))
        return usageError(log, "--satisfied-target-policy must be veto, penalise or ignore", command);
    const std::pair<const char *, DumpMode *> dumpOptions[] = {
        {"dump-on-deviation", &cfg.dumps.onDeviation},
        // DeepSeek V4.1 Flash: the run-time outcome is quiescence (v0.1.4 item
        // 8); the old option name stays a working alias.
        {"dump-on-quiescence", &cfg.dumps.onQuiescence},
        {"dump-on-deadlock", &cfg.dumps.onQuiescence},
        {"dump-on-livelock", &cfg.dumps.onLivelock}};
    for (const auto &d : dumpOptions)
        if (args.given(d.first) && !parseDump(args.get(d.first), *d.second))
            return usageError(log, std::string("--") + d.first + " must be none, snapshot or crash", command);
    for (const std::string &name : args.all("initial")) {
        std::size_t index = net.initialMarkings.size();
        for (std::size_t i = 0; i < net.initialMarkings.size(); ++i)
            if (net.initialMarkings[i].name == name)
                index = i;
        if (index == net.initialMarkings.size())
            return usageError(log, "the model has no initial marking \"" + name + "\"", command);
        cfg.initialMarkings.push_back(index);
    }

    // --- run log ------------------------------------------------------------------------------
    RunLogWriter writer;
    std::vector<PersistedRun> restored;
    const std::string logPath = args.get("log");
    const std::string logDisplay = runLogDisplayName(logPath);
    if (!logPath.empty()) {
        const std::string fingerprint = graphFingerprint(net);
        // DeepSeek V4.1 Flash: one reader for files and databases (v0.1.2 item
        // 3). A log that does not exist yet is not an error: the writer below
        // creates it with this model's header.
        const RunLogReadResult r = readRunLog(logPath);
        if (!r.ok && !r.missing) {
            log.err << prefix << r.error << "\n";
            return kExitUsage;
        }
        if (r.ok) {
            if (r.contents.fingerprint != fingerprint) {
                log.err << prefix << logDisplay
                        << " belongs to a different model; use another log\n";
                return kExitUsage;
            }
            for (const std::string &w : r.contents.warnings)
                log.err << log.yellow("warning") << " " << logDisplay << ": " << w << "\n";
            restored = r.contents.runs;
        }
        // DeepSeek V4.1 Flash: every invocation that appends to the log is a
        // new attempt, marked with the same command text the campaign log
        // keeps (v0.1.8 item 1).
        RunLogSession logSession;
        logSession.command = commandLineText(command, argv);
        logSession.quiescenceMs = static_cast<unsigned long long>(quiescence);
        if (!writer.open(logPath, fingerprint, logSession, &error)) {
            log.err << prefix << error << "\n";
            return kExitUsage;
        }
        cfg.runSink = [&writer, &log](const PersistedRun &run) {
            std::string e;
            if (!writer.append(run, &e))
                log.err << log.yellow("warning") << " could not append to the run log: " << e << "\n";
        };
    }

    // DeepSeek V4.1 Flash: the management-facing campaign log (doku section
    // 42). Its path comes from --log-file, or from the model's "log_file"
    // (relative to the model file). It is opened once the SUT is ready, so a
    // failed connection leaves no empty campaign behind.
    CampaignLog campaignLog;
    const std::string cliCampaignLog = args.get("log-file");
    std::string campaignLogPath = cliCampaignLog;
    if (campaignLogPath.empty() && !net.logFile.empty())
        campaignLogPath = modelRelativePath(args.positional[0], net.logFile);
    std::vector<std::string> campaignNotes = args.all("log-note");
    for (const std::string &note : campaignNotes)
        if (note.empty())
            return usageError(log, "--log-note needs a non-empty text", command);

    // --- progress -------------------------------------------------------------------------------
    cfg.progress = [&log, &campaignLog](const RunReport &r) {
        if (campaignLog.isOpen()) {
            std::string e;
            if (!campaignLog.appendRun(r, &e))
                log.err << log.yellow("warning") << " could not append to the campaign log: " << e << "\n";
        }
        if (log.quiet)
            return;
        std::string line = "  run " + padRight(std::to_string(r.id + 1), 4) + " " + padRight("", 0);
        log.out << line << runWord(log, r)
                << std::string(r.usageCap ? 7 : (r.outcome == RunOutcome::Completed ? 5 : 0), ' ');
        log.out << "  " << r.events << " events, " << r.stimuli << " inputs, "
                << formatMillis(r.durationMs);  // DeepSeek V4.1 Flash: v0.1.2 item 1
        if (r.newStates || r.newEdges)
            log.out << ", +" << r.newStates << " states +" << r.newEdges << " edges";
        if (r.dumps)
            log.out << ", " << r.dumps << " post-mortem(s)";
        if (!r.detail.empty())
            log.out << "  " << log.dim(truncate(r.detail, 90));
        log.out << "\n";
        for (const std::string &n : r.notes)
            log.out << "         " << log.yellow("note") << " " << n << "\n";
        // DeepSeek V4.1 Flash: a fixed claim the SUT just refuted is a finding,
        // not a note (doku section 46).
        for (const FixedDisproof &d : r.fixedDisproved) {
            FixedClaim claim;
            claim.plain = d.plain;
            claim.references = d.references;
            log.out << "         " << log.red("fixed disproved") << " " << d.transition
                    << (d.label.empty() ? "" : " (" + d.label + ")") << ": fixed " << fixedText(claim)
                    << "\n";
        }
    };

    Session session(net, cfg);
    // DeepSeek V4.1 Flash: the reuse outcome is provenance for the report, not
    // steering for the session, so it travels beside the session (v0.2.3).
    std::optional<SessionConfig::ReuseInfo> reuseInfo;

    // DeepSeek V4.1 Flash: compare with the previous specification and reuse
    // its pheromone (doku section 43). The old runs go first, so the current
    // specification's own restored runs (--log) are the newer teaching on top.
    if (args.given("previous")) {
        const std::optional<Net> oldNet = loadModel(args.get("previous"), log, args.has("strict"));
        if (!oldNet)
            return kExitUsage;
        const NetDiff diff = diffNets(*oldNet, specNet);
        if (!log.quiet)
            printNetDiff(log, diff);
        if (!net.specVersion.empty() && oldNet->specVersion == net.specVersion && !log.quiet)
            log.err << log.yellow("warning") << " the specification version did not change (both say \""
                    << net.specVersion << "\"); the comparison is between two edits of the same version\n";
        // DeepSeek V4.1 Flash: the old campaign taught the opposite of the new
        // claim at a crash/fixed swap, so its pheromone must not be merged
        // (doku section 46). The diff above has already named the transition.
        if (diff.hasCrashFixedSwap() && args.given("reuse-log")) {
            log.err << log.red(prefix + "--reuse-log refused:")
                    << " the specification changed a transition between \"crash\" and \"fixed\";"
                    << " the older campaign's pheromone teaches the opposite of the new claim and must not be merged\n";
            return kExitUsage;
        }
        if (args.given("reuse-log")) {
            const std::string reusePath = args.get("reuse-log");
            const std::string reuseDisplay = runLogDisplayName(reusePath);
            const RunLogReadResult oldLog = readRunLog(reusePath);
            if (!oldLog.ok) {
                log.err << prefix << oldLog.error << "\n";
                return kExitUsage;
            }
            for (const std::string &w : oldLog.contents.warnings)
                log.err << log.yellow("warning") << " " << reuseDisplay << ": " << w << "\n";
            if (oldLog.contents.fingerprint != graphFingerprint(*oldNet))
                log.err << log.yellow("warning") << " " << reuseDisplay << " was not recorded against "
                        << args.get("previous") << "; reusing only the runs that still fit\n";
            if (!cfg.useAnts)
                log.err << log.yellow("warning")
                        << " --no-ants is set; the old runs are checked but no pheromone is reused\n";
            std::size_t replayed = 0;
            std::size_t skipped = 0;
            for (std::size_t i = 0; i < oldLog.contents.runs.size(); ++i) {
                const ReplayResult r = session.restorePheromones(oldLog.contents.runs[i]);
                if (r.ok) {
                    ++replayed;
                } else {
                    ++skipped;
                    if (!log.quiet)
                        log.out << log.yellow("warning") << " old run " << (i + 1)
                                << " no longer fits the model and teaches nothing: " << r.error << "\n";
                }
            }
            // DeepSeek V4.1 Flash: the same counts in the machine-readable
            // report (v0.2.3), so a CI job needs neither the console nor the
            // campaign note.
            SessionConfig::ReuseInfo reuse;
            reuse.log = reuseDisplay;
            reuse.replayed = replayed;
            reuse.skipped = skipped;
            reuse.total = oldLog.contents.runs.size();
            reuseInfo = reuse;
            if (!log.quiet) {
                log.out << "Reusing pheromones from " << reuseDisplay << ": " << replayed << " of "
                        << oldLog.contents.runs.size() << " run(s) replayed";
                if (skipped)
                    log.out << ", " << skipped << " skipped";
                log.out << "\n";
            }
            std::string note = "reused pheromones from " + std::to_string(replayed) + " of "
                               + std::to_string(oldLog.contents.runs.size()) + " run(s) of " + reuseDisplay;
            if (skipped)
                note += " (" + std::to_string(skipped) + " skipped)";
            campaignNotes.push_back(note);
        }
    } else if (args.given("reuse-log")) {
        return usageError(log, "--reuse-log needs --previous OLD", command);
    }

    for (std::size_t i = 0; i < restored.size(); ++i) {
        const ReplayResult r = session.restore(restored[i]);
        if (!r.ok)
            log.err << log.yellow("warning") << " run " << (i + 1) << " of the log no longer fits the model and was skipped: "
                    << r.error << "\n";
    }
    if (!restored.empty() && !log.quiet)
        log.out << "Continuing from " << logDisplay << ": " << session.coverage().numRuns() << " earlier run(s) restored.\n";

    // DeepSeek V4.1 Flash: after every restore and reuse has rebuilt the old
    // teaching, erase the transitions the user named (v0.2.5). This is the
    // post-fix step: the coverage stays, but the path to the repaired site is
    // re-learned instead of trusted.
    if (!eraseTargets.empty()) {
        if (!args.given("log") && !args.given("reuse-log")) {
            // Erasure is a post-merge step; without an older log there is no
            // merged teaching to remove, and a silent no-op would mislead.
            log.out << log.yellow("warning")
                    << " --erase-pheromone needs --log or --reuse-log: there is no merged "
                       "pheromone to erase\n";
        } else {
            const AntColony::EraseResult erased = session.erasePheromones(eraseTargets);
            std::string list;
            for (TransitionIndex t : eraseTargets)
                list += (list.empty() ? "" : ", ") + net.transitions[t].id;
            if (!log.quiet)
                log.out << "Erased pheromone on " << list << ": " << erased.edges
                        << " edge channel(s), " << erased.pairs << " pair entry(ies)\n";
            campaignNotes.push_back("erased pheromone on " + list + " (" + std::to_string(erased.edges)
                                    + " edge channel(s), " + std::to_string(erased.pairs)
                                    + " pair entry(ies))");
        }
    }

    // --- the SUT ----------------------------------------------------------------------------------
    Endpoint ep;
    if (args.has("simulate")) {
        SimulatedSutOptions so;
        if (!buildSimOptions(args, so, net, &error))
            return usageError(log, error, command);
        ep.sim = std::make_unique<SimulatedSut>(net, so);
        ep.plugin = ep.sim.get();
        ep.description = "the built-in simulated SUT";
    } else {
#ifdef MBT_POSIX_IO
        if (args.given("agent")) {
            ep.transport = ProcessTransport::spawn(splitCommandLine(args.get("agent")), &error);
            ep.description = "agent \"" + args.get("agent") + "\"";
        } else if (args.given("connect")) {
            std::string host;
            int port = 0;
            if (!splitHostPort(args.get("connect"), host, port, false))
                return usageError(log, "--connect needs HOST:PORT", command);
            ep.transport = tcpConnect(host, port, 10000, &error);
            ep.description = "agent at " + args.get("connect");
        } else if (args.given("listen")) {
            std::string host;
            int port = 0;
            if (!splitHostPort(args.get("listen"), host, port, true))
                return usageError(log, "--listen needs [ADDR:]PORT", command);
            TcpListener listener;
            if (!listener.open(host, port, &error)) {
                log.err << prefix << error << "\n";
                return kExitInfra;
            }
            log.out << "Waiting for an agent on " << host << ":" << listener.port() << " ...\n" << std::flush;
            ep.transport = listener.accept(static_cast<int>(acceptTimeout) * 1000, &error);
            ep.description = "agent connected on port " + std::to_string(listener.port());
        } else
#endif
        if (args.has("stdio")) {
#ifdef MBT_POSIX_IO
            // FdTransport, not StreamTransport, so the process can exit while
            // the agent keeps the pipe open; see cmdAgentSim.
            ep.transport = std::make_unique<FdTransport>(0, 1, false);
#else
            ep.transport = std::make_unique<StreamTransport>(std::cin, std::cout);
#endif
            ep.description = "agent on standard input/output";
        } else {
            return usageError(log, "this option needs POSIX sockets and processes, which this build does not have; use --stdio or --simulate", command);
        }
        if (!ep.transport) {
            log.err << prefix << error << "\n";
            return kExitInfra;
        }
        ep.remote = std::make_unique<RemotePlugin>(*ep.transport);
        if (!ep.remote->waitForHello(std::chrono::milliseconds(helloTimeout))) {
            log.err << prefix << "the agent did not say hello within " << helloTimeout << " ms\n";
            return kExitInfra;
        }
        const PluginCapabilities caps = ep.remote->capabilities();
        ep.description += " (" + ep.remote->agentName() + "; snapshot " + (caps.snapshot ? "yes" : "no") + ", crash " +
                          (caps.crash ? "yes" : "no") + ")";
        ep.plugin = ep.remote.get();
    }

    if (!campaignLogPath.empty()) {
        std::string e;
        if (!campaignLog.open(campaignLogPath, net, commandLineText(command, argv), campaignNotes, &e)) {
            log.err << prefix << e << "\n";
            return kExitUsage;
        }
    }
    if (!log.quiet) {
        log.out << log.bold("Testing ") << (net.name.empty() ? args.positional[0] : net.name)
                << modelVersionSuffix(net) << " against " << ep.description << "\n";
        if (campaignLog.isOpen())
            log.out << "Campaign log  " << campaignLogPath << "\n";
    }

    // --- Ctrl-C ends the campaign cleanly ------------------------------------------------------
    g_interrupted = 0;
    const auto oldHandler = std::signal(SIGINT, onSignal);
    std::atomic<bool> finished{false};
    std::thread watcher([&] {
        while (!finished) {
            if (g_interrupted) {
                session.requestStop();
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    });

    const CampaignReport report = session.runCampaign(*ep.plugin);

    // DeepSeek V4.1 Flash: close the campaign log with the campaign's verdict
    // (doku section 42), before the report is printed.
    if (campaignLog.isOpen()) {
        std::string e;
        if (!campaignLog.appendCampaign(report, &e))
            log.err << log.yellow("warning") << " could not append to the campaign log: " << e << "\n";
        campaignLog.close();
    }

    finished = true;
    watcher.join();
    std::signal(SIGINT, oldHandler);
    if (ep.remote)
        ep.remote->shutdown();

    // --- the report -----------------------------------------------------------------------------
    for (const std::string &w : report.warnings)
        log.out << log.yellow("warning") << " " << w << "\n";
    log.out << "\n" << log.bold(singleRun ? "Run" : "Campaign") << "  ";
    if (report.usageCap) {
        // DeepSeek V4.1 Flash: the termination class is visible, with the cap
        // that ended the experiment (v0.2.8, TODO.md item 11).
        log.out << log.yellow("stopped") << " (usage cap: " << report.usageCapReason << ")";
        if (report.usageCapReason != report.stopReason)
            log.out << "; " << report.stopReason;
    } else {
        log.out << report.stopReason;
    }
    log.out << "; " << report.runs.size() << " run(s) this session\n";
    // DeepSeek V4.1 Flash (T4, v0.3.3): the marking cap's own count, so the
    // stop reason is more than a phrase.
    if (report.markingLimit > 0)
        log.out << "  marking cap: " << report.newMarkings << " new, cap "
                << report.markingLimit << " (the crossing run is kept)\n";
    log.out << "\n";
    printCoverage(log, net, session.coverage());
    printRunsAndFindings(log, session.coverage());
    printSpecificationFindings(log, session);  // DeepSeek V4.1 Flash: v0.2.9, TODO.md item 9
    printFixedDisproofs(log, net, session.coverage());  // DeepSeek V4.1 Flash: doku section 46
    printCrashPredictions(log, session.coverage());  // GLM-5.3-Flash
    printHookRuns(log, session.coverage());  // GLM-5.3-Flash

    // GLM-5.3-Flash: say which guidance steered the campaign, so a switched-off
    // ant colony is visible in the output (--no-ants).
    log.out << "\n" << log.bold("Guidance") << "  ";
    if (session.antsEnabled()) {
        const pn::AntStats &ants = session.ants().stats();
        const AntConfig &antsCfg = session.config().ants;
        log.out << "ant colony: " << ants.iterations << " round(s), " << ants.ants
                << " ant walk(s), " << toString(antsCfg.algorithm);
        if (boundedTrail(antsCfg.algorithm))
            log.out << " (attract floor " << antsCfg.tauMin() << ")";
        if (antsCfg.algorithm == AntAlgorithm::PACS || antsCfg.algorithm == AntAlgorithm::GACS)
            log.out << " (population " << antsCfg.pacsPopulation << ", replacements "
                    << ants.populationReplacements << ")";
        if (antsCfg.algorithm == AntAlgorithm::GACS)
            log.out << " (candidates " << antsCfg.gacsCandidates << ", smoothing events "
                    << ants.smoothingEvents << ")";
        if (localUpdateRule(antsCfg.algorithm))
            log.out << " (xi " << antsCfg.xi << ", a0 " << antsCfg.a0 << ", q0 "
                    << antsCfg.q0 << ", kappa " << antsCfg.kappa << ", eta "
                    << antsCfg.eta << ", local updates " << ants.localUpdates << ")";
        if (antsCfg.algorithm == AntAlgorithm::Tabu)
            log.out << " (tabu tenure " << antsCfg.tabuTenure << ", penalty "
                    << antsCfg.tabuPenalty << ", penalties " << ants.tabuPenalties
                    << ", aspirations " << ants.tabuAspirations << ")";
        if (antsCfg.lookaheadSteps > 0)
            log.out << " (lookahead " << antsCfg.lookaheadSteps << ", checks "
                    << ants.lookaheadChecks << ")";
        if (antsCfg.temporalMonitor && !net.properties.empty())
            log.out << " (temporal monitor: " << ants.temporalViolated << " violated, "
                    << ants.temporalSatisfied << " satisfied";
        if (antsCfg.temporalMonitor && !net.properties.empty()) {
            if (ants.temporalResidualCaps > 0)
                log.out << ", caps " << ants.temporalResidualCaps;
            log.out << ")";
        }
        log.out << "\n";
    } else {
        log.out << "suggester only: the ant colony is switched off (--no-ants)\n";
    }

    // GLM-5.3-Flash: the remaining guidance switches, same words and order as
    // in the --json report, so the console output and the JSON agree.
    const SessionConfig &sessionCfg = session.config();
    log.out << "  targets: deadlock " << toString(sessionCfg.targets.deadlock) << ", livelock "
            << toString(sessionCfg.targets.livelock) << "; coverage threshold " << sessionCfg.coverage.threshold
            << "\n";
    // DeepSeek V4.1 Flash: what the suggester does with a satisfied target
    // (doku section 28). Veto is the default and the historical behaviour.
    log.out << "  satisfied targets: " << toString(sessionCfg.suggester.satisfiedTargets) << "\n";
    // DeepSeek V4.1 Flash (T28): only when opted in, so the default guidance
    // output keeps its historical shape.
    if (sessionCfg.suggester.suggestPropertyGoals)
        log.out << "  property goals: accepting temporal product states (--suggest-property-goals)\n";
    log.out << "  post-mortems: on deviation " << toString(sessionCfg.dumps.onDeviation) << ", on quiescence "
            << toString(sessionCfg.dumps.onQuiescence) << ", on livelock " << toString(sessionCfg.dumps.onLivelock)
            << "\n";

    // GLM-5.3-Flash: the catastrophe-pheromone pricing switch, plus how many
    // transitions the model tags as temporally unpredictable (human operator
    // in the loop; runs through them keep the deposit flat). Same words and
    // order as in the --json report.
    std::size_t unpredictableCount = 0;
    for (const Transition &t : net.transitions)
        if (t.unpredictable)
            ++unpredictableCount;
    log.out << "  catastrophes: "
            << (sessionCfg.catastropheTimePricing ? "priced by the way in" : "flat (--flat-catastrophe)")
            << "; unpredictable transitions " << unpredictableCount << "\n";

    // GLM-5.3-Flash: the milestone transitions of the model and the attract
    // deposit the session lays for reaching one (per rank), so the milestone
    // feature is visible next to the other pheromone switches.
    std::size_t milestoneCount = 0;
    for (const Transition &t : net.transitions)
        if (t.milestone)
            ++milestoneCount;
    log.out << "  milestones: deposit " << sessionCfg.ants.depositMilestone
            << " per rank; milestone transitions " << milestoneCount << "\n";
    // DeepSeek V4.1 Flash: how loudly an ant advertises an unresolved piece of
    // coverage (v0.2.3). Same words and order as in the --json report.
    log.out << "  unexplored territory: deposit " << sessionCfg.ants.depositUnexplored
            << " per frontier arrival\n";
    // DeepSeek V4.1 Flash (T2, v0.3.1): what the watched edge channels did.
    printEdgeChannelSaturation(log, net, report.saturation);

    // DeepSeek V4.1 Flash: local quiescence waits (v0.2.5), so the reader can
    // see which transitions get more time than the global timer.
    std::vector<std::string> localWaits;
    for (const Transition &t : net.transitions)
        if (t.quiescenceMs != 0)
            localWaits.push_back(t.id + "=" + std::to_string(t.quiescenceMs) + " ms");
    if (!localWaits.empty()) {
        log.out << "  local quiescence waits: ";
        for (std::size_t i = 0; i < localWaits.size(); ++i)
            log.out << (i ? ", " : "") << localWaits[i];
        log.out << "\n";
    }

    // DeepSeek V4.1 Flash: the effective testing strategy and the evaporation
    // boundary (doku section 27), so a campaign's console says how it was
    // steered next to the other guidance switches.
    log.out << "  strategy: goals " << toString(sessionCfg.goalPriority.value_or(GoalPriority::Balanced))
            << ", errors " << toString(sessionCfg.errorPriority.value_or(ErrorPriority::Balanced)) << "\n";
    log.out << "  evaporation: "
            << (sessionCfg.evaporateBetweenRuns ? "between runs (--evaporate-between-runs)" : "per suggestion")
            << "\n";
    // DeepSeek V4.1 Flash: the rates are switches too (v0.2.4), and a campaign
    // is not comparable across them; print them beside the aging boundary.
    log.out << "  evaporation rates: attract " << sessionCfg.ants.evaporationAttract
            << ", repel " << sessionCfg.ants.evaporationRepel << " per aging step\n";
    // DeepSeek V4.1 Flash: how much of the earlier runs' teaching was merged,
    // and whether it aged between the restored runs (doku sections 16 and 34).
    log.out << "  restored pheromones: " << sessionCfg.restoredPheromonePercent << "%; merge evaporation: "
            << (sessionCfg.evaporateRestoredPheromones
                    ? "between restored runs, matured targets spared"
                    : "off")
            << "; channels: "
            << (sessionCfg.restoreAttract && sessionCfg.restoreRepel
                    ? "good and bad"
                    : sessionCfg.restoreAttract ? "good only (--merge-good-only)"
                                                : "bad only (--merge-bad-only)")
            << "\n";

    // DeepSeek V4.1 Flash: the rare hunt (doku section 30): how many of the
    // model's rare transitions the campaign has seen, how many attempts the
    // dwells have used, and whether hunting is on. Silent when the model
    // declares none, like the command and sync lines below.
    std::size_t rareCount = 0;
    std::size_t rareSeen = 0;
    std::uint64_t rareUsed = 0;
    for (std::size_t t = 0; t < net.transitions.size(); ++t) {
        const Transition &tr = net.transitions[t];
        if (!tr.rare)
            continue;
        ++rareCount;
        const auto ti = static_cast<TransitionIndex>(t);
        if (session.coverage().transitionHits(ti) > 0)
            ++rareSeen;
        rareUsed += session.coverage().rareAttempts(ti);
    }
    if (rareCount > 0)
        log.out << "  rare: " << rareCount << " transition(s), " << rareSeen << " seen, " << rareUsed
                << " attempt(s) used; "
                << (sessionCfg.huntRare ? "hunting (--hunt-rare)" : "not hunted (add --hunt-rare)") << "\n";

    // GLM-5.3-Flash: the command hooks of the model and their bound, so the
    // feature is visible next to the other switches. Nothing when the model
    // declares none (doku section 18). Same words and order as in the --json
    // report.
    std::size_t commandCount = 0;
    for (const Transition &t : net.transitions)
        if (t.command)
            ++commandCount;
    if (commandCount > 0)
        log.out << "  commands: " << commandCount << " transition(s), timeout "
                << sessionCfg.hookTimeoutSeconds << " s\n";

    // DeepSeek V4.1 Flash: synchronized events (doku section 19): how many the model
    // marks, and whether this campaign holds them.
    std::size_t syncCount = 0;
    for (const Transition &t : net.transitions)
        if (t.synchronized)
            ++syncCount;
    if (syncCount > 0)
        log.out << "  sync: " << syncCount << " transition(s), "
                << (sessionCfg.syncEvents ? "held until acknowledged (--sync-events)"
                                          : "not held (no --sync-events)")
                << "\n";

    // GLM-5.3-Flash: the time criterion next to coverage, and how much the
    // runs of this campaign overlap.
    printTime(log, report, !singleRun);
    printOverlap(log, runOverlapMatrix(session.coverage()));

    if (args.given("json")) {
        std::ofstream f(args.get("json"));
        f << campaignJson(net, session, report, args.has("coverage-elements"), reuseInfo,
                          campaignNotes).dump()
          << "\n";
        if (!f)
            log.err << prefix << "cannot write " << args.get("json") << "\n";
    }
    // DeepSeek V4.1 Flash: the pheromone dump (doku section 21), written after the
    // campaign so it holds what steered it.
    if (args.given("dump-pheromone")) {
        std::ofstream f(args.get("dump-pheromone"));
        f << pheromoneJson(net, session).dump() << "\n";
        if (!f)
            log.err << prefix << "cannot write " << args.get("dump-pheromone") << "\n";
        else
            log.out << "\nPheromone written to " << args.get("dump-pheromone") << "\n";
    }

    bool failures = false;
    for (const RunReport &r : report.runs)
        failures = failures || isFailure(r.outcome);
    if (failures)
        return kExitFailures;
    if (report.stopReason == "too many aborted runs in a row")
        return kExitInfra;
    if (args.has("require-complete") && !report.complete)
        return kExitIncomplete;
    return kExitOk;
}

}  // namespace

int cmdRun(const std::vector<std::string> &argv, std::ostream &out, std::ostream &err)
{
    return runCommand(argv, out, err, "run", /*singleRun=*/true);
}

int cmdCampaign(const std::vector<std::string> &argv, std::ostream &out, std::ostream &err)
{
    return runCommand(argv, out, err, "campaign", /*singleRun=*/false);
}

}  // namespace cli
