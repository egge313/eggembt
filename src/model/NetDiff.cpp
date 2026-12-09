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

using CanonicalArc = std::pair<std::string, TokenCount>;

std::vector<CanonicalArc> canonicalArcs(const Net &net, const std::vector<WeightedArc> &arcs)
{
    std::vector<CanonicalArc> out;
    out.reserve(arcs.size());
    for (const WeightedArc &a : arcs)
        out.emplace_back(net.places[a.place].id, a.weight);
    std::sort(out.begin(), out.end());
    return out;
}

std::string arcsText(const Net &net, const std::vector<WeightedArc> &arcs)
{
    if (arcs.empty())
        return "-";
    std::vector<std::string> parts;
    for (const WeightedArc &a : arcs)
        parts.push_back(net.places[a.place].id + "*" + std::to_string(a.weight));
    std::sort(parts.begin(), parts.end());
    return join(parts, ", ");
}

void compareTransition(const Net &oldNet, const Net &newNet, const Transition &a, const Transition &b,
                       std::vector<std::string> &details)
{
    // DeepSeek V4.1 Flash: the "added"/"modified" declaration is metadata,
    // but a change of it is still a difference (doku section 49).
    if (a.changeMark != b.changeMark)
        details.push_back(std::string("annotation ") + toString(a.changeMark) + " -> "
                          + toString(b.changeMark));
    if (a.kind != b.kind)
        details.push_back(std::string("kind ") + kindName(a.kind) + " -> " + kindName(b.kind));
    if (a.label != b.label)
        details.push_back("label " + quoted(a.label) + " -> " + quoted(b.label));
    if (a.traced != b.traced)
        details.push_back(std::string("traced ") + (a.traced ? "true" : "false") + " -> "
                          + (b.traced ? "true" : "false"));
    if (a.synchronized != b.synchronized)
        details.push_back(std::string("synchronized ") + (a.synchronized ? "true" : "false") + " -> "
                          + (b.synchronized ? "true" : "false"));
    if (a.unpredictable != b.unpredictable)
        details.push_back(std::string("unpredictable ") + (a.unpredictable ? "true" : "false") + " -> "
                          + (b.unpredictable ? "true" : "false"));
    // DeepSeek V4.1 Flash: the local quiescence wait is a tuning difference,
    // not a structural one (v0.2.5).
    if (a.quiescenceMs != b.quiescenceMs) {
        const auto wait = [](std::uint32_t ms) {
            return ms == 0 ? std::string("global") : std::to_string(ms) + " ms";
        };
        details.push_back("quiescence " + wait(a.quiescenceMs) + " -> " + wait(b.quiescenceMs));
    }
    if (a.pheromoneRole != b.pheromoneRole)
        details.push_back(std::string("pheromone role ") + toString(a.pheromoneRole) + " -> "
                          + toString(b.pheromoneRole));
    if (a.error != b.error)
        details.push_back(std::string("error ") + (a.error ? "true" : "false") + " -> "
                          + (b.error ? "true" : "false"));
    if (a.crashDump != b.crashDump)
        details.push_back(std::string("crash dump ") + dumpName(a.crashDump) + " -> " + dumpName(b.crashDump));
    if (a.maxDumps != b.maxDumps)
        details.push_back("max dumps " + std::to_string(a.maxDumps) + " -> " + std::to_string(b.maxDumps));
    if (a.milestone != b.milestone)
        details.push_back(std::string("milestone ") + (a.milestone ? "true" : "false") + " -> "
                          + (b.milestone ? "true" : "false"));
    if (a.milestoneRank != b.milestoneRank)
        details.push_back("milestone rank " + std::to_string(a.milestoneRank) + " -> "
                          + std::to_string(b.milestoneRank));
    if (crashText(a.crashPrediction) != crashText(b.crashPrediction))
        details.push_back("crash prediction " + crashText(a.crashPrediction) + " -> "
                          + crashText(b.crashPrediction));
    if ((a.fixed ? fixedText(*a.fixed) : std::string("none"))
        != (b.fixed ? fixedText(*b.fixed) : std::string("none")))
        details.push_back("fixed " + (a.fixed ? fixedText(*a.fixed) : std::string("none")) + " -> "
                          + (b.fixed ? fixedText(*b.fixed) : std::string("none")));
    if (commandText(oldNet, a.command) != commandText(newNet, b.command))
        details.push_back("command " + commandText(oldNet, a.command) + " -> " + commandText(newNet, b.command));
    if (rareText(a.rare) != rareText(b.rare))
        details.push_back("rare " + rareText(a.rare) + " -> " + rareText(b.rare));

    if (canonicalArcs(oldNet, a.pre) != canonicalArcs(newNet, b.pre))
        details.push_back("pre " + arcsText(oldNet, a.pre) + " -> " + arcsText(newNet, b.pre));
    if (canonicalArcs(oldNet, a.post) != canonicalArcs(newNet, b.post))
        details.push_back("post " + arcsText(oldNet, a.post) + " -> " + arcsText(newNet, b.post));
    if (canonicalArcs(oldNet, a.inhibit) != canonicalArcs(newNet, b.inhibit))
        details.push_back("inhibit " + arcsText(oldNet, a.inhibit) + " -> " + arcsText(newNet, b.inhibit));
}

void compareMarking(const Net &oldNet, const Net &newNet, const NamedMarking &a, const NamedMarking &b,
                    bool errorMarking, bool targetMarking, std::vector<std::string> &details)
{
    if (a.changeMark != b.changeMark)
        details.push_back(std::string("annotation ") + toString(a.changeMark) + " -> "
                          + toString(b.changeMark));
    if (tokensText(oldNet, a.tokens) != tokensText(newNet, b.tokens))
        details.push_back("tokens " + tokensText(oldNet, a.tokens) + " -> " + tokensText(newNet, b.tokens));
    if (errorMarking || targetMarking) {
        if (a.match != b.match)
            details.push_back(std::string("match ") + toString(a.match) + " -> " + toString(b.match));
    }
    if (targetMarking && a.intentional != b.intentional)
        details.push_back(std::string("intentional ") + (a.intentional ? "true" : "false") + " -> "
                          + (b.intentional ? "true" : "false"));
    if (errorMarking) {
        if (a.policy != b.policy)
            details.push_back(std::string("policy ") + toString(a.policy) + " -> " + toString(b.policy));
        if (a.targetHits != b.targetHits)
            details.push_back("target hits " + optionalUInt(a.targetHits) + " -> " + optionalUInt(b.targetHits));
        if (a.crashDump != b.crashDump)
            details.push_back(std::string("crash dump ") + dumpName(a.crashDump) + " -> " + dumpName(b.crashDump));
        if (a.maxDumps != b.maxDumps)
            details.push_back("max dumps " + std::to_string(a.maxDumps) + " -> " + std::to_string(b.maxDumps));
    }
    if (crashText(a.crash) != crashText(b.crash))
        details.push_back("crash prediction " + crashText(a.crash) + " -> " + crashText(b.crash));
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
            changes.push_back({NetChange::Kind::MarkingRemoved, entry.first, detail});
            continue;
        }
        std::vector<std::string> details;
        compareMarking(oldNet, newNet, *entry.second, *it->second, errorMarking, targetMarking, details);
        if (!details.empty())
            changes.push_back({NetChange::Kind::MarkingChanged, entry.first,
                               std::string(role) + "; " + join(details, "; ")});
    }
    for (const auto &entry : after) {
        if (before.find(entry.first) == before.end()) {
            std::string detail = std::string(role) + "; " + tokensText(newNet, entry.second->tokens);
            if (entry.second->changeMark != ChangeMark::None)
                detail += std::string("; declared ") + toString(entry.second->changeMark);
            changes.push_back({NetChange::Kind::MarkingAdded, entry.first, detail});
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
            diff.changes.push_back({NetChange::Kind::PlaceRemoved, entry.first, ""});
            continue;
        }
        const std::optional<TokenCount> &a = entry.second->bound;
        const std::optional<TokenCount> &b = it->second->bound;
        std::vector<std::string> details;
        if (a != b) {
            const std::string from = a ? std::to_string(*a) : "unbounded";
            const std::string to = b ? std::to_string(*b) : "unbounded";
            details.push_back("bound " + from + " -> " + to);
        }
        if (entry.second->changeMark != it->second->changeMark)
            details.push_back(std::string("annotation ") + toString(entry.second->changeMark) + " -> "
                              + toString(it->second->changeMark));
        if (!details.empty())
            diff.changes.push_back({NetChange::Kind::PlaceChanged, entry.first, join(details, "; ")});
    }
    for (const auto &entry : newPlaces) {
        if (oldPlaces.find(entry.first) == oldPlaces.end()) {
            std::string detail;
            if (entry.second->changeMark != ChangeMark::None)
                detail = std::string("declared ") + toString(entry.second->changeMark);
            diff.changes.push_back({NetChange::Kind::PlaceAdded, entry.first, detail});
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
            diff.changes.push_back({NetChange::Kind::TransitionRemoved, entry.first, detail});
            continue;
        }
        std::vector<std::string> details;
        compareTransition(oldNet, newNet, *entry.second, *it->second, details);
        if (crashFixedSwap(*entry.second, *it->second)) {
            // State the swap once, as its own kind; the generic crash/fixed
            // detail strings would only repeat it.
            details.erase(std::remove_if(details.begin(), details.end(),
                                         [](const std::string &d) {
                                             return d.rfind("crash prediction ", 0) == 0
                                                    || d.rfind("fixed ", 0) == 0;
                                         }),
                          details.end());
            diff.changes.push_back({NetChange::Kind::CrashFixedSwap, entry.first,
                                    crashFixedSwapText(*entry.second, *it->second)});
        }
        if (!details.empty())
            diff.changes.push_back({NetChange::Kind::TransitionChanged, entry.first, join(details, "; ")});
    }
    for (const auto &entry : newTransitions) {
        if (oldTransitions.find(entry.first) == oldTransitions.end()) {
            const Transition &t = *entry.second;
            std::string detail = kindName(t.kind);
            if (!t.label.empty())
                detail += " " + quoted(t.label);
            if (t.changeMark != ChangeMark::None)
                detail += std::string(", declared ") + toString(t.changeMark);
            diff.changes.push_back({NetChange::Kind::TransitionAdded, entry.first, detail});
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
        std::string detail = std::string("goals ") + toString(oldNet.strategy.goals) + " -> "
                             + toString(newNet.strategy.goals) + "; errors "
                             + toString(oldNet.strategy.errors) + " -> "
                             + toString(newNet.strategy.errors);
        if (oldNet.strategy.frontierDeposit != newNet.strategy.frontierDeposit)
            detail += "; frontier deposit " + deposit(oldNet.strategy.frontierDeposit) + " -> "
                      + deposit(newNet.strategy.frontierDeposit);
        diff.changes.push_back({NetChange::Kind::StrategyChanged, "strategy", std::move(detail)});
    }
    const auto metadata = [&](const char *key, const std::string &a, const std::string &b) {
        if (a != b)
            diff.changes.push_back({NetChange::Kind::MetadataChanged, key, quoted(a) + " -> " + quoted(b)});
    };
    metadata("name", oldNet.name, newNet.name);
    metadata("spec_version", oldNet.specVersion, newNet.specVersion);
    metadata("sut_version", oldNet.sutVersion, newNet.sutVersion);
    metadata("log_file", oldNet.logFile, newNet.logFile);

    return diff;
}

}  // namespace pn
