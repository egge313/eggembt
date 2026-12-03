# TODO list for the eggembt project

Egge stores and communicates his thoughts via this file. 

2026-12-02

[Rewritten. The new text applies and overrides the old one.]

1. Open questions

1.1 Should `gdb-agent` be installed by default on POSIX, as it is now, or stay
  a build-tree example like the other agents? Installing it makes the
  debugger path available after `cmake --install`, but it is also the only
  installed program that needs an external tool at run time.

  Egge: Installed by default.

1.2 Should the database backend grow a small maintenance command, such as
  listing the named logs or deleting one? SQL can do both, but a
  `report --list-logs` would keep the user out of the client.

  Egge: Yes, a maintenance command is a good idea. I can imagine more
  uses for the database in real life.

1.3 Should `--observe` allow several breakpoints for one label, for example a
  function and a source line that the optimiser kept apart? The protocol
  would not change; only the agent's map would.

  Egge: Yes, a good idea. More than that: With gdb you can modify the
  code and set variable values (or show some data).

1.4 Is the 56-scenario CLI suite still the right size for every commit? It now
  takes about 39 seconds, mostly the long-running campaign and the debugger
  scenario. A `slow` label could keep the local loop shorter without losing
  the coverage.

  Egge: As long as it's less than 10 minutes, it's okay. This many
  tests makes eggembt believable.

2. Feature: At a gdb breakpoint, run a gdb command sequence. Redirect
its stdout and stderr to the run log.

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