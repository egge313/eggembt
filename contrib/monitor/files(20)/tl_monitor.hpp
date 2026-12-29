// tl_monitor.hpp -- header-only, dependency-free, C++17.
//
// Finite-trace monitors for a restricted temporal logic:
//   Level A:  G p, F p, G !p with p a propositional formula over atoms
//   Level B:  five patterns x five scopes (the "specification patterns" of
//             Dwyer, Avrunin and Corbett, with the finite-trace, interval
//             semantics defined below; NOT a literal copy of their LTL).
//
// A monitor is a tiny state machine. One State is 7 bits, so it can be copied
// freely, compared, hashed and persisted (keyCode / fullCode).
//
// Atoms are integers. The caller supplies a callable `bool(int atomId)` at
// each step that says whether that atom holds at the current trace position
// (for a Petri net: marking predicates, or "transition t just fired").
//
// ---------------------------------------------------------------------------
// SEMANTICS (a trace is a finite non-empty or empty sequence of positions)
//
// A scope selects zero or more WINDOWS [a,b) of positions:
//   Global      one window [0,n).
//   Before R    if R holds somewhere: one window [0,r), r = first R position
//               (R itself is excluded; the window may be empty). Otherwise
//               there is no window: the property holds vacuously.
//   After Q     if Q holds somewhere: one window [q,n), q = first Q position
//               (Q included). Otherwise no window (vacuous).
//   Between Q,R windows [q,r): q is a position with Q and not R, r is the
//               first R position after q. Windows do not nest: a new window
//               can open only after the previous one closed. A window that is
//               never closed by an R is IGNORED.
//   AfterUntil  as Between, but a window never closed by an R runs to the
//               end of the trace and is checked like any other.
// A pattern is checked on every window; the property holds iff all windows
// satisfy it (a trace with no window satisfies it).
//   Absence P       no position of the window has P
//   Universality P  every position of the window has P
//   Existence P     some position of the window has P (an empty window fails)
//   Precedence      every P position has an S at the same or an earlier
//                   position of the window ("S precedes P", i.e. !P W S)
//   Response        every P position has an S at the same or a later
//                   position of the window ("G(P -> F S)" inside the window)
//
// VERDICTS
//   verdict(state) is DEFINITE only when no continuation of the trace can
//   change the final finite-trace result: True or False. Otherwise Open.
//   closeAtEnd(state) is the final result if the trace ends right now.
//   An ant that walks a bounded number of steps must never use closeAtEnd:
//   only definite verdicts are facts about every continuation.
// ---------------------------------------------------------------------------
#pragma once

#include <cstdint>
#include <utility>
#include <vector>

namespace eggembt::tl {

enum class Verdict : uint8_t { Open = 0, True = 1, False = 2 };

// ---------------------------------------------------------------------------
// Propositional formulas over integer atoms.
// ---------------------------------------------------------------------------
class Prop {
 public:
  Prop() : nodes_{{Op::True, 0, 0}}, root_(0) {}  // default: constant true

  static Prop truth() { return Prop(); }
  static Prop falsity() {
    Prop p;
    p.nodes_[0].op = Op::False;
    return p;
  }
  static Prop atom(int id) {
    Prop p;
    p.nodes_[0] = {Op::Atom, id, 0};
    return p;
  }
  static Prop negate(const Prop& x) {
    Prop p = x;
    p.nodes_.push_back({Op::Not, x.root_, 0});
    p.root_ = static_cast<int>(p.nodes_.size()) - 1;
    return p;
  }
  static Prop conj(const Prop& l, const Prop& r) { return combine(Op::And, l, r); }
  static Prop disj(const Prop& l, const Prop& r) { return combine(Op::Or, l, r); }
  static Prop implies(const Prop& l, const Prop& r) { return disj(negate(l), r); }

  template <class AtomFn>
  bool eval(const AtomFn& atom) const {
    return evalAt(root_, atom);
  }

 private:
  enum class Op : uint8_t { True, False, Atom, Not, And, Or };
  struct Node {
    Op op;
    int a;  // child index, or atom id for Atom
    int b;  // second child index
  };

  static Prop combine(Op op, const Prop& l, const Prop& r) {
    Prop p = l;
    const int off = static_cast<int>(l.nodes_.size());
    for (Node n : r.nodes_) {
      switch (n.op) {
        case Op::Not: n.a += off; break;
        case Op::And:
        case Op::Or: n.a += off; n.b += off; break;
        default: break;  // True, False, Atom: no child indices
      }
      p.nodes_.push_back(n);
    }
    p.nodes_.push_back({op, l.root_, r.root_ + off});
    p.root_ = static_cast<int>(p.nodes_.size()) - 1;
    return p;
  }

  template <class AtomFn>
  bool evalAt(int i, const AtomFn& atom) const {
    const Node& n = nodes_[static_cast<size_t>(i)];
    switch (n.op) {
      case Op::True: return true;
      case Op::False: return false;
      case Op::Atom: return atom(n.a);
      case Op::Not: return !evalAt(n.a, atom);
      case Op::And: return evalAt(n.a, atom) && evalAt(n.b, atom);
      case Op::Or: return evalAt(n.a, atom) || evalAt(n.b, atom);
    }
    return false;
  }

  std::vector<Node> nodes_;
  int root_;
};

// ---------------------------------------------------------------------------
// Specifications
// ---------------------------------------------------------------------------
enum class Pattern : uint8_t { Absence, Existence, Universality, Precedence, Response };
enum class Scope : uint8_t { Global, Before, After, Between, AfterUntil };

struct Spec {
  Pattern pattern = Pattern::Absence;
  Scope scope = Scope::Global;
  Prop P;  // the pattern's main proposition
  Prop S;  // Precedence and Response only (the "S" proposition)
  Prop Q;  // After, Between, AfterUntil (scope opens)
  Prop R;  // Before, Between, AfterUntil (scope closes)
};

// General constructor. Propositions a pattern or scope does not use may be
// left at their default.
inline Spec spec(Pattern pt, Scope sc, Prop P, Prop S = Prop(), Prop Q = Prop(),
                 Prop R = Prop()) {
  Spec s;
  s.pattern = pt;
  s.scope = sc;
  s.P = std::move(P);
  s.S = std::move(S);
  s.Q = std::move(Q);
  s.R = std::move(R);
  return s;
}

// Level A shortcuts (all global scope).
inline Spec always(Prop p) { return spec(Pattern::Universality, Scope::Global, std::move(p)); }
inline Spec eventually(Prop p) { return spec(Pattern::Existence, Scope::Global, std::move(p)); }
inline Spec never(Prop p) { return spec(Pattern::Absence, Scope::Global, std::move(p)); }
// G(p -> F s)
inline Spec responds(Prop p, Prop s) {
  return spec(Pattern::Response, Scope::Global, std::move(p), std::move(s));
}
// "s precedes p": p may not occur before the first s (!p W s)
inline Spec precedes(Prop s, Prop p) {
  return spec(Pattern::Precedence, Scope::Global, std::move(p), std::move(s));
}

// ---------------------------------------------------------------------------
// Monitor state: 7 bits.
// ---------------------------------------------------------------------------
struct State {
  uint8_t phase = 0;      // 0 Idle (no window open yet), 1 Open, 2 Done
  uint8_t w0 = 0;         // window bit 0 (meaning depends on the pattern)
  uint8_t w1 = 0;         // window bit 1 (Precedence only)
  uint8_t violated = 0;   // an already-checked window failed (sticky)
  uint8_t entered = 0;    // a window has been opened at least once (sticky)
  uint8_t activated = 0;  // pattern antecedent seen: P for Precedence and
                          // Response, window opened for the other patterns

  // keyCode: what matters for the future of the monitor. Use this as the
  // memory key (pair store, property suffix). 5 bits.
  uint32_t keyCode() const {
    return static_cast<uint32_t>(phase) | (static_cast<uint32_t>(w0) << 2) |
           (static_cast<uint32_t>(w1) << 3) | (static_cast<uint32_t>(violated) << 4);
  }
  // fullCode adds the two sticky vacuity bits. 7 bits.
  uint32_t fullCode() const {
    return keyCode() | (static_cast<uint32_t>(entered) << 5) |
           (static_cast<uint32_t>(activated) << 6);
  }
  static State fromCode(uint32_t c) {
    State s;
    s.phase = static_cast<uint8_t>(c & 3u);
    s.w0 = static_cast<uint8_t>((c >> 2) & 1u);
    s.w1 = static_cast<uint8_t>((c >> 3) & 1u);
    s.violated = static_cast<uint8_t>((c >> 4) & 1u);
    s.entered = static_cast<uint8_t>((c >> 5) & 1u);
    s.activated = static_cast<uint8_t>((c >> 6) & 1u);
    return s;
  }
  friend bool operator==(const State& a, const State& b) { return a.fullCode() == b.fullCode(); }
  friend bool operator!=(const State& a, const State& b) { return !(a == b); }
};

// ---------------------------------------------------------------------------
// Monitor
// ---------------------------------------------------------------------------
class Monitor {
 public:
  explicit Monitor(Spec sp) : sp_(std::move(sp)) {
    needS_ = sp_.pattern == Pattern::Precedence || sp_.pattern == Pattern::Response;
    needQ_ = sp_.scope == Scope::After || sp_.scope == Scope::Between ||
             sp_.scope == Scope::AfterUntil;
    needR_ = sp_.scope == Scope::Before || sp_.scope == Scope::Between ||
             sp_.scope == Scope::AfterUntil;
  }

  const Spec& spec() const { return sp_; }

  // State before the first trace position has been read.
  State initial() const {
    State st;
    if (sp_.scope == Scope::Global || sp_.scope == Scope::Before) openWindow(st);
    return st;
  }

  // Advance by one trace position. `atom(int)` says which atoms hold there.
  template <class AtomFn>
  void step(State& st, const AtomFn& atom) const {
    const bool p = sp_.P.eval(atom);
    const bool s = needS_ ? sp_.S.eval(atom) : false;
    const bool q = needQ_ ? sp_.Q.eval(atom) : false;
    const bool r = needR_ ? sp_.R.eval(atom) : false;
    switch (sp_.scope) {
      case Scope::Global:
        feed(st, p, s);
        break;
      case Scope::Before:
        if (st.phase == 1) {
          if (r) {
            closeWindow(st);
            st.phase = 2;
          } else {
            feed(st, p, s);
          }
        }
        break;
      case Scope::After:
        if (st.phase == 0) {
          if (q) {
            openWindow(st);
            feed(st, p, s);
          }
        } else if (st.phase == 1) {
          feed(st, p, s);
        }
        break;
      case Scope::Between:
      case Scope::AfterUntil:
        if (st.phase == 0) {
          if (q && !r) {
            openWindow(st);
            feed(st, p, s);
          }
        } else if (st.phase == 1) {
          if (r) {
            closeWindow(st);
            st.phase = 0;
          } else {
            feed(st, p, s);
          }
        }
        break;
    }
  }

  // Definite verdict: True or False only if no continuation can change the
  // final result.
  Verdict verdict(const State& st) const {
    if (st.violated) return Verdict::False;
    if (st.phase == 2) return Verdict::True;
    if (st.phase == 1) {
      if (certainlyChecked() && badForever(st)) return Verdict::False;
      if (singleWindow() && goodForever(st)) return Verdict::True;
    }
    return Verdict::Open;
  }

  // A window is already doomed to fail, but it will be checked only if a
  // closing R arrives later (Before, Between). Useful as an early warning.
  bool pendingViolation(const State& st) const {
    return !st.violated && st.phase == 1 && !certainlyChecked() && badForever(st);
  }

  // The open window currently fails but can still be repaired by a future
  // position (Existence: no P yet; Response: a P not yet answered).
  bool openObligation(const State& st) const {
    return !st.violated && st.phase == 1 && !okIfClosed(st) && !badForever(st);
  }

  // Final finite-trace result if the trace ends now. true = property holds.
  bool closeAtEnd(const State& st) const {
    if (st.violated) return false;
    if (st.phase == 1 && evaluatesUnclosed()) return okIfClosed(st);
    return true;
  }

 private:
  void openWindow(State& st) const {
    st.phase = 1;
    st.w0 = 0;
    st.w1 = 0;
    st.entered = 1;
    if (sp_.pattern != Pattern::Precedence && sp_.pattern != Pattern::Response)
      st.activated = 1;
  }

  void closeWindow(State& st) const {
    if (!okIfClosed(st)) st.violated = 1;
    st.w0 = 0;
    st.w1 = 0;
  }

  void feed(State& st, bool p, bool s) const {
    switch (sp_.pattern) {
      case Pattern::Absence:
        if (p) st.w0 = 1;
        break;
      case Pattern::Universality:
        if (!p) st.w0 = 1;
        break;
      case Pattern::Existence:
        if (p) st.w0 = 1;
        break;
      case Pattern::Precedence:
        if (s) st.w0 = 1;  // w0: an S has been seen in this window
        if (p) {
          st.activated = 1;
          if (!st.w0) st.w1 = 1;  // w1: a P came before any S
        }
        break;
      case Pattern::Response:
        if (p) st.activated = 1;
        st.w0 = static_cast<uint8_t>((st.w0 || p) && !s);  // w0: unanswered P
        break;
    }
  }

  // Would the open window satisfy the pattern if it closed right now?
  bool okIfClosed(const State& st) const {
    switch (sp_.pattern) {
      case Pattern::Absence: return !st.w0;
      case Pattern::Universality: return !st.w0;
      case Pattern::Existence: return st.w0;
      case Pattern::Precedence: return !st.w1;
      case Pattern::Response: return !st.w0;
    }
    return true;
  }

  // The window fails whatever follows.
  bool badForever(const State& st) const {
    switch (sp_.pattern) {
      case Pattern::Absence: return st.w0;
      case Pattern::Universality: return st.w0;
      case Pattern::Precedence: return st.w1;
      default: return false;
    }
  }

  // The window passes whatever follows.
  bool goodForever(const State& st) const {
    switch (sp_.pattern) {
      case Pattern::Existence: return st.w0;
      case Pattern::Precedence: return st.w0 && !st.w1;
      default: return false;
    }
  }

  // An open window is certain to be checked (closed by R, or by the end).
  bool certainlyChecked() const {
    return sp_.scope == Scope::Global || sp_.scope == Scope::After ||
           sp_.scope == Scope::AfterUntil;
  }
  // No window can follow the current one.
  bool singleWindow() const {
    return sp_.scope == Scope::Global || sp_.scope == Scope::Before ||
           sp_.scope == Scope::After;
  }
  // At the end of the trace an open (unclosed) window is checked.
  bool evaluatesUnclosed() const { return certainlyChecked(); }

  Spec sp_;
  bool needS_ = false, needQ_ = false, needR_ = false;
};

}  // namespace eggembt::tl
