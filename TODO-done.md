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

