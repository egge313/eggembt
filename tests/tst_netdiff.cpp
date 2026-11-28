// DeepSeek V4.1 Flash: comparison of two specification versions (doku
// section 43). The diff is by identifier, independent of declaration order;
// a change that leaves the reachability graph untouched keeps the old
// pheromone reusable.
#include "MiniTest.h"
#include "io/JsonNetLoader.h"
#include "model/NetDiff.h"

#include <optional>
#include <string>

using namespace pn;

namespace {

const char *kBase = R"({
  "version": 1,
  "name": "machine",
  "spec_version": "1.0",
  "sut_version": "sut-a",
  "places": [{"id": "p", "bound": 3}, {"id": "q"}],
  "transitions": [
    {"id": "t", "label": "go", "kind": "controllable"},
    {"id": "u", "kind": "internal"}
  ],
  "arcs": [
    {"from": "p", "to": "t"}, {"from": "t", "to": "q"},
    {"from": "q", "to": "u"}, {"from": "u", "to": "p"}
  ],
  "markings": {
    "initial": [{"name": "s", "tokens": {"p": 1}}],
    "target": [{"name": "f", "tokens": {"q": 1}}]
  }
})";

std::optional<Net> load(const std::string &json)
{
    LoadResult r = JsonNetLoader::loadJson(json);
    if (!r.ok())
        return std::nullopt;
    return std::move(*r.net);
}

Net base()
{
    return *load(kBase);
}

bool hasChange(const NetDiff &diff, NetChange::Kind kind, const std::string &name,
               const std::string &detailPart = std::string())
{
    for (const NetChange &change : diff.changes)
        if (change.kind == kind && change.name == name && minitest::contains(change.detail, detailPart))
            return true;
    return false;
}

}  // namespace

struct TstNetDiff {
    void identicalNetsHaveNoChanges()
    {
        const Net net = base();
        const NetDiff diff = diffNets(net, net);
        T_VERIFY(diff.identical());
        T_VERIFY(diff.graphCompatible());
        T_COMPARE(diff.changes.size(), std::size_t(0));
    }

    void labelOnlyChangeKeepsGraphCompatible()
    {
        std::string doc = kBase;
        doc.replace(doc.find("\"label\": \"go\""), std::string("\"label\": \"go\"").size(),
                    "\"label\": \"go-renamed\"");
        const std::optional<Net> changed = load(doc);
        T_VERIFY(changed.has_value());
        const NetDiff diff = diffNets(base(), *changed);
        T_VERIFY(!diff.identical());
        T_VERIFY(diff.graphCompatible());
        T_COMPARE(diff.count(NetChange::Kind::TransitionChanged), std::size_t(1));
        T_VERIFY(hasChange(diff, NetChange::Kind::TransitionChanged, "t", "label"));
    }

    // DeepSeek V4.1 Flash: the specification/SUT metadata is part of the
    // comparison but not of the reachability graph (doku sections 42, 43).
    void metadataChangesAreReported()
    {
        std::string doc = kBase;
        doc.replace(doc.find("\"spec_version\": \"1.0\""), std::string("\"spec_version\": \"1.0\"").size(),
                    "\"spec_version\": \"2.0\"");
        doc.replace(doc.find("\"sut_version\": \"sut-a\""), std::string("\"sut_version\": \"sut-a\"").size(),
                    "\"sut_version\": \"sut-b\"");
        doc.replace(doc.find("\"name\": \"machine\""), std::string("\"name\": \"machine\"").size(),
                    "\"name\": \"machine-next\"");
        doc.insert(doc.find("\"places\""), "\"log_file\": \"logs/campaign.jsonl\",\n  ");
        const std::optional<Net> changed = load(doc);
        T_VERIFY(changed.has_value());
        const NetDiff diff = diffNets(base(), *changed);
        T_VERIFY(!diff.identical());
        T_VERIFY(diff.graphCompatible());
        T_COMPARE(diff.count(NetChange::Kind::MetadataChanged), std::size_t(4));
        T_VERIFY(hasChange(diff, NetChange::Kind::MetadataChanged, "spec_version", "1.0"));
        T_VERIFY(hasChange(diff, NetChange::Kind::MetadataChanged, "sut_version", "sut-b"));
        T_VERIFY(hasChange(diff, NetChange::Kind::MetadataChanged, "name", "machine-next"));
        T_VERIFY(hasChange(diff, NetChange::Kind::MetadataChanged, "log_file", "campaign.jsonl"));
        T_COMPARE(diff.oldSpecVersion, std::string("1.0"));
        T_COMPARE(diff.newSpecVersion, std::string("2.0"));
    }

    void structuralChangesBreakCompatibility()
    {
        {   // a new place
            std::string doc = kBase;
            doc.replace(doc.find("\"places\": ["), std::string("\"places\": [").size(),
                        "\"places\": [{\"id\": \"r\"}, ");
            const std::optional<Net> changed = load(doc);
            T_VERIFY(changed.has_value());
            const NetDiff diff = diffNets(base(), *changed);
            T_VERIFY(!diff.graphCompatible());
            T_VERIFY(hasChange(diff, NetChange::Kind::PlaceAdded, "r"));
        }
        {   // a renamed transition (removed + added)
            std::string doc = kBase;
            for (std::size_t at = doc.find("\"u\""); at != std::string::npos;
                 at = doc.find("\"u\"", at + 3))
                doc.replace(at, 3, "\"u2\"");
            const std::optional<Net> changed = load(doc);
            T_VERIFY(changed.has_value());
            const NetDiff diff = diffNets(base(), *changed);
            T_VERIFY(!diff.graphCompatible());
            T_VERIFY(hasChange(diff, NetChange::Kind::TransitionRemoved, "u"));
            T_VERIFY(hasChange(diff, NetChange::Kind::TransitionAdded, "u2"));
        }
    }

    void markingChangesAreReported()
    {
        std::string doc = kBase;
        doc.replace(doc.find("\"tokens\": {\"q\": 1}"), std::string("\"tokens\": {\"q\": 1}").size(),
                    "\"tokens\": {\"q\": 2}");
        const std::optional<Net> changed = load(doc);
        T_VERIFY(changed.has_value());
        const NetDiff diff = diffNets(base(), *changed);
        T_VERIFY(!diff.identical());
        T_COMPARE(diff.count(NetChange::Kind::MarkingChanged), std::size_t(1));
        T_VERIFY(hasChange(diff, NetChange::Kind::MarkingChanged, "f", "target"));
    }

    // DeepSeek V4.1 Flash: the prelude/interlude marker changes what the
    // pheromone teaches but not the graph (doku section 45).
    void pheromoneRoleChangeIsReportedAndCompatible()
    {
        std::string doc = kBase;
        doc.replace(doc.find("\"label\": \"go\", \"kind\": \"controllable\""),
                    std::string("\"label\": \"go\", \"kind\": \"controllable\"").size(),
                    "\"label\": \"go\", \"kind\": \"controllable\", \"prelude\": true");
        const std::optional<Net> changed = load(doc);
        T_VERIFY(changed.has_value());
        const NetDiff diff = diffNets(base(), *changed);
        T_VERIFY(diff.graphCompatible());
        T_COMPARE(diff.count(NetChange::Kind::TransitionChanged), std::size_t(1));
        T_VERIFY(hasChange(diff, NetChange::Kind::TransitionChanged, "t", "pheromone role normal -> prelude"));
    }

    void strategyChangeIsReportedAndCompatible()
    {
        std::string doc = kBase;
        doc.insert(doc.find("\"markings\""), "\"strategy\": {\"goals\": \"targets\"},\n  ");
        const std::optional<Net> changed = load(doc);
        T_VERIFY(changed.has_value());
        const NetDiff diff = diffNets(base(), *changed);
        T_VERIFY(diff.graphCompatible());
        T_COMPARE(diff.count(NetChange::Kind::StrategyChanged), std::size_t(1));
        T_VERIFY(hasChange(diff, NetChange::Kind::StrategyChanged, "strategy", "targets"));
    }

    void changeKindNamesAreMachineReadable()
    {
        T_COMPARE(std::string(toString(NetChange::Kind::PlaceAdded)), std::string("place_added"));
        T_COMPARE(std::string(toString(NetChange::Kind::TransitionChanged)),
                  std::string("transition_changed"));
        T_COMPARE(std::string(toString(NetChange::Kind::MetadataChanged)),
                  std::string("metadata_changed"));
    }
};

int main()
{
    T_RUN(TstNetDiff, identicalNetsHaveNoChanges);
    T_RUN(TstNetDiff, labelOnlyChangeKeepsGraphCompatible);
    T_RUN(TstNetDiff, metadataChangesAreReported);
    T_RUN(TstNetDiff, structuralChangesBreakCompatibility);
    T_RUN(TstNetDiff, markingChangesAreReported);
    T_RUN(TstNetDiff, pheromoneRoleChangeIsReportedAndCompatible);
    T_RUN(TstNetDiff, strategyChangeIsReportedAndCompatible);
    T_RUN(TstNetDiff, changeKindNamesAreMachineReadable);
    return T_SUMMARY();
}
