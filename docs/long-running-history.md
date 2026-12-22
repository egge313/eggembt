# Long-running campaign history

This file is the day-by-day record for the long-term campaigns on the
32,252-marking, 43,002-edge `contrib/long-running.json` pipeline model.  The
analysis is deliberately short: the daily runs are continued campaigns, not
controlled benchmark rows, and the series smooth out over days.  The detailed
commands and raw entries are in `journal.md`, in
`contrib/long-running.campaign.jsonl`, and in the L3 diaries under
`contrib/long-running-l3/`.

## Setup

Both series use the same model, the `both-fixed` agent, `--quiescence 40`,
`--goal-priority coverage`, a 300-second wall-clock budget, a 240-run limit,
and `--max-markings 5000`.  The default seeds are kept: input seed 0 and ant
seed 1.  Each daily continuation replays its own run log, restores coverage and
pheromone, starts a new attempt, and appends to the same files.

### L1: classic trail rule

Day 1 used 180 runs, because its run cap was chosen to land near 5,000 new
markings.  From day 2 onward the cap is 240 runs.  The exact day 6 command is:

```sh
./build/eggembt campaign contrib/long-running.json \
  --agent "./build/long-running-agent both-fixed" \
  --quiescence 40 --goal-priority coverage \
  --budget 300s --max-runs 240 --max-markings 5000 \
  --log contrib/long-running.runs.jsonl \
  --log-file contrib/long-running.campaign.jsonl \
  --log-note "L1 daily campaign, 21 December 2026, day 6: \
about 5000 new markings"
```

The tracked campaign diary is `contrib/long-running.campaign.jsonl`; the
replayable run log `contrib/long-running.runs.jsonl` is untracked because of
its size.

### L3: alternative trail rules with and without pair layers

The second series was restarted on 21 December 2026.  It tests the five
alternative trail rules (MMAS, PACS, GACS, Scratch, Persistent) and Tabu,
each with `--ptail 3`, with `--tsuffix 4`, and without a pair layer, plus the
classic rule and a no-ants control.  Every variant has its own run log and
campaign diary under `contrib/long-running-l3/`, named `<rule>-ptail3`,
`<rule>-tsuffix4`, `<rule>-nopair`, `classic`, or `no-ants`.  The daily suite
is launched with:

```sh
./contrib/long-running-l3.sh 1 "21 December 2026" 4
```

The script runs the twenty campaigns with `--ant-algorithm` where applicable
(or `--no-ants` for the control) and otherwise the same setup as L1.  The `4`
is the number of concurrent campaigns.  The campaign diaries are tracked; the
`.runs.jsonl` files and the console outputs under `temp/long-running-l3/` are
local working records.

## L1: classic trail rule

All six L1 days stopped on the run limit, not on the 5,000-marking cap or
the 300-second budget, and covered all 138 transitions and 137 places.

| Day | Date (UTC) | Runs | New markings | Total markings |
|----:|------------|-----:|-------------:|---------------:|
| 1   | 2026-12-15 | 180  | 5,032        | 5,032 (16%)    |
| 2   | 2026-12-15 | 240  | 3,864        | 8,896 (28%)    |
| 3   | 2026-12-17 | 240  | 2,718        | 11,614 (36%)   |
| 4   | 2026-12-19 | 240  | 2,265        | 13,879 (43%)   |
| 5   | 2026-12-20 | 240  | 1,859        | 15,738 (49%)   |
| 6   | 2026-12-21 | 240  | 1,578        | 17,316 (54%)   |

| Day | New edges | Total edges | Wall (s) | CPU (s) | Mean run (ms) |
|----:|----------:|------------:|---------:|--------:|--------------:|
| 1   | 5,568     | 5,568 (13%) | 91.8     | --      | 508.9         |
| 2   | 4,584     | 10,152 (24%) | 111.9   | 103.5   | 465.4         |
| 3   | 3,291     | 13,443 (31%) | 97.7    | 88.4    | 406.4         |
| 4   | 2,745     | 16,188 (38%) | 75.0    | 67.6    | 311.9         |
| 5   | 2,339     | 18,527 (43%) | 65.1    | 56.3    | 270.8         |
| 6   | 2,058     | 20,585 (48%) | 82.5    | 73.2    | 343.1         |

The campaign log does not carry CPU for days 1--2; day 2's console value is
the 103.5 seconds reported in `journal.md` §70.

### Day 1: 15 December 2026

Campaign 32 added 5,032 markings, 5,568 edges, and all 138 transitions in
180 runs and 91.8 seconds (campaign mean 508.9 ms/run).  It reached 16% of
the markings and 13% of the edges.  A three-run continuation on a copy of
the log raised the count from 5,032 to 5,090 and confirmed that `--log`
restores coverage and pheromone and starts a new attempt.  The yield was
28.0 new markings per run, and the run cap, not the wall-clock cap, stopped
the day.  The day's note and timestamp both say 15 December 2026.

### Day 2: 15 December 2026

Campaign 34 raised the run cap to 240 and added the 5,000-marking cap.  It
added 3,864 markings, 4,584 edges, and all 138 transitions in 111.9 seconds
(103.5 seconds of CPU, 465.4 ms/run), reaching 8,896 markings (28%) and
10,152 edges (24%).  The yield fell from 28.0 to 16.1 markings per run, as
the easy frontier was consumed, but the run limit still stopped the day
before either cap.  The log entry is timestamped 15 December 2026.

### Day 3: 17 December 2026

Campaign 35 added 2,718 markings, 3,291 edges, and all 138 transitions in 240
runs and 97.7 seconds (88.4 seconds of CPU, 406.4 ms/run), reaching 11,614
markings (36%) and 13,443 edges (31%).  The yield fell to 11.3 markings per
run, and the daily addition was 2,718, a little over half of day 1's.  The
run limit still stopped it; the 5,000-marking cap remained headroom.  The
note and timestamp agree on 17 December 2026.

### Day 4: 19 December 2026

Campaign 36 added 2,265 markings, 2,745 edges, and all 138 transitions and
137 places in 240 runs and 75.0 seconds (67.6 seconds of CPU, 311.9 ms/run),
reaching 13,879 markings (43%) and 16,188 edges (38%).  The yield fell to
9.4 markings per run.  The diary note says "18 December 2026, day 4", but
the append-only entry is timestamped `2026-12-19T06:49:10Z` with runs from
`06:47:56Z`; the note is kept verbatim and the run date is 19 December 2026.

### Day 5: 20 December 2026

Campaign 37 added 1,859 markings, 2,339 edges, and all 138 transitions and
137 places in 240 runs and 65.1 seconds (56.3 seconds of CPU, 270.8 ms/run,
145.8 events/s), reaching 15,738 markings (49%) and 18,527 edges (43%).
The yield fell to 7.7 markings per run.  The note and timestamp agree on
20 December 2026; the run limit stopped it, and the 5,000-marking cap is
still headroom.  After day 5 the series totals 1,140 runs, 15,738 markings,
and 18,527 edges.

### Day 6: 21 December 2026

Campaign 38 added 1,578 markings, 2,058 edges, and all 138 transitions and
137 places in 240 runs and 82.5 seconds (73.2 seconds of CPU, 343.1 ms/run),
reaching 17,316 markings (54%) and 20,585 edges (48%).  The yield fell to
6.6 markings per run, and the longest run was 695.7 ms.  Campaign entry 38
is timestamped `2026-12-21T04:59:42Z` with runs from `04:58:20Z` to
`04:59:42Z`; the note and timestamp agree on 21 December 2026.  The run limit
stopped it, and the 5,000-marking cap is still headroom.  After day 6 the
series totals 1,380 runs, 17,316 markings, and 20,585 edges.  Wall and CPU
time rose compared with day 5, which is the expected growth as the explored
region and the log grow; the yield continues its monotone decline.

## L3: alternative trail rules

The restarted L3 series starts twenty separate campaigns from empty coverage
and empty pheromone: the five alternative trail rules (MMAS, PACS, GACS,
Scratch, Persistent) and Tabu, each with `--ptail 3`, with `--tsuffix 4`,
and without a pair layer, plus classic and a no-ants control.  Each variant
has its own tracked diary under `contrib/long-running-l3/`, named
`<variant>.campaign.jsonl`, and its own untracked replay log
`<variant>.runs.jsonl`.  The daily script and its arguments are:

```sh
./contrib/long-running-l3.sh 1 "21 December 2026" 4
```

The suite uses the same model, agent, `--quiescence 40`,
`--goal-priority coverage`, 300-second budget, 240-run limit, and
`--max-markings 5000` as L1, plus `--ant-algorithm` and the chosen pair flag,
or `--no-ants` for the control.  The last script argument is the number of
campaigns run in parallel.

### Day 1: 21 December 2026 (restarted series)

All twenty campaigns ran on 21 December 2026, with diary start times between
`04:59:48Z` and `05:03:54Z` and campaign entries between `05:02:03Z` and
`05:06:06Z`.  Every campaign finished cleanly with zero faults and covered
all 138 transitions and 137 places.  The nineteen ant-running campaigns
stopped on the 5,000-marking cap; the no-ants control stopped on the 240-run
limit.  The entry dates and notes agree.

| Variant | Runs | New markings | Edges | Wall (s) | CPU (s) |
|---------|-----:|-------------:|------:|---------:|--------:|
| classic | 179 | 5,009 | 5,542 | 135.4 | 77.0 |
| no-ants | 240 | 4,415 | 5,131 | 155.4 | 89.6 |
| mmas-ptail3 | 179 | 5,006 | 5,539 | 134.9 | 78.3 |
| mmas-tsuffix4 | 179 | 5,006 | 5,539 | 135.0 | 77.9 |
| mmas-nopair | 183 | 5,018 | 5,563 | 108.4 | 77.2 |
| pacs-ptail3 | 179 | 5,009 | 5,542 | 108.0 | 75.1 |
| pacs-tsuffix4 | 179 | 5,009 | 5,542 | 109.8 | 74.8 |
| pacs-nopair | 179 | 5,009 | 5,542 | 100.2 | 74.3 |
| gacs-ptail3 | 236 | 5,011 | 5,715 | 134.3 | 100.6 |
| gacs-tsuffix4 | 236 | 5,000 | 5,704 | 134.3 | 99.7 |
| gacs-nopair | 236 | 5,000 | 5,704 | 132.3 | 99.3 |
| scratch-ptail3 | 185 | 5,004 | 5,555 | 106.2 | 78.0 |
| scratch-tsuffix4 | 185 | 5,004 | 5,555 | 105.7 | 78.2 |
| scratch-nopair | 185 | 5,004 | 5,555 | 106.0 | 78.0 |
| persistent-ptail3 | 187 | 5,016 | 5,573 | 106.3 | 79.1 |
| persistent-tsuffix4 | 188 | 5,016 | 5,576 | 107.5 | 79.4 |
| persistent-nopair | 188 | 5,016 | 5,576 | 105.4 | 78.8 |
| tabu-ptail3 | 179 | 5,009 | 5,542 | 100.6 | 75.5 |
| tabu-tsuffix4 | 179 | 5,009 | 5,542 | 99.5 | 75.2 |
| tabu-nopair | 179 | 5,009 | 5,542 | 100.3 | 74.8 |

| Variant | Mean run (ms) | Longest run (ms) |
|---------|--------------:|-----------------:|
| classic | 753.6 | 2,692.4 |
| no-ants | 646.0 | 2,409.6 |
| mmas-ptail3 | 752.8 | 2,553.4 |
| mmas-tsuffix4 | 752.3 | 2,814.0 |
| mmas-nopair | 591.1 | 1,879.7 |
| pacs-ptail3 | 602.3 | 1,832.7 |
| pacs-tsuffix4 | 612.0 | 2,149.6 |
| pacs-nopair | 558.4 | 1,063.6 |
| gacs-ptail3 | 568.1 | 1,007.3 |
| gacs-tsuffix4 | 568.1 | 993.7 |
| gacs-nopair | 559.7 | 955.1 |
| scratch-ptail3 | 572.7 | 909.0 |
| scratch-tsuffix4 | 570.0 | 1,086.7 |
| scratch-nopair | 571.3 | 993.9 |
| persistent-ptail3 | 567.5 | 1,089.9 |
| persistent-tsuffix4 | 570.7 | 1,135.6 |
| persistent-nopair | 559.3 | 883.1 |
| tabu-ptail3 | 560.6 | 922.2 |
| tabu-tsuffix4 | 554.2 | 874.5 |
| tabu-nopair | 559.3 | 880.1 |

Because four campaigns shared the machine at a time and started in waves,
wall time is not a clean comparison; CPU time (user plus system) and the run
count are the steadier measures.  Classic needed 77.0 CPU seconds in 179
runs.  Tabu used 74.8--75.5 CPU seconds and PACS 74.3--75.1 in the same
179 runs with the same 5,009 markings and 5,542 edges, slightly below
classic; MMAS used 77.2--78.3 CPU seconds, Scratch 78.0--78.2, and Persistent
78.8--79.4 in 179--188 runs.  GACS needed the most runs (236) and CPU
(99.3--100.6 seconds) but found the most edges (5,704--5,715).  The no-ants
control reached 4,415 markings and 5,131 edges in 240 runs and 89.6 CPU
seconds.  The cap is checked after a run, so the ant-running totals overshoot
5,000 by 0--18 markings.

The pair layers often changed nothing on day 1.  For classic there is no pair
layer; PACS and Tabu gave identical counts in all three modes.  MMAS without
a pair layer used four more runs than with P-tail 3 or T-suffix 4 and found
12 more markings and 24 more edges.  Scratch gave the same counts in all
three modes.  Persistent with T-suffix 4 or without a pair layer used one
more run than with P-tail 3 and found three more edges.  GACS with P-tail 3
found 11 more markings and 11 more edges than with T-suffix 4 or without a
pair layer.  The results are a first day of a restarted series; day 1 alone
does not separate the pair layers, and the daily record continues alongside
L1.

### Superseded pilot: 20 December 2026

An earlier twelve-campaign L3 pilot ran on 20 December 2026 with `v0.3.6`
and was superseded by the restart on 21 December 2026.  It tested the six
non-classic rules (MMAS, PACS, GACS, Scratch, Persistent, Tabu) with
`--ptail 3` and `--tsuffix 4` only.  Its twelve diaries were restarted from
empty coverage, so the old day-1 entries are no longer active; the pilot
results are preserved here for the record.

All twelve campaigns stopped on the 5,000-marking cap and covered all 138
transitions and 137 places, with entries timestamped between `04:33:58Z` and
`04:37:54Z`.  P-tail and T-suffix that day gave MMAS 179 runs, 5,006
markings, 5,539 edges; MMAS T-suffix 179 / 5,006 / 5,539; PACS both 179 /
5,009 / 5,542; GACS P-tail 236 / 5,011 / 5,715 and T-suffix 236 / 5,000 /
5,704; Scratch both 185 / 5,004 / 5,555; Persistent P-tail 187 / 5,016 /
5,573 and T-suffix 188 / 5,016 / 5,576; Tabu both 179 / 5,009 / 5,542.
CPU time was 68.1--95.4 seconds, with Tabu lowest and GACS highest.  Those
figures are qualitatively consistent with the restarted day 1, but the old
pilot is not part of the active series.
