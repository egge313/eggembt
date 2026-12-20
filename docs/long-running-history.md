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
markings.  From day 2 onward the cap is 240 runs.  The exact day 5 command is:

```sh
./build/eggembt campaign contrib/long-running.json \
  --agent "./build/long-running-agent both-fixed" \
  --quiescence 40 --goal-priority coverage \
  --budget 300s --max-runs 240 --max-markings 5000 \
  --log contrib/long-running.runs.jsonl \
  --log-file contrib/long-running.campaign.jsonl \
  --log-note "L1 daily campaign, 20 December 2026, day 5: \
about 5000 new markings"
```

The tracked campaign diary is `contrib/long-running.campaign.jsonl`; the
replayable run log `contrib/long-running.runs.jsonl` is untracked because of
its size.

### L3: alternative trail rules with P-tail and T-suffix

The second series tests the six non-classic trail rules (MMAS, PACS, GACS,
Scratch, Persistent, and Tabu), each with `--ptail 3` and with `--tsuffix 4`.
Every variant has its own run log and campaign diary under
`contrib/long-running-l3/`, named `<rule>-ptail3` or `<rule>-tsuffix4`.  The
daily suite is launched with:

```sh
./contrib/long-running-l3.sh 1 "20 December 2026" 4
```

The script runs the twelve campaigns with `--ant-algorithm RULE`, the chosen
pair flag, and otherwise the same setup as L1.  The `4` is the number of
concurrent campaigns.  The campaign diaries are tracked; the `.runs.jsonl`
files and the console outputs under `temp/long-running-l3/` are local working
records.

## L1: classic trail rule

All five L1 days stopped on the run limit, not on the 5,000-marking cap or
the 300-second budget, and covered all 138 transitions and 137 places.

| Day | Date (UTC) | Runs | New markings | Total markings |
|----:|------------|-----:|-------------:|---------------:|
| 1   | 2026-12-15 | 180  | 5,032        | 5,032 (16%)    |
| 2   | 2026-12-15 | 240  | 3,864        | 8,896 (28%)    |
| 3   | 2026-12-17 | 240  | 2,718        | 11,614 (36%)   |
| 4   | 2026-12-19 | 240  | 2,265        | 13,879 (43%)   |
| 5   | 2026-12-20 | 240  | 1,859        | 15,738 (49%)   |

| Day | New edges | Total edges | Wall (s) | CPU (s) | Mean run (ms) |
|----:|----------:|------------:|---------:|--------:|--------------:|
| 1   | 5,568     | 5,568 (13%) | 91.8     | --      | 508.9         |
| 2   | 4,584     | 10,152 (24%) | 111.9   | 103.5   | 465.4         |
| 3   | 3,291     | 13,443 (31%) | 97.7    | 88.4    | 406.4         |
| 4   | 2,745     | 16,188 (38%) | 75.0    | 67.6    | 311.9         |
| 5   | 2,339     | 18,527 (43%) | 65.1    | 56.3    | 270.8         |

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

## L3: alternative trail rules

The L3 series starts twelve separate campaigns from empty coverage and empty
pheromone: the five alternative trail rules (MMAS, PACS, GACS, Scratch,
Persistent) and Tabu, each crossed with `--ptail 3` or `--tsuffix 4`.  Each
variant has its own tracked diary under `contrib/long-running-l3/`, named
`<rule>-<pair>.campaign.jsonl`, and its own untracked replay log
`<rule>-<pair>.runs.jsonl`.  The daily script and its arguments are:

```sh
./contrib/long-running-l3.sh 1 "20 December 2026" 4
```

The suite uses the same model, agent, `--quiescence 40`,
`--goal-priority coverage`, 300-second budget, 240-run limit, and
`--max-markings 5000` as L1, plus `--ant-algorithm RULE` and the pair flag.
The fourth argument is the number of campaigns run in parallel.

### Day 1: 20 December 2026

All twelve campaigns ran on 20 December 2026 with `v0.3.6`; the diary
entries are timestamped between `04:33:58Z` and `04:37:54Z`.  Every campaign
stopped on the 5,000-marking cap, not on the 240-run limit or the
300-second budget, and every one covered all 138 transitions and all 137
places.  The entry date and the note date agree.

| Rule | Pair | Runs | New markings | Edges | Wall (s) | CPU (s) |
|------|------|-----:|-------------:|------:|---------:|--------:|
| MMAS | P-tail 3 | 179 | 5,006 | 5,539 | 170.2 | 81.8 |
| MMAS | T-suffix 4 | 179 | 5,006 | 5,539 | 168.3 | 81.6 |
| PACS | P-tail 3 | 179 | 5,009 | 5,542 | 168.1 | 80.9 |
| PACS | T-suffix 4 | 179 | 5,009 | 5,542 | 169.1 | 80.7 |
| GACS | P-tail 3 | 236 | 5,011 | 5,715 | 137.7 | 95.4 |
| GACS | T-suffix 4 | 236 | 5,000 | 5,704 | 139.8 | 95.0 |
| Scratch | P-tail 3 | 185 | 5,004 | 5,555 | 114.2 | 74.8 |
| Scratch | T-suffix 4 | 185 | 5,004 | 5,555 | 110.5 | 74.8 |
| Persistent | P-tail 3 | 187 | 5,016 | 5,573 | 104.0 | 73.4 |
| Persistent | T-suffix 4 | 188 | 5,016 | 5,576 | 104.9 | 73.4 |
| Tabu | P-tail 3 | 179 | 5,009 | 5,542 | 97.1 | 68.5 |
| Tabu | T-suffix 4 | 179 | 5,009 | 5,542 | 95.2 | 68.1 |

| Rule | Pair | Mean run (ms) | Longest run (ms) |
|------|------|--------------:|-----------------:|
| MMAS | P-tail 3 | 949.5 | 2,907.8 |
| MMAS | T-suffix 4 | 938.0 | 2,709.7 |
| PACS | P-tail 3 | 937.0 | 2,697.8 |
| PACS | T-suffix 4 | 942.2 | 2,491.3 |
| GACS | P-tail 3 | 582.6 | 1,729.3 |
| GACS | T-suffix 4 | 591.5 | 1,712.1 |
| Scratch | P-tail 3 | 615.9 | 2,114.4 |
| Scratch | T-suffix 4 | 596.4 | 1,756.3 |
| Persistent | P-tail 3 | 555.4 | 1,469.1 |
| Persistent | T-suffix 4 | 557.1 | 1,192.2 |
| Tabu | P-tail 3 | 541.0 | 1,540.0 |
| Tabu | T-suffix 4 | 530.7 | 1,626.5 |

Because four campaigns shared the machine at a time and started in waves,
wall time is not a clean comparison; CPU time (user plus system) and the
run count are the steadier measures.  Tabu reached the cap in 179 runs with
the lowest CPU time, 68.1--68.5 seconds, about 16\% below MMAS and PACS
and 28\% below GACS.  Persistent and Scratch came next at 73.4--74.8
seconds, MMAS and PACS used 80.7--81.8 seconds, and GACS 95.0--95.4
seconds.  GACS needed the most runs, 236, but also found the most edges:
5,704--5,715 against 5,539--5,576 for the other rules.  The cap is checked
after a run, so the recorded totals overshoot 5,000 by 0--16 markings.

The pair layers had almost no effect on day 1.  MMAS, PACS, Scratch, and
Tabu produced identical counts with P-tail 3 and T-suffix 4; Persistent
with T-suffix 4 used one extra run and found three extra edges; GACS with
P-tail 3 found 11 more markings and 11 more edges than with T-suffix 4.
That agrees with the earlier observation that the pair layer rarely
changes early decisions on this model, so both series are kept separate
for later days.

These first-day figures are in the same range as L1 day 1 (classic: 180
runs, 5,032 markings, 5,568 edges), but L1 day 1 had no marking cap and
ran under less concurrency.  The L3 suite therefore tracks twelve
continuations alongside L1; the next day's command is the same with day 2
and its date in place of day 1.
