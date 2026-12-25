## Egge:

Is it possible to find a limited version of temporal logic which would be easier to implement? What operators are the thresholds of difficulty?

## Claude:

Egge, yes. The difficulty depends less on which operators you allow than on how they are nested, so a fragment can be cut cleanly. Since the ants only need the monitor, not the full real-run evaluator, any formula outside the supported fragment can simply stay "real-run only" and be ignored by the ants. I have not checked which operators your current evaluator supports, so this is a general ladder.

| Level | Operators | Monitor state | Effort |
|---|---|---|---|
| A | atoms, boolean connectives, `G p`, `F p` with p propositional (no nesting) | 3 states: open, true, false | very small |
| B | the Dwyer specification patterns as templates (absence, existence, universality, precedence, response, each with scopes such as before, after, between) | 2–4 states per pattern, hand-written | small |
| C | past-time operators (previous, once, historically, since) under a top-level `G` | a fixed bit vector, one bit per past subformula | small to medium |
| D | general finite-trace LTL by progression (`X`, `U`, nested `G`/`F`) | canonical residual formula | medium |
| E | bounded or real-time operators, data parameters | counters, unbounded product | avoid |

I would implement A and B first, which cover most real requirements. Past-time (C) is worth considering because it is the easiest general-purpose option. Its monitor is a bit vector of constant size with no residual growth, and it handles safety properties like "q never happens before p" naturally. It cannot express liveness, but your `seek` and the plain `F p` goal cover that separately.

**Where the real thresholds are:**

1. **Normalisation, not operators.** Progression stays finite only if you canonicalise residuals (sorted operands, idempotence, constant folding). Without it, `G F p` grows without bound; with it, it settles at a fixed point. This is the cliff between B and D.
2. **Nesting temporal operators.** `G(p -> F q)` nests `F` under `G` and still stays small. Trouble starts with `U` under `G`, or distinct obligations stacked on one another, because the number of distinct outstanding obligations drives the residual count.
3. **Metric operators** (`X` repeated k times, `F` within k steps) multiply the state by k. Fine for tiny k, otherwise avoid.
4. **Automata translation** (LTL to Büchi) is the hard route and is unnecessary. Your traces are finite, so progression avoids it entirely.
5. **Event atoms** ("transition t fired") need the arriving edge as well as the marking. That is a small interface change (`step(edge, marking)`), but decide it early.

**One advantage of templates.** Anti-vacuity is easy for patterns: each has an obvious "triggered" state, for example the antecedent of a response. In general LTL, detecting vacuity is itself a nontrivial problem. So with levels A–C, the vacuity report from Phase 3 of the plan comes almost for free.

If you want to simplify the plan for DeepSeek, I would make Phase 1 implement levels A and B, and treat C and D as later extensions behind the same `step`/`verdict` interface.