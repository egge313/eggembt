// DeepSeek V4.1 Flash: comparison of two specification versions. See
// NetDiff.h.
#include "model/NetDiff.h"

#include "model/Fingerprint.h"

#include <algorithm>
#include <map>
#include <sstream>
#include <utility>

namespace pn {

namespace {

std::string join(const std::vector<std::string> &parts, const char *sep)
{
    std::string out;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i)
            out += sep;
        out += parts[i];
    }
    return out;
}

std::string quoted(const std::string &text)
{
    return "\"" + text + "\"";
}

const char *kindName(TransitionKind kind)
{
    switch (kind) {
    case TransitionKind::Controllable: return "controllable";
    case TransitionKind::Observable:   return "observable";
    case TransitionKind::Internal:     return "internal";
    }
    return "internal";
}

const char *dumpName(DumpMode mode)
{
    switch (mode) {
    case DumpMode::None:     return "none";
    case DumpMode::Snapshot: return "snapshot";
    case DumpMode::Crash:    return "crash";
    }
    return "none";
}

std::string optionalUInt(const std::optional<std::uint32_t> &value)
{
    return value ? std::to_string(*value) : std::string("unset");
}

std::string tokensText(const Net &net, const SparseMarking &marking)
{
    if (marking.empty())
        return "(empty)";
    std::vector<std::string> parts;
    for (const TokenEntry &e : marking)
        parts.push_back(net.places[e.place].id + ":" + std::to_string(e.tokens));
    std::sort(parts.begin(), parts.end());
    return join(parts, ", ");
}

std::string crashText(const std::optional<CrashPrediction> &crash)
{
    if (!crash)
        return "none";
    std::vector<std::string> parts;
    parts.push_back(std::string("class ") + toString(crash->crashClass));
    if (crash->p)
        parts.push_back("p " + std::to_string(*crash->p));
    if (crash->attempts)
        parts.push_back("attempts " + std::to_string(*crash->attempts));
    parts.push_back(std::string("dump ") + dumpName(crash->crashDump));
    if (crash->crashDump != DumpMode::None)
        parts.push_back("max dumps " + std::to_string(crash->maxDumps));
    return join(parts, ", ");
}

std::string commandText(const Net &net, const std::optional<CommandHook> &command)
{
    if (!command)
        return "none";
    std::vector<std::string> parts;
    parts.push_back(quoted(command->run));
    parts.push_back(toString(command->mode));
    parts.push_back(command->times ? "times " + std::to_string(*command->times) : "unlimited");
    if (command->when != kNoPlace)
        parts.push_back("when " + net.places[command->when].id);
    return join(parts, ", ");
}

std::string rareText(const std::optional<RareSpec> &rare)
{
    if (!rare)
        return "none";
    std::ostringstream out;
    out << "p " << rare->p << ", attempts " << rare->attempts << ", wait-for " << rare->waitForMs << " ms";
    return out.str();
}

std::string fixedTextOf(const std::optional<FixedClaim> &claim)
{
    return claim ? fixedText(*claim) : std::string("none");
}

// DeepSeek V4.1 Flash: the crash/fixed swap is the one annotation change
// that forbids a pheromone merge (doku section 46). It is a swap only when
// BOTH labels change and each side names one of the two: a crash prediction
// removed without a fixed claim, or a fixed claim removed without a crash
// prediction, is an ordinary edit.
bool crashFixedSwap(const Transition &a, const Transition &b)
{
    const bool oldCrash = a.crashPrediction.has_value();
    const bool newCrash = b.crashPrediction.has_value();
    const bool oldFixed = a.fixed.has_value();
    const bool newFixed = b.fixed.has_value();
    return oldCrash != newCrash && oldFixed != newFixed
           && (oldCrash || oldFixed) && (newCrash || newFixed);
}

std::string crashFixedSwapText(const Transition &a, const Transition &b)
{
    if (a.crashPrediction && b.fixed)
        return "crash \"" + crashText(a.crashPrediction) + "\" -> fixed \"" + fixedText(*b.fixed) + "\"";
    return "fixed \"" + fixedTextOf(a.fixed) + "\" -> crash \"" + crashText(b.crashPrediction) + "\"";
}

// DeepSeek V4.1 Flash: an arc's review declaration is part of the compared
// side (v0.2.9, TODO.md item 11): otherwise a mark-only edit would be
// invisible, and an arc that was unchanged but declared modified could not be
// checked.
struct CanonicalArc {
    std::string place;
    TokenCount weight = 0;
    ChangeMark mark = ChangeMark::None;
    bool operator<(const CanonicalArc &other) const
    {
        if (place != other.place)
            return place < other.place;
        if (weight != other.weight)
            return weight < other.weight;
        return static_cast<int>(mark) < static_cast<int>(other.mark);
    }
    bool operator==(const CanonicalArc &other) const
    {
        return place == other.place && weight == other.weight && mark == other.mark;
    }
};

std::vector<CanonicalArc> canonicalArcs(const Net &net, const std::vector<WeightedArc> &arcs)
{
    std::vector<CanonicalArc> out;
    out.reserve(arcs.size());
    for (const WeightedArc &a : arcs)
        out.push_back({net.places[a.place].id, a.weight, a.changeMark});
    std::sort(out.begin(), out.end());
    return out;
}

std::string arcsText(const Net &net, const std::vector<WeightedArc> &arcs)
{
    if (arcs.empty())
        return "-";
    std::vector<std::string> parts;
    for (const WeightedArc &a : arcs) {
        std::string text = net.places[a.place].id + "*" + std::to_string(a.weight);
        if (a.changeMark != ChangeMark::None)
            text += std::string(" (") + toString(a.changeMark) + ")";
        parts.push_back(std::move(text));
    }
    std::sort(parts.begin(), parts.end());
    return join(parts, ", ");
}

// A declaration is checked against the changes the comparison found. The
// "annotation" field is the declaration itself, not evidence of a change.
bool substantivelyChanged(const std::vector<NetChangeField> &fields)
{
    return std::any_of(fields.begin(), fields.end(),
                       [](const NetChangeField &f) { return f.field != "annotation"; });
}

void validateDeclaration(NetDiff &diff, const std::string &element, ChangeMark mark,
                         bool existsInOld, bool changed)
{
    if (!existsInOld) {
        if (mark != ChangeMark::Added) {
            diff.annotationIssues.push_back(
                {element, mark == ChangeMark::Modified
                              ? "new but declared modified; use added"
                              : "new but not declared added"});
        }
        return;
    }
    if (mark == ChangeMark::Added)
        diff.annotationIssues.push_back({element, "declared added but also exists in OLD"});
    else if (mark == ChangeMark::Modified && !changed)
        diff.annotationIssues.push_back(
            {element, "declared modified but no change found"});
    else if (mark == ChangeMark::None && changed)
        diff.annotationIssues.push_back({element, "changed but not declared modified"});
}

bool usesDeclarations(const Net &net)
{
    for (const Place &p : net.places)
        if (p.changeMark != ChangeMark::None)
            return true;
    for (const Transition &t : net.transitions) {
        if (t.changeMark != ChangeMark::None)
            return true;
        for (const std::vector<WeightedArc> *arcs : {&t.pre, &t.post, &t.inhibit})
            for (const WeightedArc &a : *arcs)
                if (a.changeMark != ChangeMark::None)
                    return true;
    }
    for (const std::vector<NamedMarking> *markings :
         {&net.initialMarkings, &net.targetMarkings, &net.errorMarkings})
        for (const NamedMarking &m : *markings)
            if (m.changeMark != ChangeMark::None)
                return true;
    return false;
}

// DeepSeek V4.1 Flash: every compared aspect is added in both forms -- the
// human sentence and the field pair the JSON writer emits (v0.2.8).
void addField(std::vector<std::string> &details, std::vector<NetChangeField> &fields,
              const std::string &field, const std::string &from, const std::string &to)
{
    details.push_back(field + " " + from + " -> " + to);
    fields.push_back({field, from, to});
}

std::string boolText(bool value)
{
    return value ? "true" : "false";
}

void compareTransition(const Net &oldNet, const Net &newNet, const Transition &a, const Transition &b,
                       std::vector<std::string> &details, std::vector<NetChangeField> &fields)
{
    // DeepSeek V4.1 Flash: the "added"/"modified" declaration is metadata,
    // but a change of it is still a difference (doku section 49).
    if (a.changeMark != b.changeMark)
        addField(details, fields, "annotation", toString(a.changeMark), toString(b.changeMark));
    if (a.kind != b.kind)
        addField(details, fields, "kind", kindName(a.kind), kindName(b.kind));
    if (a.label != b.label)
        addField(details, fields, "label", quoted(a.label), quoted(b.label));
    if (a.traced != b.traced)
        addField(details, fields, "traced", boolText(a.traced), boolText(b.traced));
    if (a.synchronized != b.synchronized)
        addField(details, fields, "synchronized", boolText(a.synchronized), boolText(b.synchronized));
    if (a.unpredictable != b.unpredictable)
        addField(details, fields, "unpredictable", boolText(a.unpredictable), boolText(b.unpredictable));
    // DeepSeek V4.1 Flash: the local quiescence wait is a tuning difference,
    // not a structural one (v0.2.5).
    if (a.quiescenceMs != b.quiescenceMs) {
        const auto wait = [](std::uint32_t ms) {
            return ms == 0 ? std::string("global") : std::to_string(ms) + " ms";
        };
        addField(details, fields, "quiescence", wait(a.quiescenceMs), wait(b.quiescenceMs));
    }
    if (a.pheromoneRole != b.pheromoneRole)
        addField(details, fields, "pheromone role", toString(a.pheromoneRole), toString(b.pheromoneRole));
    if (a.error != b.error)
        addField(details, fields, "error", boolText(a.error), boolText(b.error));
    if (a.crashDump != b.crashDump)
        addField(details, fields, "crash dump", dumpName(a.crashDump), dumpName(b.crashDump));
    if (a.maxDumps != b.maxDumps)
        addField(details, fields, "max dumps", std::to_string(a.maxDumps), std::to_string(b.maxDumps));
    if (a.milestone != b.milestone)
        addField(details, fields, "milestone", boolText(a.milestone), boolText(b.milestone));
    if (a.milestoneRank != b.milestoneRank)
        addField(details, fields, "milestone rank", std::to_string(a.milestoneRank),
                 std::to_string(b.milestoneRank));
    if (crashText(a.crashPrediction) != crashText(b.crashPrediction))
        addField(details, fields, "crash prediction", crashText(a.crashPrediction),
                 crashText(b.crashPrediction));
    if ((a.fixed ? fixedText(*a.fixed) : std::string("none"))
        != (b.fixed ? fixedText(*b.fixed) : std::string("none")))
        addField(details, fields, "fixed", a.fixed ? fixedText(*a.fixed) : std::string("none"),
                 b.fixed ? fixedText(*b.fixed) : std::string("none"));
    if (commandText(oldNet, a.command) != commandText(newNet, b.command))
        addField(details, fields, "command", commandText(oldNet, a.command), commandText(newNet, b.command));
    if (rareText(a.rare) != rareText(b.rare))
        addField(details, fields, "rare", rareText(a.rare), rareText(b.rare));

    if (canonicalArcs(oldNet, a.pre) != canonicalArcs(newNet, b.pre))
        addField(details, fields, "pre", arcsText(oldNet, a.pre), arcsText(newNet, b.pre));
    if (canonicalArcs(oldNet, a.post) != canonicalArcs(newNet, b.post))
        addField(details, fields, "post", arcsText(oldNet, a.post), arcsText(newNet, b.post));
    if (canonicalArcs(oldNet, a.inhibit) != canonicalArcs(newNet, b.inhibit))
        addField(details, fields, "inhibit", arcsText(oldNet, a.inhibit), arcsText(newNet, b.inhibit));
}

void compareMarking(const Net &oldNet, const Net &newNet, const NamedMarking &a, const NamedMarking &b,
                    bool errorMarking, bool targetMarking, std::vector<std::string> &details,
                    std::vector<NetChangeField> &fields)
{
    if (a.changeMark != b.changeMark)
        addField(details, fields, "annotation", toString(a.changeMark), toString(b.changeMark));
    if (tokensText(oldNet, a.tokens) != tokensText(newNet, b.tokens))
        addField(details, fields, "tokens", tokensText(oldNet, a.tokens), tokensText(newNet, b.tokens));
    if (errorMarking || targetMarking) {
        if (a.match != b.match)
            addField(details, fields, "match", toString(a.match), toString(b.match));
    }
    if (targetMarking && a.intentional != b.intentional)
        addField(details, fields, "intentional", boolText(a.intentional), boolText(b.intentional));
    if (errorMarking) {
        if (a.policy != b.policy)
            addField(details, fields, "policy", toString(a.policy), toString(b.policy));
        if (a.targetHits != b.targetHits)
            addField(details, fields, "target hits", optionalUInt(a.targetHits), optionalUInt(b.targetHits));
        if (a.crashDump != b.crashDump)
            addField(details, fields, "crash dump", dumpName(a.crashDump), dumpName(b.crashDump));
        if (a.maxDumps != b.maxDumps)
            addField(details, fields, "max dumps", std::to_string(a.maxDumps), std::to_string(b.maxDumps));
    }
    if (crashText(a.crash) != crashText(b.crash))
        addField(details, fields, "crash prediction", crashText(a.crash), crashText(b.crash));
}

std::map<std::string, const Place *> placesById(const std::vector<Place> &places)
{
    std::map<std::string, const Place *> out;
    for (const Place &place : places)
        out[place.id] = &place;
    return out;
}

std::map<std::string, const Transition *> transitionsById(const std::vector<Transition> &transitions)
{
    std::map<std::string, const Transition *> out;
    for (const Transition &transition : transitions)
        out[transition.id] = &transition;
    return out;
}

std::map<std::string, const NamedMarking *> markingsByName(const std::vector<NamedMarking> &markings)
{
    std::map<std::string, const NamedMarking *> out;
    for (const NamedMarking &marking : markings)
        out[marking.name] = &marking;
    return out;
}

void compareMarkingList(const Net &oldNet, const Net &newNet, const std::vector<NamedMarking> &oldList,
                        const std::vector<NamedMarking> &newList, bool errorMarking, bool targetMarking,
                        const char *role, std::vector<NetChange> &changes)
{
    const auto before = markingsByName(oldList);
    const auto after = markingsByName(newList);
    for (const auto &entry : before) {
        const auto it = after.find(entry.first);
        if (it == after.end()) {
            std::string detail = std::string(role) + "; was " + tokensText(oldNet, entry.second->tokens);
            if (entry.second->changeMark != ChangeMark::None)
                detail += std::string("; declared ") + toString(entry.second->changeMark);
            changes.push_back({NetChange::Kind::MarkingRemoved, entry.first, detail, {}});
            continue;
        }
        std::vector<std::string> details;
        std::vector<NetChangeField> fields;
        compareMarking(oldNet, newNet, *entry.second, *it->second, errorMarking, targetMarking, details,
                       fields);
        if (!details.empty())
            changes.push_back({NetChange::Kind::MarkingChanged, entry.first,
                               std::string(role) + "; " + join(details, "; "), std::move(fields)});
    }
    for (const auto &entry : after) {
        if (before.find(entry.first) == before.end()) {
            std::string detail = std::string(role) + "; " + tokensText(newNet, entry.second->tokens);
            if (entry.second->changeMark != ChangeMark::None)
                detail += std::string("; declared ") + toString(entry.second->changeMark);
            changes.push_back({NetChange::Kind::MarkingAdded, entry.first, detail, {}});
        }
    }
}

}  // namespace

const char *toString(NetChange::Kind kind)
{
    switch (kind) {
    case NetChange::Kind::PlaceAdded:        return "place_added";
    case NetChange::Kind::PlaceRemoved:      return "place_removed";
    case NetChange::Kind::PlaceChanged:      return "place_changed";
    case NetChange::Kind::TransitionAdded:   return "transition_added";
    case NetChange::Kind::TransitionRemoved: return "transition_removed";
    case NetChange::Kind::TransitionChanged: return "transition_changed";
    case NetChange::Kind::MarkingAdded:      return "marking_added";
    case NetChange::Kind::MarkingRemoved:    return "marking_removed";
    case NetChange::Kind::MarkingChanged:    return "marking_changed";
    case NetChange::Kind::StrategyChanged:   return "strategy_changed";
    case NetChange::Kind::MetadataChanged:   return "metadata_changed";
    case NetChange::Kind::CrashFixedSwap:    return "crash_fixed_swap";
    }
    return "metadata_changed";
}

std::size_t NetDiff::count(NetChange::Kind kind) const
{
    std::size_t n = 0;
    for (const NetChange &change : changes)
        if (change.kind == kind)
            ++n;
    return n;
}

NetDiff diffNets(const Net &oldNet, const Net &newNet)
{
    NetDiff diff;
    diff.oldName = oldNet.name;
    diff.newName = newNet.name;
    diff.oldSpecVersion = oldNet.specVersion;
    diff.newSpecVersion = newNet.specVersion;
    diff.oldSutVersion = oldNet.sutVersion;
    diff.newSutVersion = newNet.sutVersion;
    diff.oldFingerprint = graphFingerprint(oldNet);
    diff.newFingerprint = graphFingerprint(newNet);

    // --- places -------------------------------------------------------------------------------
    const auto oldPlaces = placesById(oldNet.places);
    const auto newPlaces = placesById(newNet.places);
    for (const auto &entry : oldPlaces) {
        const auto it = newPlaces.find(entry.first);
        if (it == newPlaces.end()) {
            diff.changes.push_back({NetChange::Kind::PlaceRemoved, entry.first, "", {}});
            continue;
        }
        const std::optional<TokenCount> &a = entry.second->bound;
        const std::optional<TokenCount> &b = it->second->bound;
        std::vector<std::string> details;
        std::vector<NetChangeField> fields;
        if (a != b) {
            const std::string from = a ? std::to_string(*a) : "unbounded";
            const std::string to = b ? std::to_string(*b) : "unbounded";
            addField(details, fields, "bound", from, to);
        }
        if (entry.second->changeMark != it->second->changeMark)
            addField(details, fields, "annotation", toString(entry.second->changeMark),
                     toString(it->second->changeMark));
        if (!details.empty())
            diff.changes.push_back({NetChange::Kind::PlaceChanged, entry.first, join(details, "; "),
                                    std::move(fields)});
    }
    for (const auto &entry : newPlaces) {
        if (oldPlaces.find(entry.first) == oldPlaces.end()) {
            std::string detail;
            if (entry.second->changeMark != ChangeMark::None)
                detail = std::string("declared ") + toString(entry.second->changeMark);
            diff.changes.push_back({NetChange::Kind::PlaceAdded, entry.first, detail, {}});
        }
    }

    // --- transitions --------------------------------------------------------------------------
    const auto oldTransitions = transitionsById(oldNet.transitions);
    const auto newTransitions = transitionsById(newNet.transitions);
    for (const auto &entry : oldTransitions) {
        const auto it = newTransitions.find(entry.first);
        if (it == newTransitions.end()) {
            std::string detail = kindName(entry.second->kind);
            if (entry.second->changeMark != ChangeMark::None)
                detail += std::string(", declared ") + toString(entry.second->changeMark);
            diff.changes.push_back({NetChange::Kind::TransitionRemoved, entry.first, detail, {}});
            continue;
        }
        std::vector<std::string> details;
        std::vector<NetChangeField> fields;
        compareTransition(oldNet, newNet, *entry.second, *it->second, details, fields);
        if (crashFixedSwap(*entry.second, *it->second)) {
            // State the swap once, as its own kind; the generic crash/fixed
            // detail strings would only repeat it. The structured fields keep
            // both sides, so a script can see what became what.
            details.erase(std::remove_if(details.begin(), details.end(),
                                         [](const std::string &d) {
                                             return d.rfind("crash prediction ", 0) == 0
                                                    || d.rfind("fixed ", 0) == 0;
                                         }),
                          details.end());
            fields.erase(std::remove_if(fields.begin(), fields.end(),
                                        [](const NetChangeField &f) {
                                            return f.field == "crash prediction" || f.field == "fixed";
                                        }),
                         fields.end());
            const Transition &a = *entry.second;
            const Transition &b = *it->second;
            // The swap change owns the two sides; the remaining fields stay
            // with the ordinary TransitionChanged change, so neither repeats
            // the other's pairs.
            std::vector<NetChangeField> swapFields;
            swapFields.push_back({"crash prediction",
                                  a.crashPrediction ? crashText(a.crashPrediction) : std::string("none"),
                                  b.crashPrediction ? crashText(b.crashPrediction) : std::string("none")});
            swapFields.push_back({"fixed", a.fixed ? fixedText(*a.fixed) : std::string("none"),
                                  b.fixed ? fixedText(*b.fixed) : std::string("none")});
            diff.changes.push_back({NetChange::Kind::CrashFixedSwap, entry.first,
                                    crashFixedSwapText(a, b), std::move(swapFields)});
        }
        if (!details.empty())
            diff.changes.push_back({NetChange::Kind::TransitionChanged, entry.first, join(details, "; "),
                                    std::move(fields)});
    }
    for (const auto &entry : newTransitions) {
        if (oldTransitions.find(entry.first) == oldTransitions.end()) {
            const Transition &t = *entry.second;
            std::string detail = kindName(t.kind);
            if (!t.label.empty())
                detail += " " + quoted(t.label);
            if (t.changeMark != ChangeMark::None)
                detail += std::string(", declared ") + toString(t.changeMark);
            diff.changes.push_back({NetChange::Kind::TransitionAdded, entry.first, detail, {}});
        }
    }

    // --- markings -----------------------------------------------------------------------------
    compareMarkingList(oldNet, newNet, oldNet.initialMarkings, newNet.initialMarkings, false, false, "initial",
                       diff.changes);
    compareMarkingList(oldNet, newNet, oldNet.targetMarkings, newNet.targetMarkings, false, true, "target",
                       diff.changes);
    compareMarkingList(oldNet, newNet, oldNet.errorMarkings, newNet.errorMarkings, true, false, "error",
                       diff.changes);

    // --- strategy and metadata ----------------------------------------------------------------
    if (oldNet.strategy.goals != newNet.strategy.goals || oldNet.strategy.errors != newNet.strategy.errors
        || oldNet.strategy.frontierDeposit != newNet.strategy.frontierDeposit) {
        const auto deposit = [](const std::optional<double> &value) {
            if (!value)
                return std::string("default");
            std::ostringstream text;
            text << *value;
            return text.str();
        };
        std::vector<std::string> details;
        std::vector<NetChangeField> fields;
        if (oldNet.strategy.goals != newNet.strategy.goals)
            addField(details, fields, "goals", toString(oldNet.strategy.goals),
                     toString(newNet.strategy.goals));
        if (oldNet.strategy.errors != newNet.strategy.errors)
            addField(details, fields, "errors", toString(oldNet.strategy.errors),
                     toString(newNet.strategy.errors));
        if (oldNet.strategy.frontierDeposit != newNet.strategy.frontierDeposit)
            addField(details, fields, "frontier deposit", deposit(oldNet.strategy.frontierDeposit),
                     deposit(newNet.strategy.frontierDeposit));
        diff.changes.push_back({NetChange::Kind::StrategyChanged, "strategy", join(details, "; "),
                                std::move(fields)});
    }
    const auto metadata = [&](const char *key, const std::string &a, const std::string &b) {
        if (a != b) {
            std::vector<std::string> details;
            std::vector<NetChangeField> fields;
            addField(details, fields, key, quoted(a), quoted(b));
            diff.changes.push_back({NetChange::Kind::MetadataChanged, key, join(details, "; "),
                                    std::move(fields)});
        }
    };
    metadata("name", oldNet.name, newNet.name);
    metadata("spec_version", oldNet.specVersion, newNet.specVersion);
    metadata("sut_version", oldNet.sutVersion, newNet.sutVersion);
    metadata("log_file", oldNet.logFile, newNet.logFile);

    // --- declaration validation (v0.2.9, TODO.md item 11) -------------------------------------
    // When the new specification uses review declarations at all, check every
    // element: a declared "modified" must have a change, a changed element
    // must say so, a new element must say "added", and an existing element
    // must not claim to be added. Without any declaration the diff stays
    // quiet, so the check does not demand metadata from old specifications.
    if (usesDeclarations(newNet)) {
        const auto placeName = [](const std::string &id) { return "place " + id; };
        const auto transitionName = [](const std::string &id) { return "transition " + id; };
        for (const auto &entry : newPlaces) {
            const auto old = oldPlaces.find(entry.first);
            const bool exists = old != oldPlaces.end();
            const bool changed = exists && old->second->bound != entry.second->bound;
            validateDeclaration(diff, placeName(entry.first), entry.second->changeMark, exists, changed);
        }
        for (const auto &entry : newTransitions) {
            const auto old = oldTransitions.find(entry.first);
            const bool exists = old != oldTransitions.end();
            bool changed = false;
            if (exists) {
                std::vector<std::string> details;
                std::vector<NetChangeField> fields;
                compareTransition(oldNet, newNet, *old->second, *entry.second, details, fields);
                changed = substantivelyChanged(fields);
            }
            validateDeclaration(diff, transitionName(entry.first), entry.second->changeMark, exists,
                                changed);
        }

        const auto validateMarkings = [&](const std::vector<NamedMarking> &oldList,
                                          const std::vector<NamedMarking> &newList, bool error,
                                          bool target, const char *role) {
            const auto before = markingsByName(oldList);
            for (const auto &entry : markingsByName(newList)) {
                const auto old = before.find(entry.first);
                const bool exists = old != before.end();
                bool changed = false;
                if (exists) {
                    std::vector<std::string> details;
                    std::vector<NetChangeField> fields;
                    compareMarking(oldNet, newNet, *old->second, *entry.second, error, target, details,
                                   fields);
                    changed = substantivelyChanged(fields);
                }
                validateDeclaration(diff, std::string(role) + " marking " + entry.first,
                                    entry.second->changeMark, exists, changed);
            }
        };
        validateMarkings(oldNet.initialMarkings, newNet.initialMarkings, false, false, "initial");
        validateMarkings(oldNet.targetMarkings, newNet.targetMarkings, false, true, "target");
        validateMarkings(oldNet.errorMarkings, newNet.errorMarkings, true, false, "error");

        const auto validateArcs = [&](const Transition &oldT, const Transition &newT) {
            const auto check = [&](const char *role, const std::vector<WeightedArc> &oldArcs,
                                   const std::vector<WeightedArc> &newArcs, bool intoPlace) {
                // Place indices are local to a net; match the arcs by place id
                // so a reordered or extended place list cannot pair two
                // different arcs.
                std::map<std::string, const WeightedArc *> before;
                for (const WeightedArc &a : oldArcs)
                    before[oldNet.places[a.place].id] = &a;
                for (const WeightedArc &a : newArcs) {
                    const std::string placeId = newNet.places[a.place].id;
                    const auto old = before.find(placeId);
                    const bool exists = old != before.end();
                    const bool changed = exists && old->second->weight != a.weight;
                    const std::string element = intoPlace ? newT.id + " -> " + placeId
                                                          : placeId + " -> " + newT.id;
                    validateDeclaration(diff, "arc " + element + " (" + role + ")", a.changeMark,
                                        exists, changed);
                }
            };
            check("pre", oldT.pre, newT.pre, false);
            check("post", oldT.post, newT.post, true);
            check("inhibit", oldT.inhibit, newT.inhibit, false);
        };
        for (const auto &entry : newTransitions) {
            const auto old = oldTransitions.find(entry.first);
            if (old != oldTransitions.end())
                validateArcs(*old->second, *entry.second);
        }
    }

    return diff;
}

}  // namespace pn
