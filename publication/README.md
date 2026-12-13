# A formal account of the Petri nets and the ant colony

`kettunen2026.tex` is a self-contained LaTeX article that defines, in mathematical
terms, the Petri nets, reachability graph, coverage and target machinery, the
off-target region, the ant-colony equations (including the T-suffix layer) and
the suggester score used by `eggembt` at version `v0.2.9`.  The definitions
follow the implementation; the final correspondence section maps every symbol
to its implementation component.

## Build

`build.sh` is the reproducible entry point.  It finds `pdflatex` and `bibtex`
on `PATH` or under TeX Live 2025, runs them in the required order, and fails
on an overfull box:

```sh
cd publication
sh build.sh            # write kettunen2026.pdf here
sh build.sh --check    # build in a temporary directory and verify the PDF
```

`--check` also refuses a PDF whose title block does not carry the version in
`src/Version.h`, and refuses a source whose title block disagrees before the
build starts.  On a machine without TeX Live it exits 77, so CTest skips it
like the MariaDB and gdb tests.  `PDFLATEX`, `BIBTEX`, and `PDFTOTEXT` may
name alternative binaries; an override that is not executable is an error,
not a silent fallback.

The equivalent manual sequence is:

```sh
cd publication
pdflatex kettunen2026.tex
bibtex kettunen2026
pdflatex kettunen2026.tex
pdflatex kettunen2026.tex
```

On this machine TeX Live 2025 is installed at
`/usr/local/texlive/2025/bin/x86_64-linux`; when `pdflatex` is not on `PATH`,
put that directory first:

```sh
PATH=/usr/local/texlive/2025/bin/x86_64-linux:$PATH \
    pdflatex kettunen2026.tex
```

The checked-in PDF was built with `build.sh` on 13 December 2026 for version
`v0.2.9` (60 pages).

The result is `kettunen2026.pdf`.  With `latexmk` installed, one command does the same:

```sh
latexmk -pdf kettunen2026.tex
```

The generated files (`kettunen2026.aux`, `kettunen2026.bbl`, `kettunen2026.blg`,
`kettunen2026.log`, `kettunen2026.out`, `kettunen2026.toc`,
`kettunen2026.pdf`) are ignored by git; only the sources are
tracked.

## What the article covers

- the net `N = (P, T, F, I, w, beta, ell, kappa)`: weighted ordinary and
  inhibitor arcs, place bounds, transition kinds and labels, initial, target,
  and error markings with exact, covering, and incomplete match modes,
  milestones, rare transitions, crash predictions, fixed claims, and the
  `added`/`modified` change declarations;
- the firing and bound-violation rules, and the full and lazily explored
  reachability graph, which is the state space of the net;
- coverage, saturation and novelty, the colouring rules of the two
  Graphviz drawings (`--dot` for the reachability graph and `--net-dot` for
  the Petri net itself), and the per-element counts behind the net drawing
  (`--net-coverage`);
- target phases, board classes, and the off-target region, including the proof
  that the region is reward-inaccessible and closed under successors;
- the ant colony: attract, repel, and off-target channels, the choice weight,
  deposits, back-propagation, evaporation, the T-suffix recurrence, and the
  pair channels;
- the suggester's effective score and its coupling to the colony;
- abstract algorithms for lazy graph generation, one ant's walk and choice,
  pheromone deposition and evaporation, and event selection with and without
  the colony;
- an application chapter built from the journal's campaigns: the model ladder
  (including the four-process POTS, the contributed lock model, and the
  32,252-state long-running pipeline), the ATM
  campaign, the fork benchmark, the evaporation and run-length experiments,
  the scaled 480-second campaign with its seed and throughput controls, the
  rare hunt, and the limits of the evidence;
- a strategy chapter that follows the chain from a test question to a
  specification, an oracle, a coverage criterion, a stopping rule, and an
  evidence trail; it separates structural from semantic compatibility, states
  the one-sided refutation of a fixed claim, and explains why a crash/fixed
  swap refuses a pheromone merge;
- a chapter on the semantics of testing that defines input-output transition
  systems, quiescence, suspension traces, and Tretmans's ioco relation, reads
  the net as an IOTS, proves that a deviation is a one-sided witness of
  non-conformance, and lists the conformance features the code does not
  implement;
- a short account of the two engineering surfaces behind the observations:
  the gdb agent's breakpoints, breakpoint commands, and per-event notes, and
  the MariaDB run log with its `logs` maintenance and transition-statistics
  commands;
- a chapter on the collaboration between the human test manager and the AI
  assistant, using the scaled long-running campaign as the worked example and
  separating the manager's accountability from the assistant's labour;
- a table of default parameters and a symbol-to-implementation-component table.

The engineering history behind the definitions, including the rename to
`off-target`, is in `journal.md` sections 16, 36, and 38; the application
chapter follows the campaigns recorded in sections 13, 25, 27, 30, and 32, and
the import and initial-marking work is in section 41.
