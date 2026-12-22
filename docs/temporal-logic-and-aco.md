## Egge makes a question:

My question is: Can I derive some benefit in ACO from the temporal logic definitions?

## Claude replies:

Egge, I'll check the newest version of the paper for where it defines temporal logic, then judge what the colony could gain from it.

Egge, yes, and the benefit is larger than the paper currently exploits. I read Section 2.5 and searched the whole document for every mention of properties. I have not read the engineering record the paper refers to as the "temporal-logic open item", so some of this may already be on your list. I also have not viewed the figure pages (31–33) of this version as images.

What the colony gets today. Properties are evaluated only on real runs. A satisfied require or seek deposits the target amount on every believed state. A violated require or forbid ends the run as an error. The ants' virtual walks never evaluate a formula, so the colony cannot see a violation coming. It also cannot back-propagate a property lesson to the edges that lead in, as it does for catastrophes (Section 4.9).

### Where the benefit is, strongest first:

1. Product states as the memory key. An LTL monitor's residual formula
(what is still owed after the trace so far) is the minimal history the
property cares about. Keying the pair channels on (marking, residual)
instead of (marking, hash of the last N steps) gives an exact, tiny
and semantically meaningful suffix, with no hash collisions. For G NOT
q the residual never changes, so you gain nothing there. For F s1, a U
b or G(p -> F q) it separates "reached s with the obligation open"
from "reached s with it discharged", which the plain edge channel
cannot. This is the same job as the T-suffix, but the property tells
you what to remember.

2. Ants as predictors. If each ant carries the residual along its
walk, a definite violation in the graph deposits repel with
back-propagation, and a satisfied seek deposits attract with
back-propagation. Violations are expensive because they force a crash
dump and a restart, so finding them virtually before the SUT hits them
is a real saving.

3. Anti-vacuity coverage. A run that never triggers the antecedent of
G(p -> F q) satisfies it trivially. Counting coverage over product
states, with the novelty term applied to them, steers ants toward
situations where the property is actually exercised. This is the
property analogue of your edge coverage.

4. Goals for the suggester. Add a tier for accepting product states in
the backward Dijkstra of Section 6.1, next to rare transitions and
targets. A seek F s1 then pulls the live suggestion toward
satisfaction, not only the ants.

### Cautions.

Ants walk 40 steps, and a finite-trace verdict can be unfinished at the end of that walk. Only definite verdicts should deposit anything, as your real-run rule already requires.

Real runs see only belief sets, so deposits from them must stay anchored at definitely credited steps. The ants see true markings, so they can be sharper than reality, which is acceptable for a prediction.
Nested formulas can make the residual space grow. Cap it or hash it, and prune product entries as you do pair entries.

A model without properties gains nothing, so this does not help the pure structural-coverage benchmarks (the pipeline). It would need a model with require/forbid properties of the G(p -> F q) kind to show a measurable effect.

Suggested first experiment. Implement item 2 with the residual carried but not yet used as a key, and compare ants-with-monitor against ants-without on a model with one forbid and one response property. Measure runs-to-first-violation and the number of real runs spent on property failures. If that works, add item 1 as a replacement for the T-suffix on the same model, since it answers the same fork problem with less machinery.