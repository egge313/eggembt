# TODO list for the eggembt project

Egge stores and communicates his thoughts via this file. 

2026-12-03

[Rewritten. The new text applies and overrides the old one.]

[Comment: Yesterday's items 1-2 were covered, right?]

3. "eggembt run" currently launches a campaign. Let's keep it simple:
"eggembt run" is a single run, whereas "eggembt campaign" runs a
campaign. Any problem with this?

4. The debugger plug-in should be able to report signals and different
kinds of crashes. They should find their way to the log and reports,
too.

5. Feature: We should be able to count the number of times a
transition was visited, and how long it took to execute the firing of
a transition. This is the kind of information that belongs to the
database, and could be extracted for, say, a weekly report.

6. I'm not happy with the testing strategy chapter in the
publication. Please provide an improved one.

7. In the publication I'd appreciate a treatise of the semantics of
testing. Especially a comparison with Tretmans's ioco might be
useful. Is there something we are missing in the code?

8. I'd appreciate getting rid of the concept of SUT deadlock. Better
call it quiescence because that's what it is. After all it's (a) a
suspected deadlock, (b) a forever loop, (c) a slow operation, or (d)
too tight a time limit for maturing the quiescence timer.

9. "eggembt help" output is too wide. All output to a terminal shall
not exceed 79 characters.

10. I updated the --credits in main.cpp.
