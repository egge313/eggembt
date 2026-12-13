// DeepSeek V4.1 Flash: comparison of two versions of a specification (doku
// section 43).
//
// A campaign is tied to the model it was run against. When the model changes,
// the first question is what changed, and the second is whether the pheromone
// the earlier campaign taught is still meaningful. This module answers both
// without running anything: diffNets() walks the two nets by identifier
// (declaration order is irrelevant) and reports every difference; the graph
// fingerprint says whether the reachable behaviour is untouched.
//
// The comparison is deliberately conservative. A change of a label, kind or
// target/error annotation does not alter the reachability graph, so old
// pheromone can be reused as it is. A structural change makes the old run log
// only partially reusable; whether a particular recorded run still fits is
// decided by replaying it (engine/RunLog.h), not by this comparison.
#pragma once

#include "model/Net.h"

#include <cstddef>
#include <string>
#include <vector>

namespace pn {

// DeepSeek V4.1 Flash: one changed aspect of an element (v0.2.8, TODO.md
// item 12). `detail` is the human sentence; the fields are its two sides, so
// `netDiffJson` can emit `from_annotation`, `to_match`, and so on without a
// review tool parsing prose.
struct NetChangeField {
    std::string field;  // "annotation", "match", "label", ...
    std::string from;
    std::string to;
};

struct NetChange {
    enum class Kind {
        PlaceAdded,
        PlaceRemoved,
        PlaceChanged,
        TransitionAdded,
        TransitionRemoved,
        TransitionChanged,
        MarkingAdded,
        MarkingRemoved,
        MarkingChanged,
        StrategyChanged,
        MetadataChanged,
        // DeepSeek V4.1 Flash: a transition changed from "crash" to "fixed"
        // (or back). This is not an ordinary annotation edit: the two say
        // opposite things about the same bug, so pheromone must not be merged
        // across the change (doku section 46).
        CrashFixedSwap
    };

    Kind kind;
    std::string name;    // the place, transition, marking or metadata key
    std::string detail;  // human-readable description of what differs
    // DeepSeek V4.1 Flash: the same differences in structured form (v0.2.8).
    // Empty for an addition or removal, whose detail has no two sides.
    std::vector<NetChangeField> fields;
};

// "place_added", "transition_changed", ... for machine-readable output.
const char *toString(NetChange::Kind kind);

// DeepSeek V4.1 Flash: a change declaration that contradicts the structural
// comparison (v0.2.9, TODO.md item 11). The declarations are review metadata;
// `diff` can see whether the element really changed, so it checks the two
// stories against each other.
struct AnnotationIssue {
    std::string element;  // "place p", "arc p -> t (pre)", ...
    std::string message;
};

struct NetDiff {
    std::string oldName, newName;
    std::string oldSpecVersion, newSpecVersion;
    std::string oldSutVersion, newSutVersion;
    std::string oldFingerprint, newFingerprint;
    std::vector<NetChange> changes;
    // DeepSeek V4.1 Flash: declarations that do not match the comparison
    // (v0.2.9, TODO.md item 11). Empty when no element uses declarations, so
    // an ordinary diff stays quiet.
    std::vector<AnnotationIssue> annotationIssues;

    bool identical() const { return changes.empty(); }

    // At least one "added"/"modified" declaration exists and contradicts the
    // structural comparison. `--strict-annotations` turns this into exit 1.
    bool hasAnnotationIssues() const { return !annotationIssues.empty(); }

    // The reachability graph is unchanged: labels, kinds, target/error
    // annotations, the strategy and the metadata may differ, but every edge
    // and every initial marking is the same. Every old edge therefore still
    // exists, so the old pheromone is structurally compatible; whether a
    // recorded run still replays depends on the observations it contains, and
    // the comparison cannot judge what the labels mean.
    bool graphCompatible() const { return oldFingerprint == newFingerprint; }

    // DeepSeek V4.1 Flash: at least one transition swapped a "crash" label
    // for a "fixed" one (or the other way round). The old campaign taught the
    // opposite of what the new specification claims, so its pheromone must not
    // be merged; `run --previous --reuse-log` refuses (doku section 46).
    bool hasCrashFixedSwap() const { return count(NetChange::Kind::CrashFixedSwap) > 0; }

    // DeepSeek V4.1 Flash: the graph is unchanged but a transition or marking
    // annotation changed (v0.2.5). The fingerprint cannot judge what a label
    // means, so `diff` prints a semantic-review caution for such a change.
    bool hasSemanticAnnotationChange() const
    {
        return graphCompatible()
               && (count(NetChange::Kind::TransitionChanged) > 0
                   || count(NetChange::Kind::MarkingChanged) > 0);
    }

    std::size_t count(NetChange::Kind kind) const;
};

NetDiff diffNets(const Net &oldNet, const Net &newNet);

}  // namespace pn
