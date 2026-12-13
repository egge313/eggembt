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

// DeepSeek V4.1 Flash: the declaration check (v0.2.9, TODO.md item 11).
bool hasAnnotationIssue(const NetDiff &diff, const std::string &element,
                        const std::string &messagePart)
{
    for (const AnnotationIssue &issue : diff.annotationIssues)
        if (issue.element == element && minitest::contains(issue.message, messagePart))
            return true;
    return false;
}

// DeepSeek V4.1 Flash: the structured sides (v0.2.8, TODO.md item 12).
bool hasField(const NetDiff &diff, NetChange::Kind kind, const std::string &name,
              const std::string &field, const std::string &from, const std::string &to)
{
    for (const NetChange &change : diff.changes) {
        if (change.kind != kind || change.name != name)
            continue;
        for (const NetChangeField &f : change.fields)
            if (f.field == field && f.from == from && f.to == to)
                return true;
    }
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
        T_VERIFY(hasField(diff, NetChange::Kind::TransitionChanged, "t", "label",
                          "\"go\"", "\"go-renamed\""));
        // DeepSeek V4.1 Flash: a label change is structurally compatible but
        // semantically needs review (v0.2.5).
        T_VERIFY(diff.hasSemanticAnnotationChange());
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
            T_VERIFY(!diff.hasSemanticAnnotationChange());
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
            T_VERIFY(!diff.hasSemanticAnnotationChange());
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

    // DeepSeek V4.1 Flash: a crash/fixed swap is the annotation change that
    // forbids a pheromone merge (doku section 46). It gets its own kind, and
    // the generic crash/fixed detail is not repeated.
    void crashToFixedSwapIsReported()
    {
        std::string oldDoc = kBase;
        oldDoc.replace(oldDoc.find("\"kind\": \"controllable\""),
                       std::string("\"kind\": \"controllable\"").size(),
                       "\"kind\": \"controllable\", \"crash\": \"always\"");
        std::string newDoc = kBase;
        newDoc.replace(newDoc.find("\"kind\": \"controllable\""),
                       std::string("\"kind\": \"controllable\"").size(),
                       "\"kind\": \"controllable\", \"fixed\": \"#pots-42\"");
        const std::optional<Net> oldNet = load(oldDoc);
        const std::optional<Net> newNet = load(newDoc);
        T_VERIFY(oldNet.has_value() && newNet.has_value());
        const NetDiff diff = diffNets(*oldNet, *newNet);
        T_VERIFY(diff.hasCrashFixedSwap());
        T_COMPARE(diff.count(NetChange::Kind::CrashFixedSwap), std::size_t(1));
        T_COMPARE(diff.count(NetChange::Kind::TransitionChanged), std::size_t(0));
        T_VERIFY(hasChange(diff, NetChange::Kind::CrashFixedSwap, "t", "#pots-42"));
        T_VERIFY(hasChange(diff, NetChange::Kind::CrashFixedSwap, "t", "crash"));
        T_VERIFY(hasField(diff, NetChange::Kind::CrashFixedSwap, "t", "crash prediction",
                          "class always, dump none", "none"));
        T_VERIFY(hasField(diff, NetChange::Kind::CrashFixedSwap, "t", "fixed", "none", "#pots-42"));
    }

    void fixedToCrashSwapIsReported()
    {
        std::string oldDoc = kBase;
        oldDoc.replace(oldDoc.find("\"kind\": \"controllable\""),
                       std::string("\"kind\": \"controllable\"").size(),
                       "\"kind\": \"controllable\", \"fixed\": \"#4711\"");
        std::string newDoc = kBase;
        newDoc.replace(newDoc.find("\"kind\": \"controllable\""),
                       std::string("\"kind\": \"controllable\"").size(),
                       "\"kind\": \"controllable\", \"crash\": \"sometimes\"");
        const std::optional<Net> oldNet = load(oldDoc);
        const std::optional<Net> newNet = load(newDoc);
        T_VERIFY(oldNet.has_value() && newNet.has_value());
        const NetDiff diff = diffNets(*oldNet, *newNet);
        T_VERIFY(diff.hasCrashFixedSwap());
        T_VERIFY(hasChange(diff, NetChange::Kind::CrashFixedSwap, "t", "sometimes"));
    }

    void ordinaryFixedChangesAreNotSwaps()
    {
        std::string oldDoc = kBase;
        oldDoc.replace(oldDoc.find("\"kind\": \"controllable\""),
                       std::string("\"kind\": \"controllable\"").size(),
                       "\"kind\": \"controllable\", \"fixed\": \"#4711\"");
        std::string newDoc = kBase;
        newDoc.replace(newDoc.find("\"kind\": \"controllable\""),
                       std::string("\"kind\": \"controllable\"").size(),
                       "\"kind\": \"controllable\", \"fixed\": \"#4712\"");
        const std::optional<Net> oldNet = load(oldDoc);
        const std::optional<Net> newNet = load(newDoc);
        T_VERIFY(oldNet.has_value() && newNet.has_value());
        const NetDiff diff = diffNets(*oldNet, *newNet);
        T_VERIFY(!diff.hasCrashFixedSwap());
        T_COMPARE(diff.count(NetChange::Kind::TransitionChanged), std::size_t(1));
        T_VERIFY(hasChange(diff, NetChange::Kind::TransitionChanged, "t", "fixed #4711 -> #4712"));
    }

    void removingACrashWithoutAFixedClaimIsNotASwap()
    {
        std::string oldDoc = kBase;
        oldDoc.replace(oldDoc.find("\"kind\": \"controllable\""),
                       std::string("\"kind\": \"controllable\"").size(),
                       "\"kind\": \"controllable\", \"crash\": \"always\"");
        const std::optional<Net> oldNet = load(oldDoc);
        T_VERIFY(oldNet.has_value());
        const NetDiff diff = diffNets(*oldNet, base());
        T_VERIFY(!diff.hasCrashFixedSwap());
        T_COMPARE(diff.count(NetChange::Kind::TransitionChanged), std::size_t(1));
        T_VERIFY(hasChange(diff, NetChange::Kind::TransitionChanged, "t", "crash prediction"));
    }

    // DeepSeek V4.1 Flash: the "added"/"modified" declarations of TODO.md
    // item 1 (doku section 49) are reported as element changes, and they keep
    // the graph fingerprint intact because they change no behaviour.
    void changeMarksAreReportedAndCompatible()
    {
        std::string doc = kBase;
        doc.replace(doc.find("\"places\": [{\"id\": \"p\", \"bound\": 3}"),
                    std::string("\"places\": [{\"id\": \"p\", \"bound\": 3}").size(),
                    "\"places\": [{\"id\": \"p\", \"bound\": 3, \"modified\": true}");
        doc.replace(doc.find("\"id\": \"t\", \"label\": \"go\""),
                    std::string("\"id\": \"t\", \"label\": \"go\"").size(),
                    "\"id\": \"t\", \"label\": \"go\", \"added\": true");
        doc.replace(doc.find("\"name\": \"f\", \"tokens\": {\"q\": 1}"),
                    std::string("\"name\": \"f\", \"tokens\": {\"q\": 1}").size(),
                    "\"name\": \"f\", \"tokens\": {\"q\": 1}, \"added\": true");
        const std::optional<Net> changed = load(doc);
        T_VERIFY(changed.has_value());
        const NetDiff diff = diffNets(base(), *changed);
        T_VERIFY(diff.graphCompatible());
        T_COMPARE(diff.count(NetChange::Kind::PlaceChanged), std::size_t(1));
        T_COMPARE(diff.count(NetChange::Kind::TransitionChanged), std::size_t(1));
        T_COMPARE(diff.count(NetChange::Kind::MarkingChanged), std::size_t(1));
        T_VERIFY(hasChange(diff, NetChange::Kind::PlaceChanged, "p", "annotation none -> modified"));
        T_VERIFY(hasChange(diff, NetChange::Kind::TransitionChanged, "t", "annotation none -> added"));
        T_VERIFY(hasChange(diff, NetChange::Kind::MarkingChanged, "f", "annotation none -> added"));
        T_VERIFY(hasField(diff, NetChange::Kind::PlaceChanged, "p", "annotation", "none", "modified"));
        T_VERIFY(hasField(diff, NetChange::Kind::TransitionChanged, "t", "annotation", "none", "added"));
        T_VERIFY(hasField(diff, NetChange::Kind::MarkingChanged, "f", "annotation", "none", "added"));
    }

    // DeepSeek V4.1 Flash: an incomplete marking is a target/error match mode
    // (TODO.md item 2, doku section 49), so the comparison reports it.
    void incompleteMatchIsReportedAndCompatible()
    {
        std::string doc = kBase;
        doc.replace(doc.find("\"tokens\": {\"q\": 1}"), std::string("\"tokens\": {\"q\": 1}").size(),
                    "\"tokens\": {\"q\": 1}, \"match\": \"incomplete\"");
        const std::optional<Net> changed = load(doc);
        T_VERIFY(changed.has_value());
        const NetDiff diff = diffNets(base(), *changed);
        T_VERIFY(diff.graphCompatible());
        T_COMPARE(diff.count(NetChange::Kind::MarkingChanged), std::size_t(1));
        T_VERIFY(hasChange(diff, NetChange::Kind::MarkingChanged, "f", "match exact -> incomplete"));
        T_VERIFY(hasField(diff, NetChange::Kind::MarkingChanged, "f", "match", "exact", "incomplete"));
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
        // A strategy change is not an annotation of the graph.
        T_VERIFY(!diff.hasSemanticAnnotationChange());
    }

    // DeepSeek V4.1 Flash: local quiescence waits and the model's frontier
    // deposit are tuning, not structure (v0.2.5).
    void localWaitChangeIsReportedAndCompatible()
    {
        std::string doc = kBase;
        doc.replace(doc.find("\"label\": \"go\""), std::string("\"label\": \"go\"").size(),
                    "\"label\": \"go\", \"quiescence_ms\": 250");
        const std::optional<Net> changed = load(doc);
        T_VERIFY(changed.has_value());
        const NetDiff diff = diffNets(base(), *changed);
        T_VERIFY(diff.graphCompatible());
        T_COMPARE(diff.count(NetChange::Kind::TransitionChanged), std::size_t(1));
        T_VERIFY(hasChange(diff, NetChange::Kind::TransitionChanged, "t", "quiescence global -> 250 ms"));
        T_VERIFY(diff.hasSemanticAnnotationChange());
    }

    void frontierDepositChangeIsReportedAndCompatible()
    {
        std::string doc = kBase;
        doc.insert(doc.find("\"markings\""), "\"strategy\": {\"frontier_deposit\": 2.5},\n  ");
        const std::optional<Net> changed = load(doc);
        T_VERIFY(changed.has_value());
        const NetDiff diff = diffNets(base(), *changed);
        T_VERIFY(diff.graphCompatible());
        T_COMPARE(diff.count(NetChange::Kind::StrategyChanged), std::size_t(1));
        T_VERIFY(hasChange(diff, NetChange::Kind::StrategyChanged, "strategy",
                           "frontier deposit default -> 2.5"));
        T_VERIFY(!diff.hasSemanticAnnotationChange());
    }

    // DeepSeek V4.1 Flash: a declaration that agrees with the structural
    // comparison is accepted silently (v0.2.9, TODO.md item 11). A changed
    // transition declared modified and a new arc declared added are the
    // normal review workflow.
    void consistentDeclarationsPass()
    {
        std::string doc = kBase;
        doc.replace(doc.find("\"label\": \"go\""), std::string("\"label\": \"go\"").size(),
                    "\"label\": \"go faster\", \"modified\": true");
        doc.replace(doc.find("{\"from\": \"q\", \"to\": \"u\"}"),
                    std::string("{\"from\": \"q\", \"to\": \"u\"}").size(),
                    "{\"from\": \"q\", \"to\": \"t\", \"added\": true},"
                    " {\"from\": \"q\", \"to\": \"u\"}");
        const std::optional<Net> changed = load(doc);
        T_VERIFY(changed.has_value());
        const NetDiff diff = diffNets(base(), *changed);
        T_VERIFY(!diff.hasAnnotationIssues());
        T_COMPARE(diff.annotationIssues.size(), std::size_t(0));
        T_VERIFY(hasChange(diff, NetChange::Kind::TransitionChanged, "t"));
    }

    // DeepSeek V4.1 Flash: once the new specification uses declarations, the
    // comparison checks every place, transition, marking and arc against it
    // (v0.2.9, TODO.md item 11). The four ordinary mistakes are named
    // separately, so a review can fix them without reading the diff twice.
    void inconsistentDeclarationsAreReported()
    {
        std::string doc = kBase;
        doc.replace(doc.find("\"id\": \"p\", \"bound\": 3"),
                    std::string("\"id\": \"p\", \"bound\": 3").size(),
                    "\"id\": \"p\", \"bound\": 3, \"modified\": true");
        doc.replace(doc.find("\"label\": \"go\""), std::string("\"label\": \"go\"").size(),
                    "\"label\": \"go faster\"");
        doc.replace(doc.find("{\"from\": \"p\", \"to\": \"t\"}"),
                    std::string("{\"from\": \"p\", \"to\": \"t\"}").size(),
                    "{\"from\": \"p\", \"to\": \"t\", \"added\": true},"
                    " {\"from\": \"q\", \"to\": \"t\"}");
        const std::optional<Net> changed = load(doc);
        T_VERIFY(changed.has_value());
        const NetDiff diff = diffNets(base(), *changed);
        T_VERIFY(diff.hasAnnotationIssues());
        T_VERIFY(hasAnnotationIssue(diff, "place p", "declared modified but no change"));
        T_VERIFY(hasAnnotationIssue(diff, "transition t", "changed but not declared modified"));
        T_VERIFY(hasAnnotationIssue(diff, "arc p -> t (pre)",
                                    "declared added but also exists in OLD"));
        T_VERIFY(hasAnnotationIssue(diff, "arc q -> t (pre)", "new but not declared added"));

        // A new element declared modified and an existing one declared added
        // are the two remaining contradictions.
        std::string swapped = kBase;
        swapped.replace(swapped.find("{\"from\": \"p\", \"to\": \"t\"}"),
                        std::string("{\"from\": \"p\", \"to\": \"t\"}").size(),
                        "{\"from\": \"p\", \"to\": \"t\", \"modified\": true},"
                        " {\"from\": \"q\", \"to\": \"t\", \"modified\": true}");
        const std::optional<Net> swappedNet = load(swapped);
        T_VERIFY(swappedNet.has_value());
        const NetDiff swappedDiff = diffNets(base(), *swappedNet);
        T_VERIFY(hasAnnotationIssue(swappedDiff, "arc p -> t (pre)",
                                    "declared modified but no change"));
        T_VERIFY(hasAnnotationIssue(swappedDiff, "arc q -> t (pre)",
                                    "new but declared modified; use added"));
    }

    // DeepSeek V4.1 Flash: arc declarations are matched by place id, not by
    // the place's position in the array (v0.2.9, TODO.md item 11). Reordering
    // the places must not pair p->t with q->u and invent a contradiction.
    void declarationsFollowPlaceIdsWhenPlacesAreReordered()
    {
        std::string oldDoc = kBase;
        const std::string qToU = "{\"from\": \"q\", \"to\": \"u\"}";
        oldDoc.replace(oldDoc.find(qToU), qToU.size(),
                       "{\"from\": \"q\", \"to\": \"u\", \"weight\": 2}");
        std::string newDoc = oldDoc;
        const std::string places = "\"places\": [{\"id\": \"p\", \"bound\": 3}, {\"id\": \"q\"}]";
        newDoc.replace(newDoc.find(places), places.size(),
                       "\"places\": [{\"id\": \"q\"}, {\"id\": \"p\", \"bound\": 3}]");
        const std::string pToT = "{\"from\": \"p\", \"to\": \"t\"}";
        newDoc.replace(newDoc.find(pToT), pToT.size(),
                       "{\"from\": \"p\", \"to\": \"t\", \"weight\": 2, \"modified\": true}");
        const std::string qToUNew = "{\"from\": \"q\", \"to\": \"u\", \"weight\": 2}";
        newDoc.replace(newDoc.find(qToUNew), qToUNew.size(),
                       "{\"from\": \"q\", \"to\": \"u\", \"modified\": true}");
        newDoc.replace(newDoc.find("\"label\": \"go\""), std::string("\"label\": \"go\"").size(),
                       "\"label\": \"go faster\", \"modified\": true");
        newDoc.replace(newDoc.find("{\"id\": \"u\", \"kind\": \"internal\"}"),
                       std::string("{\"id\": \"u\", \"kind\": \"internal\"}").size(),
                       "{\"id\": \"u\", \"kind\": \"internal\", \"modified\": true}");
        const std::optional<Net> oldNet = load(oldDoc);
        const std::optional<Net> newNet = load(newDoc);
        T_VERIFY(oldNet.has_value());
        T_VERIFY(newNet.has_value());
        const NetDiff diff = diffNets(*oldNet, *newNet);
        T_VERIFY(!diff.hasAnnotationIssues());
        T_VERIFY(hasChange(diff, NetChange::Kind::TransitionChanged, "t"));
        T_VERIFY(hasChange(diff, NetChange::Kind::TransitionChanged, "u"));
    }

    void changeKindNamesAreMachineReadable()
    {
        T_COMPARE(std::string(toString(NetChange::Kind::PlaceAdded)), std::string("place_added"));
        T_COMPARE(std::string(toString(NetChange::Kind::TransitionChanged)),
                  std::string("transition_changed"));
        T_COMPARE(std::string(toString(NetChange::Kind::MetadataChanged)),
                  std::string("metadata_changed"));
        T_COMPARE(std::string(toString(NetChange::Kind::CrashFixedSwap)),
                  std::string("crash_fixed_swap"));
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
    T_RUN(TstNetDiff, crashToFixedSwapIsReported);  // DeepSeek V4.1 Flash
    T_RUN(TstNetDiff, fixedToCrashSwapIsReported);  // DeepSeek V4.1 Flash
    T_RUN(TstNetDiff, ordinaryFixedChangesAreNotSwaps);  // DeepSeek V4.1 Flash
    T_RUN(TstNetDiff, removingACrashWithoutAFixedClaimIsNotASwap);  // DeepSeek V4.1 Flash
    T_RUN(TstNetDiff, changeMarksAreReportedAndCompatible);  // DeepSeek V4.1 Flash
    T_RUN(TstNetDiff, incompleteMatchIsReportedAndCompatible);  // DeepSeek V4.1 Flash
    T_RUN(TstNetDiff, strategyChangeIsReportedAndCompatible);
    T_RUN(TstNetDiff, localWaitChangeIsReportedAndCompatible);  // DeepSeek V4.1 Flash
    T_RUN(TstNetDiff, frontierDepositChangeIsReportedAndCompatible);  // DeepSeek V4.1 Flash
    T_RUN(TstNetDiff, consistentDeclarationsPass);  // DeepSeek V4.1 Flash
    T_RUN(TstNetDiff, inconsistentDeclarationsAreReported);  // DeepSeek V4.1 Flash
    T_RUN(TstNetDiff, declarationsFollowPlaceIdsWhenPlacesAreReordered);  // DeepSeek V4.1 Flash
    T_RUN(TstNetDiff, changeKindNamesAreMachineReadable);
    return T_SUMMARY();
}
