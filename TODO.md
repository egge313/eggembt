# TODO list for the eggembt project

Egge stores and communicates his thoughts via this file. 

2026-11-26

1. Expand the JSON file to have fields for the specification name and
version. A field for the SUT version, too. This information should
show on the reports.

2. Establish a new file, such as "eggembt-log.json", where each run
and each campaign store a log entry, which includes the command line
and a verdict for the run. Add a command line option to add a text in
the log, such as "Test Manager: Phase 7 complete. New version of the
SUT. Reusing 20% of the pheromones." The location of the log file
shall be settable in the JSON specification.

3. Feature: Make it possible for eggembt to accept a new, modified
version of the specification, to be identified with a different 
version identification. A comparison with a previous version is to be done, whereupon
the detected changes are to be reported. If the differences are small
enough, enable the use of pheromones from an earlier version. (Motive:
It may be useful to employ previous pheromones to avoid crashes or
even detect that no such crash exists any longer.)

4. Add a chapter on "Test strategy considerations" in the publication and user manual.

5. All of the work done based on "TODO.md" is of course documented in
"journal.md". For important AI feedback you can write your opinion in
a new file called "TODO-suggestions-by-AI.md".

2026-11-26 (as an addition to the previous items)

6. Command line options for merging the "bad" or "good" channel only.

7. Feature: Sometimes there will be a sequence of events leading to
the actual working of the system. The transitions can be labelled as
"prelude", and are to have no effect on the pheromones. (This may have
a brearing on the corridor in the fork benchmark.) A similar
phenomenon inside the system can have an "interlude" label with the
same effect.

2026-11-27 (as an addition to the previous items)

8. Regarding the feature described in item 3: Create a test, where an
erroneous edit has been done to, say, the ATM example. (E.g. The order
of password and card-in has been swapped. Preferably something less
critical.) Even if the SUT accepted the change, examine what happens
regarding the pheromone usage. Note that it is the responsibility of
the specification writer and programmer to ensure that regardless of
the order of events occurring, there is always some sort of
semantics. Our tool can only do what it is designed to
do. (I.e. technically there is no problem about any order of {
card-in, password }, but the semantical level is above it.)

