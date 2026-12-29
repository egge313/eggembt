// Tests for tl_monitor.hpp. Build and run:
//   g++ -std=c++17 -O2 -Wall -Wextra -o tl_test tl_monitor_test.cpp && ./tl_test
#include <cstdio>
#include <cstdlib>
#include <random>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "tl_monitor.hpp"

using namespace eggembt::tl;

static int g_fail = 0;
static long g_checks = 0;
#define CHECK(c)                                                          \
  do {                                                                    \
    ++g_checks;                                                           \
    if (!(c)) {                                                           \
      ++g_fail;                                                           \
      std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c);            \
    }                                                                     \
  } while (0)

// A trace position is a bit mask over atoms 0..3.
static bool atomOf(unsigned mask, int id) { return (mask >> id) & 1u; }
static Prop A(int i) { return Prop::atom(i); }

// ---------------------------------------------------------------------------
// Reference evaluator: written directly from the interval definitions in
// tl_monitor.hpp, over a whole trace, independent of the monitor's code.
// ---------------------------------------------------------------------------
struct Pos {
  bool p, s, q, r;
};

static bool windowOk(Pattern pt, const std::vector<Pos>& t, int a, int b) {
  switch (pt) {
    case Pattern::Absence:
      for (int i = a; i < b; ++i) if (t[i].p) return false;
      return true;
    case Pattern::Universality:
      for (int i = a; i < b; ++i) if (!t[i].p) return false;
      return true;
    case Pattern::Existence:
      for (int i = a; i < b; ++i) if (t[i].p) return true;
      return false;
    case Pattern::Precedence:
      for (int i = a; i < b; ++i) {
        if (!t[i].p) continue;
        bool found = false;
        for (int j = a; j <= i; ++j) if (t[j].s) { found = true; break; }
        if (!found) return false;
      }
      return true;
    case Pattern::Response:
      for (int i = a; i < b; ++i) {
        if (!t[i].p) continue;
        bool found = false;
        for (int j = i; j < b; ++j) if (t[j].s) { found = true; break; }
        if (!found) return false;
      }
      return true;
  }
  return true;
}

static bool refHolds(const Spec& sp, const std::vector<unsigned>& trace) {
  const int n = static_cast<int>(trace.size());
  std::vector<Pos> t(static_cast<size_t>(n));
  for (int i = 0; i < n; ++i) {
    auto at = [&](int id) { return atomOf(trace[static_cast<size_t>(i)], id); };
    t[static_cast<size_t>(i)] = {sp.P.eval(at), sp.S.eval(at), sp.Q.eval(at), sp.R.eval(at)};
  }
  std::vector<std::pair<int, int>> windows;
  switch (sp.scope) {
    case Scope::Global:
      windows.push_back({0, n});
      break;
    case Scope::Before: {
      int r = -1;
      for (int i = 0; i < n; ++i) if (t[static_cast<size_t>(i)].r) { r = i; break; }
      if (r >= 0) windows.push_back({0, r});
      break;
    }
    case Scope::After: {
      int q = -1;
      for (int i = 0; i < n; ++i) if (t[static_cast<size_t>(i)].q) { q = i; break; }
      if (q >= 0) windows.push_back({q, n});
      break;
    }
    case Scope::Between:
    case Scope::AfterUntil: {
      int i = 0;
      while (i < n) {
        if (t[static_cast<size_t>(i)].q && !t[static_cast<size_t>(i)].r) {
          int j = i + 1;
          while (j < n && !t[static_cast<size_t>(j)].r) ++j;
          if (j < n) {
            windows.push_back({i, j});
            i = j + 1;
          } else {
            if (sp.scope == Scope::AfterUntil) windows.push_back({i, n});
            break;
          }
        } else {
          ++i;
        }
      }
      break;
    }
  }
  for (auto& w : windows) if (!windowOk(sp.pattern, t, w.first, w.second)) return false;
  return true;
}

// ---------------------------------------------------------------------------
// The specs under test: all 25 pattern x scope combinations, in two families:
// plain atoms, and compound propositions.
// ---------------------------------------------------------------------------
static std::vector<Spec> allSpecs() {
  std::vector<Spec> out;
  const Pattern pats[] = {Pattern::Absence, Pattern::Existence, Pattern::Universality,
                          Pattern::Precedence, Pattern::Response};
  const Scope scs[] = {Scope::Global, Scope::Before, Scope::After, Scope::Between,
                       Scope::AfterUntil};
  for (int family = 0; family < 2; ++family) {
    Prop P, S, Q, R;
    if (family == 0) {
      P = A(0); S = A(1); Q = A(2); R = A(3);
    } else {
      P = Prop::disj(A(0), A(1));
      S = Prop::conj(A(1), Prop::negate(A(2)));
      Q = Prop::disj(A(2), A(3));
      R = Prop::conj(A(3), Prop::negate(A(0)));
    }
    for (Pattern pt : pats)
      for (Scope sc : scs) out.push_back(spec(pt, sc, P, S, Q, R));
  }
  return out;
}

// ---------------------------------------------------------------------------
// Bounded-exhaustive soundness: for every trace of length <= L over 16
// valuations and every spec:
//   (a) closeAtEnd(state) == reference(trace)
//   (c) a definite verdict equals the reference result of the trace itself
//   (b) a definite verdict persists in every one-step extension
// (a)+(b)+(c) at every node imply that a definite verdict is correct for
// every extension up to the bound.
// ---------------------------------------------------------------------------
struct Stats {
  long nodes = 0, defTrue = 0, defFalse = 0, pending = 0, obligations = 0;
};

static void dfs(int depth, int maxDepth, const std::vector<Monitor>& mons,
                std::vector<State>& states, std::vector<Verdict>& parent,
                std::vector<unsigned>& trace, Stats& st) {
  for (size_t k = 0; k < mons.size(); ++k) {
    const Verdict v = mons[k].verdict(states[k]);
    const bool ref = refHolds(mons[k].spec(), trace);
    ++st.nodes;
    CHECK(mons[k].closeAtEnd(states[k]) == ref);
    if (v == Verdict::True) { ++st.defTrue; CHECK(ref); }
    if (v == Verdict::False) { ++st.defFalse; CHECK(!ref); }
    if (parent[k] != Verdict::Open) CHECK(v == parent[k]);
    if (mons[k].pendingViolation(states[k])) ++st.pending;
    if (mons[k].openObligation(states[k])) ++st.obligations;
    // State code round trip
    CHECK(State::fromCode(states[k].fullCode()) == states[k]);
  }
  if (depth == maxDepth) return;
  std::vector<State> saved = states;
  std::vector<Verdict> savedParent = parent;
  for (unsigned mask = 0; mask < 16; ++mask) {
    trace.push_back(mask);
    auto atom = [mask](int id) { return atomOf(mask, id); };
    std::vector<Verdict> nowParent(mons.size());
    for (size_t k = 0; k < mons.size(); ++k) {
      nowParent[k] = mons[k].verdict(saved[k]);
      states[k] = saved[k];
      mons[k].step(states[k], atom);
    }
    dfs(depth + 1, maxDepth, mons, states, nowParent, trace, st);
    trace.pop_back();
  }
  states = saved;
  parent = savedParent;
}

static void testExhaustive(int maxDepth) {
  std::vector<Monitor> mons;
  for (auto& s : allSpecs()) mons.emplace_back(s);
  std::vector<State> states;
  std::vector<Verdict> parent(mons.size(), Verdict::Open);
  for (auto& m : mons) states.push_back(m.initial());
  std::vector<unsigned> trace;
  Stats st;
  dfs(0, maxDepth, mons, states, parent, trace, st);
  std::printf("exhaustive depth<=%d: %zu specs, %ld node checks, definite True %ld, "
              "definite False %ld, pending-violation %ld, open-obligation %ld\n",
              maxDepth, mons.size(), st.nodes, st.defTrue, st.defFalse, st.pending,
              st.obligations);
  CHECK(st.defTrue > 0 && st.defFalse > 0 && st.pending > 0 && st.obligations > 0);
}

static void testRandom(int samples, int maxLen) {
  std::mt19937 rng(12345);
  std::vector<Monitor> mons;
  for (auto& s : allSpecs()) mons.emplace_back(s);
  long defs = 0;
  for (auto& m : mons) {
    for (int it = 0; it < samples; ++it) {
      const int n = static_cast<int>(rng() % static_cast<unsigned>(maxLen + 1));
      std::vector<unsigned> tr;
      State st = m.initial();
      Verdict prev = m.verdict(st);
      CHECK(m.closeAtEnd(st) == refHolds(m.spec(), tr));
      for (int i = 0; i < n; ++i) {
        // biased masks so that rare combinations (Q then R, etc.) occur
        unsigned mask = rng() & rng() & 15u;
        if (rng() % 4 == 0) mask = rng() & 15u;
        tr.push_back(mask);
        m.step(st, [mask](int id) { return atomOf(mask, id); });
        const bool ref = refHolds(m.spec(), tr);
        const Verdict v = m.verdict(st);
        CHECK(m.closeAtEnd(st) == ref);
        if (v == Verdict::True) { ++defs; CHECK(ref); }
        if (v == Verdict::False) { ++defs; CHECK(!ref); }
        if (prev != Verdict::Open) CHECK(v == prev);
        prev = v;
      }
    }
  }
  std::printf("random: %zu specs x %d traces (len<=%d), %ld definite verdicts checked\n",
              mons.size(), samples, maxLen, defs);
}

// ---------------------------------------------------------------------------
// Targeted unit tests (also document the intended behaviour).
// ---------------------------------------------------------------------------
static void runTrace(const Monitor& m, State& st, const std::vector<unsigned>& tr) {
  for (unsigned mask : tr) m.step(st, [mask](int id) { return atomOf(mask, id); });
}
enum : unsigned { P = 1, S = 2, Q = 4, R = 8 };

static void testUnits() {
  // Prop truth tables
  {
    Prop f = Prop::implies(A(0), Prop::conj(A(1), Prop::negate(A(2))));
    for (unsigned m = 0; m < 8; ++m) {
      bool a = m & 1, b = m & 2, c = m & 4;
      CHECK(f.eval([m](int i) { return atomOf(m, i); }) == (!a || (b && !c)));
    }
    CHECK(Prop::truth().eval([](int) { return false; }));
    CHECK(!Prop::falsity().eval([](int) { return true; }));
    // operands with their own children keep indices right
    Prop g = Prop::disj(Prop::conj(A(0), A(1)), Prop::negate(Prop::disj(A(2), A(3))));
    for (unsigned m = 0; m < 16; ++m) {
      bool v = ((m & 1) && (m & 2)) || !((m & 4) || (m & 8));
      CHECK(g.eval([m](int i) { return atomOf(m, i); }) == v);
    }
  }
  // never(p): definite False the moment p occurs
  {
    Monitor m(never(A(0)));
    State st = m.initial();
    runTrace(m, st, {0, 0});
    CHECK(m.verdict(st) == Verdict::Open && m.closeAtEnd(st));
    runTrace(m, st, {P});
    CHECK(m.verdict(st) == Verdict::False);
  }
  // eventually(p): definite True at the first p; empty trace fails
  {
    Monitor m(eventually(A(0)));
    State st = m.initial();
    CHECK(!m.closeAtEnd(st));
    runTrace(m, st, {0, 0});
    CHECK(m.verdict(st) == Verdict::Open && !m.closeAtEnd(st));
    runTrace(m, st, {P});
    CHECK(m.verdict(st) == Verdict::True);
  }
  // always(p)
  {
    Monitor m(always(A(0)));
    State st = m.initial();
    runTrace(m, st, {P, P, P});
    CHECK(m.verdict(st) == Verdict::Open && m.closeAtEnd(st));
    runTrace(m, st, {0});
    CHECK(m.verdict(st) == Verdict::False);
  }
  // responds(p,s): obligation opens at p, closes at s; never definite True
  {
    Monitor m(responds(A(0), A(1)));
    State st = m.initial();
    runTrace(m, st, {P});
    CHECK(m.openObligation(st) && !m.closeAtEnd(st) && m.verdict(st) == Verdict::Open);
    runTrace(m, st, {S});
    CHECK(!m.openObligation(st) && m.closeAtEnd(st) && m.verdict(st) == Verdict::Open);
    State st2 = m.initial();
    runTrace(m, st2, {P | S});  // S at the same position answers P
    CHECK(m.closeAtEnd(st2));
  }
  // precedes(s,p): s first gives definite True, p first definite False
  {
    Monitor m(precedes(A(1), A(0)));
    State a = m.initial(), b = m.initial(), c = m.initial();
    runTrace(m, a, {S});
    CHECK(m.verdict(a) == Verdict::True);
    runTrace(m, b, {P});
    CHECK(m.verdict(b) == Verdict::False);
    runTrace(m, c, {P | S});  // same position counts as preceded
    CHECK(m.verdict(c) == Verdict::True);
  }
  // Absence before R: P is only a pending violation until R arrives
  {
    Monitor m(spec(Pattern::Absence, Scope::Before, A(0), Prop(), Prop(), A(3)));
    State st = m.initial();
    runTrace(m, st, {0, P});
    CHECK(st.violated == 0 && m.pendingViolation(st) && m.verdict(st) == Verdict::Open);
    CHECK(m.closeAtEnd(st));  // R never came: vacuous
    runTrace(m, st, {R});
    CHECK(m.verdict(st) == Verdict::False);
    State ok = m.initial();
    runTrace(m, ok, {0, 0, R});
    CHECK(m.verdict(ok) == Verdict::True);  // scope finished, no violation
  }
  // Between vs AfterUntil on an unclosed window containing P
  {
    Monitor bt(spec(Pattern::Absence, Scope::Between, A(0), Prop(), A(2), A(3)));
    Monitor au(spec(Pattern::Absence, Scope::AfterUntil, A(0), Prop(), A(2), A(3)));
    State a = bt.initial(), b = au.initial();
    runTrace(bt, a, {Q, P});
    runTrace(au, b, {Q, P});
    CHECK(bt.closeAtEnd(a) && bt.verdict(a) == Verdict::Open && bt.pendingViolation(a));
    CHECK(!au.closeAtEnd(b) && au.verdict(b) == Verdict::False);
  }
  // Windows do not nest: Q P Q R is one window for Existence-between(P)
  {
    Monitor m(spec(Pattern::Existence, Scope::Between, A(0), Prop(), A(2), A(3)));
    State st = m.initial();
    runTrace(m, st, {Q | P, Q, R});
    CHECK(m.closeAtEnd(st) && m.verdict(st) == Verdict::Open);
  }
  // After Q with no Q: vacuous; with Q: checked to the end
  {
    Monitor m(spec(Pattern::Absence, Scope::After, A(0), Prop(), A(2)));
    State st = m.initial();
    runTrace(m, st, {P, P});
    CHECK(m.closeAtEnd(st) && m.verdict(st) == Verdict::Open);
    runTrace(m, st, {Q});
    CHECK(m.verdict(st) == Verdict::Open);  // Q itself is in the window; P absent there
    runTrace(m, st, {P});
    CHECK(m.verdict(st) == Verdict::False);
  }
  // Vacuity flags: response never activated
  {
    Monitor m(responds(A(0), A(1)));
    State st = m.initial();
    runTrace(m, st, {S, 0, S});
    CHECK(st.entered == 1 && st.activated == 0);
    runTrace(m, st, {P});
    CHECK(st.activated == 1);
  }
  // keyCode ignores the sticky vacuity bits; fullCode keeps them
  {
    Monitor m(responds(A(0), A(1)));
    State a = m.initial(), b = m.initial();
    runTrace(m, a, {P, S});
    runTrace(m, b, {0, 0});
    CHECK(a.keyCode() == b.keyCode());
    CHECK(a.fullCode() != b.fullCode());
  }
  // Reachable state space is tiny and closed under fromCode/keyCode
  {
    std::set<uint32_t> codes;
    for (auto& sp : allSpecs()) {
      Monitor m(sp);
      std::vector<State> frontier{m.initial()};
      std::set<uint32_t> seen{m.initial().fullCode()};
      while (!frontier.empty()) {
        State s = frontier.back();
        frontier.pop_back();
        for (unsigned mask = 0; mask < 16; ++mask) {
          State t = s;
          m.step(t, [mask](int id) { return atomOf(mask, id); });
          if (seen.insert(t.fullCode()).second) frontier.push_back(t);
        }
      }
      for (auto c : seen) codes.insert(c);
      CHECK(seen.size() <= 128);
    }
    std::printf("distinct reachable full codes over all 50 specs: %zu (max 128)\n", codes.size());
  }
}

int main() {
  testUnits();
  testExhaustive(5);
  testRandom(20000, 16);
  std::printf("%ld checks, %d failed\n", g_checks, g_fail);
  return g_fail ? 1 : 0;
}
