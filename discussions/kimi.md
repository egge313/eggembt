#Kimi 2026-11-29

Egge: <<Upload user manual.>>
Egge: "Create an eggembt specification JSON for realistic system with
concurrency issues such as a deadlock and unresponding file syste,"

Kimi responds:
The model validates cleanly. Here's the specification:

## `file-server-locks.json` — a two-client file server with a lock manager

**The system.** Clients A and B share two files, `f1` and `f2`, guarded by binary locks. A always locks f1 then f2; B always locks f2 then f1 — the classic lock-order inversion. Writes go through a file system that occasionally stops responding.

**How each concurrency issue is modeled:**

1. **Deadlock (lock-order inversion).** `a_waits_f2` and `b_waits_f1` are modeling claims that the client still *holds* its first lock while waiting. When both wait simultaneously, nothing is enabled — the analysis found exactly one specification deadlock:
   ```
   a_waits_f2:1, b_waits_f1:1
   ```
   witnessed by `start > a.request.lock.f1 > b.request.lock.f2 > a.request.lock.f2 > b.request.lock.f1`. The campaign seeks it once (`--deadlock-policy once` default); if the real SUT then goes silent there, the run ends as `deadlock`.

2. **Unresponsive file system.** Two faces, deliberately:
   - *Declared hang:* `fs.write.timeout.a/b` are observable events with `"rare": {"p": 0.02, "attempts": 30, "wait-for": 2000}` — hunt them with `--hunt-rare`, which dwells at `a_writing`/`b_writing` giving the SUT time to hang. Arrival at `fs_hung` is an error marking (`match: covers`, `until_covered`, snapshot post-mortem) → outcome `error_reached`.
   - *Undeclared hang:* if the real FS simply never answers (no timeout event), the SUT falls quiet while the model requires `fs.write.complete.*` — per §6.12 that's the everyday "hung system" case and reports as `deviation`: "no output arrived, but the model requires one".
   - *Hang takes the server down:* the error marking carries a crash prediction `"crash": {"class": "rare", "p": 0.2, ...}` — the campaign keeps revisiting the hung state until the experiment is certain the crash is deterministic (§6.11).

**Other annotations.** `all-done` is an *intentional* target (both clients finished, locks free) — reaching it ends the campaign successfully. Grants of the second lock are milestones (rank deposits on the way into the critical section). Lock places carry `"bound": 1`, and `strategy.errors` is `seek` since both the deadlock and the hang are things the campaign should reproduce. `spec_version`/`sut_version`/`log_file` are set per §8.8.

**Validation results** (eggembt isn't installed in this workspace, so I ran an independent reachability analysis):
- 24 states, 36 edges; no terminal cycles (the graph is a DAG)
- exactly 1 specification deadlock (the circular wait); success and hang paths both reachable — witness paths above
- the only sink states are the deadlock, `all-done` (target) and `fs_hung` (error), so no false deadlock findings

**Try it:**
```bash
eggembt check file-server-locks.json
eggembt run file-server-locks.json --simulate --hunt-rare
eggembt run file-server-locks.json --agent "your-wrapper.sh" \
    --hunt-rare --dump-on-deadlock snapshot --livelock-timeout 2000
```

One tuning note: a run-time SUT livelock isn't part of this model's findings (no cycles), but a hung-yet-chatty FS would be caught by `--livelock-timeout`; for this model the interesting failure modes are the `deadlock`, the `error_reached` hang, and the undeclared-hang `deviation`.

