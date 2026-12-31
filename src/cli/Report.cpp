#include "cli/Report.h"

#include "engine/TargetBoard.h"

#include <algorithm>
#include <cstdio>
#include <map>
#include <set>
#include <utility>

namespace cli {

using namespace pn;

// Defined with the trace view below; the findings list names the first error
// too, so it needs the same wording.
std::string errorSiteText(const FirstError &site);

std::string formatMarking(const Net &net, const Marking &marking)
{
    std::string out;
    for (std::size_t p = 0; p < marking.size() && p < net.places.size(); ++p) {
        if (marking[p] == 0)
            continue;
        if (!out.empty())
            out += ", ";
        out += net.places[p].id + ":" + std::to_string(marking[p]);
    }
    return out.empty() ? "(empty)" : out;
}

bool isFailure(RunOutcome outcome)
{
    return outcome == RunOutcome::Deviation || outcome == RunOutcome::Quiescence
           || outcome == RunOutcome::Livelock || outcome == RunOutcome::PropertyViolated;
}

namespace {

std::string versionSuffix(const std::string &specVersion, const std::string &sutVersion)
{
    std::string text;
    if (!specVersion.empty())
        text += "specification " + specVersion;
    if (!sutVersion.empty())
        text += (text.empty() ? "" : ", ") + std::string("SUT ") + sutVersion;
    return text.empty() ? std::string() : " (" + text + ")";
}

std::string displayName(const std::string &name)
{
    return name.empty() ? std::string("(unnamed)") : name;
}

const char *changeKindName(NetChange::Kind kind)
{
    switch (kind) {
    case NetChange::Kind::PlaceAdded:
    case NetChange::Kind::PlaceRemoved:
    case NetChange::Kind::PlaceChanged:        return "place";
    case NetChange::Kind::TransitionAdded:
    case NetChange::Kind::TransitionRemoved:
    case NetChange::Kind::TransitionChanged:   return "transition";
    case NetChange::Kind::MarkingAdded:
    case NetChange::Kind::MarkingRemoved:
    case NetChange::Kind::MarkingChanged:      return "marking";
    case NetChange::Kind::StrategyChanged:     return "strategy";
    case NetChange::Kind::MetadataChanged:     return "metadata";
    case NetChange::Kind::CrashFixedSwap:      return "crash/fixed swap";
    }
    return "change";
}

char changeMark(NetChange::Kind kind)
{
    switch (kind) {
    case NetChange::Kind::PlaceRemoved:
    case NetChange::Kind::TransitionRemoved:
    case NetChange::Kind::MarkingRemoved:  return '-';
    case NetChange::Kind::PlaceChanged:
    case NetChange::Kind::TransitionChanged:
    case NetChange::Kind::MarkingChanged:
    case NetChange::Kind::StrategyChanged:
    case NetChange::Kind::MetadataChanged:
    case NetChange::Kind::CrashFixedSwap:  return '~';
    case NetChange::Kind::PlaceAdded:
    case NetChange::Kind::TransitionAdded:
    case NetChange::Kind::MarkingAdded:    return '+';
    }
    return '~';
}

JsonValue diffSide(const std::string &name, const std::string &specVersion, const std::string &sutVersion,
                   const std::string &fingerprint)
{
    JsonValue side = JsonValue::object();
    side.set("name", JsonValue::string(name));
    side.set("spec_version", JsonValue::string(specVersion));
    side.set("sut_version", JsonValue::string(sutVersion));
    side.set("fingerprint", JsonValue::string(fingerprint));
    return side;
}

}  // namespace

std::string modelVersionSuffix(const Net &net)
{
    return versionSuffix(net.specVersion, net.sutVersion);
}

void printNetDiff(const Console &con, const NetDiff &diff)
{
    con.out << con.bold("Specification comparison") << "\n";
    con.out << "  old: " << displayName(diff.oldName)
            << versionSuffix(diff.oldSpecVersion, diff.oldSutVersion) << "\n";
    con.out << "  new: " << displayName(diff.newName)
            << versionSuffix(diff.newSpecVersion, diff.newSutVersion) << "\n";
    if (diff.graphCompatible()) {
        con.out << "  reachability graph: unchanged (" << diff.oldFingerprint
                << "); old pheromone is structurally compatible, subject to replay\n";
    } else {
        con.out << "  reachability graph: changed (" << diff.oldFingerprint << " -> " << diff.newFingerprint
                << "); earlier pheromone is reused run by run\n";
    }

    if (diff.identical()) {
        con.out << "\nThe specifications are identical.\n";
        return;
    }
    // DeepSeek V4.1 Flash: a crash/fixed swap is not an ordinary annotation
    // edit (doku section 46). Say so before the list, so a reader cannot miss
    // why the older campaign's pheromone is not merged.
    if (diff.hasCrashFixedSwap()) {
        con.out << "\n" << con.red("Crash/fixed swap: a transition changed between \"crash\" and \"fixed\".")
                << "\n  The two labels say opposite things about the same bug. Pheromone from the"
                << "\n  older campaign must not be merged across this change; --reuse-log refuses."
                << "\n";
    } else if (diff.hasSemanticAnnotationChange()) {
        // DeepSeek V4.1 Flash: the fingerprint is structural only (v0.2.5).
        con.out << "\n" << con.yellow("note")
                << " labels, kinds or annotations changed; structural compatibility is not"
                << "\n  semantic compatibility. The replay checks what an old run observed, not what"
                << "\n  the labels mean in the SUT.\n";
    }
    con.out << "\n" << diff.changes.size() << " difference(s):\n";
    for (const NetChange &change : diff.changes) {
        con.out << "  " << changeMark(change.kind) << " " << changeKindName(change.kind) << " " << change.name;
        if (!change.detail.empty())
            con.out << ": " << change.detail;
        con.out << "\n";
    }
    // DeepSeek V4.1 Flash: review declarations are checked against the
    // structural comparison (v0.2.9, TODO.md item 11). Without this, an
    // unchanged element could claim "modified" forever.
    if (diff.hasAnnotationIssues()) {
        con.out << "\n" << con.yellow("Annotation check") << "  " << diff.annotationIssues.size()
                << " declaration(s) do not match the comparison\n";
        for (const AnnotationIssue &issue : diff.annotationIssues)
            con.out << "  " << truncate(issue.element, 36) << ": " << issue.message << "\n";
    }
}

JsonValue netDiffJson(const NetDiff &diff)
{
    JsonValue o = JsonValue::object();
    o.set("old", diffSide(diff.oldName, diff.oldSpecVersion, diff.oldSutVersion, diff.oldFingerprint));
    o.set("new", diffSide(diff.newName, diff.newSpecVersion, diff.newSutVersion, diff.newFingerprint));
    o.set("graph_compatible", JsonValue::boolean(diff.graphCompatible()));
    o.set("identical", JsonValue::boolean(diff.identical()));
    // DeepSeek V4.1 Flash: a machine-readable flag for the one annotation
    // change that forbids a pheromone merge (doku section 46).
    o.set("crash_fixed_swap", JsonValue::boolean(diff.hasCrashFixedSwap()));
    // DeepSeek V4.1 Flash: a label/annotation change the graph fingerprint
    // cannot judge (v0.2.5).
    o.set("semantic_review_required", JsonValue::boolean(diff.hasSemanticAnnotationChange()));
    // DeepSeek V4.1 Flash: the declaration check (v0.2.9, TODO.md item 11).
    o.set("annotations_consistent", JsonValue::boolean(!diff.hasAnnotationIssues()));
    JsonValue issues = JsonValue::array();
    for (const AnnotationIssue &issue : diff.annotationIssues) {
        JsonValue i = JsonValue::object();
        i.set("element", JsonValue::string(issue.element));
        i.set("message", JsonValue::string(issue.message));
        issues.push(std::move(i));
    }
    o.set("annotation_issues", std::move(issues));

    JsonValue changes = JsonValue::array();
    for (const NetChange &change : diff.changes) {
        JsonValue c = JsonValue::object();
        c.set("kind", JsonValue::string(toString(change.kind)));
        c.set("name", JsonValue::string(change.name));
        c.set("detail", JsonValue::string(change.detail));
        // DeepSeek V4.1 Flash: the structured sides of the change (v0.2.8,
        // TODO.md item 12), so a review tool does not parse `detail`.
        for (const NetChangeField &field : change.fields) {
            std::string key = field.field;
            for (char &ch : key)
                if (ch == ' ')
                    ch = '_';
            c.set("from_" + key, JsonValue::string(field.from));
            c.set("to_" + key, JsonValue::string(field.to));
        }
        changes.push(c);
    }
    o.set("changes", std::move(changes));

    JsonValue counts = JsonValue::object();
    const NetChange::Kind kinds[] = {
        NetChange::Kind::PlaceAdded,      NetChange::Kind::PlaceRemoved,      NetChange::Kind::PlaceChanged,
        NetChange::Kind::TransitionAdded, NetChange::Kind::TransitionRemoved, NetChange::Kind::TransitionChanged,
        NetChange::Kind::MarkingAdded,    NetChange::Kind::MarkingRemoved,    NetChange::Kind::MarkingChanged,
        NetChange::Kind::StrategyChanged, NetChange::Kind::MetadataChanged,
        NetChange::Kind::CrashFixedSwap};
    for (NetChange::Kind kind : kinds)
        counts.set(toString(kind), JsonValue::number(static_cast<double>(diff.count(kind))));
    o.set("counts", std::move(counts));
    return o;
}

static std::string kindName(TransitionKind k)
{
    switch (k) {
    case TransitionKind::Controllable: return "input";
    case TransitionKind::Observable:   return "output";
    case TransitionKind::Internal:     return "internal";
    }
    return "?";
}

namespace {

// DeepSeek V4.1 Flash: cumulative first-visit coverage at a few run counts.
// Fixed checkpoints keep the curve comparable between campaigns that stopped
// at different wall-clock times; the final run is always present. The counts
// are first visits, so a state reached by two runs is counted once, exactly
// as the coverage summary counts it.
struct CoverageCurvePoint {
    std::size_t run = 0;
    std::size_t states = 0;
    std::size_t edges = 0;
    std::size_t transitions = 0;
};

std::vector<CoverageCurvePoint> coverageCurve(const CoverageDb &db)
{
    const std::size_t checkpoints[] = {1, 10, 25, 50, 100, 250, 500, 1000};
    std::vector<CoverageCurvePoint> points;
    std::size_t states = 0;
    std::size_t edges = 0;
    std::set<TransitionIndex> transitions;
    for (RunId i = 0; i < db.numRuns(); ++i) {
        const RunRecord &run = db.run(i);
        states += run.newStates;
        edges += run.newEdges;
        transitions.insert(run.transitions.begin(), run.transitions.end());
        const std::size_t count = static_cast<std::size_t>(i) + 1;
        bool checkpoint = false;
        for (std::size_t mark : checkpoints)
            checkpoint = checkpoint || count == mark;
        if (checkpoint || count == db.numRuns())
            points.push_back({count, states, edges, transitions.size()});
    }
    return points;
}

void printCoverageCurve(const Console &con, const CoverageDb &db)
{
    if (db.numRuns() < 2)
        return;
    const std::vector<CoverageCurvePoint> points = coverageCurve(db);
    if (points.empty())
        return;
    con.out << "\n" << con.bold("Coverage at equal run counts") << "  (cumulative first visits)\n";
    std::vector<std::vector<std::string>> rows = {{"run", "states", "edges", "transitions"}};
    for (const CoverageCurvePoint &p : points)
        rows.push_back({std::to_string(p.run), std::to_string(p.states), std::to_string(p.edges),
                        std::to_string(p.transitions)});
    printTable(con, rows);
}

// DeepSeek V4.1 Flash: the campaign report groups spontaneous SUT deaths by
// the agent's structured crash kind. "unclassified" is the bucket for an
// agent that did not classify a death; it is not a kind the protocol emits.
struct CrashKindRow {
    std::string kind;
    std::size_t runs = 0;
    RunId first = kNoRun;
    RunId last = kNoRun;
};

std::vector<CrashKindRow> crashKindRows(const CoverageDb &db)
{
    std::map<std::string, CrashKindRow> byKind;
    for (RunId i = 0; i < db.numRuns(); ++i) {
        const RunRecord &run = db.run(i);
        if (run.outcome != RunOutcome::SutCrashed)
            continue;
        const std::string kind = run.crashKind.empty() ? "unclassified" : run.crashKind;
        CrashKindRow &row = byKind[kind];
        row.kind = kind;
        ++row.runs;
        if (row.first == kNoRun)
            row.first = i;
        row.last = i;
    }
    std::vector<CrashKindRow> rows;
    rows.reserve(byKind.size());
    for (const auto &entry : byKind)
        rows.push_back(entry.second);
    std::sort(rows.begin(), rows.end(), [](const CrashKindRow &a, const CrashKindRow &b) {
        if (a.runs != b.runs)
            return a.runs > b.runs;
        return a.kind < b.kind;
    });
    return rows;
}

void printCrashKinds(const Console &con, const CoverageDb &db)
{
    const std::vector<CrashKindRow> rows = crashKindRows(db);
    if (rows.empty())
        return;
    con.out << "\n" << con.bold("Crashes by kind")
            << "  spontaneous SUT deaths; \"unclassified\" = the agent gave no kind\n";
    std::vector<std::vector<std::string>> table = {{"crash kind", "runs", "first run", "last run"}};
    for (const CrashKindRow &row : rows)
        table.push_back({row.kind, std::to_string(row.runs),
                         std::to_string(static_cast<std::size_t>(row.first) + 1),
                         std::to_string(static_cast<std::size_t>(row.last) + 1)});
    printTable(con, table);
}

}  // namespace

JsonValue coverageCurveJson(const CoverageDb &db)
{
    JsonValue curve = JsonValue::array();
    for (const CoverageCurvePoint &p : coverageCurve(db)) {
        JsonValue point = JsonValue::object();
        point.set("run", JsonValue::number(static_cast<double>(p.run)));
        point.set("states", JsonValue::number(static_cast<double>(p.states)));
        point.set("edges", JsonValue::number(static_cast<double>(p.edges)));
        point.set("transitions", JsonValue::number(static_cast<double>(p.transitions)));
        curve.push(std::move(point));
    }
    return curve;
}

JsonValue crashKindsJson(const CoverageDb &db)
{
    JsonValue kinds = JsonValue::array();
    for (const CrashKindRow &row : crashKindRows(db)) {
        JsonValue kind = JsonValue::object();
        kind.set("kind", JsonValue::string(row.kind));
        kind.set("runs", JsonValue::number(static_cast<double>(row.runs)));
        kind.set("first_run", JsonValue::number(static_cast<double>(row.first) + 1));
        kind.set("last_run", JsonValue::number(static_cast<double>(row.last) + 1));
        kinds.push(std::move(kind));
    }
    return kinds;
}

void printCoverage(const Console &con, const Net &net, const CoverageDb &db)
{
    const CoverageSummary s = db.summary();
    const auto line = [&](const char *what, std::size_t covered, std::size_t total, const char *note) {
        con.out << "  " << padRight(what, 13) << covered << " of " << total << note << "  (" << percent(covered, total)
                << ")\n";
    };
    con.out << con.bold("Coverage") << "\n";
    line("transitions", s.transitionsCovered, s.transitionsTotal, "");
    line("places", s.placesCovered, s.placesTotal, "");
    line("states", s.statesCovered, s.statesKnown, " known");
    line("edges", s.edgesCovered, s.edgesKnown, " known");
    // DeepSeek V4.1 Flash: say whether those percentages describe a complete
    // reachability graph or only the part explored so far (v0.2.9, TODO.md
    // item 8), and how much is still open.
    if (s.graphComplete) {
        con.out << "  " << padRight("graph", 13)
                << "complete: the percentages describe the full reachability graph\n";
    } else {
        con.out << "  " << padRight("graph", 13)
                << "partial: the percentages describe the known part only\n";
        con.out << "               " << s.statesOpen << " of " << s.statesKnown
                << " known state(s) open (not expanded)\n";
        con.out << "               " << s.statesIncomplete << " incomplete, " << s.boundViolations
                << " bound violation(s)\n";
    }

    std::vector<std::string> missing;
    for (std::size_t t = 0; t < net.transitions.size(); ++t) {
        if (db.transitionHits(static_cast<TransitionIndex>(t)) == 0) {
            const Transition &tr = net.transitions[t];
            missing.push_back(tr.id + " (" + kindName(tr.kind) + (tr.label.empty() ? "" : ", " + tr.label) + ")");
        }
    }
    if (!missing.empty()) {
        con.out << "\n" << con.bold("Transitions not definitely covered") << "\n";
        for (const std::string &m : missing)
            con.out << "  " << m << "\n";
    }
    std::string places;
    for (std::size_t p = 0; p < net.places.size(); ++p)
        if (db.placeVisits(static_cast<PlaceIndex>(p)) == 0)
            places += (places.empty() ? "" : ", ") + net.places[p].id;
    if (!places.empty())
        con.out << "\n" << con.bold("Places never marked") << "\n  " << places << "\n";

    if (!net.errorMarkings.empty()) {
        con.out << "\n" << con.bold("Error markings (targets)") << "\n";
        std::vector<std::vector<std::string>> rows = {{"name", "hits", "dumps", "status"}};
        for (std::size_t i = 0; i < net.errorMarkings.size(); ++i) {
            const NamedMarking &m = net.errorMarkings[i];
            const std::string hits = std::to_string(db.errorMarkingHits(i)) + " / " + std::to_string(db.errorTarget(i));
            const std::string dumps = m.crashDump == DumpMode::None
                                          ? "-"
                                          : std::to_string(db.errorMarkingDumps(i)) + " / " + std::to_string(m.maxDumps);
            rows.push_back({m.name, hits, dumps, db.isErrorSatisfied(i) ? "satisfied (avoided from now on)" : "being sought"});
        }
        printTable(con, rows);
    }
    printCoverageCurve(con, db);
}

namespace {

struct TemporalAggregate {
    TemporalResult sample;
    std::size_t counts[4] = {};  // Pending, Satisfied, Violated, Unfinished

    // DeepSeek V4.1 Flash (T26 C.b): additive campaign coverage facts,
    // aggregated only from runs that recorded them. `vacuous` starts true so
    // the aggregate stays vacuous only when every recorded run did.
    bool coverageRecorded = false;
    bool vacuous = true;
    bool antecedentApplicable = false;
    bool antecedentTriggered = false;
    std::set<std::string> residualsReached;  // sorted union of stable ids
};

std::size_t temporalStatusIndex(TemporalStatus status)
{
    switch (status) {
    case TemporalStatus::Pending:    return 0;
    case TemporalStatus::Satisfied:  return 1;
    case TemporalStatus::Violated:   return 2;
    case TemporalStatus::Unfinished: return 3;
    }
    return 0;
}

std::vector<TemporalAggregate> temporalAggregates(const CoverageDb &db)
{
    std::vector<TemporalAggregate> out;
    for (RunId i = 0; i < db.numRuns(); ++i) {
        for (const TemporalResult &r : db.run(i).temporal) {
            auto it = std::find_if(out.begin(), out.end(), [&](const TemporalAggregate &a) {
                return a.sample.name == r.name && a.sample.kind == r.kind
                       && a.sample.formula == r.formula;
            });
            if (it == out.end()) {
                TemporalAggregate a;
                a.sample = r;
                out.push_back(std::move(a));
                it = out.end() - 1;
            }
            ++it->counts[temporalStatusIndex(r.status)];
            // DeepSeek V4.1 Flash (T26 C.b): older runs (and runs made with
            // --property-coverage off) carry no coverage facts and are ignored
            // here; a campaign with none keeps the historical table and JSON.
            if (r.coverageRecorded) {
                it->coverageRecorded = true;
                it->residualsReached.insert(r.residualsReached.begin(),
                                            r.residualsReached.end());
                it->vacuous = it->vacuous && r.vacuous;
                it->antecedentApplicable =
                    it->antecedentApplicable || r.antecedentApplicable;
                it->antecedentTriggered =
                    it->antecedentTriggered || r.antecedentTriggered;
            }
        }
    }
    return out;
}

JsonValue temporalResultJson(const TemporalResult &r)
{
    JsonValue o = JsonValue::object();
    o.set("name", JsonValue::string(r.name));
    o.set("kind", JsonValue::string(toString(r.kind)));
    o.set("formula", JsonValue::string(r.formula));
    o.set("status", JsonValue::string(toString(r.status)));
    o.set("step", JsonValue::number(static_cast<double>(r.step)));
    // DeepSeek V4.1 Flash (T24 C.a): additive per-run residual coverage
    // facts; omitted when the run did not record coverage so default output
    // stays unchanged.
    if (r.coverageRecorded) {
        JsonValue reached = JsonValue::array();
        for (const std::string &id : r.residualsReached)
            reached.push(JsonValue::string(id));
        o.set("residuals_reached", std::move(reached));
        o.set("distinct_residuals",
              JsonValue::number(static_cast<double>(r.residualsReached.size())));
        o.set("vacuous", JsonValue::boolean(r.vacuous));
        o.set("antecedent_applicable", JsonValue::boolean(r.antecedentApplicable));
        o.set("antecedent_triggered", JsonValue::boolean(r.antecedentTriggered));
    }
    return o;
}

void printTemporalProperties(const Console &con, const CoverageDb &db)
{
    const std::vector<TemporalAggregate> aggs = temporalAggregates(db);
    if (aggs.empty())
        return;
    // DeepSeek V4.1 Flash (T26 C.b): add coverage columns only when at least
    // one run recorded coverage, so a default or legacy campaign prints the
    // historical table byte for byte.
    bool anyCoverage = false;
    for (const TemporalAggregate &a : aggs)
        anyCoverage = anyCoverage || a.coverageRecorded;
    con.out << "\n" << con.bold("Temporal properties") << "\n";
    std::vector<std::vector<std::string>> rows = {
        {"name", "kind", "formula", "satisfied", "violated", "unfinished", "pending"}};
    if (anyCoverage) {
        rows[0].push_back("distinct");
        rows[0].push_back("vacuous");
        rows[0].push_back("antecedent");
    }
    for (const TemporalAggregate &a : aggs) {
        std::vector<std::string> row = {
            a.sample.name, toString(a.sample.kind), a.sample.formula,
            std::to_string(a.counts[1]), std::to_string(a.counts[2]),
            std::to_string(a.counts[3]), std::to_string(a.counts[0])};
        if (anyCoverage) {
            if (!a.coverageRecorded) {
                row.push_back("-");
                row.push_back("-");
                row.push_back("-");
            } else {
                row.push_back(std::to_string(a.residualsReached.size()));
                row.push_back(a.vacuous ? "yes" : "no");
                if (a.antecedentTriggered)
                    row.push_back("triggered");
                else if (a.antecedentApplicable)
                    row.push_back("not triggered");
                else
                    row.push_back("-");
            }
        }
        rows.push_back(std::move(row));
    }
    printTable(con, rows);

    bool head = false;
    for (RunId i = 0; i < db.numRuns(); ++i) {
        for (const TemporalResult &r : db.run(i).temporal) {
            if (r.status == TemporalStatus::Satisfied)
                continue;
            if (!head) {
                con.out << "\n" << con.bold("Temporal property reports") << "  (non-satisfied verdicts)\n";
                head = true;
            }
            con.out << "  run " << padRight(std::to_string(i + 1), 4)
                    << padRight(toString(r.status), 11) << r.name << " at step " << r.step
                    << ": " << r.formula << "\n";
        }
    }
}

}  // namespace

JsonValue temporalPropertiesJson(const CoverageDb &db)
{
    JsonValue arr = JsonValue::array();
    for (const TemporalAggregate &a : temporalAggregates(db)) {
        JsonValue o = JsonValue::object();
        o.set("name", JsonValue::string(a.sample.name));
        o.set("kind", JsonValue::string(toString(a.sample.kind)));
        o.set("formula", JsonValue::string(a.sample.formula));
        o.set("satisfied", JsonValue::number(static_cast<double>(a.counts[1])));
        o.set("violated", JsonValue::number(static_cast<double>(a.counts[2])));
        o.set("unfinished", JsonValue::number(static_cast<double>(a.counts[3])));
        o.set("pending", JsonValue::number(static_cast<double>(a.counts[0])));
        // DeepSeek V4.1 Flash (T26 C.b): additive campaign coverage summary;
        // omitted when no run recorded coverage so the historical JSON stays
        // unchanged.
        if (a.coverageRecorded) {
            JsonValue reached = JsonValue::array();
            for (const std::string &id : a.residualsReached)
                reached.push(JsonValue::string(id));
            o.set("residuals_reached", std::move(reached));
            o.set("distinct_residuals",
                  JsonValue::number(static_cast<double>(a.residualsReached.size())));
            o.set("vacuous", JsonValue::boolean(a.vacuous));
            o.set("antecedent_applicable", JsonValue::boolean(a.antecedentApplicable));
            o.set("antecedent_triggered", JsonValue::boolean(a.antecedentTriggered));
        }
        arr.push(std::move(o));
    }
    return arr;
}

JsonValue temporalRunsJson(const CoverageDb &db)
{
    JsonValue runs = JsonValue::array();
    for (RunId i = 0; i < db.numRuns(); ++i) {
        const std::vector<TemporalResult> &results = db.run(i).temporal;
        if (results.empty())
            continue;
        JsonValue r = JsonValue::object();
        r.set("run", JsonValue::number(static_cast<double>(i + 1)));
        JsonValue props = JsonValue::array();
        for (const TemporalResult &p : results)
            props.push(temporalResultJson(p));
        r.set("properties", std::move(props));
        runs.push(std::move(r));
    }
    return runs;
}

void printRunsAndFindings(const Console &con, const CoverageDb &db)
{
    std::size_t counts[9] = {};
    std::size_t stopped = 0;
    for (RunId i = 0; i < db.numRuns(); ++i) {
        const RunRecord &run = db.run(i);
        // DeepSeek V4.1 Flash: a usage-cap run is counted as stopped, not as
        // completed, in the summary (v0.2.8, TODO.md item 11).
        if (run.usageCap)
            ++stopped;
        else
            ++counts[static_cast<int>(run.outcome)];
    }
    con.out << "\n" << con.bold("Runs") << "  " << db.numRuns() << " recorded";
    const RunOutcome all[] = {RunOutcome::Completed, RunOutcome::ErrorReached, RunOutcome::Deviation, RunOutcome::Quiescence,
                              RunOutcome::Livelock, RunOutcome::SutCrashed, RunOutcome::Aborted,
                              RunOutcome::PropertyViolated};
    std::string parts;
    for (RunOutcome o : all)
        if (counts[static_cast<int>(o)] > 0)
            parts += (parts.empty() ? "" : ", ") + std::to_string(counts[static_cast<int>(o)]) + " " + toString(o);
    if (stopped > 0)
        parts += (parts.empty() ? "" : ", ") + std::to_string(stopped) + " stopped (usage cap)";
    if (!parts.empty())
        con.out << "  (" << parts << ")";
    con.out << "\n";

    printCrashKinds(con, db);

    // DeepSeek V4.1 Flash: a run may reach an error and continue, so the
    // finding is not in the outcome. Name the first site here; the
    // --trace-to-error view shows the way to it (v0.2.9, TODO.md item 7).
    bool anyFirstError = false;
    for (RunId i = 0; i < db.numRuns(); ++i) {
        const RunRecord &r = db.run(i);
        if (r.firstError.kind == ErrorSiteKind::None)
            continue;
        if (!anyFirstError)
            con.out << "\n" << con.bold("First errors") << "  the run may have continued afterwards\n";
        anyFirstError = true;
        con.out << "  run " << padRight(std::to_string(i + 1), 4) << errorSiteText(r.firstError)
                << " at step " << r.firstError.stepIndex << "\n";
    }

    bool anyFinding = false;
    for (RunId i = 0; i < db.numRuns(); ++i) {
        const RunRecord &r = db.run(i);
        if (!isFailure(r.outcome))
            continue;
        if (!anyFinding)
            con.out << "\n" << con.bold("Findings") << "\n";
        anyFinding = true;
        con.out << "  " << con.red("run " + std::to_string(i + 1) + "  " + toString(r.outcome));
        if (!r.crashKind.empty())
            con.out << "  [" << r.crashKind << "]";
        con.out << "  " << r.detail << "\n";
    }

    bool anyDump = false;
    for (RunId i = 0; i < db.numRuns(); ++i) {
        for (const DumpRecord &d : db.run(i).dumps) {
            if (!anyDump)
                con.out << "\n" << con.bold("Post-mortems") << "\n";
            anyDump = true;
            std::string files;
            for (const std::string &f : d.files)
                files += (files.empty() ? "" : ", ") + f;
            con.out << "  run " << (i + 1) << "  " << toString(d.mode) << (d.marking.empty() ? "" : "  at " + d.marking)
                    << "  " << files << "\n";
        }
    }
    printTemporalProperties(con, db);
}

// DeepSeek V4.1 Flash: the static findings and their SUT hits (v0.2.9,
// TODO.md item 9). The target board supplies the same seeking/satisfied
// classification the campaign uses; the board is refreshed from the replayed
// coverage, so a finding the SUT never reached stays seeking.
namespace {

struct SpecFinding {
    std::size_t states = 0;
    TargetStatus status;
    std::string marking;
};

const char *phaseName(TargetPhase phase)
{
    return phase == TargetPhase::Satisfied ? "satisfied" : "seeking";
}

std::vector<SpecFinding> livelockFindings(const Session &session, const TargetBoard &board)
{
    std::vector<SpecFinding> out;
    const LivelockReport &report = session.staticReport();
    const ReachabilityGraph &rg = session.graph();
    for (const LivelockFinding &f : report.findings) {
        if (f.kind != LivelockKind::TerminalCycle || !f.certain)
            continue;
        SpecFinding row;
        row.states = f.states.size();
        row.status = board.livelock(out.size());
        row.marking = f.states.empty() ? std::string("(none)")
                                       : formatMarking(session.net(), rg.marking(f.states.front()));
        out.push_back(std::move(row));
    }
    return out;
}

std::size_t deadlockStates(const Session &session)
{
    const ReachabilityGraph &rg = session.graph();
    std::size_t count = 0;
    for (StateId s = 0; s < rg.numStates(); ++s)
        if (rg.isDeadlock(s))
            ++count;
    return count;
}

}  // namespace

void printSpecificationFindings(const Console &con, const Session &session)
{
    con.out << "\n" << con.bold("Specification findings")
            << "  deadlocks and certain terminal cycles\n";
    if (!session.modelAnalyzed()) {
        con.out << "  the model was not analyzed (--no-analyze); no static findings are available\n";
        return;
    }
    TargetBoard board(session.graph(), session.coverage(), session.config().targets);
    board.setLivelockFindings(session.staticReport().findings);
    board.refresh();

    const std::size_t dead = deadlockStates(session);
    if (dead == 0) {
        con.out << "  deadlocks      none in the specification\n";
    } else {
        const TargetStatus st = board.deadlocks();
        con.out << "  deadlocks      " << dead << " state(s), SUT reached " << st.hits
                << " time(s); " << phaseName(st.phase) << " (target " << st.target << ")\n";
    }

    const std::vector<SpecFinding> cycles = livelockFindings(session, board);
    if (cycles.empty()) {
        con.out << "  livelocks      no certain terminal cycle in the specification\n";
    } else {
        for (std::size_t i = 0; i < cycles.size(); ++i) {
            const SpecFinding &f = cycles[i];
            con.out << "  livelock " << (i + 1) << "     " << f.states << " state(s), SUT reached "
                    << f.status.hits << " time(s); " << phaseName(f.status.phase) << " (target "
                    << f.status.target << ")\n";
            con.out << "                 at " << truncate(f.marking, 52) << "\n";
        }
    }
    if (!session.staticReport().graphComplete)
        con.out << "  the exploration was incomplete (state limit or bounds): findings may be missing\n";
}

JsonValue specificationFindingsJson(const Session &session)
{
    JsonValue o = JsonValue::object();
    o.set("analyzed", JsonValue::boolean(session.modelAnalyzed()));
    if (!session.modelAnalyzed()) {
        o.set("graph_complete", JsonValue::boolean(false));
        o.set("deadlocks", JsonValue());
        o.set("livelocks", JsonValue::array());
        return o;
    }
    TargetBoard board(session.graph(), session.coverage(), session.config().targets);
    board.setLivelockFindings(session.staticReport().findings);
    board.refresh();
    o.set("graph_complete", JsonValue::boolean(session.staticReport().graphComplete));

    const std::size_t dead = deadlockStates(session);
    if (dead == 0) {
        o.set("deadlocks", JsonValue());
    } else {
        const TargetStatus st = board.deadlocks();
        JsonValue d = JsonValue::object();
        d.set("states", JsonValue::number(static_cast<double>(dead)));
        d.set("hits", JsonValue::number(static_cast<double>(st.hits)));
        d.set("target", JsonValue::number(static_cast<double>(st.target)));
        d.set("phase", JsonValue::string(phaseName(st.phase)));
        o.set("deadlocks", std::move(d));
    }

    JsonValue cycles = JsonValue::array();
    for (const SpecFinding &f : livelockFindings(session, board)) {
        JsonValue c = JsonValue::object();
        c.set("states", JsonValue::number(static_cast<double>(f.states)));
        c.set("hits", JsonValue::number(static_cast<double>(f.status.hits)));
        c.set("target", JsonValue::number(static_cast<double>(f.status.target)));
        c.set("phase", JsonValue::string(phaseName(f.status.phase)));
        c.set("marking", JsonValue::string(f.marking));
        cycles.push(std::move(c));
    }
    o.set("livelocks", std::move(cycles));
    return o;
}

// DeepSeek V4.1 Flash: re-derive the fixed claims a recorded run disproved
// (doku section 46). A spontaneous death is attributed to "t:<transition id>";
// the log names the crash site, and the specification supplies the claim. The
// report therefore judges every recorded crash against the current claim: a
// claim added after the run is checked against that run too, and a claim
// removed after the run is no longer reported.
namespace {

struct FixedDisproofRecord {
    RunId run = kNoRun;
    const Transition *transition = nullptr;
    std::string attribution;
};

std::vector<FixedDisproofRecord> findFixedDisproofs(const Net &net, const CoverageDb &db)
{
    std::vector<FixedDisproofRecord> out;
    const std::string prefix = "t:";
    for (RunId i = 0; i < db.numRuns(); ++i) {
        const RunRecord &run = db.run(i);
        if (run.outcome != RunOutcome::SutCrashed || run.crashAttribution.rfind(prefix, 0) != 0)
            continue;
        const std::string id = run.crashAttribution.substr(prefix.size());
        const std::optional<TransitionIndex> t = net.findTransition(id);
        if (!t || !net.transitions[*t].fixed)
            continue;
        out.push_back({i, &net.transitions[*t], run.crashAttribution});
    }
    return out;
}

}  // namespace

void printFixedDisproofs(const Console &con, const Net &net, const CoverageDb &db)
{
    const std::vector<FixedDisproofRecord> found = findFixedDisproofs(net, db);
    if (found.empty())
        return;
    con.out << "\n" << con.bold("Fixed claims disproved")
            << "  a spontaneous crash refuted the repair the specification claims\n";
    for (const FixedDisproofRecord &d : found) {
        con.out << "  " << con.red("run " + std::to_string(d.run + 1)) << "  transition '" << d.transition->id << "'";
        if (!d.transition->label.empty())
            con.out << " (" << d.transition->label << ")";
        con.out << "  fixed " << fixedText(*d.transition->fixed) << "  attributed to " << d.attribution
                << "\n";
    }
}

JsonValue fixedDisproofsJson(const Net &net, const CoverageDb &db)
{
    JsonValue out = JsonValue::array();
    for (const FixedDisproofRecord &d : findFixedDisproofs(net, db)) {
        JsonValue j = JsonValue::object();
        j.set("run", JsonValue::number(static_cast<double>(d.run + 1)));
        j.set("transition", JsonValue::string(d.transition->id));
        if (!d.transition->label.empty())
            j.set("label", JsonValue::string(d.transition->label));
        j.set("fixed", JsonValue::boolean(d.transition->fixed->plain));
        JsonValue references = JsonValue::array();
        for (const std::string &reference : d.transition->fixed->references)
            references.push(JsonValue::string(reference));
        j.set("references", std::move(references));
        j.set("attribution", JsonValue::string(d.attribution));
        out.push(std::move(j));
    }
    return out;
}

// GLM-5.3-Flash: the crash predictions and their reproduction experiments
// (engine/CrashCredibility.h). Predicted entries exist from the start; an
// implicit one appears at its first attributed spontaneous crash, so a model
// without predictions and without deaths prints no block at all.
void printCrashPredictions(const Console &con, const CoverageDb &db)
{
    const std::vector<CrashEntry> &entries = db.crashEntries();
    if (entries.empty())
        return;
    const CoverageConfig &cfg = db.config();
    char level[16];
    std::snprintf(level, sizeof level, "%.3g", cfg.crashLevel);
    con.out << "\n" << con.bold("Crash predictions") << "  credibility level " << level
            << ", give-up budget " << cfg.crashAttempts << " for crashes nobody predicted\n";
    std::vector<std::vector<std::string>> rows = {{"crash site", "prediction", "status", "attempts", "crashes", "dumps"}};
    for (const CrashEntry &e : entries) {
        std::string prediction = "implicit";
        if (e.prediction) {
            prediction = toString(e.prediction->crashClass);
            if (e.prediction->p) {
                char b[16];
                std::snprintf(b, sizeof b, " p=%.3g", *e.prediction->p);
                prediction += b;
            }
            if (e.prediction->attempts)
                prediction += " attempts=" + std::to_string(*e.prediction->attempts);
        }
        std::string dumps = "-";
        if (e.prediction && e.prediction->crashDump != DumpMode::None)
            dumps = std::to_string(e.dumps) + " / " + std::to_string(e.prediction->maxDumps);
        rows.push_back({e.key, prediction, toString(e.status), std::to_string(e.stats.attempts),
                        std::to_string(e.stats.crashes), dumps});
    }
    printTable(con, rows);
}

// GLM-5.3-Flash: the command hooks the runs executed (the "command" key of
// the JSON, doku section 18). Every execution is one line: the mode, the
// status word, the transition (its label when it has one), the exit status
// when known, and the first line of the captured output. Restored runs show
// their records too (they travel in the run log; the commands are not
// re-executed). Prints no block when no run executed a hook.
void printHookRuns(const Console &con, const CoverageDb &db)
{
    std::size_t total = 0;
    for (RunId i = 0; i < db.numRuns(); ++i)
        total += db.run(i).hookRuns.size();
    if (total == 0)
        return;
    con.out << "\n" << con.bold("Command hooks") << "\n";
    std::vector<std::vector<std::string>> rows = {{"run", "mode", "status", "transition", "exit", "output"}};
    for (RunId i = 0; i < db.numRuns(); ++i) {
        for (const HookRecord &h : db.run(i).hookRuns) {
            const std::string exit = h.exit == kHookNoExit ? std::string("-") : std::to_string(h.exit);
            std::string out = h.output;
            const std::size_t nl = out.find('\n');
            if (nl != std::string::npos)
                out = out.substr(0, nl) + " ...";
            rows.push_back({std::to_string(i + 1), std::string(h.async ? "async" : "sync"), h.status,
                            h.label.empty() ? h.transition : h.label, exit, truncate(out, 48)});
        }
    }
    printTable(con, rows);
}

// ---------------------------------------------------------------------------
// GLM-5.3-Flash: backtraces (doku section 12, item 2)
// ---------------------------------------------------------------------------

// A state marking against the tokens of a named marking (sparse, sorted).
static bool sameTokens(const Marking &m, const SparseMarking &tokens)
{
    Marking dense(m.size(), 0);
    for (const TokenEntry &te : tokens) {
        if (te.place >= dense.size())
            return false;
        dense[te.place] = te.tokens;
    }
    return dense == m;
}

// The name of the initial marking a run started from, for the head of a
// backtrace; falls back to the marking itself.
static std::string initialName(const Net &net, const ReachabilityGraph &rg, StateId s)
{
    const Marking m = rg.marking(s);
    for (const NamedMarking &im : net.initialMarkings)
        if (sameTokens(m, im.tokens))
            return im.name;
    return formatMarking(net, m);
}

// The chain of a backtrace, oldest first: the initial marking, then the
// transition taken at every step. Steps without an edge are special: the
// first step of a run has none (nothing led into the initial marking), and
// an ambiguous stretch has none either -- the run certainly went on, but the
// exact edge is not certain; both render so that the reader can tell them
// apart.
static std::string chainText(const Net &net, const ReachabilityGraph &rg, const std::vector<TraceStep> &steps)
{
    std::string out;
    for (std::size_t i = 0; i < steps.size(); ++i) {
        std::string piece;
        if (steps[i].via == kNoEdge) {
            piece = i == 0 ? initialName(net, rg, steps[i].state) : "...";
        } else {
            const Transition &tr = net.transitions[rg.edge(steps[i].via).transition];
            piece = !tr.label.empty() ? tr.label : tr.id;
        }
        if (!out.empty())
            out += " > ";
        out += piece;
    }
    return out;
}

// GLM-5.3-Flash: the GUI half of item 2 was closed as a textual report: for
// every definitely covered transition, the chain of moves that led into the
// first definite visit of its earliest covered edge, oldest first. A
// transition whose visits are all transition-level (observed certainly, but
// never on one certain edge) says so instead of guessing a chain.
void printBacktraces(const Console &con, const Net &net, const ReachabilityGraph &rg, const CoverageDb &db)
{
    // The anchor of each covered transition: its earliest covered edge,
    // ordered by first run, then by the earlier trace-tree node within that
    // run (nodes are created in run order, so both keys sort chronologically).
    std::vector<std::pair<RunId, NodeId>> anchor(net.transitions.size(), {kNoRun, kNoNode});
    std::vector<EdgeId> anchorEdge(net.transitions.size(), kNoEdge);
    for (EdgeId e = 0; e < rg.numEdges(); ++e) {
        const ElementCoverage &c = db.edge(e);
        if (c.definite == 0)
            continue;
        const TransitionIndex t = rg.edge(e).transition;
        if (anchorEdge[t] == kNoEdge
            || std::make_pair(c.firstRun, c.firstNode) < anchor[t]) {
            anchor[t] = {c.firstRun, c.firstNode};
            anchorEdge[t] = e;
        }
    }

    // DeepSeek V4.1 Flash: the name column follows the longest name printed, so a
    // long label never runs into its chain (a fixed 16 made `bank.stolen_report`
    // and its chain read as one word).
    std::size_t nameWidth = 16;
    for (std::size_t t = 0; t < net.transitions.size(); ++t) {
        if (db.transitionHits(static_cast<TransitionIndex>(t)) == 0)
            continue;
        const Transition &tr = net.transitions[t];
        nameWidth = std::max(nameWidth, tr.label.empty() ? tr.id.size() : tr.label.size());
    }

    std::string rows;
    for (std::size_t t = 0; t < net.transitions.size(); ++t) {
        if (db.transitionHits(static_cast<TransitionIndex>(t)) == 0)
            continue;
        const Transition &tr = net.transitions[t];
        std::string chain;
        if (anchorEdge[t] != kNoEdge)
            chain = chainText(net, rg, db.edgeBacktrace(anchorEdge[t]));
        else
            chain = "(visited, but never on a certain edge: the visits are transition-level only)";
        // One separator space on top of the column: padRight leaves a name
        // that fills the column untouched, and it must not touch its chain.
        rows += "  " + padRight(!tr.label.empty() ? tr.label : tr.id, nameWidth) + " " + chain + "\n";
    }
    if (rows.empty())
        return;
    con.out << "\n" << con.bold("Backtraces")
            << "  (the way into the first definite visit of each covered transition, oldest first)\n"
            << rows;
    if (rows.find("...") != std::string::npos)
        con.out << "  \"...\" marks an ambiguous stretch: the run certainly went on, but the exact edge is not certain\n";
}

// GLM-5.3-Flash: the time criterion. Coverage says how much was tested; this
// says what it cost: the campaign's wall-clock time, the mean and longest run,
// and how many SUT events a second of testing buys. DeepSeek V4.1 Flash:
// every number is shown in milliseconds with sub-millisecond precision where
// needed, so a fast campaign never reads "0.0 s" (v0.1.2 item 1).
void printTime(const Console &con, const CampaignReport &report, bool campaign)
{
    if (report.runs.empty())
        return;
    double runTotal = 0.0, longest = 0.0;
    std::size_t events = 0;
    for (const RunReport &r : report.runs) {
        runTotal += r.durationMs;
        longest = std::max(longest, r.durationMs);
        events += r.events;
    }
    const double meanRun = runTotal / static_cast<double>(report.runs.size());
    const double wall = report.wallMs;
    const double perSecond = wall > 0.0 ? static_cast<double>(events) * 1000.0 / wall : 0.0;

    char rateS[32];
    std::snprintf(rateS, sizeof rateS, "%.1f", perSecond);
    con.out << "\n" << con.bold("Time") << "  ";
    if (campaign)
        con.out << "campaign " << formatMillis(wall) << ", mean run " << formatMillis(meanRun)
                << " (longest " << formatMillis(longest) << "), CPU " << formatMillis(report.cpuMs);
    else
        con.out << "run " << formatMillis(meanRun);
    con.out << ", " << rateS << " events/s\n";
}

// GLM-5.3-Flash: how much the runs of a campaign overlap. Low numbers mean
// the steering spread the testing out; 100% would mean every run repeated
// the same coverage. The full pairwise matrices are in the --json report
// and in `eggembt compare`.
void printOverlap(const Console &con, const OverlapMatrix &m)
{
    if (m.n < 2)
        return;
    const auto pct = [](double v) {
        char buf[16];
        std::snprintf(buf, sizeof buf, "%.0f%%", v * 100.0);
        return std::string(buf);
    };
    con.out << "\n" << con.bold("Overlap") << "  mean pairwise Jaccard: transitions "
            << pct(m.meanPairwise(m.transitions)) << ", states " << pct(m.meanPairwise(m.states)) << ", edges "
            << pct(m.meanPairwise(m.edges)) << "\n";
}

void printTransitionStats(const Console &con, const TransitionStatsResult &stats,
                          const std::string &context)
{
    con.out << "\n" << con.bold("Transition statistics") << "  " << context << "\n";
    if (stats.stats.empty()) {
        con.out << "  (no transition timings recorded)\n";
        return;
    }
    const auto padLeft = [](const std::string &s, std::size_t width) {
        return s.size() >= width ? s : std::string(width - s.size(), ' ') + s;
    };
    const auto mean = [](unsigned long long total, unsigned long long count) {
        return count == 0 ? 0.0 : static_cast<double>(total) / static_cast<double>(count);
    };
    // DeepSeek V4.1 Flash: the upper bound keeps its v0.1.4 columns; the
    // split intervals follow as a second table so the first stays readable
    // (v0.1.5 item 1). All durations go through formatMillis, so the units
    // match the campaign report.
    con.out << "  " << padRight("transition", 20) << " " << padLeft("visits", 6) << " "
            << padLeft("timed", 5) << " " << padLeft("total", 10) << " "
            << padLeft("mean", 10) << " " << padLeft("min", 10) << " "
            << padLeft("max", 10) << "\n";
    for (const TransitionStat &s : stats.stats) {
        const std::string id =
            s.transition.size() > 20 ? s.transition.substr(0, 19) + "~" : s.transition;
        con.out << "  " << padRight(id, 20) << " " << padLeft(std::to_string(s.visits), 6) << " "
                << padLeft(std::to_string(s.measured), 5) << " "
                << padLeft(formatMillis(static_cast<double>(s.totalMs)), 10) << " "
                << padLeft(formatMillis(mean(s.totalMs, s.measured)), 10) << " "
                << padLeft(formatMillis(static_cast<double>(s.minMs)), 10) << " "
                << padLeft(formatMillis(static_cast<double>(s.maxMs)), 10) << "\n";
    }
    // DeepSeek V4.1 Flash: the distribution beside the mean (v0.2.5). A mean
    // cannot show a bimodal latency; the percentiles say whether a long wait
    // is typical or a tail. The table stays narrow enough for the terminal
    // width guard.
    bool anyDistribution = false;
    for (const TransitionStat &s : stats.stats)
        if (s.measured > 0)
            anyDistribution = true;
    if (anyDistribution) {
        con.out << "\n  " << con.bold("Distribution")
                << "  (event-to-event upper bound, nearest rank)\n";
        con.out << "  " << padRight("transition", 20) << " " << padLeft("timed", 6) << " "
                << padLeft("p50", 10) << " " << padLeft("p90", 10) << " "
                << padLeft("p99", 10) << "\n";
        for (const TransitionStat &s : stats.stats) {
            if (s.measured == 0)
                continue;
            const std::string id =
                s.transition.size() > 20 ? s.transition.substr(0, 19) + "~" : s.transition;
            con.out << "  " << padRight(id, 20) << " "
                    << padLeft(std::to_string(s.measured), 6) << " "
                    << padLeft(formatMillis(static_cast<double>(s.p50Ms)), 10) << " "
                    << padLeft(formatMillis(static_cast<double>(s.p90Ms)), 10) << " "
                    << padLeft(formatMillis(static_cast<double>(s.p99Ms)), 10) << "\n";
        }
    }

    bool anySplit = false;
    for (const TransitionStat &s : stats.stats)
        if (s.inputMeasured > 0 || s.endMeasured > 0)
            anySplit = true;
    if (!anySplit)
        return;
    con.out << "\n  " << con.bold("Timing split") << "  (mean, n = measured intervals)\n";
    con.out << "  " << padRight("transition", 20) << " " << padLeft("in-out ms", 16) << " "
            << padLeft("e2e ms", 16) << "\n";
    const auto split = [](unsigned long long total, unsigned long long count) {
        if (count == 0)
            return std::string("-");
        return formatMillis(static_cast<double>(total) / static_cast<double>(count)) + " ("
               + std::to_string(count) + ")";
    };
    for (const TransitionStat &s : stats.stats) {
        const std::string id =
            s.transition.size() > 20 ? s.transition.substr(0, 19) + "~" : s.transition;
        con.out << "  " << padRight(id, 20) << " "
                << padLeft(split(s.inputTotalMs, s.inputMeasured), 16) << " "
                << padLeft(split(s.endTotalMs, s.endMeasured), 16) << "\n";
    }
    con.out << "  upper = event-to-event bound; in-out = agent capture to agent capture;\n"
            << "  e2e = tester send to tester processing\n";
}

void printTransitionWindow(const Console &con, const RunLogWindow &window,
                           const RunLogWindowCut &cut, std::size_t totalRuns)
{
    con.out << "\n" << con.bold("Transition window") << "  ";
    con.out << (window.since.empty() ? std::string("...") : window.since) << " to "
            << (window.until.empty() ? std::string("...") : window.until);
    con.out << "  (" << cut.kept << " of " << totalRuns << " runs";
    if (cut.outside > 0)
        con.out << ", " << cut.outside << " outside";
    if (cut.undated > 0)
        con.out << ", " << cut.undated << " undated";
    con.out << "; times are UTC)\n";
}

JsonValue transitionWindowJson(const RunLogWindow &window, const RunLogWindowCut &cut,
                               std::size_t totalRuns)
{
    JsonValue o = JsonValue::object();
    o.set("since", JsonValue::string(window.since));
    o.set("until", JsonValue::string(window.until));
    o.set("runs", JsonValue::number(static_cast<double>(cut.kept)));
    o.set("total_runs", JsonValue::number(static_cast<double>(totalRuns)));
    o.set("outside", JsonValue::number(static_cast<double>(cut.outside)));
    o.set("undated", JsonValue::number(static_cast<double>(cut.undated)));
    return o;
}

JsonValue transitionStatsJson(const TransitionStatsResult &stats)
{
    JsonValue t = JsonValue::array();
    const auto mean = [](unsigned long long total, unsigned long long count) {
        return count == 0 ? 0.0 : static_cast<double>(total) / static_cast<double>(count);
    };
    for (const TransitionStat &s : stats.stats) {
        JsonValue o = JsonValue::object();
        o.set("transition", JsonValue::string(s.transition));
        o.set("visits", JsonValue::number(static_cast<double>(s.visits)));
        o.set("measured", JsonValue::number(static_cast<double>(s.measured)));
        o.set("total_ms", JsonValue::number(static_cast<double>(s.totalMs)));
        o.set("mean_ms", JsonValue::number(mean(s.totalMs, s.measured)));
        o.set("min_ms", JsonValue::number(static_cast<double>(s.minMs)));
        o.set("max_ms", JsonValue::number(static_cast<double>(s.maxMs)));
        // DeepSeek V4.1 Flash: the distribution (v0.2.5).
        o.set("p50_ms", JsonValue::number(static_cast<double>(s.p50Ms)));
        o.set("p90_ms", JsonValue::number(static_cast<double>(s.p90Ms)));
        o.set("p99_ms", JsonValue::number(static_cast<double>(s.p99Ms)));
        // DeepSeek V4.1 Flash: the split aggregates (v0.1.5 item 1).
        o.set("in_out_measured", JsonValue::number(static_cast<double>(s.inputMeasured)));
        o.set("in_out_total_ms", JsonValue::number(static_cast<double>(s.inputTotalMs)));
        o.set("in_out_mean_ms", JsonValue::number(mean(s.inputTotalMs, s.inputMeasured)));
        o.set("in_out_min_ms", JsonValue::number(static_cast<double>(s.inputMinMs)));
        o.set("in_out_max_ms", JsonValue::number(static_cast<double>(s.inputMaxMs)));
        o.set("e2e_measured", JsonValue::number(static_cast<double>(s.endMeasured)));
        o.set("e2e_total_ms", JsonValue::number(static_cast<double>(s.endTotalMs)));
        o.set("e2e_mean_ms", JsonValue::number(mean(s.endTotalMs, s.endMeasured)));
        o.set("e2e_min_ms", JsonValue::number(static_cast<double>(s.endMinMs)));
        o.set("e2e_max_ms", JsonValue::number(static_cast<double>(s.endMaxMs)));
        t.push(std::move(o));
    }
    return t;
}

JsonValue overlapJson(const OverlapMatrix &m)
{
    JsonValue o = JsonValue::object();
    o.set("runs", JsonValue::number(static_cast<double>(m.n)));
    const auto matrix = [&](const std::vector<double> &v) {
        JsonValue rows = JsonValue::array();
        for (std::size_t i = 0; i < m.n; ++i) {
            JsonValue row = JsonValue::array();
            for (std::size_t j = 0; j < m.n; ++j)
                row.push(JsonValue::number(v[i * m.n + j]));
            rows.push(row);
        }
        return rows;
    };
    o.set("transitions", matrix(m.transitions));
    o.set("states", matrix(m.states));
    o.set("edges", matrix(m.edges));
    JsonValue mean = JsonValue::object();
    mean.set("transitions", JsonValue::number(m.meanPairwise(m.transitions)));
    mean.set("states", JsonValue::number(m.meanPairwise(m.states)));
    mean.set("edges", JsonValue::number(m.meanPairwise(m.edges)));
    o.set("mean_pairwise", mean);
    return o;
}

JsonValue netCoverageJson(const Net &net, const CoverageDb &db)
{
    JsonValue o = JsonValue::object();
    o.set("model", JsonValue::string(net.name));
    o.set("threshold", JsonValue::number(db.config().threshold));
    JsonValue places = JsonValue::array();
    for (std::size_t i = 0; i < net.places.size(); ++i) {
        JsonValue p = JsonValue::object();
        p.set("id", JsonValue::string(net.places[i].id));
        p.set("visits", JsonValue::number(static_cast<double>(db.placeVisits(static_cast<PlaceIndex>(i)))));
        places.push(std::move(p));
    }
    o.set("places", std::move(places));
    JsonValue transitions = JsonValue::array();
    for (std::size_t i = 0; i < net.transitions.size(); ++i) {
        const Transition &t = net.transitions[i];
        JsonValue tr = JsonValue::object();
        tr.set("id", JsonValue::string(t.id));
        if (!t.label.empty())
            tr.set("label", JsonValue::string(t.label));
        tr.set("kind", JsonValue::string(kindName(t.kind)));
        tr.set("hits", JsonValue::number(static_cast<double>(db.transitionHits(static_cast<TransitionIndex>(i)))));
        transitions.push(std::move(tr));
    }
    o.set("transitions", std::move(transitions));
    return o;
}

JsonValue coverageJson(const Net &net, const CoverageDb &db, bool elements)
{
    const CoverageSummary s = db.summary();
    JsonValue cov = JsonValue::object();
    const auto pair = [](std::size_t covered, std::size_t total) {
        JsonValue o = JsonValue::object();
        o.set("covered", JsonValue::number(static_cast<double>(covered)));
        o.set("total", JsonValue::number(static_cast<double>(total)));
        return o;
    };
    cov.set("transitions", pair(s.transitionsCovered, s.transitionsTotal));
    cov.set("places", pair(s.placesCovered, s.placesTotal));
    cov.set("states", pair(s.statesCovered, s.statesKnown));
    cov.set("edges", pair(s.edgesCovered, s.edgesKnown));
    // DeepSeek V4.1 Flash: the shape of the graph behind those percentages
    // (v0.2.9, TODO.md item 8): a complete graph or a partial exploration,
    // with its open, incomplete and bound-violating states.
    JsonValue graph = JsonValue::object();
    graph.set("complete", JsonValue::boolean(s.graphComplete));
    graph.set("states_open", JsonValue::number(static_cast<double>(s.statesOpen)));
    graph.set("states_incomplete", JsonValue::number(static_cast<double>(s.statesIncomplete)));
    graph.set("bound_violations", JsonValue::number(static_cast<double>(s.boundViolations)));
    cov.set("graph", std::move(graph));

    JsonValue uncovered = JsonValue::array();
    for (std::size_t t = 0; t < net.transitions.size(); ++t)
        if (db.transitionHits(static_cast<TransitionIndex>(t)) == 0)
            uncovered.push(JsonValue::string(net.transitions[t].id));
    cov.set("uncovered_transitions", uncovered);

    JsonValue errors = JsonValue::array();
    for (std::size_t i = 0; i < net.errorMarkings.size(); ++i) {
        JsonValue e = JsonValue::object();
        e.set("name", JsonValue::string(net.errorMarkings[i].name));
        e.set("hits", JsonValue::number(static_cast<double>(db.errorMarkingHits(i))));
        e.set("target", JsonValue::number(db.errorTarget(i)));
        e.set("dumps", JsonValue::number(static_cast<double>(db.errorMarkingDumps(i))));
        e.set("satisfied", JsonValue::boolean(db.isErrorSatisfied(i)));
        errors.push(e);
    }
    cov.set("error_markings", errors);

    // GLM-5.3-Flash: error transitions. Their visits are the ordinary
    // transition hits; dumps counts the post-mortems taken for them.
    JsonValue errorTransitions = JsonValue::array();
    for (std::size_t t = 0; t < net.transitions.size(); ++t) {
        const Transition &tr = net.transitions[t];
        if (!tr.error)
            continue;
        const auto idx = static_cast<TransitionIndex>(t);
        JsonValue e = JsonValue::object();
        e.set("id", JsonValue::string(tr.id));
        e.set("label", JsonValue::string(tr.label));
        e.set("hits", JsonValue::number(static_cast<double>(db.transitionHits(idx))));
        e.set("dumps", JsonValue::number(static_cast<double>(db.errorTransitionDumps(idx))));
        errorTransitions.push(e);
    }
    cov.set("error_transitions", errorTransitions);

    // GLM-5.3-Flash: milestone transitions. Their visits are the ordinary
    // transition hits; the rank is the deposit multiplier.
    JsonValue milestones = JsonValue::array();
    for (std::size_t t = 0; t < net.transitions.size(); ++t) {
        const Transition &tr = net.transitions[t];
        if (!tr.milestone)
            continue;
        JsonValue m = JsonValue::object();
        m.set("id", JsonValue::string(tr.id));
        m.set("label", JsonValue::string(tr.label));
        m.set("rank", JsonValue::number(static_cast<double>(tr.milestoneRank)));
        m.set("hits", JsonValue::number(static_cast<double>(db.transitionHits(static_cast<TransitionIndex>(t)))));
        milestones.push(m);
    }
    cov.set("milestones", milestones);

    // DeepSeek V4.1 Flash: the per-element view (--coverage-elements, doku section
    // 21). Off by default because a large graph makes this large; on, every
    // known state and edge is listed with its hit counts and runs, so a
    // campaign can be inspected in detail after the fact.
    if (elements) {
        const ReachabilityGraph &rg = db.graph();
        JsonValue states = JsonValue::array();
        for (StateId s = 0; s < rg.numStates(); ++s) {
            const ElementCoverage &c = db.state(s);
            JsonValue j = JsonValue::object();
            j.set("marking", JsonValue::string(formatMarking(net, rg.marking(s))));
            j.set("definite", JsonValue::number(static_cast<double>(c.definite)));
            j.set("ambiguous", JsonValue::number(static_cast<double>(c.ambiguous)));
            j.set("covered", JsonValue::boolean(c.definite >= db.config().threshold));
            if (c.firstRun != kNoRun)
                j.set("first_run", JsonValue::number(static_cast<double>(c.firstRun + 1)));
            if (c.lastRun != kNoRun)
                j.set("last_run", JsonValue::number(static_cast<double>(c.lastRun + 1)));
            states.push(j);
        }
        cov.set("states", states);

        JsonValue edges = JsonValue::array();
        for (StateId s = 0; s < rg.numStates(); ++s) {
            if (!rg.isExpanded(s))
                continue;
            const EdgeRange range = rg.successors(s);
            for (std::size_t i = 0; i < range.size(); ++i) {
                const EdgeId e = rg.firstEdge(s) + static_cast<EdgeId>(i);
                const Edge &ed = rg.edge(e);
                const Transition &tr = net.transitions[ed.transition];
                const ElementCoverage &c = db.edge(e);
                JsonValue j = JsonValue::object();
                j.set("from", JsonValue::string(formatMarking(net, rg.marking(s))));
                j.set("transition", JsonValue::string(tr.id));
                if (!tr.label.empty())
                    j.set("label", JsonValue::string(tr.label));
                j.set("to", JsonValue::string(formatMarking(net, rg.marking(ed.target))));
                j.set("definite", JsonValue::number(static_cast<double>(c.definite)));
                j.set("ambiguous", JsonValue::number(static_cast<double>(c.ambiguous)));
                j.set("covered", JsonValue::boolean(c.definite >= db.config().threshold));
                if (c.firstRun != kNoRun)
                    j.set("first_run", JsonValue::number(static_cast<double>(c.firstRun + 1)));
                if (c.lastRun != kNoRun)
                    j.set("last_run", JsonValue::number(static_cast<double>(c.lastRun + 1)));
                edges.push(j);
            }
        }
        cov.set("edges", edges);
    }
    return cov;
}

JsonValue campaignJson(const Net &net, const Session &session, const CampaignReport &report,
                       bool coverageElements,
                       const std::optional<SessionConfig::ReuseInfo> &reuse,
                       const std::vector<std::string> &notes)
{
    JsonValue o = JsonValue::object();
    o.set("model", JsonValue::string(net.name));
    // DeepSeek V4.1 Flash: the revision the campaign belongs to (doku section
    // 42). Always emitted, empty when the model does not declare one, so the
    // schema does not depend on the model.
    o.set("spec_name", JsonValue::string(net.name));
    o.set("spec_version", JsonValue::string(net.specVersion));
    o.set("sut_version", JsonValue::string(net.sutVersion));
    o.set("complete", JsonValue::boolean(report.complete));
    o.set("stop_reason", JsonValue::string(report.stopReason));
    // DeepSeek V4.1 Flash: the termination class (v0.2.8, TODO.md item 11).
    // A campaign stopped by one of its own usage caps says so beside the
    // complete/incomplete verdict; the stop reason and this reason differ
    // only when a rarer hunt keeps the longer wording.
    if (report.usageCap) {
        o.set("termination", JsonValue::string("usage-cap"));
        o.set("termination_reason", JsonValue::string(report.usageCapReason));
    }
    // DeepSeek V4.1 Flash: the effective testing strategy (doku section 27).
    if (const auto goals = session.config().goalPriority) {
        JsonValue strategy = JsonValue::object();
        strategy.set("goals", JsonValue::string(toString(*goals)));
        strategy.set("errors", JsonValue::string(toString(*session.config().errorPriority)));
        // DeepSeek V4.1 Flash: what the model itself declared (v0.2.5); the
        // effective value is unexplored_attraction below.
        if (net.strategy.frontierDeposit)
            strategy.set("frontier_deposit", JsonValue::number(*net.strategy.frontierDeposit));
        o.set("strategy", strategy);
    }
    // DeepSeek V4.1 Flash: where the pheromone ages, how much each step costs,
    // and the campaign budget. The rates are always emitted (v0.2.4).
    o.set("evaporate_between_runs", JsonValue::boolean(session.config().evaporateBetweenRuns));
    o.set("evaporation_attract", JsonValue::number(session.config().ants.evaporationAttract));
    o.set("evaporation_repel", JsonValue::number(session.config().ants.evaporationRepel));
    o.set("time_budget_ms", JsonValue::number(static_cast<double>(session.config().timeBudget.count())));
    // DeepSeek V4.1 Flash: the rare hunt (doku section 30). Both keys are
    // always emitted so the schema does not depend on the model or the option.
    o.set("hunt_rare", JsonValue::boolean(session.config().huntRare));
    {
        const CoverageDb &db = session.coverage();
        JsonValue rare = JsonValue::array();
        for (std::size_t t = 0; t < net.transitions.size(); ++t) {
            const Transition &tr = net.transitions[t];
            if (!tr.rare)
                continue;
            const auto ti = static_cast<TransitionIndex>(t);
            JsonValue j = JsonValue::object();
            j.set("transition", JsonValue::string(tr.id));
            if (!tr.label.empty())
                j.set("label", JsonValue::string(tr.label));
            j.set("p", JsonValue::number(tr.rare->p));
            j.set("attempts", JsonValue::number(static_cast<double>(tr.rare->attempts)));
            j.set("wait_for_ms", JsonValue::number(static_cast<double>(tr.rare->waitForMs)));
            j.set("seen", JsonValue::boolean(db.transitionHits(ti) > 0));
            j.set("attempts_used", JsonValue::number(static_cast<double>(db.rareAttempts(ti))));
            rare.push(j);
        }
        o.set("rare_transitions", rare);
    }
    // DeepSeek V4.1 Flash: the per-transition local quiescence waits (v0.2.5),
    // always emitted (possibly empty) so the schema does not depend on the
    // model.
    {
        JsonValue waits = JsonValue::array();
        for (const Transition &t : net.transitions) {
            if (t.quiescenceMs == 0)
                continue;
            JsonValue j = JsonValue::object();
            j.set("transition", JsonValue::string(t.id));
            j.set("ms", JsonValue::number(static_cast<double>(t.quiescenceMs)));
            waits.push(std::move(j));
        }
        o.set("transition_quiescence", waits);
    }

    JsonValue warnings = JsonValue::array();
    for (const std::string &w : report.warnings)
        warnings.push(JsonValue::string(w));
    o.set("warnings", warnings);
    // DeepSeek V4.1 Flash: --log-note is not only a campaign-log field; the
    // machine report carries the same notes (v0.2.6, TODO.md item 2).
    JsonValue noteList = JsonValue::array();
    for (const std::string &n : notes)
        noteList.push(JsonValue::string(n));
    o.set("notes", noteList);

    JsonValue runs = JsonValue::array();
    for (const RunReport &r : report.runs) {
        JsonValue j = JsonValue::object();
        j.set("outcome", JsonValue::string(toString(r.outcome)));
        // DeepSeek V4.1 Flash: the run ended at a usage cap (v0.2.8, TODO.md
        // item 11). The outcome stays completed; the detail names the cap.
        if (r.usageCap)
            j.set("termination", JsonValue::string("usage-cap"));
        j.set("detail", JsonValue::string(r.detail));
        // DeepSeek V4.1 Flash: the first error marking or transition the run
        // reached (v0.2.9, TODO.md item 7), or null when it reached none.
        if (r.firstError.kind == ErrorSiteKind::None) {
            j.set("first_error", JsonValue());
        } else {
            JsonValue fe = JsonValue::object();
            fe.set("kind", JsonValue::string(toString(r.firstError.kind)));
            fe.set("name", JsonValue::string(r.firstError.name));
            fe.set("step", JsonValue::number(static_cast<double>(r.firstError.stepIndex)));
            j.set("first_error", std::move(fe));
        }
        // DeepSeek V4.1 Flash: the structured death category (v0.1.5 item 3);
        // always emitted, empty when the run did not die or was not classified.
        j.set("crash_kind", JsonValue::string(r.crashKind));
        j.set("events", JsonValue::number(static_cast<double>(r.events)));
        j.set("inputs", JsonValue::number(static_cast<double>(r.stimuli)));
        j.set("dumps", JsonValue::number(static_cast<double>(r.dumps)));
        j.set("new_states", JsonValue::number(r.newStates));
        j.set("new_edges", JsonValue::number(r.newEdges));
        // DeepSeek V4.1 Flash: fractional milliseconds, so sub-ms runs survive
        // the report (v0.1.2 item 1).
        j.set("duration_ms", JsonValue::number(r.durationMs));
        // DeepSeek V4.1 Flash: this run was cut short by the campaign's budget.
        j.set("budget_reached", JsonValue::boolean(r.budgetReached));
        // GLM-5.3-Flash: the good target marking the run ended in ("" when none;
        // always emitted so the schema does not depend on the model).
        j.set("good_target", JsonValue::string(r.goodTarget));
        JsonValue errs = JsonValue::array();
        for (const std::string &e : r.errorsReached)
            errs.push(JsonValue::string(e));
        j.set("errors_reached", errs);
        // GLM-5.3-Flash: the milestone transitions certainly stepped in this
        // run (mirror of errors_reached).
        JsonValue msts = JsonValue::array();
        for (const std::string &m : r.milestonesReached)
            msts.push(JsonValue::string(m));
        j.set("milestones_reached", msts);
        // DeepSeek V4.1 Flash: the fixed claims this run's spontaneous crash
        // disproved (doku section 46). Always emitted as an array, so the
        // schema does not depend on whether a claim was refuted.
        JsonValue disproved = JsonValue::array();
        for (const FixedDisproof &d : r.fixedDisproved) {
            JsonValue f = JsonValue::object();
            f.set("transition", JsonValue::string(d.transition));
            if (!d.label.empty())
                f.set("label", JsonValue::string(d.label));
            f.set("fixed", JsonValue::boolean(d.plain));
            JsonValue refs = JsonValue::array();
            for (const std::string &reference : d.references)
                refs.push(JsonValue::string(reference));
            f.set("references", std::move(refs));
            disproved.push(std::move(f));
        }
        j.set("fixed_disproved", std::move(disproved));
        // DeepSeek V4.1 Flash: temporal property verdicts (v0.3.7, TODO.md
        // item T17). Always emitted, empty when the model declares none.
        JsonValue props = JsonValue::array();
        for (const TemporalResult &p : r.temporal)
            props.push(temporalResultJson(p));
        j.set("properties", std::move(props));
        runs.push(j);
    }
    o.set("runs", runs);
    o.set("temporal_properties", temporalPropertiesJson(session.coverage()));
    // DeepSeek V4.1 Flash: the two equal-run views. `crash_kinds` groups the
    // spontaneous deaths without a script over `runs`; `coverage_curve` lets
    // a fixed wall-clock budget be separated from coverage per run. Both are
    // always emitted (possibly empty or a single point), so the schema does
    // not depend on the campaign.
    o.set("crash_kinds", crashKindsJson(session.coverage()));
    o.set("coverage_curve", coverageCurveJson(session.coverage()));
    o.set("coverage", coverageJson(net, session.coverage(), coverageElements));
    // DeepSeek V4.1 Flash: the static findings and whether the SUT hit them
    // (v0.2.9, TODO.md item 9).
    o.set("specification_findings", specificationFindingsJson(session));

    // GLM-5.3-Flash: the time criterion. Total wall time, mean run duration,
    // and how many SUT events a second of testing bought. Also per run, as
    // duration_ms above, so different seeds or configurations can be compared
    // by testing efficiency next to their coverage. DeepSeek V4.1 Flash:
    // fractional milliseconds preserve sub-millisecond runs (v0.1.2 item 1).
    {
        double runTotal = 0.0;
        std::size_t events = 0;
        for (const RunReport &r : report.runs) {
            runTotal += r.durationMs;
            events += r.events;
        }
        const double meanRun =
            report.runs.empty() ? 0.0 : runTotal / static_cast<double>(report.runs.size());
        const double wall = report.wallMs;
        JsonValue time = JsonValue::object();
        time.set("wall_ms", JsonValue::number(wall));
        // DeepSeek V4.1 Flash (T5, v0.3.3): process CPU time, user + system.
        time.set("cpu_ms", JsonValue::number(report.cpuMs));
        time.set("mean_run_ms", JsonValue::number(meanRun));
        time.set("events_per_s", JsonValue::number(wall > 0.0 ? static_cast<double>(events) * 1000.0 / wall : 0.0));
        o.set("time", time);
    }
    // DeepSeek V4.1 Flash (T4, v0.3.3): the campaign's marking cap and the
    // fresh markings it counted. Always emitted, so the schema is stable.
    o.set("new_markings", JsonValue::number(static_cast<double>(report.newMarkings)));
    o.set("max_markings", JsonValue::number(static_cast<double>(report.markingLimit)));

    // GLM-5.3-Flash: how much the runs of this session overlap (pairwise
    // Jaccard indices over transitions/states/edges, and their means).
    o.set("overlap", overlapJson(runOverlapMatrix(session.coverage())));

    // GLM-5.3-Flash: which guidance steered the campaign. The ant colony can
    // be switched off (--no-ants / SessionConfig::useAnts = false); its
    // counters say how much it actually walked the model (0 when switched
    // off, so the schema does not depend on the setting).
    o.set("ants", JsonValue::boolean(session.antsEnabled()));
    const pn::AntStats &ants = session.ants().stats();
    o.set("ant_iterations", JsonValue::number(static_cast<double>(ants.iterations)));
    o.set("ant_walks", JsonValue::number(static_cast<double>(ants.ants)));

    // GLM-5.3-Flash: the remaining guidance switches, always emitted so the
    // --json schema does not depend on what was passed on the command line.
    const SessionConfig &cfg = session.config();
    // GLM-5.3-Flash: the seeds, so a campaign can be reproduced from the report.
    o.set("seed", JsonValue::number(static_cast<double>(cfg.selectionSeed)));
    o.set("ant_seed", JsonValue::number(static_cast<double>(cfg.ants.seed)));
    // CoPilot: the colony's trail rule (T0, v0.3.0). Always emitted, so the
    // schema does not depend on the option.
    o.set("ant_algorithm", JsonValue::string(toString(cfg.ants.algorithm)));
    o.set("mmas_tau_min_ratio", JsonValue::number(cfg.ants.mmasTauMinRatio));
    // DeepSeek V4.1 Flash (T2/T3, v0.3.3): the variant's knobs and activity.
    o.set("ant_population", JsonValue::number(static_cast<double>(cfg.ants.pacsPopulation)));
    o.set("gacs_candidates", JsonValue::number(static_cast<double>(cfg.ants.gacsCandidates)));
    o.set("gacs_stagnation", JsonValue::number(static_cast<double>(cfg.ants.gacsStagnation)));
    o.set("gacs_smoothing", JsonValue::number(cfg.ants.gacsSmoothing));
    o.set("lookahead", JsonValue::number(static_cast<double>(cfg.ants.lookaheadSteps)));
    // DeepSeek V4.1 Flash (T12, v0.3.4): Scratch/Persistent parameters and
    // activity, always emitted like the other variant knobs.
    o.set("xi", JsonValue::number(cfg.ants.xi));
    o.set("a0", JsonValue::number(cfg.ants.a0));
    o.set("q0", JsonValue::number(cfg.ants.q0));
    o.set("kappa", JsonValue::number(cfg.ants.kappa));
    o.set("eta", JsonValue::number(cfg.ants.eta));
    o.set("population_replacements", JsonValue::number(static_cast<double>(ants.populationReplacements)));
    o.set("smoothing_events", JsonValue::number(static_cast<double>(ants.smoothingEvents)));
    o.set("lookahead_checks", JsonValue::number(static_cast<double>(ants.lookaheadChecks)));
    o.set("local_updates", JsonValue::number(static_cast<double>(ants.localUpdates)));
    // DeepSeek V4.1 Flash (T9, v0.3.5): Tabu memory parameters and activity,
    // always emitted like the other variant knobs.
    o.set("tabu_tenure", JsonValue::number(static_cast<double>(cfg.ants.tabuTenure)));
    o.set("tabu_penalty", JsonValue::number(cfg.ants.tabuPenalty));
    o.set("tabu_penalties", JsonValue::number(static_cast<double>(ants.tabuPenalties)));
    o.set("tabu_aspirations", JsonValue::number(static_cast<double>(ants.tabuAspirations)));
    // DeepSeek V4.1 Flash (T19, v0.3.8): the ants' temporal predictor switch
    // and its definite-verdict activity, always emitted like the other
    // variant knobs so the schema does not depend on the option.
    o.set("ant_temporal_monitor", JsonValue::boolean(cfg.ants.temporalMonitor));
    o.set("ant_temporal_violations", JsonValue::number(static_cast<double>(ants.temporalViolated)));
    o.set("ant_temporal_satisfactions", JsonValue::number(static_cast<double>(ants.temporalSatisfied)));
    o.set("ant_temporal_caps", JsonValue::number(static_cast<double>(ants.temporalResidualCaps)));
    o.set("deadlock_policy", JsonValue::string(toString(cfg.targets.deadlock)));
    o.set("livelock_policy", JsonValue::string(toString(cfg.targets.livelock)));
    // DeepSeek V4.1 Flash: the suggester's reaction to a satisfied target
    // (doku section 28). Always emitted, so the schema does not depend on it.
    o.set("satisfied_target_policy", JsonValue::string(toString(cfg.suggester.satisfiedTargets)));
    o.set("dump_on_deviation", JsonValue::string(toString(cfg.dumps.onDeviation)));
    o.set("dump_on_quiescence", JsonValue::string(toString(cfg.dumps.onQuiescence)));
    o.set("dump_on_livelock", JsonValue::string(toString(cfg.dumps.onLivelock)));
    o.set("coverage_threshold", JsonValue::number(cfg.coverage.threshold));
    // GLM-5.3-Flash: whether the catastrophe pheromones are priced by the way
    // in (--flat-catastrophe switches that off).
    o.set("catastrophe_time_pricing", JsonValue::boolean(cfg.catastropheTimePricing));
    // GLM-5.3-Flash: the T-suffix layer (doku section 16). The length of the
    // lists, 0 when the layer is off; always emitted so the schema does not
    // depend on the setting.
    o.set("tsuffix", JsonValue::number(static_cast<double>(cfg.ants.tsuffixLength)));
    // DeepSeek V4.1 Flash (T3): the P-tail length, 0 when that layer is off.
    o.set("ptail", JsonValue::number(static_cast<double>(cfg.ants.ptailLength)));
    // DeepSeek V4.1 Flash (T23): the property suffix is opt-in; emit the
    // non-default choice only, so default output stays byte-identical.
    if (cfg.ants.suffixKind != SuffixKind::Trace)
        o.set("suffix_kind", JsonValue::string(toString(cfg.ants.suffixKind)));
    // DeepSeek V4.1 Flash (T24 C.a): emit the opt-in coverage switch only
    // when it is on, so the default report stays byte-identical.
    if (cfg.propertyCoverage)
        o.set("property_coverage", JsonValue::boolean(true));
    // DeepSeek V4.1 Flash (T28): emit the opt-in property-goal switch only
    // when it is on, so the default report stays byte-identical.
    if (cfg.suggester.suggestPropertyGoals)
        o.set("suggest_property_goals", JsonValue::boolean(true));
    // DeepSeek V4.1 Flash: the ants' deposit on an unexplored marking or an
    // uncovered edge (v0.2.3), always emitted so the report says how strongly
    // the campaign was pushed toward the unresolved coverage frontier.
    o.set("unexplored_attraction", JsonValue::number(cfg.ants.depositUnexplored));
    // DeepSeek V4.1 Flash (T2): the same for a still-sought target, so a run
    // with a raised or lowered --target-attraction is reproducible.
    o.set("target_attraction", JsonValue::number(cfg.ants.depositTarget));
    // DeepSeek V4.1 Flash (T2): the watched edge channels. Always emitted
    // (possibly empty), so the schema does not depend on the option.
    o.set("edge_channel_saturation",
          edgeChannelSaturationJson(net, report.saturation));
    // GLM-5.3-Flash: how much of the earlier rounds' pheromone teaching a
    // continued campaign starts with, in percent (doku section 16).
    o.set("restored_pheromones", JsonValue::number(static_cast<double>(cfg.restoredPheromonePercent)));
    // DeepSeek V4.1 Flash: whether the rebuilt teaching aged between restored
    // runs, sparing matured targets and errors (doku section 34).
    o.set("evaporate_restored_pheromones", JsonValue::boolean(cfg.evaporateRestoredPheromones));
    // DeepSeek V4.1 Flash: which pheromone channels a merge rebuilds (doku
    // section 44). Always emitted, so the schema does not depend on the flags.
    o.set("merge_channels", JsonValue::string(cfg.restoreAttract && cfg.restoreRepel
                                                  ? "good-and-bad"
                                                  : cfg.restoreAttract ? "good-only" : "bad-only"));
    // DeepSeek V4.1 Flash: the structured outcome of --reuse-log (v0.2.3).
    // Emitted only when this run reused an older campaign; the console and the
    // campaign note carry the same counts for a human.
    if (reuse) {
        JsonValue reuseJson = JsonValue::object();
        reuseJson.set("log", JsonValue::string(reuse->log));
        reuseJson.set("replayed", JsonValue::number(static_cast<double>(reuse->replayed)));
        reuseJson.set("skipped", JsonValue::number(static_cast<double>(reuse->skipped)));
        reuseJson.set("total", JsonValue::number(static_cast<double>(reuse->total)));
        o.set("reuse", reuseJson);
    }

    // GLM-5.3-Flash: the crash predictions of the model and their reproduction
    // experiments (doku section 17), plus the two knobs so a campaign can be
    // reproduced. Always emitted: an empty array when the model predicts
    // nothing and nothing died, so the schema does not depend on the model.
    o.set("crash_level", JsonValue::number(cfg.coverage.crashLevel));
    o.set("crash_attempts", JsonValue::number(static_cast<double>(cfg.coverage.crashAttempts)));
    JsonValue crashes = JsonValue::array();
    for (const CrashEntry &e : session.coverage().crashEntries()) {
        JsonValue c = JsonValue::object();
        c.set("key", JsonValue::string(e.key));
        c.set("prediction", JsonValue::string(e.prediction ? toString(e.prediction->crashClass) : "implicit"));
        c.set("status", JsonValue::string(toString(e.status)));
        c.set("attempts", JsonValue::number(static_cast<double>(e.stats.attempts)));
        c.set("crashes", JsonValue::number(static_cast<double>(e.stats.crashes)));
        c.set("dumps", JsonValue::number(static_cast<double>(e.dumps)));
        crashes.push(c);
    }
    o.set("crash_predictions", crashes);

    // GLM-5.3-Flash: the command hooks (doku section 18): the bound, plus the
    // executions per run. Always emitted so the schema does not depend on
    // the model or on what ran.
    o.set("hook_timeout", JsonValue::number(static_cast<double>(cfg.hookTimeoutSeconds)));
    // DeepSeek V4.1 Flash: synchronized events (doku section 19): the campaign
    // switch and how many transitions the model marks. Always emitted.
    o.set("sync_events", JsonValue::boolean(cfg.syncEvents));
    std::size_t syncTransitions = 0;
    for (const Transition &t : net.transitions)
        if (t.synchronized)
            ++syncTransitions;
    o.set("sync_transitions", JsonValue::number(static_cast<double>(syncTransitions)));
    JsonValue hookRuns = JsonValue::array();
    for (RunId i = 0; i < session.coverage().numRuns(); ++i) {
        const RunRecord &r = session.coverage().run(i);
        if (r.hookRuns.empty())
            continue;
        JsonValue hr = JsonValue::object();
        hr.set("run", JsonValue::number(static_cast<double>(i + 1)));
        JsonValue hooks = JsonValue::array();
        for (const HookRecord &h : r.hookRuns) {
            JsonValue hobj = JsonValue::object();
            hobj.set("transition", JsonValue::string(h.transition));
            hobj.set("label", JsonValue::string(h.label));
            hobj.set("async", JsonValue::boolean(h.async));
            hobj.set("status", JsonValue::string(h.status));
            if (h.exit != kHookNoExit)
                hobj.set("exit", JsonValue::number(h.exit));
            if (!h.output.empty())
                hobj.set("output", JsonValue::string(h.output));
            hooks.push(hobj);
        }
        hr.set("hooks", hooks);
        hookRuns.push(hr);
    }
    o.set("hook_runs", hookRuns);
    return o;
}


// ---------------------------------------------------------------------------
// DeepSeek V4.1 Flash: inspection views (doku section 21)
// ---------------------------------------------------------------------------

// One step's display name: the transition's label when it has one, else its
// id -- the same rule backtraces use. The log records ids, so the net has to
// say what to print.
static std::string stepName(const Net &net, const std::string &id)
{
    const std::optional<TransitionIndex> t = net.findTransition(id);
    if (!t)
        return id;
    const Transition &tr = net.transitions[*t];
    return tr.label.empty() ? tr.id : tr.label;
}

// DeepSeek V4.1 Flash: the trace view shows the agent's recorded note beside
// the event that produced it (v0.2.6, TODO.md item 2). The log keeps the full
// evidence; only this terminal view is bounded, so a gdb `bt full` cannot
// drown the trace.
static std::string traceNote(const std::string &note)
{
    constexpr std::size_t kMax = 1000;
    if (note.size() <= kMax)
        return note;
    return note.substr(0, kMax) + " [truncated]";
}

static void printTraceNotes(const Console &con, const PersistedRun &run)
{
    for (const SutEvent &e : run.events) {
        if (e.note.empty())
            continue;
        const std::string who = e.label.empty() ? std::string("[") + toString(e.kind) + "]" : e.label;
        const std::string note = traceNote(e.note);
        std::size_t at = 0;
        bool first = true;
        while (at < note.size()) {
            const std::size_t end = note.find('\n', at);
            const std::string line = note.substr(at, end == std::string::npos ? std::string::npos : end - at);
            if (first) {
                con.out << "           " << con.yellow("note") << " " << who << ": " << line << "\n";
                first = false;
            } else {
                con.out << "                " << line << "\n";
            }
            if (end == std::string::npos)
                break;
            at = end + 1;
        }
    }
}

// DeepSeek V4.1 Flash: the trace-to-error view (v0.2.9, TODO.md item 7).
// A run may pass through an error marking or error transition and continue;
// this prints its steps up to that first site, with the site as the last
// element of the chain.
std::string errorSiteText(const FirstError &site)
{
    if (site.kind == ErrorSiteKind::Marking)
        return "marking '" + site.name + "'";
    if (site.kind == ErrorSiteKind::Transition)
        return "transition '" + site.name + "'";
    return "no error";
}

// The chain from the initial marking through the first `count` steps. A
// first-error marker is inserted at the site, so a full trace shows both the
// moment and the continuation.
std::string traceChain(const std::vector<std::string> &steps, const std::string &initial,
                       std::size_t count, const FirstError *site)
{
    std::string chain = initial.empty() ? "?" : initial;
    const std::size_t marker = site && site->kind != ErrorSiteKind::None
                                   ? std::min<std::size_t>(site->stepIndex, steps.size())
                                   : steps.size() + 1;
    for (std::size_t k = 0; k < count; ++k) {
        if (k == marker)
            chain += " > [error: " + errorSiteText(*site) + "]";
        chain += " > " + steps[k];
    }
    if (marker == count && marker <= steps.size() && site && site->kind != ErrorSiteKind::None)
        chain += " > [error: " + errorSiteText(*site) + "]";
    return chain;
}

void printTraces(const Console &con, const Net &net, const std::vector<PersistedRun> &runs, int onlyRun,
                 bool full, bool toError)
{
    if (runs.empty())
        return;
    if (onlyRun > 0 && static_cast<std::size_t>(onlyRun) > runs.size()) {
        con.out << "\n" << con.bold("Traces") << "  the log has " << runs.size() << " run(s), no run " << onlyRun
                << "\n";
        return;
    }
    const std::size_t cap = full ? 0 : 20;  // --trace shows everything
    con.out << "\n" << con.bold(toError ? "Traces to first error" : "Traces") << "  ("
            << (onlyRun > 0 ? "run " + std::to_string(onlyRun) : "the recorded steps of every run")
            << (toError ? ", up to the first error" : "") << ", oldest first)\n";
    for (std::size_t i = 0; i < runs.size(); ++i) {
        if (onlyRun > 0 && i + 1 != static_cast<std::size_t>(onlyRun))
            continue;
        const PersistedRun &r = runs[i];
        std::vector<std::string> steps;
        if (!r.transitions.empty()) {
            for (const std::string &id : r.transitions)
                steps.push_back(stepName(net, id));
        } else {
            // An event run records its live events instead of a path.
            for (const SutEvent &e : r.events)
                steps.push_back(e.label.empty() ? "[" + std::string(toString(e.kind)) + "]" : e.label);
        }

        const bool elided = cap > 0 && steps.size() > cap;
        const std::size_t first = elided ? steps.size() - cap : 0;
        const bool hasSite = r.firstError.kind != ErrorSiteKind::None;
        // DeepSeek V4.1 Flash: the trace-to-error view cuts at the site
        // (v0.2.9, TODO.md item 7). A run without an error is shown whole;
        // a full ordinary trace inserts the site between its steps.
        const std::size_t shown =
            toError && hasSite ? std::min<std::size_t>(r.firstError.stepIndex, steps.size())
                               : steps.size();
        std::string chain;
        if (toError && hasSite) {
            chain = traceChain(steps, r.initialMarking, shown, &r.firstError);
        } else {
            chain = r.initialMarking.empty() ? "?" : r.initialMarking;
            if (elided)
                chain += " > ...";
            if (full && hasSite) {
                chain = traceChain(steps, r.initialMarking, steps.size(), &r.firstError);
            } else {
                for (std::size_t k = first; k < steps.size(); ++k)
                    chain += " > " + steps[k];
                if (hasSite)
                    chain += "  [first error at step " + std::to_string(r.firstError.stepIndex)
                             + ": " + errorSiteText(r.firstError) + "]";
            }
        }
        if (full && !r.detail.empty())
            chain += "  (" + truncate(r.detail, 60) + ")";

        // DeepSeek V4.1 Flash: a capped run is shown as stopped here too
        // (v0.2.8, TODO.md item 11); the detail follows in the full view.
        const std::string word = r.usageCap ? "stopped" : toString(r.outcome);
        con.out << "  run " << padRight(std::to_string(i + 1), 4) << padRight(word, 14)
                << chain;
        if (elided)
            con.out << "  [" << steps.size() << " steps]";
        con.out << "\n";
        if (full)
            printTraceNotes(con, r);
    }
}

// DeepSeek V4.1 Flash (T2, v0.3.1): the watched edge channels. A cap is a
// dead end for the channel: once attract or repel sits at tauMax, another
// deposit cannot make it any stronger, which is exactly the conflict the
// option exists to expose. `both` counts an edge where both channels have
// reached the cap at some point, so a sought target and a catastrophe fought
// over the same edge.
void printEdgeChannelSaturation(const Console &con, const Net &net,
                                const std::vector<AntColony::SaturationRow> &rows)
{
    if (rows.empty())
        return;
    con.out << "\n" << con.bold("Edge-channel saturation") << "\n";
    for (const AntColony::SaturationRow &row : rows) {
        const std::string name =
            row.transition < net.transitions.size() ? net.transitions[row.transition].id
                                                    : std::string("?");
        con.out << "  " << padRight(name, 22) << row.edges << " edge(s), attract capped "
                << row.attractCapped << ", repel capped " << row.repelCapped << ", both "
                << row.bothCapped << "; max attract " << row.maxAttract << ", max repel "
                << row.maxRepel << "\n";
    }
}

JsonValue edgeChannelSaturationJson(const Net &net,
                                    const std::vector<AntColony::SaturationRow> &rows)
{
    JsonValue out = JsonValue::array();
    for (const AntColony::SaturationRow &row : rows) {
        JsonValue j = JsonValue::object();
        const bool known = row.transition < net.transitions.size();
        j.set("transition", JsonValue::string(known ? net.transitions[row.transition].id
                                                    : std::string()));
        if (known && !net.transitions[row.transition].label.empty())
            j.set("label", JsonValue::string(net.transitions[row.transition].label));
        j.set("edges", JsonValue::number(static_cast<double>(row.edges)));
        j.set("attract_capped", JsonValue::number(static_cast<double>(row.attractCapped)));
        j.set("repel_capped", JsonValue::number(static_cast<double>(row.repelCapped)));
        j.set("both_capped", JsonValue::number(static_cast<double>(row.bothCapped)));
        j.set("max_attract", JsonValue::number(row.maxAttract));
        j.set("max_repel", JsonValue::number(row.maxRepel));
        out.push(std::move(j));
    }
    return out;
}

JsonValue pheromoneJson(const Net &net, const Session &session)
{
    const ReachabilityGraph &rg = session.graph();
    const AntColony &ants = session.ants();
    JsonValue o = JsonValue::object();
    o.set("model", JsonValue::string(net.name));
    o.set("algorithm", JsonValue::string(toString(ants.algorithm())));
    o.set("tsuffix", JsonValue::number(static_cast<double>(ants.tsuffixLength())));
    o.set("ptail", JsonValue::number(static_cast<double>(ants.ptailLength())));
    o.set("tau_max", JsonValue::number(ants.tauMax()));
    o.set("tau_min", JsonValue::number(boundedTrail(ants.algorithm()) ? ants.tauMin() : 0.0));
    // DeepSeek V4.1 Flash (T12, v0.3.4): the Scratch/Persistent knobs travel
    // with the pheromone dump too, so a stored campaign names its rule fully.
    const AntConfig &antsCfg = session.config().ants;
    o.set("xi", JsonValue::number(antsCfg.xi));
    o.set("a0", JsonValue::number(antsCfg.a0));
    o.set("q0", JsonValue::number(antsCfg.q0));
    o.set("kappa", JsonValue::number(antsCfg.kappa));
    o.set("eta", JsonValue::number(antsCfg.eta));
    // DeepSeek V4.1 Flash (T9, v0.3.5): the Tabu memory knobs travel with
    // the pheromone dump as well.
    o.set("tabu_tenure", JsonValue::number(static_cast<double>(antsCfg.tabuTenure)));
    o.set("tabu_penalty", JsonValue::number(antsCfg.tabuPenalty));
    if (antsCfg.suffixKind != SuffixKind::Trace)
        o.set("suffix_kind", JsonValue::string(toString(antsCfg.suffixKind)));
    if (antsCfg.propertyCoverage)
        o.set("property_coverage", JsonValue::boolean(true));
    o.set("ant_temporal_monitor", JsonValue::boolean(antsCfg.temporalMonitor));
    o.set("iterations", JsonValue::number(static_cast<double>(ants.stats().iterations)));
    o.set("ant_walks", JsonValue::number(static_cast<double>(ants.stats().ants)));

    JsonValue edges = JsonValue::array();
    for (StateId s = 0; s < rg.numStates(); ++s) {
        if (!rg.isExpanded(s))
            continue;
        const EdgeRange range = rg.successors(s);
        for (std::size_t i = 0; i < range.size(); ++i) {
            const EdgeId e = rg.firstEdge(s) + static_cast<EdgeId>(i);
            const Edge &ed = rg.edge(e);
            const Transition &tr = net.transitions[ed.transition];
            JsonValue j = JsonValue::object();
            j.set("from", JsonValue::string(formatMarking(net, rg.marking(s))));
            j.set("transition", JsonValue::string(tr.id));
            if (!tr.label.empty())
                j.set("label", JsonValue::string(tr.label));
            j.set("to", JsonValue::string(formatMarking(net, rg.marking(ed.target))));
            j.set("attract", JsonValue::number(ants.attract(e)));
            j.set("repel", JsonValue::number(ants.repel(e)));
            j.set("region", JsonValue::number(ants.region(e)));
            edges.push(j);
        }
    }
    o.set("edges", edges);

    JsonValue pairs = JsonValue::array();
    for (const AntColony::PairEntry &p : ants.pairEntries()) {
        JsonValue j = JsonValue::object();
        j.set("state", JsonValue::string(formatMarking(net, rg.marking(p.state))));
        if (p.kind == SuffixKind::Property) {
            // DeepSeek V4.1 Flash (T23): a property row names its kind and
            // normalized stable residual tuple; no trace suffix fields.
            j.set("kind", JsonValue::string("property"));
            JsonValue residuals = JsonValue::array();
            for (const TemporalResidualEntry &entry : p.residuals) {
                JsonValue r = JsonValue::object();
                r.set("property_index",
                      JsonValue::number(static_cast<double>(entry.propertyIndex)));
                r.set("id", JsonValue::string(entry.id));
                residuals.push(std::move(r));
            }
            j.set("residuals", residuals);
        } else {
            JsonValue list = JsonValue::array();
            j.set("length", JsonValue::number(static_cast<double>(p.length)));
            for (std::size_t k = 0; k < p.length && k < kMaxTSuffix; ++k)
                list.push(JsonValue::number(static_cast<double>(p.tsuffix[k])));
            j.set("tsuffix", list);
        }
        j.set("attract", JsonValue::number(p.attract));
        j.set("repel", JsonValue::number(p.repel));
        pairs.push(j);
    }
    o.set("pairs", pairs);
    return o;
}

}  // namespace cli
