// DeepSeek V4.1 Flash: temporal properties over place predicates (v0.3.7,
// TODO.md item T17; the design is journal.md section 35).
//
// A property is a finite-trace LTL formula over the model's places. A place
// atom `p` is true when the place holds at least one token; `p >= n` asks for
// n tokens. The temporal operators are ALWAYS (G), EVENTUALLY (F), NEXT (X)
// and UNTIL (U), with the usual Boolean connectives. The parser accepts the
// long words, the one-letter forms, and the symbolic spellings (->, &&, ||, !),
// then prints one canonical form: uppercase Boolean words, the short temporal
// operators G/F/X/U, minimal parentheses, and `p` for `p >= 1`. An operator
// whose word is also a place id takes its other spelling, since a real place
// always wins in the parser.
//
// The evaluator is three-valued: a belief with several possible markings
// makes an atom true only when every possible marking marks it, false only
// when none does, and unknown otherwise. A finite run is evaluated as LTLf:
// at the end of the trace, G and F have their finite-trace meanings and X at
// the last position is false. While the run is still open, an unresolved
// future is unknown, not true.
//
// `require` is a checked obligation: a definite true verdict is a
// satisfaction (the bonus of a target), a definite false verdict a violation
// (the effect of an error). `forbid` is its dual: the formula names what must
// not happen, so a definite true verdict is the violation and a false one the
// satisfaction. `seek` is a test goal: a true verdict is a satisfaction, and
// an unresolved or false verdict at the end is reported as unfinished, never
// as an error. An unresolved require or forbid formula is unfinished at the
// end. The formula is evaluated from the start of the run trace, as in LTLf:
// `p` tests the initial marking, `G p` every position, `F p` some position.
#pragma once

#include "model/Net.h"

#include <cstdint>
#include <string>
#include <vector>

namespace pn {

enum class TemporalTruth { False, Unknown, True };

enum class TemporalStatus {
    Pending,     // the run is still open and the formula is not decided
    Satisfied,   // the bonus of a target
    Violated,    // the effect of an error
    Unfinished   // the run ended without a definite verdict
};

const char *toString(TemporalStatus status);
bool parseTemporalStatus(const std::string &text, TemporalStatus &out);

// One property's verdict in one run. The formula travels with the verdict so
// a report can still name it after the model has changed.
struct TemporalResult {
    std::string name;
    TemporalKind kind = TemporalKind::Require;
    std::string formula;
    TemporalStatus status = TemporalStatus::Pending;
    std::uint32_t step = 0;  // credited step when the verdict became definite
};

enum class TemporalOp {
    Atom,
    Not,
    And,
    Or,
    Implies,
    Always,
    Eventually,
    Next,
    Until
};

struct TemporalNode {
    TemporalOp op = TemporalOp::Atom;
    PlaceIndex place = 0;       // Atom
    TokenCount threshold = 1;   // Atom: p >= threshold
    std::uint32_t left = 0;     // unary operand, or the left binary operand
    std::uint32_t right = 0;    // right binary operand
};

struct TemporalFormula {
    std::vector<TemporalNode> nodes;
    std::uint32_t root = 0;
};

// What one position of a run says about every place: the minimum and maximum
// token count over the belief's possible markings. A place is true when the
// minimum reaches the atom's threshold and false when the maximum does not;
// anything between is unknown.
struct TemporalValuation {
    std::vector<TokenCount> minTokens;
    std::vector<TokenCount> maxTokens;
    bool empty = true;  // no possible marking (an empty belief)
};

// Parses `text` against `net`'s places and writes the canonical form. On
// failure returns false and sets `error` to a human-readable message.
bool parseTemporalFormula(const Net &net, const std::string &text, TemporalFormula &out,
                          std::string &canonical, std::string &error);

// Evaluates the formula at trace position `pos`. With `atEnd` false the trace
// is a prefix and an unresolved future is Unknown; with `atEnd` true the
// trace is the whole run (LTLf).
TemporalTruth evaluateTemporal(const TemporalFormula &formula,
                               const std::vector<TemporalValuation> &trace,
                               std::size_t pos, bool atEnd);

}  // namespace pn
