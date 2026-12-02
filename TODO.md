# TODO list for the eggembt project

Egge stores and communicates his thoughts via this file. 

2026-12-01

[Rewritten. The new text applies and overrides the old one.]

1. It would be an improvement to measure test times with millisecond accuracy. So many test reported with "Time: 0.0 s".

2. Question and possible new feature: Would it be possible to run the
plug-in as a debugger? Wouldn't it be better at detecting, say,
crashes, even from an optimized program. In some cases the
instrumentation could be provided via the debugger instead of
modifying the source. (I'm asking because I still consider this an
idea, possibly a bad idea.)

3. Feature: Instead of using files only, let us start storing run data
into a MariaDB database. (Originally an optional feature but this is a
move towards the real world.)

[Added]

4. In all of the writing from now on, use the Oxford comma. Fix missing commas.

5. In the publication we have: "The heuristic is presented as a stochastic process on the
graph: two learned pheromone channels, one static off-target channel, novelty weighting,
back-propagating deposits, evaporation, and an optional finer store indexed by a marking
together with a hash of the recent trace (a T-suffix)". -- The question arises: How is this a stochastic process. That's a different thing altogether.