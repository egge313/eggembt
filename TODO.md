# TODO list for the eggembt project

Egge stores and communicates his thoughts via this file.

2026-12-08

[Rewritten. The new text applies and overrides the old one.]

1. The publication and user manual need a new section: "Tweaking the
   parameters". Discuss the consequences. Discuss the effect of campaign
   boundary conditions (e.g. wall-time and CPU availability) as well as
   the importance what kind of software process we are at: E.g. is this a
   quickie test or part of regularly run integration tests. Include these
   sentences or their meaning: "We should keep in mind that in a real
   world case, the state space of the system is most often very large or
   infinite. Therefore we can only expect to cover a small part of the state
   space in testing."

2. Again, go through TODO-suggestions-by-AI and select three more items to
   work on. The selection for this round, all three feeding the new section:

   a. Expose the evaporation rates: `--evaporation-attract R` and
      `--evaporation-repel R`, validated, shown in the console guidance
      block and the JSON, and documented with the measured plateau and the
      staleness trade-off.

   b. Measure the prelude/interlude effect on the fork benchmark: mark the
      corridor as a prelude, rerun the benchmark, and report crash discovery
      and coverage against the unmarked corridor.

   c. Add `diff --require-identical` for CI: exit non-zero when the two
      specifications differ; the default stays 0 because a difference is a
      result, not a failure.

3. Standing order: it is okay for the AI to `git add` all changed files.
   Egge does `git commit` and `git push`.
