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
markings.  From day 2 onward the cap is 240 runs.  The exact day 10 command
is:

```sh
./build/eggembt campaign contrib/long-running.json \
  --agent "./build/long-running-agent both-fixed" \
  --quiescence 40 --goal-priority coverage \
  --budget 300s --max-runs 240 --max-markings 5000 \
  --log contrib/long-running.runs.jsonl \
  --log-file contrib/long-running.campaign.jsonl \
  --log-note "L1 daily campaign, 2 January 2027, day 10: \
about 5000 new markings"
```

The tracked campaign diary is `contrib/long-running.campaign.jsonl`; the
replayable run log `contrib/long-running.runs.jsonl` is tracked alongside it.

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
is the number of concurrent campaigns.  The campaign diaries and `.runs.jsonl`
files are tracked; the console outputs under `temp/long-running-l3/` are local
working records.

## L1: classic trail rule

All ten L1 days stopped on the run limit, not on the 5,000-marking cap or
the 300-second budget, and covered all 138 transitions and 137 places.

| Day | Date (UTC) | Runs | New markings | Total markings |
|----:|------------|-----:|-------------:|---------------:|
| 1   | 2026-12-15 | 180  | 5,032        | 5,032 (16%)    |
| 2   | 2026-12-15 | 240  | 3,864        | 8,896 (28%)    |
| 3   | 2026-12-17 | 240  | 2,718        | 11,614 (36%)   |
| 4   | 2026-12-19 | 240  | 2,265        | 13,879 (43%)   |
| 5   | 2026-12-20 | 240  | 1,859        | 15,738 (49%)   |
| 6   | 2026-12-21 | 240  | 1,578        | 17,316 (54%)   |
| 7   | 2026-12-30 | 240  | 1,448        | 18,764 (58%)   |
| 8   | 2026-12-31 | 240  | 1,295        | 20,059 (62%)   |
| 9   | 2027-01-01 | 240  | 1,169        | 21,228 (66%)   |
| 10  | 2027-01-02 | 240  | 786          | 22,014 (68%)   |

| Day | New edges | Total edges | Wall (s) | CPU (s) | Mean run (ms) |
|----:|----------:|------------:|---------:|--------:|--------------:|
| 1   | 5,568     | 5,568 (13%) | 91.8     | --      | 508.9         |
| 2   | 4,584     | 10,152 (24%) | 111.9   | 103.5   | 465.4         |
| 3   | 3,291     | 13,443 (31%) | 97.7    | 88.4    | 406.4         |
| 4   | 2,745     | 16,188 (38%) | 75.0    | 67.6    | 311.9         |
| 5   | 2,339     | 18,527 (43%) | 65.1    | 56.3    | 270.8         |
| 6   | 2,058     | 20,585 (48%) | 82.5    | 73.2    | 343.1         |
| 7   | 1,928     | 22,513 (52%) | 72.5    | 65.1    | 301.8         |
| 8   | 1,775     | 24,288 (56%) | 62.7    | 55.6    | 261.1         |
| 9   | 1,598     | 25,886 (60%) | 169.4   | 68.6    | 705.0         |
| 10  | 1,026     | 26,912 (63%) | 89.5    | 31.6    | 372.2         |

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

### Day 7: 30 December 2026

Campaign 39 added 1,448 markings, 1,928 edges, and all 138 transitions and
137 places in 240 runs and 72.5 seconds (65.1 seconds of CPU, 301.8 ms/run),
reaching 18,764 markings (58%) and 22,513 edges (52%).  The yield fell to
6.0 markings per run, and the longest run was 390.5 ms.  Campaign entry 39
is timestamped `2026-12-30T06:27:40Z` with runs from `06:26:28Z` to
`06:27:40Z`; the note and timestamp agree on 30 December 2026.  The run limit
stopped it, and the 5,000-marking cap is still headroom.  After day 7 the
series totals 1,620 runs, 18,764 markings, and 22,513 edges.  Wall and CPU
time fell compared with day 6; the yield continues its monotone decline.

### Day 8: 31 December 2026

Campaign 40 added 1,295 markings, 1,775 edges, and all 138 transitions and
137 places in 240 runs and 62.7 seconds (55.6 seconds of CPU, 261.1 ms/run),
reaching 20,059 markings (62%) and 24,288 edges (56%).  The yield fell to
5.4 markings per run, and the longest run was 348.6 ms.  Campaign entry 40
is timestamped `2026-12-31T06:52:12Z` with runs from `06:51:09Z` to
`06:52:12Z`; the note and timestamp agree on 31 December 2026.  The run limit
stopped it, and the 5,000-marking cap is still headroom.  After day 8 the
series totals 1,860 runs, 20,059 markings, and 24,288 edges.  Wall and CPU
time fell compared with day 7; the yield continues its monotone decline.

### Day 9: 1 January 2027

Campaign 41 added 1,169 markings, 1,598 edges, and all 138 transitions and
137 places in 240 runs, reaching 21,228 markings (66%) and 25,886 edges
(60%).  The yield fell to 4.9 markings per run, and the longest run was
1,716.1 ms.  Campaign entry 41 is timestamped `2027-01-01T06:09:05Z` with
runs from `06:06:16Z` to `06:09:05Z`; the note and timestamp agree on
1 January 2027.  The run limit stopped it, and the 5,000-marking cap is
still headroom.  After day 9 the series totals 2,100 runs, 21,228 markings,
and 25,886 edges.  Wall time was 169.4 s and mean run 705.0 ms, much higher
than day 8's 62.7 s and 261.1 ms, because L3 day 4 ran alongside it; CPU
time was 68.6 s.  Wall and per-run timing are therefore not comparable with
the earlier quiet days, while the coverage and yield figures are.

### Day 10: 2 January 2027

Campaign 42 added 786 markings, 1,026 edges, and all 138 transitions and
137 places in 240 runs, reaching 22,014 markings (68%) and 26,912 edges
(63%).  The yield fell to 3.3 markings per run, and the longest run was
989.9 ms.  Campaign entry 42 is timestamped `2027-01-02T06:52:37Z` with
runs from `06:51:08Z` to `06:52:37Z`; the note and timestamp agree on
2 January 2027.  The run limit stopped it, and the 5,000-marking cap is
still headroom.  After day 10 the series totals 2,340 runs, 22,014 markings,
and 26,912 edges.  Wall time was 89.5 s and CPU time 31.6 s (mean run
372.2 ms); L3 day 5 ran alongside it, so wall and per-run timing are not
comparable with the quiet days.

## L3: alternative trail rules

The restarted L3 series starts twenty separate campaigns from empty coverage
and empty pheromone: the five alternative trail rules (MMAS, PACS, GACS,
Scratch, Persistent) and Tabu, each with `--ptail 3`, with `--tsuffix 4`,
and without a pair layer, plus classic and a no-ants control.  Each variant
has its own tracked diary under `contrib/long-running-l3/`, named
`<variant>.campaign.jsonl`, and its own tracked replay log
`<variant>.runs.jsonl`.  The daily script and its arguments are:

```sh
./contrib/long-running-l3.sh 5 "2 January 2027" 4
```

The suite uses the same model, agent, `--quiescence 40`,
`--goal-priority coverage`, 300-second budget, 240-run limit, and
`--max-markings 5000` as L1, plus `--ant-algorithm` and the chosen pair flag,
or `--no-ants` for the control.  The last script argument is the number of
campaigns run in parallel.

### Day 1: 21 December 2026 (restarted series)

All twenty campaigns ran on 21 December 2026, with diary start times between
`04:59:48Z` and `05:03:54Z` and campaign entries between `05:02:03Z` and
`05:06:06Z`.  Every campaign finished cleanly with zero faults.  The nineteen
ant-running campaigns covered all 138 transitions and 137 places and stopped
on the 5,000-marking cap; the no-ants control stopped on the 240-run limit
with 120 transitions and 128 places.  The entry dates and notes agree.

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

### Day 2: 30 December 2026

All twenty campaigns ran on 30 December 2026, alongside L1 day 7.  Their
first runs started between `06:27:46Z` and `06:38:38Z`, and their campaign
entries are timestamped between `06:30:43Z` and `06:41:12Z`; the entry dates
and notes agree.  Every campaign finished cleanly with zero faults and zero
crashes.  All twenty stopped on the 240-run limit, since none reached the
5,000-marking cap on this day.  The nineteen ant-running campaigns covered
all 138 transitions and 137 places; the no-ants control reached 7,390
markings and 8,826 edges, with 126 transitions and 131 places.

| Variant | Runs | New markings | Total markings | New edges | Total edges | Wall (s) | CPU (s) |
|---------|-----:|-------------:|---------------:|----------:|------------:|---------:|--------:|
| classic | 240 | 3,860 | 8,869 | 4,580 | 10,122 | 195.3 | 114.9 |
| no-ants | 240 | 2,975 | 7,390 | 3,695 | 8,826 | 178.3 | 98.9 |
| mmas-ptail3 | 240 | 3,859 | 8,865 | 4,579 | 10,118 | 199.5 | 117.9 |
| mmas-tsuffix4 | 240 | 3,900 | 8,906 | 4,620 | 10,159 | 196.1 | 116.8 |
| mmas-nopair | 240 | 3,875 | 8,893 | 4,595 | 10,158 | 155.0 | 111.5 |
| pacs-ptail3 | 240 | 3,866 | 8,875 | 4,586 | 10,128 | 153.1 | 110.9 |
| pacs-tsuffix4 | 240 | 3,863 | 8,872 | 4,583 | 10,125 | 150.2 | 110.1 |
| pacs-nopair | 240 | 3,877 | 8,886 | 4,597 | 10,139 | 151.7 | 109.7 |
| gacs-ptail3 | 240 | 3,232 | 8,243 | 3,952 | 9,667 | 152.8 | 111.4 |
| gacs-tsuffix4 | 240 | 3,183 | 8,183 | 3,903 | 9,607 | 153.1 | 109.9 |
| gacs-nopair | 240 | 3,215 | 8,215 | 3,935 | 9,639 | 149.0 | 109.0 |
| scratch-ptail3 | 240 | 3,787 | 8,791 | 4,507 | 10,062 | 150.2 | 109.8 |
| scratch-tsuffix4 | 240 | 3,840 | 8,844 | 4,560 | 10,115 | 148.4 | 108.8 |
| scratch-nopair | 240 | 3,840 | 8,844 | 4,560 | 10,115 | 146.3 | 108.0 |
| persistent-ptail3 | 240 | 3,790 | 8,806 | 4,510 | 10,083 | 151.4 | 109.3 |
| persistent-tsuffix4 | 240 | 3,735 | 8,751 | 4,455 | 10,031 | 147.2 | 108.3 |
| persistent-nopair | 240 | 3,742 | 8,758 | 4,462 | 10,038 | 155.6 | 109.2 |
| tabu-ptail3 | 240 | 3,859 | 8,868 | 4,579 | 10,121 | 156.7 | 110.3 |
| tabu-tsuffix4 | 240 | 3,860 | 8,869 | 4,580 | 10,122 | 152.0 | 109.5 |
| tabu-nopair | 240 | 3,860 | 8,869 | 4,580 | 10,122 | 154.6 | 107.7 |

| Variant | Mean run (ms) | Longest run (ms) |
|---------|--------------:|-----------------:|
| classic | 812.5 | 2,642.8 |
| no-ants | 741.9 | 2,173.3 |
| mmas-ptail3 | 830.2 | 2,332.9 |
| mmas-tsuffix4 | 816.0 | 2,179.5 |
| mmas-nopair | 644.9 | 1157.7 |
| pacs-ptail3 | 636.8 | 967.8 |
| pacs-tsuffix4 | 625.0 | 1016.9 |
| pacs-nopair | 631.0 | 1051.6 |
| gacs-ptail3 | 636.0 | 941.0 |
| gacs-tsuffix4 | 637.2 | 987.2 |
| gacs-nopair | 620.0 | 956.2 |
| scratch-ptail3 | 625.1 | 929.5 |
| scratch-tsuffix4 | 617.6 | 1059.9 |
| scratch-nopair | 608.9 | 997.1 |
| persistent-ptail3 | 629.9 | 1265.0 |
| persistent-tsuffix4 | 612.6 | 996.4 |
| persistent-nopair | 647.2 | 1193.8 |
| tabu-ptail3 | 652.1 | 1337.6 |
| tabu-tsuffix4 | 632.3 | 1119.4 |
| tabu-nopair | 643.4 | 1154.7 |

The easy frontier consumed on day 1 lowered the daily yield.  Classic added
3,860 markings and 4,580 edges and reached 8,869 markings (27%) and 10,122
edges (24%), up from 5,009 and 5,542 on day 1, with 114.9 CPU seconds.  The
no-ants control added the least, 2,975 markings and 3,695 edges, but used
the least CPU (98.9 seconds) and still had not reached all transitions.  The
ant variants added 3,183--3,900 markings and 3,903--4,620 edges; GACS added
the least (3,183--3,232 markings) and MMAS with T-suffix 4 the most (3,900).
The first wave (classic, no-ants, and two MMAS pair modes) had the highest
wall times (178--200 seconds) and, for classic and those MMAS modes, the
longest runs (2,179--2,643 ms); the other campaigns stayed near 146--157
seconds.  Four campaigns ran concurrently, so wall time is not a clean
comparison.  CPU time was 107.7--117.9 seconds for the ant variants.

The pair layers again made only small differences.  Without a pair layer,
MMAS found 3,875 markings, T-suffix 4 found 3,900 and P-tail 3 found 3,859;
PACS gave 3,877 / 3,863 / 3,866 in the same order; GACS gave 3,215 / 3,183
/ 3,232; Scratch gave 3,840 / 3,840 / 3,787; Persistent gave 3,742 / 3,735
/ 3,790; and Tabu gave 3,860 / 3,860 / 3,859.  The spreads are small and
do not establish an ordering between the pair layers; both series continue
daily.

### Day 3: 31 December 2026

All twenty campaigns ran on 31 December 2026, alongside L1 day 8.  Their
first runs started between `06:52:18Z` and `07:03:44Z`, and their campaign
entries are timestamped between `06:54:35Z` and `07:06:18Z`; the entry dates
and notes agree.  Every campaign finished cleanly with zero faults and zero
crashes.  All twenty stopped on the 240-run limit, since none reached the
5,000-marking cap on this day.  The nineteen ant-running campaigns covered
all 138 transitions and 137 places; the no-ants control reached 9,853
markings and 11,802 edges, with 130 transitions and 133 places.

| Variant | Runs | New markings | Total markings | New edges | Total edges | Wall (s) | CPU (s) |
|---------|-----:|-------------:|---------------:|----------:|------------:|---------:|--------:|
| classic | 240 | 2,743 | 11,612 | 3,317 | 13,439 | 174.6 | 99.6 |
| no-ants | 240 | 2,463 | 9,853 | 2,976 | 11,802 | 137.8 | 76.9 |
| mmas-ptail3 | 240 | 2,726 | 11,591 | 3,300 | 13,418 | 178.7 | 104.2 |
| mmas-tsuffix4 | 240 | 2,676 | 11,582 | 3,250 | 13,409 | 175.7 | 102.9 |
| mmas-nopair | 240 | 2,713 | 11,606 | 3,283 | 13,441 | 161.3 | 102.1 |
| pacs-ptail3 | 240 | 2,731 | 11,606 | 3,305 | 13,433 | 168.4 | 105.1 |
| pacs-tsuffix4 | 240 | 2,719 | 11,591 | 3,293 | 13,418 | 164.6 | 103.5 |
| pacs-nopair | 240 | 2,675 | 11,561 | 3,249 | 13,388 | 161.0 | 101.8 |
| gacs-ptail3 | 240 | 2,439 | 10,682 | 2,956 | 12,623 | 161.6 | 99.5 |
| gacs-tsuffix4 | 240 | 2,476 | 10,659 | 2,993 | 12,600 | 163.4 | 97.0 |
| gacs-nopair | 240 | 2,470 | 10,685 | 2,987 | 12,626 | 156.5 | 94.5 |
| scratch-ptail3 | 240 | 2,670 | 11,461 | 3,238 | 13,300 | 172.6 | 106.1 |
| scratch-tsuffix4 | 240 | 2,695 | 11,539 | 3,263 | 13,378 | 170.7 | 104.9 |
| scratch-nopair | 240 | 2,688 | 11,532 | 3,256 | 13,371 | 165.8 | 102.9 |
| persistent-ptail3 | 240 | 2,677 | 11,483 | 3,243 | 13,326 | 173.3 | 106.2 |
| persistent-tsuffix4 | 240 | 2,710 | 11,461 | 3,275 | 13,306 | 166.2 | 104.2 |
| persistent-nopair | 240 | 2,699 | 11,457 | 3,264 | 13,302 | 167.5 | 101.9 |
| tabu-ptail3 | 240 | 2,759 | 11,627 | 3,333 | 13,454 | 164.8 | 106.0 |
| tabu-tsuffix4 | 240 | 2,725 | 11,594 | 3,299 | 13,421 | 159.9 | 103.1 |
| tabu-nopair | 240 | 2,743 | 11,612 | 3,317 | 13,439 | 153.5 | 101.6 |

| Variant | Mean run (ms) | Longest run (ms) |
|---------|--------------:|-----------------:|
| classic | 726.5 | 1,975.3 |
| no-ants | 573.0 | 1,335.1 |
| mmas-ptail3 | 743.7 | 2,409.8 |
| mmas-tsuffix4 | 731.3 | 1,919.0 |
| mmas-nopair | 671.2 | 1,111.9 |
| pacs-ptail3 | 700.7 | 1,131.6 |
| pacs-tsuffix4 | 684.8 | 1,096.6 |
| pacs-nopair | 669.8 | 1,114.9 |
| gacs-ptail3 | 672.5 | 1,052.1 |
| gacs-tsuffix4 | 679.8 | 1,359.7 |
| gacs-nopair | 650.4 | 1,382.6 |
| scratch-ptail3 | 717.7 | 1,294.4 |
| scratch-tsuffix4 | 710.5 | 1,254.9 |
| scratch-nopair | 689.7 | 1,314.8 |
| persistent-ptail3 | 721.2 | 1,175.1 |
| persistent-tsuffix4 | 691.7 | 1,176.0 |
| persistent-nopair | 696.5 | 1,683.7 |
| tabu-ptail3 | 685.5 | 1,242.9 |
| tabu-tsuffix4 | 665.3 | 1,300.5 |
| tabu-nopair | 638.6 | 1,521.5 |

The daily yield fell again as the frontier was consumed.  Classic added
2,743 markings and 3,317 edges, reaching 11,612 markings (36%) and 13,439
edges (31%), in 99.6 CPU seconds.  The ant variants added 2,439--2,759
markings and 2,956--3,333 edges; GACS added the least and Tabu with P-tail 3
the most.  The no-ants control added 2,463 markings and 2,976 edges in 76.9
CPU seconds and now covers 130 transitions and 133 places.  CPU time was
94.5--106.2 seconds for the ant variants.  Four campaigns ran concurrently,
so wall time is not a clean comparison.

The pair-layer ordering again showed no consistent direction.  Without a
pair layer, MMAS found 2,713 markings, P-tail 3 found 2,726 and T-suffix 4
found 2,676; PACS gave 2,675 / 2,731 / 2,719; GACS gave 2,470 / 2,439 /
2,476; Scratch gave 2,688 / 2,670 / 2,695; Persistent gave 2,699 / 2,677 /
2,710; and Tabu gave 2,743 / 2,759 / 2,725.  The spreads are small and do
not establish an ordering between the pair layers; both series continue
daily.

### Day 4: 1 January 2027

All twenty campaigns ran on 1 January 2027, alongside L1 day 9.  Their
first runs started between `06:06:15Z` and `06:18:32Z`, and their campaign
entries are timestamped between `06:09:10Z` and `06:20:36Z`; the entry dates
and notes agree.  Every campaign finished cleanly with zero faults and zero
crashes.  All twenty stopped on the 240-run limit, since none reached the
5,000-marking cap on this day.  The nineteen ant-running campaigns covered
all 138 transitions and 137 places; the no-ants control reached 11,390
markings and 13,819 edges, still with 130 transitions and 133 places.

| Variant | Runs | New markings | Total markings | New edges | Total edges | Wall (s) | CPU (s) |
|---------|-----:|-------------:|---------------:|----------:|------------:|---------:|--------:|
| classic | 240 | 2,173 | 13,785 | 2,653 | 16,092 | 194.9 | 83.5 |
| no-ants | 240 | 1,537 | 11,390 | 2,017 | 13,819 | 175.2 | 70.1 |
| mmas-ptail3 | 240 | 2,241 | 13,832 | 2,721 | 16,139 | 207.7 | 91.0 |
| mmas-tsuffix4 | 240 | 2,227 | 13,809 | 2,707 | 16,116 | 201.0 | 87.9 |
| mmas-nopair | 240 | 2,241 | 13,847 | 2,721 | 16,162 | 156.9 | 85.1 |
| pacs-ptail3 | 240 | 2,270 | 13,876 | 2,750 | 16,183 | 167.5 | 88.8 |
| pacs-tsuffix4 | 240 | 2,219 | 13,810 | 2,699 | 16,117 | 164.5 | 86.8 |
| pacs-nopair | 240 | 2,249 | 13,810 | 2,729 | 16,117 | 166.5 | 84.4 |
| gacs-ptail3 | 240 | 1,793 | 12,475 | 2,273 | 14,896 | 184.2 | 90.9 |
| gacs-tsuffix4 | 240 | 1,810 | 12,469 | 2,290 | 14,890 | 184.9 | 89.0 |
| gacs-nopair | 240 | 1,828 | 12,513 | 2,308 | 14,934 | 179.1 | 85.0 |
| scratch-ptail3 | 240 | 2,202 | 13,663 | 2,682 | 15,982 | 181.2 | 91.0 |
| scratch-tsuffix4 | 240 | 2,193 | 13,732 | 2,673 | 16,051 | 179.4 | 89.6 |
| scratch-nopair | 240 | 2,197 | 13,729 | 2,677 | 16,048 | 174.2 | 86.5 |
| persistent-ptail3 | 240 | 2,200 | 13,683 | 2,680 | 16,006 | 175.8 | 92.1 |
| persistent-tsuffix4 | 240 | 2,205 | 13,666 | 2,685 | 15,991 | 174.9 | 89.6 |
| persistent-nopair | 240 | 2,215 | 13,672 | 2,695 | 15,997 | 142.3 | 81.4 |
| tabu-ptail3 | 240 | 2,207 | 13,834 | 2,687 | 16,141 | 136.4 | 84.0 |
| tabu-tsuffix4 | 240 | 2,257 | 13,851 | 2,737 | 16,158 | 131.7 | 82.7 |
| tabu-nopair | 240 | 2,173 | 13,785 | 2,653 | 16,092 | 125.8 | 78.7 |

| Variant | Mean run (ms) | Longest run (ms) |
|---------|--------------:|-----------------:|
| classic | 812.1 | 1,681.2 |
| no-ants | 729.9 | 1,512.6 |
| mmas-ptail3 | 865.6 | 1,949.0 |
| mmas-tsuffix4 | 837.5 | 1,632.3 |
| mmas-nopair | 653.8 | 1,686.7 |
| pacs-ptail3 | 697.9 | 1,948.5 |
| pacs-tsuffix4 | 685.5 | 1,975.5 |
| pacs-nopair | 693.7 | 1,418.3 |
| gacs-ptail3 | 767.6 | 1,855.9 |
| gacs-tsuffix4 | 770.4 | 1,480.8 |
| gacs-nopair | 746.4 | 1,340.2 |
| scratch-ptail3 | 755.2 | 1,915.6 |
| scratch-tsuffix4 | 747.5 | 1,815.4 |
| scratch-nopair | 725.7 | 1,793.7 |
| persistent-ptail3 | 732.3 | 2,208.4 |
| persistent-tsuffix4 | 728.7 | 1,907.1 |
| persistent-nopair | 592.9 | 1,749.7 |
| tabu-ptail3 | 568.2 | 1,745.8 |
| tabu-tsuffix4 | 548.9 | 1,630.8 |
| tabu-nopair | 524.2 | 1,470.7 |

The daily yield fell again.  Classic added 2,173 markings and 2,653 edges,
reaching 13,785 markings (43%) and 16,092 edges (37%), in 83.5 CPU seconds.
The ant variants added 1,793--2,270 markings and 2,273--2,750 edges; GACS
added the least and PACS with P-tail 3 the most.  The no-ants control added
1,537 markings and 2,017 edges in 70.1 CPU seconds and still covers 130
transitions and 133 places.  Ant CPU time was 78.7--92.1 seconds.  L1 day 9
and four L3 campaigns shared the machine, so wall time and mean run time are
not a clean comparison; the first wave and the MMAS pair modes took the
longest wall times (194.9--207.7 seconds).

The pair-layer ordering again showed no consistent direction.  Without a
pair layer, MMAS found 2,241 markings, P-tail 3 found 2,241 and T-suffix 4
found 2,227; PACS gave 2,249 / 2,270 / 2,219; GACS gave 1,828 / 1,793 /
1,810; Scratch gave 2,197 / 2,202 / 2,193; Persistent gave 2,215 / 2,200 /
2,205; and Tabu gave 2,173 / 2,207 / 2,257.  The spreads are small and do
not establish an ordering between the pair layers; both series continue
daily.

### Day 5: 2 January 2027

All twenty campaigns ran on 2 January 2027, alongside L1 day 10.  Their
first runs started between `06:51:07Z` and `07:01:29Z`, and their campaign
entries are timestamped between `06:53:41Z` and `07:03:41Z`; the entry dates
and notes agree.  Every campaign finished cleanly with zero faults and zero
crashes.  All twenty stopped on the 240-run limit, since none reached the
5,000-marking cap on this day.  The nineteen ant-running campaigns covered
all 138 transitions and 137 places; the no-ants control reached 13,691
markings and 16,600 edges, with 134 transitions and 135 places.

| Variant | Runs | New markings | Total markings | New edges | Total edges | Wall (s) | CPU (s) |
|---------|-----:|-------------:|---------------:|----------:|------------:|---------:|--------:|
| classic | 240 | 1,861 | 15,646 | 2,341 | 18,433 | 172.7 | 88.5 |
| no-ants | 240 | 2,301 | 13,691 | 2,781 | 16,600 | 154.5 | 76.1 |
| mmas-ptail3 | 240 | 1,870 | 15,702 | 2,350 | 18,489 | 184.4 | 96.8 |
| mmas-tsuffix4 | 240 | 1,889 | 15,698 | 2,369 | 18,485 | 180.7 | 94.2 |
| mmas-nopair | 240 | 1,834 | 15,681 | 2,314 | 18,476 | 142.2 | 89.5 |
| pacs-ptail3 | 240 | 1,822 | 15,698 | 2,302 | 18,485 | 144.9 | 94.4 |
| pacs-tsuffix4 | 240 | 1,885 | 15,695 | 2,365 | 18,482 | 141.8 | 91.6 |
| pacs-nopair | 240 | 1,879 | 15,689 | 2,359 | 18,476 | 137.8 | 87.7 |
| gacs-ptail3 | 240 | 1,995 | 14,470 | 2,475 | 17,371 | 148.8 | 97.1 |
| gacs-tsuffix4 | 240 | 2,011 | 14,480 | 2,491 | 17,381 | 142.0 | 93.6 |
| gacs-nopair | 240 | 2,014 | 14,527 | 2,494 | 17,428 | 142.6 | 89.0 |
| scratch-ptail3 | 240 | 1,869 | 15,532 | 2,349 | 18,331 | 149.3 | 95.0 |
| scratch-tsuffix4 | 240 | 1,846 | 15,578 | 2,326 | 18,377 | 143.3 | 92.0 |
| scratch-nopair | 240 | 1,807 | 15,536 | 2,287 | 18,335 | 137.9 | 87.5 |
| persistent-ptail3 | 240 | 1,878 | 15,561 | 2,358 | 18,364 | 148.0 | 96.0 |
| persistent-tsuffix4 | 240 | 1,865 | 15,531 | 2,345 | 18,336 | 142.2 | 92.0 |
| persistent-nopair | 240 | 1,822 | 15,494 | 2,302 | 18,299 | 137.2 | 87.6 |
| tabu-ptail3 | 240 | 1,860 | 15,694 | 2,340 | 18,481 | 145.1 | 94.1 |
| tabu-tsuffix4 | 240 | 1,871 | 15,722 | 2,351 | 18,509 | 133.1 | 89.8 |
| tabu-nopair | 240 | 1,861 | 15,646 | 2,341 | 18,433 | 130.1 | 86.9 |

| Variant | Mean run (ms) | Longest run (ms) |
|---------|--------------:|-----------------:|
| classic | 718.3 | 2,291.3 |
| no-ants | 642.2 | 1,897.1 |
| mmas-ptail3 | 767.6 | 2,252.1 |
| mmas-tsuffix4 | 751.2 | 2,733.6 |
| mmas-nopair | 591.9 | 912.1 |
| pacs-ptail3 | 602.9 | 881.4 |
| pacs-tsuffix4 | 590.1 | 896.9 |
| pacs-nopair | 573.3 | 965.3 |
| gacs-ptail3 | 619.1 | 1,066.0 |
| gacs-tsuffix4 | 591.1 | 962.4 |
| gacs-nopair | 593.1 | 854.3 |
| scratch-ptail3 | 621.2 | 923.4 |
| scratch-tsuffix4 | 596.3 | 1,084.5 |
| scratch-nopair | 573.6 | 958.2 |
| persistent-ptail3 | 616.0 | 904.1 |
| persistent-tsuffix4 | 591.6 | 1,003.1 |
| persistent-nopair | 571.0 | 812.4 |
| tabu-ptail3 | 603.5 | 1,045.8 |
| tabu-tsuffix4 | 553.6 | 900.4 |
| tabu-nopair | 541.3 | 903.9 |

Classic added 1,861 markings and 2,341 edges, reaching 15,646 markings
(49%) and 18,433 edges (43%), in 88.5 CPU seconds.  The eighteen
alternative-rule variants added 1,807--2,014 markings and 2,287--2,494
edges; Scratch added the least and GACS the most, across all three pair
modes.  The no-ants control added 2,301 markings and 2,781 edges in
76.1 CPU seconds, more than any ant variant on this day because its
unexplored frontier was still larger; it now covers 134 transitions and
135 places.  Ant CPU time was 86.9--97.1 seconds.  L1 day 10 and four
concurrent L3 campaigns shared the machine, so wall time and mean run time
are not a clean comparison.

The pair-layer ordering again showed no consistent direction.  Without a
pair layer, MMAS found 1,834 markings, P-tail 3 found 1,870 and T-suffix 4
found 1,889; PACS gave 1,879 / 1,822 / 1,885; GACS gave 2,014 / 1,995 /
2,011; Scratch gave 1,807 / 1,869 / 1,846; Persistent gave 1,822 / 1,878 /
1,865; and Tabu gave 1,861 / 1,860 / 1,871.  The spreads are small and do
not establish an ordering between the pair layers; both series continue
daily.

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
