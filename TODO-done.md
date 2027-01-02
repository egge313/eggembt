# Early tasks

T1. Change the expression "primitive" regarding ACO into "classic"
throughout in documentation and code. The command line flag, too.

T2. In the ACO algorithms comparison, MMAS excels for graphs larger
than 1000. There is yet another algorthm, called PACS, which is said
to be the best for graphs < 1000. We need to explore it as well. The
same applies to GACS, even more so, see docs/modelling-07-00130.pdf.

T3. This is a general comment but may prove useful. Please comment on
this. A combination of different strategies in the ant walk may prove
to be useful, too. Classic, MMAS, PACS, GACS, some more perhaps?
Regarding the ACO variants, their comparison is always based on the
Travelling Salesman Problem. Our problem is a bit different and
specialized. The need for T-suffix and P-tail is obvious. How about
having some forward view as well? I mean, the ants could play the
token game ahead a couple of turns and see what is coming up there.

T4. If we already do not have a usage cap for markings, implement
it. It's --max-states, right?

T5. Publication: The subsection "Scaling the longrunning campaign"
needs results for MMAS. Each of the results needs to have the CPU time
used.

T7. [Scrapped] Some thoughts about different ACO algorithms: As TSP already
has local optima, we have no such notion. How about the following? As
for comparing ants, isn't it a weighted sum of their findings, such as
target=10 (?), milestone=1,5m, error=3, unexplored-marking=1.5. The
weighted sum would only apply to a backtrace of 5 steps, so that
backstep 1 gets all its points, backstep 2 get 1/2 of its points,
backstep 3 gets 1/3, etc.  This is something where 1 step
forward-looking might be beneficial. Comment: The weight I proposed
are not carved in stone. Do we need something else?

T11. [New] Implement PACS as based on docs/PACS-definition.pdf. (This
is done, right?)

T12. [New] Implement Scratch and Persistent from
docs/question-egge-claude.md and run them long-running against Classic
and MMAS.

T13. [New] The new documents in docs formulate better what this is all about:
Our problem is not a TSP problem but pursuing for coverage in exploration.

2026-12-20:

T9. [New] Tabu search and AOC can be combined. Try to implement it
based on docs/tabu-search-and-aco.pdf. Priority: 1.
Cf. docs/tabu-search-egge-claude.md.

T14. [New] Publication: Explain what you mean by "trail rule".

T17. [New] The minimum level for novelty is 0.01, and the minimum
value for channels in MMAS is 0.05. Do they have a mutual impact ?

## 2026-12-22:

T17. [New, former F2] Feature: We need to introduce temporal logic to
the specification. A satisfied TL equation matches the bonus of a
target. A failed TL equation matches the effect of an error. Report
unfinished equations as well.

T18. [New] Publication: Check the sanity of the changes proposed by
Claude regarding tabu search. Possibly remove your own editing.

T19. [New] Temporal logic and ACO: Implement Claude's suggestion "Ants
as predictors". Cf. docs/temporal-logic-and-aco.md.

## 2026-12-29:

T20. [New] Temporal logic and ACO: Implement Claude's items 1, 3, and 4, too.

T22. [Done] Continue T20 with task A of deepseek-temporal-plan-md.

T23. [New] Continue T20 with task B of deepseek-temporal-plan-md.

## 2027-01-02:

T16. [Is this done?] A new feature: You can label a transition as quiescent. You
can set its wait-for time (which can differ from the default). If the
transition fires, then it is an error. However, you can set the
transition as an error to begin with. Understandably, this would ruin
the test run wall-clockwise, but this is a necessity to cover the
semantical ground. [Answer:] T16 — No, not as specified. Per-transition waits ("quiescence_ms" / --transition-quiescence) and "error": true transitions exist separately, but there is no quiescent transition marker tying a firing quiescent transition to error-by-default. [Decision:] Cancelled.



