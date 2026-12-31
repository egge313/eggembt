// Tests for temporal properties: the finite-trace LTL parser, canonical
// printer, three-valued evaluator, the run-time monitor from journal section
// 35, and the Session's bonus/violation/unfinished behaviour (v0.3.7, TODO.md
// item T17).
#include "FakeSut.h"
#include "MiniTest.h"
#include "engine/CoverageDb.h"
#include "engine/ReachabilityGraph.h"
#include "engine/Session.h"
#include "engine/TemporalMonitor.h"
#include "model/NetBuilder.h"
#include "model/Temporal.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <string>
#include <vector>
#include <sys/wait.h>
#include <unistd.h>

using namespace pn;
using testsut::FakeSut;

namespace {

Net formulaNet(std::initializer_list<const char *> names)
{
    NetBuilder b("temporal-formula");
    for (const char *name : names)
        b.place(name);
    return b.build();
}

bool canonical(const Net &net, const std::string &text, std::string &out, std::string &error)
{
    TemporalFormula formula;
    out.clear();
    error.clear();
    return parseTemporalFormula(net, text, formula, out, error);
}

void expectCanonical(const Net &net, const std::string &text, const std::string &want)
{
    TemporalFormula formula;
    std::string got;
    std::string error;
    const bool ok = parseTemporalFormula(net, text, formula, got, error);
    const std::string msg = text + " -> " + (ok ? got : error);
    T_VERIFY2(ok, minitest::cstr(msg));
    if (!ok)
        return;
    T_COMPARE(got, want);
    // The canonical form is a fixed point: parsing it back prints the same
    // text, so a load/write/reload cycle cannot drift.
    TemporalFormula again;
    std::string twice;
    std::string error2;
    const bool ok2 = parseTemporalFormula(net, got, again, twice, error2);
    const std::string msg2 = got + " -> " + (ok2 ? twice : error2);
    T_VERIFY2(ok2, minitest::cstr(msg2));
    if (ok2)
        T_COMPARE(twice, got);
}

TemporalValuation val(std::initializer_list<TokenCount> counts)
{
    TemporalValuation v;
    v.minTokens = counts;
    v.maxTokens = counts;
    v.empty = false;
    return v;
}

TemporalValuation range(std::initializer_list<TokenCount> mins,
                        std::initializer_list<TokenCount> maxs)
{
    TemporalValuation v;
    v.minTokens = mins;
    v.maxTokens = maxs;
    v.empty = false;
    return v;
}

TemporalTruth eval(const Net &net, const std::string &text,
                   const std::vector<TemporalValuation> &trace, std::size_t pos, bool atEnd)
{
    TemporalFormula formula;
    std::string canon;
    std::string error;
    if (!parseTemporalFormula(net, text, formula, canon, error)) {
        minitest::fail(__FILE__, __LINE__, text.c_str(), error.c_str());
        return TemporalTruth::Unknown;
    }
    return evaluateTemporal(formula, trace, pos, atEnd);
}

Net monitorNet(std::vector<TemporalProperty> props)
{
    NetBuilder b("temporal-monitor");
    const auto p = b.place("p");
    const auto q = b.place("q");
    const auto go = b.transition("go", TransitionKind::Controllable, "go");
    const auto back = b.transition("back", TransitionKind::Observable, "back");
    b.input(p, go).output(go, q);
    b.input(q, back).output(back, p);
    b.initial("start", {{p, 1}});
    b.targetMarking("done", {{q, 1}});
    Net net = b.build();
    net.properties = std::move(props);
    return net;
}

// The net used by the Session tests: one controllable step p -> q, with an
// intentional target at q so a completed run ends there.
Net goNet(std::vector<TemporalProperty> props)
{
    NetBuilder b("temporal-go");
    const auto p = b.place("p");
    const auto q = b.place("q");
    const auto go = b.transition("go", TransitionKind::Controllable, "go");
    b.input(p, go).output(go, q);
    b.initial("start", {{p, 1}});
    b.targetMarking("reached", {{q, 1}}, MatchMode::Exact, /*intentional=*/true);
    Net net = b.build();
    net.properties = std::move(props);
    return net;
}

// A self-loop on p with q never marked: the run completes at the intentional
// target after one "stay" step, so every pending property must be decided at
// the end of the finite trace.
Net stayNet(std::vector<TemporalProperty> props)
{
    NetBuilder b("temporal-stay");
    const auto p = b.place("p");
    b.place("q");
    const auto stay = b.transition("stay", TransitionKind::Controllable, "stay");
    b.input(p, stay).output(stay, p);
    b.initial("start", {{p, 1}});
    b.targetMarking("idle", {{p, 1}}, MatchMode::Exact, /*intentional=*/true);
    Net net = b.build();
    net.properties = std::move(props);
    return net;
}

SessionConfig temporalConfig()
{
    SessionConfig cfg;
    cfg.poll = std::chrono::milliseconds(2);
    cfg.plugin.quiescenceTimeoutMs = 30;
    cfg.idleTimeout = std::chrono::milliseconds(3000);
    cfg.stimulusAckTimeout = std::chrono::milliseconds(3000);
    cfg.maxRuns = 1;
    cfg.maxEventsPerRun = 20;
    return cfg;
}

bool contains(const std::string &text, const char *part)
{
    return text.find(part) != std::string::npos;
}

bool notesContain(const std::vector<std::string> &notes, const std::string &part)
{
    for (const std::string &n : notes)
        if (contains(n, part.c_str()))
            return true;
    return false;
}

EdgeId edgeOfTransition(const Session &session, const Net &net, const char *id)
{
    const auto t = net.findTransition(id);
    if (!t)
        return kNoEdge;
    for (EdgeId e = 0; e < session.graph().numEdges(); ++e)
        if (session.graph().edge(e).transition == *t)
            return e;
    return kNoEdge;
}

TemporalResidual makeResidual(const Net &net, const std::string &text)
{
    TemporalFormula formula;
    std::string canonical;
    std::string error;
    const bool ok = parseTemporalFormula(net, text, formula, canonical, error);
    T_VERIFY2(ok, (text + ": " + error).c_str());
    if (!ok)
        return TemporalResidual();
    return TemporalResidual(formula);
}

TemporalResidual makeCappedResidual(const Net &net)
{
    std::string text = "p U q";
    for (int i = 1; i < 25; ++i)
        text = "(" + text + ") U q";
    TemporalFormula formula;
    std::string canonical;
    std::string error;
    const bool ok = parseTemporalFormula(net, text, formula, canonical, error);
    T_VERIFY2(ok, error.c_str());
    TemporalResidual residual(formula);
    if (ok)
        residual.observe(val({1, 0}));
    T_VERIFY(residual.capped());
    return residual;
}

std::vector<std::string> sortedUniqueIds(std::vector<std::string> ids)
{
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    return ids;
}

// DeepSeek V4.1 Flash (T24 C.a): the stable residual ids a run reaches when
// it starts from the initial residual and observes the given valuations in
// order (the monitor also keeps the initial residual itself).
std::vector<std::string> residualIdsFor(const Net &net, const std::string &text,
                                        const std::vector<TemporalValuation> &observations)
{
    std::vector<std::string> ids;
    TemporalResidual residual = makeResidual(net, text);
    if (residual.valid())
        ids.push_back(residual.stableId(net));
    for (const TemporalValuation &observation : observations) {
        if (residual.valid())
            residual.observe(observation);
        if (residual.valid())
            ids.push_back(residual.stableId(net));
    }
    return sortedUniqueIds(ids);
}

}  // namespace

struct TstTemporal {
    void parsesAndCanonicalizesForms()
    {
        const Net net = formulaNet({"p", "q", "r", "p1", "p2", "p3", "done", "bad",
                                    "request", "grant", "pending", "tick"});
        // Atoms, thresholds and Boolean operators in every accepted spelling.
        expectCanonical(net, "p", "p");
        expectCanonical(net, "p >= 1", "p");
        expectCanonical(net, "p>=2", "p >= 2");
        expectCanonical(net, "p >= 4294967295", "p >= 4294967295");
        expectCanonical(net, "NOT p", "NOT p");
        expectCanonical(net, "!p", "NOT p");
        expectCanonical(net, "p AND q", "p AND q");
        expectCanonical(net, "p && q", "p AND q");
        expectCanonical(net, "p OR q", "p OR q");
        expectCanonical(net, "p || q", "p OR q");
        expectCanonical(net, "p IMPLIES q", "p IMPLIES q");
        expectCanonical(net, "p -> q", "p IMPLIES q");
        expectCanonical(net, "ALWAYS p", "G p");
        expectCanonical(net, "G p", "G p");
        expectCanonical(net, "EVENTUALLY p", "F p");
        expectCanonical(net, "F p", "F p");
        expectCanonical(net, "NEXT p", "X p");
        expectCanonical(net, "X p", "X p");
        expectCanonical(net, "p UNTIL q", "p U q");
        expectCanonical(net, "p U q", "p U q");

        // Precedence and minimal parentheses: IMPLIES < OR < AND < U < unary.
        expectCanonical(net, "p1 IMPLIES EVENTUALLY p2 AND ALWAYS p3",
                        "p1 IMPLIES F p2 AND G p3");
        expectCanonical(net, "(p1 -> F p2) AND G p3", "(p1 IMPLIES F p2) AND G p3");
        expectCanonical(net, "NOT (p AND q)", "NOT (p AND q)");
        expectCanonical(net, "p AND q OR r", "p AND q OR r");
        expectCanonical(net, "p AND (q OR r)", "p AND (q OR r)");
        expectCanonical(net, "NOT p AND q", "NOT p AND q");
        expectCanonical(net, "NOT (p AND q) OR r", "NOT (p AND q) OR r");
        expectCanonical(net, "NOT NOT p", "NOT NOT p");
        expectCanonical(net, "(NOT p)", "NOT p");
        expectCanonical(net, "NOT p U q", "NOT p U q");
        expectCanonical(net, "NOT (p U q)", "NOT (p U q)");
        expectCanonical(net, "p U q U r", "p U q U r");
        expectCanonical(net, "(p U q) U r", "(p U q) U r");
        expectCanonical(net, "p U (q U r)", "p U q U r");
        expectCanonical(net, "p U q AND r", "p U q AND r");
        expectCanonical(net, "p AND q U r", "p AND q U r");
        expectCanonical(net, "p -> q -> r", "p IMPLIES q IMPLIES r");
        expectCanonical(net, "(p -> q) -> r", "(p IMPLIES q) IMPLIES r");
        expectCanonical(net, "G (request -> F grant)", "G (request IMPLIES F grant)");
        expectCanonical(net, "pending U done", "pending U done");
        expectCanonical(net, "G (F tick)", "G F tick");
        expectCanonical(net, "F (G tick)", "F G tick");
        expectCanonical(net, "G NOT bad", "G NOT bad");
        expectCanonical(net, "(p >= 2) AND (q >= 3)", "p >= 2 AND q >= 3");
    }

    void printerAvoidsOperatorWordCollisions()
    {
        // A real place id always wins in the parser, so a canonical spelling
        // of an operator whose word collides uses its alternative.
        {
            const Net net = formulaNet({"G", "AND", "p"});
            expectCanonical(net, "ALWAYS G && AND", "ALWAYS G && AND");
            expectCanonical(net, "G", "G");
            expectCanonical(net, "AND", "AND");
        }
        {
            const Net net = formulaNet({"ALWAYS", "AND", "p"});
            expectCanonical(net, "ALWAYS", "ALWAYS");
            expectCanonical(net, "G ALWAYS && AND", "G ALWAYS && AND");
        }
        {
            const Net net = formulaNet({"NOT", "OR", "IMPLIES", "p"});
            expectCanonical(net, "! NOT", "! NOT");
            expectCanonical(net, "p || OR", "p || OR");
            expectCanonical(net, "p -> IMPLIES", "p -> IMPLIES");
        }
        {
            // Places named with the short temporal letters force the printer
            // to spell those operators out as words.
            const Net net = formulaNet({"U", "F", "X", "p"});
            expectCanonical(net, "p UNTIL U", "p UNTIL U");
            expectCanonical(net, "EVENTUALLY F", "EVENTUALLY F");
            expectCanonical(net, "NEXT X", "NEXT X");
            expectCanonical(net, "U", "U");
            expectCanonical(net, "F", "F");
            expectCanonical(net, "X", "X");
        }
        {
            // Places named with the long words force the short spellings.
            const Net net = formulaNet({"UNTIL", "EVENTUALLY", "NEXT", "p"});
            expectCanonical(net, "p U UNTIL", "p U UNTIL");
            expectCanonical(net, "F EVENTUALLY", "F EVENTUALLY");
            expectCanonical(net, "X NEXT", "X NEXT");
            expectCanonical(net, "UNTIL", "UNTIL");
            expectCanonical(net, "EVENTUALLY", "EVENTUALLY");
            expectCanonical(net, "NEXT", "NEXT");
        }
    }

    void rejectsMalformedFormulas()
    {
        const Net net = formulaNet({"p", "q"});
        const auto rejects = [&](const std::string &text, const char *part) {
            std::string out;
            std::string error;
            const bool ok = canonical(net, text, out, error);
            T_VERIFY2(!ok, (text + " unexpectedly parsed as " + out).c_str());
            if (!ok)
                T_VERIFY2(contains(error, part),
                          (text + " gave \"" + error + "\" not containing " + part).c_str());
        };
        rejects("", "empty");
        rejects(std::string(4097, ' '), "longer than 4096");
        rejects("z", "unknown place");
        rejects("p AND", "expected a place");
        rejects("p & q", "expected &&");
        rejects("p | q", "expected ||");
        rejects("p > q", "expected >=");
        rejects("p >= ", "expected a token count");
        rejects("p >= 0", "at least 1");
        rejects("p >= 2x", "whole number");
        rejects("p >= 4294967296", "does not fit in 32 bits");
        rejects("(p", "expected ')'");
        rejects("p)", "unexpected");
        rejects("()", "expected a place");
        rejects("p q", "unexpected");
        rejects("NOT", "expected a place");
        rejects("#", "unexpected character");
        rejects("p -> ", "expected a place");

        std::string deep;
        for (int i = 0; i < 140; ++i)
            deep += "NOT ";
        deep += "p";
        rejects(deep, "nested too deeply");

        // More than 2048 AST nodes: 1025 atoms and 1024 conjunctions fit in the
        // 4096-character limit but not in the node budget.
        std::string huge = "p";
        for (int i = 0; i < 1024; ++i)
            huge += "&&p";
        rejects(huge, "too many nodes");
    }

    void evaluatesBooleanAndTemporalOperators()
    {
        const Net net = formulaNet({"p", "q", "r"});
        // A trace element is one valuation of all places (p, q, r).
        const std::vector<TemporalValuation> both = {val({1, 1, 0}), val({1, 1, 0})};
        const std::vector<TemporalValuation> pOnly = {val({1, 0, 0}), val({1, 0, 0})};
        const std::vector<TemporalValuation> qOnly = {val({0, 1, 0}), val({0, 1, 0})};
        const std::vector<TemporalValuation> neither = {val({0, 0, 0}), val({0, 0, 0})};
        const std::vector<TemporalValuation> pThenBoth = {val({1, 0, 0}), val({1, 1, 0})};
        const std::vector<TemporalValuation> bothThenP = {val({1, 1, 0}), val({1, 0, 0})};
        const std::vector<TemporalValuation> pThenNone = {val({1, 0, 0}), val({0, 0, 0})};
        const std::vector<TemporalValuation> noneThenP = {val({0, 0, 0}), val({1, 0, 0})};

        // Boolean connectives.
        T_COMPARE(eval(net, "p AND q", both, 0, true), TemporalTruth::True);
        T_COMPARE(eval(net, "p AND q", pThenBoth, 0, true), TemporalTruth::False);
        T_COMPARE(eval(net, "p OR q", neither, 0, true), TemporalTruth::False);
        T_COMPARE(eval(net, "p OR q", qOnly, 0, true), TemporalTruth::True);
        T_COMPARE(eval(net, "NOT p", qOnly, 0, true), TemporalTruth::True);
        T_COMPARE(eval(net, "p IMPLIES q", pThenBoth, 0, true), TemporalTruth::False);
        T_COMPARE(eval(net, "p IMPLIES q", qOnly, 0, true), TemporalTruth::True);
        T_COMPARE(eval(net, "NOT p IMPLIES q", neither, 0, true), TemporalTruth::False);
        T_COMPARE(eval(net, "NOT p IMPLIES q", qOnly, 0, true), TemporalTruth::True);
        T_COMPARE(eval(net, "p >= 2", both, 0, true), TemporalTruth::False);

        // G is True only on a closed trace, False as soon as any position is.
        T_COMPARE(eval(net, "G p", pOnly, 0, false), TemporalTruth::Unknown);
        T_COMPARE(eval(net, "G p", pOnly, 0, true), TemporalTruth::True);
        T_COMPARE(eval(net, "G p", pThenNone, 0, false), TemporalTruth::False);
        T_COMPARE(eval(net, "G p", pThenNone, 0, true), TemporalTruth::False);

        // F becomes True as soon as a position witnesses it, False only at end.
        T_COMPARE(eval(net, "F q", pThenBoth, 0, false), TemporalTruth::True);
        T_COMPARE(eval(net, "F q", pThenBoth, 0, true), TemporalTruth::True);
        T_COMPARE(eval(net, "F q", pOnly, 0, false), TemporalTruth::Unknown);
        T_COMPARE(eval(net, "F q", pOnly, 0, true), TemporalTruth::False);

        // X reads the next position; past the end it is False (LTLf).
        T_COMPARE(eval(net, "X q", pThenBoth, 0, false), TemporalTruth::True);
        T_COMPARE(eval(net, "X q", pThenBoth, 0, true), TemporalTruth::True);
        T_COMPARE(eval(net, "X q", bothThenP, 0, true), TemporalTruth::False);
        T_COMPARE(eval(net, "X p", pThenNone, 1, false), TemporalTruth::Unknown);
        T_COMPARE(eval(net, "X p", pThenNone, 1, true), TemporalTruth::False);

        // Until: q must hold eventually while p holds before it.
        const std::vector<TemporalValuation> untilHit = {
            val({1, 0, 0}), val({1, 0, 0}), val({1, 1, 0})};
        const std::vector<TemporalValuation> untilMiss = {
            val({1, 0, 0}), val({1, 0, 0})};
        const std::vector<TemporalValuation> brokeEarly = {
            val({0, 0, 0}), val({1, 0, 0}), val({1, 1, 0})};
        T_COMPARE(eval(net, "p U q", untilHit, 0, true), TemporalTruth::True);
        T_COMPARE(eval(net, "p U q", untilHit, 0, false), TemporalTruth::True);
        T_COMPARE(eval(net, "p U q", untilMiss, 0, false), TemporalTruth::Unknown);
        T_COMPARE(eval(net, "p U q", untilMiss, 0, true), TemporalTruth::False);
        // p breaks before q is seen: False even before the trace ends and even
        // when q arrives later. q at the current position satisfies the until
        // at once, even when p is false.
        T_COMPARE(eval(net, "p U q", brokeEarly, 0, false), TemporalTruth::False);
        T_COMPARE(eval(net, "p U q", brokeEarly, 0, true), TemporalTruth::False);
        T_COMPARE(eval(net, "p U q", qOnly, 0, true), TemporalTruth::True);

        // Nested temporal operators.
        const std::vector<TemporalValuation> response = {
            val({1, 1, 0}), val({0, 1, 0}), val({1, 1, 0})};
        const std::vector<TemporalValuation> noResponse = {
            val({1, 0, 0}), val({1, 0, 0})};
        const std::vector<TemporalValuation> responseQ = {
            val({1, 0, 0}), val({0, 0, 0}), val({0, 1, 0})};
        T_COMPARE(eval(net, "G (p IMPLIES F q)", response, 0, true), TemporalTruth::True);
        T_COMPARE(eval(net, "G (p IMPLIES F q)", noResponse, 0, true), TemporalTruth::False);
        T_COMPARE(eval(net, "G (p IMPLIES F q)", responseQ, 0, true), TemporalTruth::True);
        // LTLf: G F p holds exactly when p holds at the last position, and
        // F G p holds when some suffix is all p.
        T_COMPARE(eval(net, "G F p", pThenNone, 0, true), TemporalTruth::False);
        T_COMPARE(eval(net, "G F p", noneThenP, 0, true), TemporalTruth::True);
        T_COMPARE(eval(net, "F G q", bothThenP, 0, true), TemporalTruth::False);
        T_COMPARE(eval(net, "F G p", {val({0, 0, 0}), val({1, 0, 0}), val({1, 0, 0})}, 0, true),
                  TemporalTruth::True);
    }

    void evaluatesThreeValuedBeliefs()
    {
        const Net net = formulaNet({"p", "q"});
        // One position where p is in [1, 2] and q is certainly false.
        const TemporalValuation straddle = range({1, 0}, {2, 0});
        const TemporalValuation certain = val({2, 0});
        const TemporalValuation absent = val({0, 0});

        // Atom truth depends on the threshold against the belief range.
        T_COMPARE(eval(net, "p >= 2", {straddle}, 0, true), TemporalTruth::Unknown);
        T_COMPARE(eval(net, "p >= 2", {certain}, 0, true), TemporalTruth::True);
        T_COMPARE(eval(net, "p >= 2", {absent}, 0, true), TemporalTruth::False);
        T_COMPARE(eval(net, "p", {straddle}, 0, true), TemporalTruth::True);
        T_COMPARE(eval(net, "p", {val({0, 0})}, 0, false), TemporalTruth::False);

        // An empty belief leaves every atom unknown.
        TemporalValuation empty;
        T_COMPARE(eval(net, "p", {empty}, 0, true), TemporalTruth::Unknown);
        T_COMPARE(eval(net, "NOT p", {empty}, 0, true), TemporalTruth::Unknown);

        // Kleene connectives: a definite answer wins over an unknown one.
        T_COMPARE(eval(net, "NOT (p >= 2)", {straddle}, 0, true), TemporalTruth::Unknown);
        T_COMPARE(eval(net, "(p >= 2) OR q", {range({1, 1}, {2, 1})}, 0, true), TemporalTruth::True);
        T_COMPARE(eval(net, "(p >= 2) AND q", {range({1, 0}, {2, 0})}, 0, true),
                  TemporalTruth::False);
        T_COMPARE(eval(net, "(p >= 2) AND q", {range({1, 1}, {2, 1})}, 0, true),
                  TemporalTruth::Unknown);
        T_COMPARE(eval(net, "(p >= 2) IMPLIES q", {range({1, 1}, {2, 1})}, 0, true),
                  TemporalTruth::True);
        T_COMPARE(eval(net, "(p >= 2) IMPLIES q", {range({1, 0}, {2, 0})}, 0, true),
                  TemporalTruth::Unknown);
        T_COMPARE(eval(net, "q IMPLIES (p >= 2)", {range({1, 0}, {2, 0})}, 0, true),
                  TemporalTruth::True);
        T_COMPARE(eval(net, "(p >= 2) OR q", {val({1, 0})}, 0, true), TemporalTruth::False);

        // Temporal operators over beliefs: one unknown position keeps G and F
        // undecided; a definite witness/falsification still decides them.
        const std::vector<TemporalValuation> mixed = {val({1, 1}), range({0, 0}, {1, 0})};
        T_COMPARE(eval(net, "G p", mixed, 0, true), TemporalTruth::Unknown);
        T_COMPARE(eval(net, "F p", mixed, 0, true), TemporalTruth::True);
        T_COMPARE(eval(net, "G p", {val({1, 1}), val({0, 0})}, 0, true), TemporalTruth::False);
        T_COMPARE(eval(net, "F p", {val({0, 0}), range({0, 0}, {1, 0})}, 0, true),
                  TemporalTruth::Unknown);
        T_COMPARE(eval(net, "F p", {range({0, 0}, {1, 0})}, 0, false), TemporalTruth::Unknown);
        // Until with an unknown q at the last position is unresolved; a later
        // certain q decides it true, and a broken p decides it false.
        T_COMPARE(eval(net, "p U q", {range({1, 0}, {1, 1}), val({1, 1})}, 0, true),
                  TemporalTruth::True);
        T_COMPARE(eval(net, "p U q", {range({1, 0}, {1, 1})}, 0, true),
                  TemporalTruth::Unknown);
        T_COMPARE(eval(net, "p U q", {val({1, 0}), val({0, 0})}, 0, true),
                  TemporalTruth::False);
    }


    void residualAgreesWithEvaluatorOverTraces()
    {
        const Net net = formulaNet({"p", "q", "r"});
        const std::vector<std::string> formulas = {
            "p", "NOT p", "p AND q", "p OR q", "p IMPLIES q",
            "G p", "F p", "X p", "G NOT p", "F (p AND q)",
            "p U q", "p U (q OR r)", "NOT (p U q)",
            "G (p IMPLIES q)", "G (p IMPLIES X q)", "G (p IMPLIES F q)",
            "F (G p)", "G (F p)", "(p U q) U r", "p U (q U r)",
            "G (p OR F q)", "F (p AND X q)", "p >= 2",
        };
        auto truthVal = [](int a, int b, int c) {
            TemporalValuation v;
            const auto set = [&](int mode) {
                if (mode == 0) {
                    v.minTokens.push_back(0);
                    v.maxTokens.push_back(0);
                } else if (mode == 1) {
                    v.minTokens.push_back(1);
                    v.maxTokens.push_back(1);
                } else if (mode == 2) {
                    v.minTokens.push_back(2);
                    v.maxTokens.push_back(2);
                } else if (mode == 3) {
                    v.minTokens.push_back(0);
                    v.maxTokens.push_back(1);
                } else {
                    v.minTokens.push_back(1);
                    v.maxTokens.push_back(2);
                }
            };
            set(a);
            set(b);
            set(c);
            v.empty = false;
            return v;
        };
        std::vector<TemporalValuation> alphabet;
        for (int a = 0; a < 5; ++a)
            for (int b = 0; b < 3; ++b)
                for (int c = 0; c < 3; ++c)
                    alphabet.push_back(truthVal(a, b, c));
        TemporalValuation empty;
        alphabet.push_back(empty);

        std::uint64_t state = 0x9e3779b97f4a7c15ull;
        const auto next = [&]() {
            state = state * 6364136223846793005ull + 1442695040888963407ull;
            return state >> 33;
        };
        for (const std::string &text : formulas) {
            TemporalFormula formula;
            std::string canon;
            std::string error;
            const bool parsed = parseTemporalFormula(net, text, formula, canon, error);
            T_VERIFY2(parsed, (text + ": " + error).c_str());
            if (!parsed)
                continue;
            TemporalResidual initial(formula);
            T_VERIFY(initial.valid());
            for (int round = 0; round < 60; ++round) {
                const std::size_t len = 1 + static_cast<std::size_t>(next() % 6);
                TemporalResidual res(formula);
                TemporalResidual twin(formula);
                std::vector<TemporalValuation> trace;
                for (std::size_t i = 0; i < len; ++i) {
                    const TemporalValuation &v = alphabet[next() % alphabet.size()];
                    trace.push_back(v);
                    const TemporalTruth got = res.observe(v);
                    const TemporalTruth twinTruth = twin.observe(v);
                    const TemporalTruth wantOpen = evaluateTemporal(formula, trace, 0, false);
                    if (got != wantOpen) {
                        const std::string msg = text + ": observe disagreed at step "
                                                + std::to_string(i);
                        minitest::fail(__FILE__, __LINE__, msg.c_str(), "");
                    }
                    T_COMPARE(twinTruth, got);
                    T_VERIFY(res == twin);
                    T_COMPARE(res.key(), twin.key());
                    T_COMPARE(res.text(net), twin.text(net));
                    T_COMPARE(res.atEnd(), evaluateTemporal(formula, trace, 0, true));
                }
            }
        }
    }

    void residualDecidesOpenPrefixesAndEnd()
    {
        const Net net = formulaNet({"p", "q"});
        const auto make = [&](const std::string &text) {
            TemporalFormula formula;
            std::string canon;
            std::string error;
            const bool ok = parseTemporalFormula(net, text, formula, canon, error);
            T_VERIFY2(ok, (text + ": " + error).c_str());
            return TemporalResidual(formula);
        };
        const TemporalValuation neither = val({0, 0});
        const TemporalValuation pOnly = val({1, 0});
        const TemporalValuation qOnly = val({0, 1});
        const TemporalValuation both = val({1, 1});
        const TemporalValuation qMaybe = range({0, 0}, {0, 1});

        {
            TemporalResidual res = make("F q");
            const std::uint64_t startKey = res.key();
            T_COMPARE(res.text(net), std::string("F q"));
            T_COMPARE(res.observe(neither), TemporalTruth::Unknown);
            T_COMPARE(res.atEnd(), TemporalTruth::False);
            T_COMPARE(res.key(), startKey);  // a false position leaves F q owed
            T_COMPARE(res.observe(both), TemporalTruth::True);
            T_COMPARE(res.atEnd(), TemporalTruth::True);
            T_COMPARE(res.text(net), std::string("TRUE"));
            T_VERIFY(res.key() != startKey);
        }
        {
            TemporalResidual res = make("G p");
            T_COMPARE(res.observe(pOnly), TemporalTruth::Unknown);
            T_COMPARE(res.atEnd(), TemporalTruth::True);
            T_COMPARE(res.text(net), std::string("G p"));
            T_COMPARE(res.observe(neither), TemporalTruth::False);
            T_COMPARE(res.atEnd(), TemporalTruth::False);
            T_COMPARE(res.text(net), std::string("FALSE"));
        }
        {
            TemporalResidual res = make("X q");
            T_COMPARE(res.observe(pOnly), TemporalTruth::Unknown);
            T_COMPARE(res.atEnd(), TemporalTruth::False);
            T_COMPARE(res.text(net), std::string("q"));
            T_COMPARE(res.observe(qOnly), TemporalTruth::True);
            T_COMPARE(res.atEnd(), TemporalTruth::True);
        }
        {
            TemporalResidual res = make("p U q");
            T_COMPARE(res.observe(pOnly), TemporalTruth::Unknown);
            T_COMPARE(res.atEnd(), TemporalTruth::False);
            T_COMPARE(res.observe(qOnly), TemporalTruth::True);

            TemporalResidual broke = make("p U q");
            T_COMPARE(broke.observe(pOnly), TemporalTruth::Unknown);
            T_COMPARE(broke.observe(neither), TemporalTruth::False);
            T_COMPARE(broke.atEnd(), TemporalTruth::False);
        }
        {
            TemporalResidual res = make("G (p IMPLIES X q)");
            T_COMPARE(res.observe(pOnly), TemporalTruth::Unknown);
            T_COMPARE(res.observe(neither), TemporalTruth::False);
            T_COMPARE(res.atEnd(), TemporalTruth::False);
        }
        {
            TemporalResidual res = make("q");
            T_COMPARE(res.observe(qMaybe), TemporalTruth::Unknown);
            T_COMPARE(res.atEnd(), TemporalTruth::Unknown);
            T_COMPARE(res.text(net), std::string("UNKNOWN"));
            T_VERIFY(!res.capped());
        }
    }

    void residualKeysAreCanonicalAndIndependentOfSyntax()
    {
        const Net net = formulaNet({"p", "q"});
        const auto make = [&](const std::string &text) {
            TemporalFormula formula;
            std::string canon;
            std::string error;
            const bool ok = parseTemporalFormula(net, text, formula, canon, error);
            T_VERIFY2(ok, (text + ": " + error).c_str());
            return TemporalResidual(formula);
        };
        const TemporalValuation neither = val({0, 0});
        const TemporalValuation both = val({1, 1});

        TemporalResidual a = make("p OR q");
        TemporalResidual b = make("q OR p");
        T_VERIFY(a == b);
        T_COMPARE(a.key(), b.key());
        T_COMPARE(a.text(net), b.text(net));

        TemporalResidual c = make("p IMPLIES q");
        TemporalResidual d = make("NOT p OR q");
        T_VERIFY(c == d);
        T_COMPARE(c.key(), d.key());
        T_COMPARE(c.text(net), d.text(net));
        T_COMPARE(c.observe(both), TemporalTruth::True);
        T_COMPARE(d.observe(both), TemporalTruth::True);
        T_VERIFY(c == d);

        TemporalResidual e = make("F (p OR q)");
        TemporalResidual f = make("F (q OR p)");
        T_VERIFY(e == f);
        T_COMPARE(e.key(), f.key());
        T_COMPARE(e.observe(neither), TemporalTruth::Unknown);
        T_COMPARE(f.observe(neither), TemporalTruth::Unknown);
        T_VERIFY(e == f);
        T_COMPARE(e.key(), f.key());
        T_COMPARE(e.observe(both), TemporalTruth::True);
        T_COMPARE(f.observe(both), TemporalTruth::True);
        T_VERIFY(e == f);
        T_COMPARE(e.text(net), std::string("TRUE"));
    }

    void residualCapsGrowthConservatively()
    {
        {
            NetBuilder b("large-residual");
            std::vector<PlaceIndex> places;
            for (int i = 0; i < 260; ++i)
                places.push_back(b.place("p" + std::to_string(i)));
            const Net net = b.build();
            std::string text = "X (p0";
            for (int i = 1; i < 260; ++i)
                text += " AND p" + std::to_string(i);
            text += ")";
            TemporalFormula formula;
            std::string canon;
            std::string error;
            const bool ok = parseTemporalFormula(net, text, formula, canon, error);
            T_VERIFY2(ok, error.c_str());
            TemporalValuation all;
            all.minTokens.assign(260, 1);
            all.maxTokens.assign(260, 1);
            all.empty = false;
            TemporalResidual res(formula);
            T_VERIFY(!res.capped());
            T_COMPARE(res.observe(all), TemporalTruth::Unknown);  // the X shifts the big AND
            T_VERIFY(!res.capped());  // the initial formula size raises the cap
            T_COMPARE(res.observe(all), TemporalTruth::True);
            T_VERIFY(!res.capped());
        }
        {
            const Net net = formulaNet({"p", "q"});
            std::string text = "p U q";
            for (int i = 1; i < 25; ++i)
                text = "(" + text + ") U q";
            TemporalFormula formula;
            std::string canon;
            std::string error;
            const bool ok = parseTemporalFormula(net, text, formula, canon, error);
            T_VERIFY2(ok, error.c_str());
            TemporalResidual res(formula);
            T_VERIFY(!res.capped());
            const TemporalValuation pOnly = val({1, 0});
            T_COMPARE(res.observe(pOnly), TemporalTruth::Unknown);
            T_VERIFY(res.capped());
            T_COMPARE(res.text(net), std::string("UNKNOWN"));
            T_COMPARE(res.atEnd(), TemporalTruth::Unknown);
            T_COMPARE(res.observe(pOnly), TemporalTruth::Unknown);
            T_COMPARE(res.atEnd(), TemporalTruth::Unknown);
        }
    }

    void monitorLatchesVerdictsAtTheCreditedStep()
    {
        const Net net = monitorNet({
            {"never-q", TemporalKind::Require, "G NOT q"},
            {"find-q", TemporalKind::Seek, "F q"},
        });
        ReachabilityGraph rg(net);
        const StateId s0 = rg.addInitial(0);
        rg.expand(s0);
        const auto go = net.findTransition("go");
        T_VERIFY(go.has_value());
        const auto goEdge = rg.findEdge(s0, *go);
        T_VERIFY(goEdge.has_value());
        const StateId s1 = rg.edge(*goEdge).target;

        TemporalMonitor monitor(net, rg);
        T_VERIFY(monitor.active());
        monitor.beginRun({s0});
        TemporalMonitor::Update u = monitor.check(false);
        T_VERIFY(!u.violated);
        T_VERIFY(u.satisfied.empty());
        T_VERIFY(u.results.size() == 2);
        for (const TemporalResult &r : u.results)
            T_COMPARE(r.status, TemporalStatus::Pending);

        // After the single credited step p -> q, G NOT q is violated and F q is
        // satisfied, both at step 1.
        RunStep step;
        step.target = s1;
        monitor.observe({step}, {s1});
        u = monitor.check(false);
        T_VERIFY(u.violated);
        T_COMPARE(u.violatedName, std::string("never-q"));
        T_COMPARE(u.violatedFormula, std::string("G NOT q"));
        T_COMPARE(u.satisfied.size(), std::size_t(1));
        if (!u.satisfied.empty())
            T_COMPARE(u.satisfied[0], std::string("find-q"));
        T_COMPARE(u.results[0].status, TemporalStatus::Violated);
        T_COMPARE(u.results[0].step, std::uint32_t(1));
        T_COMPARE(u.results[1].status, TemporalStatus::Satisfied);
        T_COMPARE(u.results[1].step, std::uint32_t(1));

        // Verdicts latch: a second check reports neither again.
        u = monitor.check(false);
        T_VERIFY(!u.violated);
        T_VERIFY(u.satisfied.empty());
        T_COMPARE(u.results[0].status, TemporalStatus::Violated);
        T_COMPARE(u.results[1].status, TemporalStatus::Satisfied);
    }

    void monitorDecidesForbidAndFinishesUnresolvedAtEnd()
    {
        // A closed trace with q never marked: G NOT q holds, F q is false,
        // so require G NOT q and forbid F q are satisfied, seek F q is
        // unfinished, and require F q is violated.
        {
            const Net net = monitorNet({
                {"always-safe", TemporalKind::Require, "G NOT q"},
                {"never-q", TemporalKind::Forbid, "F q"},
                {"seek-q", TemporalKind::Seek, "F q"},
                {"must-see-q", TemporalKind::Require, "F q"},
            });
            ReachabilityGraph rg(net);
            const StateId s0 = rg.addInitial(0);
            TemporalMonitor monitor(net, rg);
            monitor.beginRun({s0});
            TemporalMonitor::Update u = monitor.check(false);
            for (const TemporalResult &r : u.results)
                T_COMPARE(r.status, TemporalStatus::Pending);
            u = monitor.check(true);
            T_VERIFY(u.violated);
            T_COMPARE(u.violatedName, std::string("must-see-q"));
            T_COMPARE(u.satisfied.size(), std::size_t(2));
            T_COMPARE(u.results[0].status, TemporalStatus::Satisfied);
            T_COMPARE(u.results[0].step, std::uint32_t(0));
            T_COMPARE(u.results[1].status, TemporalStatus::Satisfied);
            T_COMPARE(u.results[2].status, TemporalStatus::Unfinished);
            T_COMPARE(u.results[2].step, std::uint32_t(0));
            T_COMPARE(u.results[3].status, TemporalStatus::Violated);
            T_COMPARE(u.results[3].step, std::uint32_t(0));
        }

        // A belief that straddles q (one state with q, one without) keeps
        // every atom about q unknown even at the end: no invented verdict.
        {
            const Net net = monitorNet({
                {"need-q", TemporalKind::Require, "q"},
                {"forbid-q", TemporalKind::Forbid, "q"},
                {"seek-q", TemporalKind::Seek, "q"},
            });
            ReachabilityGraph rg(net);
            const StateId s0 = rg.addInitial(0);
            rg.expand(s0);
            const auto go = net.findTransition("go");
            const StateId s1 = rg.edge(*rg.findEdge(s0, *go)).target;
            TemporalMonitor monitor(net, rg);
            monitor.beginRun({s0, s1});
            TemporalMonitor::Update u = monitor.check(false);
            for (const TemporalResult &r : u.results)
                T_COMPARE(r.status, TemporalStatus::Pending);
            u = monitor.check(true);
            T_VERIFY(!u.violated);
            T_VERIFY(u.satisfied.empty());
            for (const TemporalResult &r : u.results)
                T_COMPARE(r.status, TemporalStatus::Unfinished);
        }
    }

    // DeepSeek V4.1 Flash (T24 C.a): the monitor's property-coverage core
    // records reached residuals, vacuity and response antecedents on real
    // beliefs while leaving the default monitor output untouched.
    void monitorCoverageRecordsResidualsAndVacuity()
    {
        const Net net = monitorNet({
            {"find-q", TemporalKind::Seek, "F q"},
            {"never-q", TemporalKind::Require, "G NOT q"},
            {"respond", TemporalKind::Require, "G (p IMPLIES F q)"},
            {"plain", TemporalKind::Require, "p"},
        });
        ReachabilityGraph rg(net);
        const StateId s0 = rg.addInitial(0);
        rg.expand(s0);
        const auto goEdge = rg.findEdge(s0, *net.findTransition("go"));
        T_VERIFY(goEdge.has_value());
        const StateId s1 = rg.edge(*goEdge).target;
        const TemporalValuation atP = val({1, 0});
        const TemporalValuation atQ = val({0, 1});

        TemporalMonitor monitor(net, rg, true);
        T_VERIFY(monitor.propertyCoverage());
        T_COMPARE(monitor.results().size(), std::size_t(4));
        for (const TemporalResult &r : monitor.results()) {
            T_VERIFY(!r.coverageRecorded);
            T_VERIFY(r.residualsReached.empty());
            T_VERIFY(r.vacuous);
            T_VERIFY(!r.antecedentApplicable);
            T_VERIFY(!r.antecedentTriggered);
        }
        // Coverage off stays at the historical defaults, including for a
        // response-shaped property.
        TemporalMonitor off(net, rg);
        T_VERIFY(!off.propertyCoverage());
        off.beginRun({s0});
        for (const TemporalResult &r : off.results()) {
            T_VERIFY(!r.coverageRecorded);
            T_VERIFY(r.residualsReached.empty());
            T_VERIFY(r.vacuous);
            T_VERIFY(!r.antecedentApplicable);
            T_VERIFY(!r.antecedentTriggered);
        }

        monitor.beginRun({s0});
        {
            const std::vector<TemporalResult> &rows = monitor.results();
            T_COMPARE(rows[0].residualsReached,
                      residualIdsFor(net, "F q", {atP}));
            T_VERIFY(rows[0].coverageRecorded);
            T_VERIFY(rows[0].vacuous);
            T_VERIFY(!rows[0].antecedentApplicable);
            T_VERIFY(!rows[0].antecedentTriggered);

            T_COMPARE(rows[1].residualsReached,
                      residualIdsFor(net, "G NOT q", {atP}));
            T_VERIFY(rows[1].vacuous);
            T_VERIFY(!rows[1].antecedentApplicable);

            T_COMPARE(rows[2].residualsReached,
                      residualIdsFor(net, "G (p IMPLIES F q)", {atP}));
            T_VERIFY(rows[2].residualsReached.size() >= 2);
            T_VERIFY(!rows[2].vacuous);
            T_VERIFY(rows[2].antecedentApplicable);
            T_VERIFY(rows[2].antecedentTriggered);

            T_COMPARE(rows[3].residualsReached, residualIdsFor(net, "p", {atP}));
            T_VERIFY(!rows[3].vacuous);
            T_VERIFY(!rows[3].antecedentApplicable);
            T_VERIFY(!rows[3].antecedentTriggered);
        }

        // The coverage-on monitor must give the same verdicts as coverage-off.
        TemporalMonitor::Update onUpdate = monitor.check(false);
        TemporalMonitor::Update offUpdate = off.check(false);
        T_COMPARE(onUpdate.results.size(), offUpdate.results.size());
        T_COMPARE(onUpdate.violated, offUpdate.violated);
        T_COMPARE(onUpdate.satisfied, offUpdate.satisfied);
        for (std::size_t i = 0; i < onUpdate.results.size() && i < offUpdate.results.size(); ++i) {
            T_COMPARE(onUpdate.results[i].status, offUpdate.results[i].status);
            T_COMPARE(onUpdate.results[i].step, offUpdate.results[i].step);
            T_COMPARE(onUpdate.results[i].name, offUpdate.results[i].name);
            T_COMPARE(onUpdate.results[i].formula, offUpdate.results[i].formula);
        }
        T_COMPARE(onUpdate.results[3].status, TemporalStatus::Satisfied);

        RunStep step;
        step.edge = *goEdge;
        step.target = s1;
        monitor.observe({step}, {s1});
        off.observe({step}, {s1});
        onUpdate = monitor.check(false);
        offUpdate = off.check(false);
        T_COMPARE(onUpdate.violated, offUpdate.violated);
        T_COMPARE(onUpdate.satisfied, offUpdate.satisfied);
        for (std::size_t i = 0; i < onUpdate.results.size() && i < offUpdate.results.size(); ++i) {
            T_COMPARE(onUpdate.results[i].status, offUpdate.results[i].status);
            T_COMPARE(onUpdate.results[i].step, offUpdate.results[i].step);
        }
        {
            const std::vector<TemporalResult> &rows = monitor.results();
            T_COMPARE(rows[0].residualsReached,
                      residualIdsFor(net, "F q", {atP, atQ}));
            T_VERIFY(!rows[0].vacuous);
            T_COMPARE(rows[1].residualsReached,
                      residualIdsFor(net, "G NOT q", {atP, atQ}));
            T_VERIFY(!rows[1].vacuous);
            T_COMPARE(rows[2].residualsReached,
                      residualIdsFor(net, "G (p IMPLIES F q)", {atP, atQ}));
            T_VERIFY(!rows[2].vacuous);
            T_VERIFY(rows[2].antecedentTriggered);
            T_COMPARE(rows[3].residualsReached,
                      residualIdsFor(net, "p", {atP, atQ}));
            T_VERIFY(!rows[3].vacuous);
        }
        // The response residual leaves its initial state at p and returns to
        // it at q; the vacuity tracker latches non-vacuous.
        {
            TemporalResidual initial = makeResidual(net, "G (p IMPLIES F q)");
            TemporalResidual afterP = initial;
            afterP.observe(atP);
            T_VERIFY(!(afterP == initial));
            TemporalResidual afterQ = afterP;
            afterQ.observe(atQ);
            T_VERIFY(afterQ == initial);
        }

        // A new run resets the reached set and the vacuity latch.
        monitor.beginRun({s0});
        const std::vector<TemporalResult> &fresh = monitor.results();
        T_COMPARE(fresh[0].residualsReached, residualIdsFor(net, "F q", {atP}));
        T_VERIFY(fresh[0].vacuous);
        T_COMPARE(fresh[1].residualsReached,
                  residualIdsFor(net, "G NOT q", {atP}));
        T_VERIFY(fresh[1].vacuous);
    }

    void monitorCoverageAntecedentNeedsDefiniteTrue()
    {
        const Net net = monitorNet({
            {"resp-implies", TemporalKind::Require, "G (p IMPLIES F q)"},
            {"resp-or", TemporalKind::Require, "G (NOT p OR F q)"},
            {"safety", TemporalKind::Require, "G NOT q"},
        });
        ReachabilityGraph rg(net);
        const StateId s0 = rg.addInitial(0);
        rg.expand(s0);
        const auto goEdge = rg.findEdge(s0, *net.findTransition("go"));
        T_VERIFY(goEdge.has_value());
        const StateId s1 = rg.edge(*goEdge).target;
        const TemporalValuation amb = range({0, 0}, {1, 1});
        const TemporalValuation atP = val({1, 0});
        const TemporalValuation atQ = val({0, 1});

        TemporalMonitor monitor(net, rg, true);
        monitor.beginRun({s0, s1});
        {
            const std::vector<TemporalResult> &rows = monitor.results();
            T_VERIFY(rows[0].coverageRecorded);
            T_VERIFY(rows[0].antecedentApplicable);
            T_VERIFY(!rows[0].antecedentTriggered);  // p is Unknown, never True
            T_VERIFY(rows[1].antecedentApplicable);
            T_VERIFY(!rows[1].antecedentTriggered);
            T_VERIFY(!rows[2].antecedentApplicable);
            T_VERIFY(!rows[2].antecedentTriggered);
            T_COMPARE(rows[0].residualsReached,
                      residualIdsFor(net, "G (p IMPLIES F q)", {amb}));
            T_COMPARE(rows[1].residualsReached,
                      residualIdsFor(net, "G (NOT p OR F q)", {amb}));
        }
        // Same-step refinement replaces the last trace position and evaluates
        // the antecedent on the refined valuation: now p is definitely True.
        monitor.observe({}, {s0});
        {
            const std::vector<TemporalResult> &rows = monitor.results();
            T_VERIFY(rows[0].antecedentTriggered);
            T_VERIFY(rows[1].antecedentTriggered);
            T_VERIFY(!rows[0].vacuous);
            // The refined position replaces the ambiguous last residual.
            T_COMPARE(rows[0].residualsReached,
                      residualIdsFor(net, "G (p IMPLIES F q)", {atP}));
            T_COMPARE(rows[1].residualsReached,
                      residualIdsFor(net, "G (NOT p OR F q)", {atP}));
        }

        // At the q marking p is definitely false: applicable, not triggered,
        // and the residual does not move, so the run is vacuous so far.
        monitor.beginRun({s1});
        {
            const std::vector<TemporalResult> &rows = monitor.results();
            T_VERIFY(rows[0].antecedentApplicable);
            T_VERIFY(!rows[0].antecedentTriggered);
            T_VERIFY(rows[0].vacuous);
            T_COMPARE(rows[0].residualsReached,
                      residualIdsFor(net, "G (p IMPLIES F q)", {atQ}));
        }
        RunStep step;
        step.edge = *goEdge;
        step.target = s0;
        monitor.observe({step}, {s0});
        {
            const std::vector<TemporalResult> &rows = monitor.results();
            T_VERIFY(rows[0].antecedentTriggered);
            T_VERIFY(rows[1].antecedentTriggered);
            T_VERIFY(!rows[0].vacuous);
            T_VERIFY(!rows[2].antecedentApplicable);
            T_VERIFY(!rows[2].antecedentTriggered);
        }
    }

    void monitorCoverageRefinesLastPositionAndHandlesInvalid()
    {
        const Net net = monitorNet({
            {"need-q", TemporalKind::Require, "q"},
            {"never-q", TemporalKind::Require, "G NOT q"},
        });
        ReachabilityGraph rg(net);
        const StateId s0 = rg.addInitial(0);
        rg.expand(s0);
        const auto goEdge = rg.findEdge(s0, *net.findTransition("go"));
        T_VERIFY(goEdge.has_value());
        const StateId s1 = rg.edge(*goEdge).target;
        const TemporalValuation amb = range({0, 0}, {1, 1});
        const TemporalValuation atP = val({1, 0});
        const TemporalValuation atQ = val({0, 1});

        TemporalMonitor monitor(net, rg, true);
        monitor.beginRun({s0, s1});
        // Refine the initial step's belief at the same step count: the last
        // residual must be recomputed from the initial residual, not from the
        // transient ambiguous residual.
        monitor.observe({}, {s0});
        TemporalResidual exactQ = makeResidual(net, "q");
        exactQ.observe(atP);
        T_COMPARE(exactQ.constantTruth(), TemporalTruth::False);
        TemporalResidual ambQ = makeResidual(net, "q");
        ambQ.observe(amb);
        T_COMPARE(ambQ.constantTruth(), TemporalTruth::Unknown);
        {
            const std::vector<TemporalResult> &rows = monitor.results();
            // The refinement replaces the ambiguous last position: only the
            // initial residual and the recomputed definite one were reached.
            T_COMPARE(rows[0].residualsReached,
                      residualIdsFor(net, "q", {atP}));
            T_VERIFY(!rows[0].vacuous);
        }
        // The refined trace is definite: q is absent, so Require q violates.
        TemporalMonitor::Update update = monitor.check(false);
        T_VERIFY(update.violated);
        T_COMPARE(update.violatedName, std::string("need-q"));
        T_VERIFY(update.results[0].status == TemporalStatus::Violated);

        // A new step progresses from the recomputed residual: G NOT q at q=0
        // stays initial, then at q=1 becomes FALSE. A stale UNKNOWN residual
        // could not recover to FALSE.
        RunStep step;
        step.edge = *goEdge;
        step.target = s1;
        monitor.observe({step}, {s1});
        TemporalResidual falseResidual = makeResidual(net, "G NOT q");
        falseResidual.observe(atQ);
        T_VERIFY(falseResidual.constantTruth() == TemporalTruth::False);
        const std::vector<TemporalResult> &rows = monitor.results();
        const std::string falseId = falseResidual.stableId(net);
        T_VERIFY(std::find(rows[1].residualsReached.begin(),
                           rows[1].residualsReached.end(), falseId)
                 != rows[1].residualsReached.end());
        {
            // The final trace is [atP, atQ]: G NOT q stays initial at s0
            // (where q is absent) and becomes FALSE at q.
            T_COMPARE(rows[1].residualsReached,
                      residualIdsFor(net, "G NOT q", {atP, atQ}));
        }

        // An unparsable formula has no residual: the run is still marked as
        // coverage-recorded with no reached ids and the vacuous default.
        Net bad = monitorNet({{"bad", TemporalKind::Require, "q AND"}});
        ReachabilityGraph badRg(bad);
        const StateId bs = badRg.addInitial(0);
        TemporalMonitor badMonitor(bad, badRg, true);
        badMonitor.beginRun({bs});
        const std::vector<TemporalResult> &badRows = badMonitor.results();
        T_COMPARE(badRows.size(), std::size_t(1));
        T_VERIFY(badRows[0].coverageRecorded);
        T_VERIFY(badRows[0].residualsReached.empty());
        T_VERIFY(badRows[0].vacuous);
        T_VERIFY(!badRows[0].antecedentApplicable);
        T_VERIFY(!badRows[0].antecedentTriggered);
    }

    // DeepSeek V4.1 Flash (T24 C.a): a real run records per-property residual
    // coverage only with --property-coverage; the recorded facts travel with
    // the persisted run and replay/adopt keeps them unchanged.
    void sessionCoverageRecordsRealRunsAndRestoreAdopts()
    {
        const Net net = goNet({
            {"find-q", TemporalKind::Seek, "F q"},
            {"respond", TemporalKind::Require, "G (p IMPLIES F q)"},
            {"never-q", TemporalKind::Require, "G NOT q"},
        });
        const TemporalValuation atP = val({1, 0});
        const TemporalValuation atQ = val({0, 1});
        const std::vector<std::string> expectedSeek = residualIdsFor(net, "F q", {atP, atQ});
        const std::vector<std::string> expectedRespond =
            residualIdsFor(net, "G (p IMPLIES F q)", {atP, atQ});
        const std::vector<std::string> expectedNever =
            residualIdsFor(net, "G NOT q", {atP, atQ});

        {   // Default off: no run records coverage fields.
            SessionConfig cfg = temporalConfig();
            std::vector<PersistedRun> saved;
            cfg.runSink = [&saved](const PersistedRun &r) { saved.push_back(r); };
            Session session(net, cfg);
            FakeSut sut(net);
            const RunReport rep = session.runOnce(sut);
            T_COMPARE(rep.temporal.size(), std::size_t(3));
            for (const TemporalResult &r : rep.temporal) {
                T_VERIFY(!r.coverageRecorded);
                T_VERIFY(r.residualsReached.empty());
                T_VERIFY(r.vacuous);
                T_VERIFY(!r.antecedentApplicable);
                T_VERIFY(!r.antecedentTriggered);
            }
            T_COMPARE(saved.size(), std::size_t(1));
            if (saved.size() == 1)
                for (const TemporalResult &r : saved[0].temporal)
                    T_VERIFY(!r.coverageRecorded);
        }

        std::vector<PersistedRun> saved;
        {
            SessionConfig cfg = temporalConfig();
            cfg.propertyCoverage = true;
            cfg.runSink = [&saved](const PersistedRun &r) { saved.push_back(r); };
            Session session(net, cfg);
            T_VERIFY(session.config().propertyCoverage);
            T_VERIFY(session.ants().propertyCoverageOn());
            FakeSut sut(net);
            const RunReport rep = session.runOnce(sut);
            T_COMPARE(rep.outcome, RunOutcome::PropertyViolated);
            T_COMPARE(rep.temporal.size(), std::size_t(3));
            if (rep.temporal.size() == 3) {
                const TemporalResult &findQ = rep.temporal[0];
                T_VERIFY(findQ.coverageRecorded);
                T_COMPARE(findQ.residualsReached, expectedSeek);
                T_VERIFY(!findQ.vacuous);
                T_VERIFY(!findQ.antecedentApplicable);
                T_VERIFY(!findQ.antecedentTriggered);

                const TemporalResult &respond = rep.temporal[1];
                T_VERIFY(respond.coverageRecorded);
                T_COMPARE(respond.residualsReached, expectedRespond);
                T_VERIFY(!respond.vacuous);
                T_VERIFY(respond.antecedentApplicable);
                T_VERIFY(respond.antecedentTriggered);

                const TemporalResult &neverQ = rep.temporal[2];
                T_VERIFY(neverQ.coverageRecorded);
                T_COMPARE(neverQ.residualsReached, expectedNever);
                T_VERIFY(!neverQ.vacuous);
                T_VERIFY(!neverQ.antecedentApplicable);
                T_VERIFY(!neverQ.antecedentTriggered);
            }
            const RunRecord &recorded = session.coverage().run(rep.id);
            T_COMPARE(recorded.temporal.size(), rep.temporal.size());
            if (recorded.temporal.size() == rep.temporal.size()) {
                for (std::size_t i = 0; i < rep.temporal.size(); ++i) {
                    T_COMPARE(recorded.temporal[i].coverageRecorded,
                              rep.temporal[i].coverageRecorded);
                    T_COMPARE(recorded.temporal[i].residualsReached,
                              rep.temporal[i].residualsReached);
                    T_COMPARE(recorded.temporal[i].vacuous, rep.temporal[i].vacuous);
                    T_COMPARE(recorded.temporal[i].antecedentApplicable,
                              rep.temporal[i].antecedentApplicable);
                    T_COMPARE(recorded.temporal[i].antecedentTriggered,
                              rep.temporal[i].antecedentTriggered);
                }
            }
        }
        T_COMPARE(saved.size(), std::size_t(1));
        if (saved.size() == 1) {
            T_COMPARE(saved[0].temporal.size(), std::size_t(3));
            if (saved[0].temporal.size() == 3) {
                T_VERIFY(saved[0].temporal[0].coverageRecorded);
                T_COMPARE(saved[0].temporal[0].residualsReached, expectedSeek);
                T_VERIFY(!saved[0].temporal[0].vacuous);
                T_COMPARE(saved[0].temporal[1].residualsReached, expectedRespond);
                T_VERIFY(saved[0].temporal[1].antecedentApplicable);
                T_VERIFY(saved[0].temporal[1].antecedentTriggered);
                T_COMPARE(saved[0].temporal[2].residualsReached, expectedNever);
            }
            // Replaying the persisted run adopts the recorded coverage even
            // when the restoring session leaves the flag off.
            Session restored(net, temporalConfig());
            const ReplayResult rr = restored.restore(saved[0]);
            T_VERIFY(rr.ok);
            if (rr.ok) {
                const RunRecord &rec = restored.coverage().run(0);
                T_COMPARE(rec.temporal.size(), std::size_t(3));
                if (rec.temporal.size() == 3) {
                    T_COMPARE(rec.temporal[0].residualsReached, expectedSeek);
                    T_VERIFY(!rec.temporal[0].vacuous);
                    T_COMPARE(rec.temporal[1].residualsReached, expectedRespond);
                    T_VERIFY(rec.temporal[1].antecedentApplicable);
                    T_VERIFY(rec.temporal[1].antecedentTriggered);
                    T_COMPARE(rec.temporal[2].residualsReached, expectedNever);
                }
            }
        }

        // Setting the colony's spelling alone also enables the shared switch.
        SessionConfig antsCfg = temporalConfig();
        antsCfg.ants.propertyCoverage = true;
        Session antsSession(net, antsCfg);
        T_VERIFY(antsSession.config().propertyCoverage);
        T_VERIFY(antsSession.ants().propertyCoverageOn());
    }

    void sessionViolationOnRequireEndsPropertyViolated()
    {
        const Net net = goNet({{"never-q", TemporalKind::Require, "G NOT q"}});
        FakeSut sut(net);
        SessionConfig cfg = temporalConfig();
        Session session(net, cfg);
        const RunReport rep = session.runOnce(sut);
        T_COMPARE(rep.outcome, RunOutcome::PropertyViolated);
        T_VERIFY(contains(rep.detail, "never-q"));
        T_VERIFY(contains(rep.detail, "G NOT q"));
        T_VERIFY(!rep.usageCap);
        T_COMPARE(rep.temporal.size(), std::size_t(1));
        if (!rep.temporal.empty()) {
            T_COMPARE(rep.temporal[0].name, std::string("never-q"));
            T_COMPARE(rep.temporal[0].kind, TemporalKind::Require);
            T_COMPARE(rep.temporal[0].formula, std::string("G NOT q"));
            T_COMPARE(rep.temporal[0].status, TemporalStatus::Violated);
            T_COMPARE(rep.temporal[0].step, std::uint32_t(1));
        }
        T_VERIFY(notesContain(rep.notes, "temporal property 'never-q' violated"));
        const RunRecord &rec = session.coverage().run(rep.id);
        T_COMPARE(rec.outcome, RunOutcome::PropertyViolated);
        T_COMPARE(rec.temporal.size(), std::size_t(1));
        if (!rec.temporal.empty())
            T_COMPARE(rec.temporal[0].status, TemporalStatus::Violated);
    }

    void sessionForbidIsTheDualAndFiresAtTheStart()
    {
        // forbid F q: reaching q makes the forbidden formula true.
        {
            const Net net = goNet({{"forbid-q", TemporalKind::Forbid, "F q"}});
            FakeSut sut(net);
            Session session(net, temporalConfig());
            const RunReport rep = session.runOnce(sut);
            T_COMPARE(rep.outcome, RunOutcome::PropertyViolated);
            T_VERIFY(contains(rep.detail, "forbid-q"));
            T_COMPARE(rep.temporal.size(), std::size_t(1));
            if (!rep.temporal.empty()) {
                T_COMPARE(rep.temporal[0].status, TemporalStatus::Violated);
                T_COMPARE(rep.temporal[0].step, std::uint32_t(1));
            }
        }
        // forbid NOT q holds initially (q is not marked), so the very first
        // check at step 0 violates it and the run ends before any event.
        {
            const Net net = goNet({{"forbid-not-q", TemporalKind::Forbid, "NOT q"}});
            FakeSut sut(net);
            Session session(net, temporalConfig());
            const RunReport rep = session.runOnce(sut);
            T_COMPARE(rep.outcome, RunOutcome::PropertyViolated);
            T_VERIFY(contains(rep.detail, "forbid-not-q"));
            T_COMPARE(rep.events, std::size_t(0));
            T_COMPARE(rep.temporal.size(), std::size_t(1));
            if (!rep.temporal.empty()) {
                T_COMPARE(rep.temporal[0].status, TemporalStatus::Violated);
                T_COMPARE(rep.temporal[0].step, std::uint32_t(0));
            }
            T_VERIFY(session.coverage().run(rep.id).outcome == RunOutcome::PropertyViolated);
            T_VERIFY(!session.coverage().run(rep.id).usageCap);
        }
    }

    void sessionSatisfiesSeekAndDepositsTheTargetBonus()
    {
        // seek F q: fulfilled when go reaches q, then the intentional target
        // completes the run normally.
        {
            const Net net = goNet({{"find-q", TemporalKind::Seek, "F q"}});
            FakeSut sut(net);
            Session session(net, temporalConfig());
            const RunReport rep = session.runOnce(sut);
            T_COMPARE(rep.outcome, RunOutcome::Completed);
            T_VERIFY(contains(rep.goodTarget, "reached"));
            T_COMPARE(rep.temporal.size(), std::size_t(1));
            if (!rep.temporal.empty()) {
                T_COMPARE(rep.temporal[0].status, TemporalStatus::Satisfied);
                T_COMPARE(rep.temporal[0].step, std::uint32_t(1));
            }
            T_VERIFY(notesContain(rep.notes, "temporal property 'find-q' satisfied"));
        }

        // A satisfied equation deposits cfg.ants.depositTarget on the belief's
        // states, like a target bonus. Ant iterations are switched off so the
        // only possible attract deposit on the self-loop edge is the bonus.
        const std::vector<TemporalProperty> props = {
            {"never-q", TemporalKind::Require, "G NOT q"},
            {"no-q", TemporalKind::Forbid, "F q"},
            {"find-q", TemporalKind::Seek, "F q"},
        };
        const Net baselineNet = stayNet({});
        SessionConfig cfg = temporalConfig();
        cfg.antIterationsPerSuggestion = 0;
        cfg.coverage.threshold = 1000;
        {
            FakeSut sut(baselineNet);
            Session baseline(baselineNet, cfg);
            const RunReport rep = baseline.runOnce(sut);
            T_COMPARE(rep.outcome, RunOutcome::Completed);
            const EdgeId stay = edgeOfTransition(baseline, baselineNet, "stay");
            T_VERIFY(stay != kNoEdge);
            if (stay != kNoEdge)
                T_VERIFY(baseline.ants().attract(stay) == 0.0);
        }
        const Net net = stayNet(props);
        FakeSut sut(net);
        Session session(net, cfg);
        const RunReport rep = session.runOnce(sut);
        T_COMPARE(rep.outcome, RunOutcome::Completed);
        T_COMPARE(rep.temporal.size(), std::size_t(3));
        if (rep.temporal.size() == 3) {
            T_COMPARE(rep.temporal[0].status, TemporalStatus::Satisfied);
            T_COMPARE(rep.temporal[0].step, std::uint32_t(0));
            T_COMPARE(rep.temporal[1].status, TemporalStatus::Satisfied);
            T_COMPARE(rep.temporal[1].step, std::uint32_t(0));
            T_COMPARE(rep.temporal[2].status, TemporalStatus::Unfinished);
            T_COMPARE(rep.temporal[2].step, std::uint32_t(0));
        }
        T_VERIFY(notesContain(rep.notes, "temporal property 'never-q' satisfied"));
        T_VERIFY(notesContain(rep.notes, "temporal property 'no-q' satisfied"));
        T_VERIFY(notesContain(rep.notes, "temporal property 'find-q' unfinished"));
        const EdgeId stay = edgeOfTransition(session, net, "stay");
        T_VERIFY(stay != kNoEdge);
        if (stay != kNoEdge)
            T_VERIFY(session.ants().attract(stay) > 0.0);
    }

    void sessionRestoreKeepsTemporalVerdictsAndRunLogKeepsThem()
    {
        const Net net = goNet({{"never-q", TemporalKind::Require, "G NOT q"},
                               {"find-q", TemporalKind::Seek, "F q"}});
        FakeSut sut(net);
        SessionConfig cfg = temporalConfig();
        std::vector<PersistedRun> saved;
        cfg.runSink = [&saved](const PersistedRun &r) { saved.push_back(r); };
        Session session(net, cfg);
        const RunReport rep = session.runOnce(sut);
        T_COMPARE(rep.outcome, RunOutcome::PropertyViolated);
        T_COMPARE(saved.size(), std::size_t(1));
        if (saved.size() == 1) {
            T_COMPARE(saved[0].temporal.size(), std::size_t(2));
            if (saved[0].temporal.size() == 2) {
                T_COMPARE(saved[0].temporal[0].status, TemporalStatus::Violated);
                T_COMPARE(saved[0].temporal[0].step, std::uint32_t(1));
                T_COMPARE(saved[0].temporal[1].status, TemporalStatus::Satisfied);
                T_COMPARE(saved[0].temporal[1].step, std::uint32_t(1));
            }
            Session restored(net, temporalConfig());
            const ReplayResult rr = restored.restore(saved[0]);
            T_VERIFY(rr.ok);
            if (rr.ok) {
                const RunRecord &rec = restored.coverage().run(0);
                T_COMPARE(rec.outcome, RunOutcome::PropertyViolated);
                T_COMPARE(rec.temporal.size(), std::size_t(2));
                if (rec.temporal.size() == 2) {
                    T_COMPARE(rec.temporal[0].name, std::string("never-q"));
                    T_COMPARE(rec.temporal[0].kind, TemporalKind::Require);
                    T_COMPARE(rec.temporal[0].formula, std::string("G NOT q"));
                    T_COMPARE(rec.temporal[0].status, TemporalStatus::Violated);
                    T_COMPARE(rec.temporal[0].step, std::uint32_t(1));
                    T_COMPARE(rec.temporal[1].status, TemporalStatus::Satisfied);
                }
            }
        }
    }

    // DeepSeek V4.1 Flash (T22, 25 December 2026): task A of the temporal-ACO
    // plan, the stable residual contract used by T20 items 1, 3, and 4.
    void residualStableIdentityIncludesCapAndAvoidsPoolIndices()
    {
        const Net net = formulaNet({"p", "q"});
        TemporalResidual a = makeResidual(net, "p OR q");
        TemporalResidual b = makeResidual(net, "q OR p");
        T_VERIFY(a == b);
        T_COMPARE(a.key(), b.key());
        T_COMPARE(a.stableId(net), b.stableId(net));

        // A separate net object and construction order must give the same
        // identity: the serialization never uses intern pointers or indices.
        const Net sameOrder = formulaNet({"p", "q"});
        TemporalResidual c = makeResidual(sameOrder, "q OR p");
        T_COMPARE(a.key(), c.key());
        T_COMPARE(a.stableId(net), c.stableId(sameOrder));
        T_COMPARE(a.stableId(net), a.stableId(sameOrder));

        TemporalResidual implies = makeResidual(net, "p IMPLIES q");
        TemporalResidual notOr = makeResidual(net, "NOT p OR q");
        T_VERIFY(implies == notOr);
        T_COMPARE(implies.key(), notOr.key());
        T_COMPARE(implies.stableId(net), notOr.stableId(net));

        TemporalResidual p = makeResidual(net, "p");
        TemporalResidual q = makeResidual(net, "q");
        T_VERIFY(p.stableId(net) != q.stableId(net));
        T_VERIFY(p.key() != q.key());

        // A place ironically named TRUE prints the same word as the constant
        // TRUE, but stableId is unambiguous and keeps them distinct.
        const Net trueNet = formulaNet({"TRUE", "q"});
        TemporalResidual atomTrue = makeResidual(trueNet, "TRUE");
        TemporalResidual constTrue = makeResidual(trueNet, "F q");
        T_COMPARE(constTrue.observe(val({0, 1})), TemporalTruth::True);
        T_VERIFY(constTrue.isDefiniteConstant());
        T_COMPARE(atomTrue.text(trueNet), std::string("TRUE"));
        T_COMPARE(constTrue.text(trueNet), std::string("TRUE"));
        T_VERIFY(atomTrue.stableId(trueNet) != constTrue.stableId(trueNet));

        // Capped Unknown and ordinary (uncapped) Unknown differ in equality,
        // fingerprint, and stable id.
        TemporalResidual capped = makeCappedResidual(net);
        TemporalResidual uncapped = makeResidual(net, "q");
        const TemporalValuation qMaybe = range({0, 0}, {0, 1});
        T_COMPARE(uncapped.observe(qMaybe), TemporalTruth::Unknown);
        T_VERIFY(!uncapped.capped());
        T_VERIFY(uncapped.isConstant());
        T_VERIFY(!uncapped.isDefiniteConstant());
        T_VERIFY(capped.isConstant());
        T_VERIFY(!capped.isDefiniteConstant());
        T_VERIFY(!(capped == uncapped));
        T_VERIFY(capped != uncapped);
        T_VERIFY(capped.key() != uncapped.key());
        T_VERIFY(capped.stableId(net) != uncapped.stableId(net));

        TemporalResidual capped2 = makeCappedResidual(net);
        T_VERIFY(capped == capped2);
        T_COMPARE(capped.key(), capped2.key());
        T_COMPARE(capped.stableId(net), capped2.stableId(net));
        TemporalResidual cappedCopy = capped;
        T_VERIFY(cappedCopy == capped);
        T_COMPARE(cappedCopy.key(), capped.key());
        T_COMPARE(cappedCopy.stableId(net), capped.stableId(net));

        TemporalResidual invalid;
        T_VERIFY(!invalid.isConstant());
        T_VERIFY(!(invalid == uncapped));
        T_VERIFY(invalid.stableId(net) != uncapped.stableId(net));
        T_VERIFY(invalid.stableId(net) != capped.stableId(net));
    }

    // DeepSeek V4.1 Flash (T33, task F): stable residual ids are computed from
    // the canonical formula and place names, never from in-process interning,
    // so a freshly forked process reconstructs the same ids, including the
    // distinct capped identity.
    void residualStableIdsSurviveAFreshProcess()
    {
        const Net net = formulaNet({"p", "q"});
        const std::string plain = makeResidual(net, "F q").stableId(net);
        const std::string response = makeResidual(net, "G (p IMPLIES F q)").stableId(net);
        const std::string capped = makeCappedResidual(net).stableId(net);
        T_COMPARE(plain, std::string("r1:F(ATOM(1:q:1))"));
        T_VERIFY(response.rfind("r1:", 0) == 0);
        T_VERIFY(capped.rfind("r1:capped:", 0) == 0);
        T_VERIFY(capped != plain && capped != response);

        int fds[2] = {-1, -1};
        T_VERIFY(pipe(fds) == 0);
        if (fds[0] < 0 || fds[1] < 0)
            return;
        const pid_t pid = fork();
        T_VERIFY(pid >= 0);
        if (pid == 0) {
            close(fds[0]);
            const Net childNet = formulaNet({"p", "q"});
            const std::string out =
                makeResidual(childNet, "F q").stableId(childNet) + "\n"
                + makeResidual(childNet, "G (p IMPLIES F q)").stableId(childNet) + "\n"
                + makeCappedResidual(childNet).stableId(childNet) + "\n";
            const char *cursor = out.data();
            std::size_t left = out.size();
            while (left > 0) {
                const ssize_t written = write(fds[1], cursor, left);
                if (written <= 0)
                    _exit(1);
                cursor += written;
                left -= static_cast<std::size_t>(written);
            }
            close(fds[1]);
            _exit(0);
        }
        close(fds[1]);
        std::string received;
        char buffer[4096];
        for (;;) {
            const ssize_t got = read(fds[0], buffer, sizeof buffer);
            if (got > 0)
                received.append(buffer, static_cast<std::size_t>(got));
            else if (got == 0)
                break;
            else if (errno != EINTR)
                break;
        }
        close(fds[0]);
        int status = 0;
        T_VERIFY(waitpid(pid, &status, 0) == pid);
        T_VERIFY(WIFEXITED(status) && WEXITSTATUS(status) == 0);
        T_COMPARE(received, plain + "\n" + response + "\n" + capped + "\n");
    }

    void residualConstantsMemorylessAndTupleNormalization()
    {
        const Net net = formulaNet({"p", "q", "r"});
        TemporalResidual fq = makeResidual(net, "F q");
        T_VERIFY(!fq.isConstant());
        T_VERIFY(!fq.isDefiniteConstant());
        T_COMPARE(fq.constantTruth(), TemporalTruth::Unknown);
        T_VERIFY(!fq.isMemoryless());
        T_COMPARE(fq.observe(val({0, 0, 0})), TemporalTruth::Unknown);
        T_VERIFY(!fq.isConstant());
        TemporalResidual fqTrue = fq;
        T_COMPARE(fqTrue.observe(val({0, 1, 0})), TemporalTruth::True);
        T_VERIFY(fqTrue.isConstant());
        T_VERIFY(fqTrue.isDefiniteConstant());
        T_COMPARE(fqTrue.constantTruth(), TemporalTruth::True);

        TemporalResidual unknown = makeResidual(net, "q");
        const TemporalValuation qMaybe = range({0, 0, 0}, {0, 1, 0});
        T_COMPARE(unknown.observe(qMaybe), TemporalTruth::Unknown);
        T_VERIFY(unknown.isConstant());
        T_VERIFY(!unknown.isDefiniteConstant());
        T_COMPARE(unknown.constantTruth(), TemporalTruth::Unknown);

        TemporalResidual safety = makeResidual(net, "G NOT q");
        T_VERIFY(safety.isMemoryless());
        TemporalResidual safetyObserved = safety;
        T_COMPARE(safetyObserved.observe(val({0, 0, 0})), TemporalTruth::Unknown);
        T_VERIFY(safetyObserved == safety);
        T_VERIFY(safetyObserved.isMemoryless());
        T_VERIFY(makeResidual(net, "G p").isMemoryless());
        T_VERIFY(makeResidual(net, "G (p AND q)").isMemoryless());
        T_VERIFY(makeResidual(net, "G (p IMPLIES q)").isMemoryless());
        TemporalResidual brokenSafety = safety;
        T_COMPARE(brokenSafety.observe(val({0, 1, 0})), TemporalTruth::False);
        T_VERIFY(brokenSafety.isDefiniteConstant());
        T_VERIFY(!brokenSafety.isMemoryless());
        T_VERIFY(!makeResidual(net, "G (p IMPLIES F q)").isMemoryless());
        T_VERIFY(!makeResidual(net, "G (p IMPLIES X q)").isMemoryless());
        T_VERIFY(!makeResidual(net, "F p").isMemoryless());
        T_VERIFY(!makeResidual(net, "X p").isMemoryless());
        T_VERIFY(!makeResidual(net, "p U q").isMemoryless());
        T_VERIFY(!makeResidual(net, "p").isMemoryless());

        TemporalResidual capped = makeCappedResidual(net);
        T_VERIFY(capped.isConstant());
        T_VERIFY(!capped.isDefiniteConstant());
        T_VERIFY(!capped.isMemoryless());

        TemporalResidual fp = makeResidual(net, "F p");
        TemporalResidual pTrue = makeResidual(net, "p");
        T_COMPARE(pTrue.observe(val({1, 0, 0})), TemporalTruth::True);
        TemporalResidual response = makeResidual(net, "G (p IMPLIES F q)");
        TemporalResidual puqFalse = makeResidual(net, "p U q");
        T_COMPARE(puqFalse.observe(val({0, 0, 0})), TemporalTruth::False);
        std::vector<TemporalResidual> slots = {
            fp, safety, pTrue, unknown, response, capped, puqFalse};
        TemporalResidualTuple normalized = normalizeResidualTuple(slots, net);
        T_COMPARE(normalized.size(), std::size_t(4));
        if (normalized.size() == 4) {
            T_COMPARE(normalized[0].propertyIndex, std::size_t(0));
            T_COMPARE(normalized[0].id, fp.stableId(net));
            T_COMPARE(normalized[1].propertyIndex, std::size_t(3));
            T_COMPARE(normalized[1].id, unknown.stableId(net));
            T_COMPARE(normalized[2].propertyIndex, std::size_t(4));
            T_COMPARE(normalized[2].id, response.stableId(net));
            T_COMPARE(normalized[3].propertyIndex, std::size_t(5));
            T_COMPARE(normalized[3].id, capped.stableId(net));
        }

        // Memoryless safety residuals reduce the tuple to nothing; constants
        // (true and false) are dropped as well.
        T_VERIFY(normalizeResidualTuple({safety}, net).empty());
        T_VERIFY(normalizeResidualTuple({safetyObserved}, net).empty());
        T_VERIFY(normalizeResidualTuple({makeResidual(net, "G p")}, net).empty());
        T_VERIFY(normalizeResidualTuple({pTrue}, net).empty());
        T_VERIFY(normalizeResidualTuple({puqFalse}, net).empty());

        // Dropping a slot keeps the declared property index, so identical
        // residual ids in different slots cannot collide.
        TemporalResidualTuple n0 = normalizeResidualTuple({fp}, net);
        TemporalResidualTuple n1 = normalizeResidualTuple({safety, fp}, net);
        T_COMPARE(n0.size(), std::size_t(1));
        T_COMPARE(n1.size(), std::size_t(1));
        if (n0.size() == 1 && n1.size() == 1) {
            T_COMPARE(n0[0].propertyIndex, std::size_t(0));
            T_COMPARE(n1[0].propertyIndex, std::size_t(1));
            T_COMPARE(n0[0].id, n1[0].id);
            T_VERIFY(n0[0] != n1[0]);
        }

        TemporalResidualTuple syntaxA =
            normalizeResidualTuple({makeResidual(net, "F (p OR q)")}, net);
        TemporalResidualTuple syntaxB =
            normalizeResidualTuple({makeResidual(net, "F (q OR p)")}, net);
        T_COMPARE(syntaxA.size(), std::size_t(1));
        T_COMPARE(syntaxA.size(), syntaxB.size());
        if (syntaxA.size() == 1 && syntaxB.size() == 1) {
            T_COMPARE(syntaxA[0].id, syntaxB[0].id);
            T_VERIFY(syntaxA[0] == syntaxB[0]);
        }
    }

    void residualAcceptingPredicateAndProduct()
    {
        const Net net = formulaNet({"p", "q"});
        TemporalResidual findQ = makeResidual(net, "F q");
        T_COMPARE(findQ.atEnd(), TemporalTruth::False);
        T_VERIFY(!findQ.accepting(TemporalKind::Require));
        T_VERIFY(!findQ.accepting(TemporalKind::Seek));
        T_VERIFY(findQ.accepting(TemporalKind::Forbid));

        TemporalResidual afterNo = findQ;
        T_COMPARE(afterNo.observe(val({0, 0})), TemporalTruth::Unknown);
        T_VERIFY(!afterNo.accepting(TemporalKind::Require));
        T_VERIFY(!afterNo.accepting(TemporalKind::Seek));
        T_VERIFY(afterNo.accepting(TemporalKind::Forbid));
        TemporalResidual afterYes = afterNo;
        T_COMPARE(afterYes.observe(val({0, 1})), TemporalTruth::True);
        T_VERIFY(afterYes.accepting(TemporalKind::Require));
        T_VERIFY(afterYes.accepting(TemporalKind::Seek));
        T_VERIFY(!afterYes.accepting(TemporalKind::Forbid));

        TemporalResidual alwaysP = makeResidual(net, "G p");
        T_COMPARE(alwaysP.atEnd(), TemporalTruth::True);
        T_VERIFY(alwaysP.accepting(TemporalKind::Require));
        T_VERIFY(alwaysP.accepting(TemporalKind::Seek));
        T_VERIFY(!alwaysP.accepting(TemporalKind::Forbid));
        TemporalResidual alwaysPBroken = alwaysP;
        T_COMPARE(alwaysPBroken.observe(val({0, 0})), TemporalTruth::False);
        T_VERIFY(!alwaysPBroken.accepting(TemporalKind::Require));
        T_VERIFY(!alwaysPBroken.accepting(TemporalKind::Seek));
        T_VERIFY(alwaysPBroken.accepting(TemporalKind::Forbid));

        TemporalResidual trueConst = makeResidual(net, "F q");
        T_COMPARE(trueConst.observe(val({0, 1})), TemporalTruth::True);
        TemporalResidual falseConst = makeResidual(net, "p U q");
        T_COMPARE(falseConst.observe(val({0, 0})), TemporalTruth::False);
        TemporalResidual unknownConst = makeResidual(net, "q");
        T_COMPARE(unknownConst.observe(range({0, 0}, {0, 1})), TemporalTruth::Unknown);
        TemporalResidual capped = makeCappedResidual(net);
        TemporalResidual invalid;
        const std::vector<TemporalResidual> acceptedTrue = {trueConst};
        const std::vector<TemporalResidual> acceptedFalse = {falseConst};
        for (TemporalKind kind : {TemporalKind::Require, TemporalKind::Seek}) {
            T_VERIFY(acceptedTrue[0].accepting(kind));
            T_VERIFY(!acceptedFalse[0].accepting(kind));
            T_VERIFY(!unknownConst.accepting(kind));
            T_VERIFY(!capped.accepting(kind));
            T_VERIFY(!invalid.accepting(kind));
        }
        T_VERIFY(!trueConst.accepting(TemporalKind::Forbid));
        T_VERIFY(falseConst.accepting(TemporalKind::Forbid));
        T_VERIFY(!unknownConst.accepting(TemporalKind::Forbid));
        T_VERIFY(!capped.accepting(TemporalKind::Forbid));
        T_VERIFY(!invalid.accepting(TemporalKind::Forbid));

        T_VERIFY(acceptingProduct({trueConst, falseConst},
                                  {TemporalKind::Require, TemporalKind::Forbid}));
        T_VERIFY(acceptingProduct({trueConst}, {TemporalKind::Seek}));
        T_VERIFY(!acceptingProduct({trueConst, falseConst},
                                   {TemporalKind::Require, TemporalKind::Require}));
        T_VERIFY(!acceptingProduct({trueConst}, {TemporalKind::Require, TemporalKind::Require}));
        T_VERIFY(!acceptingProduct({}, {}));
        T_VERIFY(!acceptingProduct({unknownConst}, {TemporalKind::Forbid}));
    }

    void vacuityAndAntecedentHelpers()
    {
        const Net net = formulaNet({"p", "q"});
        TemporalResidual initial = makeResidual(net, "G (p IMPLIES F q)");
        TemporalVacuityTracker tracker(initial);
        T_VERIFY(tracker.vacuous());
        T_VERIFY(!tracker.leftInitial());

        TemporalResidual afterQuiet = initial;
        T_COMPARE(afterQuiet.observe(val({0, 0})), TemporalTruth::Unknown);
        T_VERIFY(afterQuiet == initial);
        tracker.observe(afterQuiet);
        T_VERIFY(tracker.vacuous());
        T_VERIFY(!tracker.leftInitial());

        TemporalResidual afterRequest = afterQuiet;
        T_COMPARE(afterRequest.observe(val({1, 0})), TemporalTruth::Unknown);
        T_VERIFY(!(afterRequest == initial));
        tracker.observe(afterRequest);
        T_VERIFY(!tracker.vacuous());
        T_VERIFY(tracker.leftInitial());

        TemporalResidual afterAnswer = afterRequest;
        T_COMPARE(afterAnswer.observe(val({0, 1})), TemporalTruth::Unknown);
        T_VERIFY(afterAnswer == initial);  // returns to the initial residual
        tracker.observe(afterAnswer);
        T_VERIFY(tracker.leftInitial());  // but the tracker stays non-vacuous

        tracker.reset(initial);
        T_VERIFY(tracker.vacuous());
        T_VERIFY(!tracker.leftInitial());

        TemporalResidual safety = makeResidual(net, "G NOT q");
        TemporalVacuityTracker safetyTracker(safety);
        TemporalResidual stillSafe = safety;
        T_COMPARE(stillSafe.observe(val({0, 0})), TemporalTruth::Unknown);
        safetyTracker.observe(stillSafe);
        T_VERIFY(safetyTracker.vacuous());
        TemporalResidual broken = stillSafe;
        T_COMPARE(broken.observe(val({0, 1})), TemporalTruth::False);
        safetyTracker.observe(broken);
        T_VERIFY(!safetyTracker.vacuous());

        auto parse = [&](const std::string &text) {
            TemporalFormula formula;
            std::string canonical;
            std::string error;
            const bool ok = parseTemporalFormula(net, text, formula, canonical, error);
            T_VERIFY2(ok, (text + ": " + error).c_str());
            return formula;
        };
        TemporalFormula antecedent;
        T_VERIFY(extractTemporalAntecedent(parse("G (p IMPLIES F q)"), antecedent));
        T_COMPARE(evaluateTemporalAntecedent(antecedent, val({1, 0})), TemporalTruth::True);
        T_COMPARE(evaluateTemporalAntecedent(antecedent, val({0, 0})), TemporalTruth::False);
        T_COMPARE(evaluateTemporalAntecedent(antecedent, range({0, 0}, {1, 0})),
                  TemporalTruth::Unknown);
        TemporalValuation emptyValuation;
        T_COMPARE(evaluateTemporalAntecedent(antecedent, emptyValuation), TemporalTruth::Unknown);

        // The canonical OR spelling G (NOT p OR F q) means p -> F q, so the
        // antecedent is p, not NOT p. A NOT on the right works symmetrically.
        T_VERIFY(extractTemporalAntecedent(parse("G (NOT p OR F q)"), antecedent));
        T_COMPARE(evaluateTemporalAntecedent(antecedent, val({1, 0})), TemporalTruth::True);
        T_COMPARE(evaluateTemporalAntecedent(antecedent, val({0, 0})), TemporalTruth::False);
        T_VERIFY(extractTemporalAntecedent(parse("G (F q OR NOT p)"), antecedent));
        T_COMPARE(evaluateTemporalAntecedent(antecedent, val({1, 0})), TemporalTruth::True);
        T_COMPARE(evaluateTemporalAntecedent(antecedent, val({0, 0})), TemporalTruth::False);

        T_VERIFY(extractTemporalAntecedent(parse("G ((p AND q) IMPLIES X q)"), antecedent));
        T_COMPARE(evaluateTemporalAntecedent(antecedent, val({1, 1})), TemporalTruth::True);
        T_COMPARE(evaluateTemporalAntecedent(antecedent, val({1, 0})), TemporalTruth::False);
        T_COMPARE(evaluateTemporalAntecedent(antecedent, range({1, 0}, {1, 1})),
                  TemporalTruth::Unknown);
        T_VERIFY(extractTemporalAntecedent(parse("G (p IMPLIES q)"), antecedent));
        T_COMPARE(evaluateTemporalAntecedent(antecedent, val({1, 0})), TemporalTruth::True);

        auto rejects = [&](const TemporalFormula &formula) {
            TemporalFormula out;
            T_VERIFY(!extractTemporalAntecedent(formula, out));
            T_VERIFY(out.nodes.empty());
            TemporalFormula stale = parse("p");
            T_VERIFY(!extractTemporalAntecedent(formula, stale));
            T_VERIFY(stale.nodes.empty());
        };
        rejects(parse("G p"));
        rejects(parse("F (p IMPLIES q)"));
        rejects(parse("p IMPLIES q"));
        rejects(parse("G (F p IMPLIES q)"));
        rejects(parse("G (NOT p OR NOT q)"));
        rejects(parse("G (p OR q)"));
        rejects(TemporalFormula{});
        T_COMPARE(evaluateTemporalAntecedent(parse("G p"), val({0, 0})),
                  TemporalTruth::Unknown);
    }
};

int main()
{
    T_RUN(TstTemporal, parsesAndCanonicalizesForms);
    T_RUN(TstTemporal, printerAvoidsOperatorWordCollisions);
    T_RUN(TstTemporal, rejectsMalformedFormulas);
    T_RUN(TstTemporal, evaluatesBooleanAndTemporalOperators);
    T_RUN(TstTemporal, evaluatesThreeValuedBeliefs);
    T_RUN(TstTemporal, residualAgreesWithEvaluatorOverTraces);
    T_RUN(TstTemporal, residualDecidesOpenPrefixesAndEnd);
    T_RUN(TstTemporal, residualKeysAreCanonicalAndIndependentOfSyntax);
    T_RUN(TstTemporal, residualCapsGrowthConservatively);
    T_RUN(TstTemporal, residualStableIdentityIncludesCapAndAvoidsPoolIndices);
    T_RUN(TstTemporal, residualStableIdsSurviveAFreshProcess);  // DeepSeek V4.1 Flash (T33)
    T_RUN(TstTemporal, residualConstantsMemorylessAndTupleNormalization);
    T_RUN(TstTemporal, residualAcceptingPredicateAndProduct);
    T_RUN(TstTemporal, vacuityAndAntecedentHelpers);
    T_RUN(TstTemporal, monitorLatchesVerdictsAtTheCreditedStep);
    T_RUN(TstTemporal, monitorDecidesForbidAndFinishesUnresolvedAtEnd);
    T_RUN(TstTemporal, monitorCoverageRecordsResidualsAndVacuity);  // DeepSeek V4.1 Flash (T24 C.a)
    T_RUN(TstTemporal, monitorCoverageAntecedentNeedsDefiniteTrue);
    T_RUN(TstTemporal, monitorCoverageRefinesLastPositionAndHandlesInvalid);
    T_RUN(TstTemporal, sessionCoverageRecordsRealRunsAndRestoreAdopts);  // DeepSeek V4.1 Flash (T24 C.a)
    T_RUN(TstTemporal, sessionViolationOnRequireEndsPropertyViolated);
    T_RUN(TstTemporal, sessionForbidIsTheDualAndFiresAtTheStart);
    T_RUN(TstTemporal, sessionSatisfiesSeekAndDepositsTheTargetBonus);
    T_RUN(TstTemporal, sessionRestoreKeepsTemporalVerdictsAndRunLogKeepsThem);
    return T_SUMMARY();
}
