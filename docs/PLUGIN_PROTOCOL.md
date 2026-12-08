# The eggembt plug-in protocol (version 1)

How the tracker (`eggembt run` or `eggembt campaign`, a `Session`) talks to an
**agent** — a small program that sits next to the system under test (SUT),
possibly in another process, on another machine, written in another language.
The agent starts the SUT in a requested state, hands over the inputs the
tracker suggests, takes post-mortems on request, and reports everything the
SUT does as events.

One JSON object per line. UTF-8, `\n` terminated, no raw newline inside a
message (escape them as `\n` inside JSON strings). Both sides flush after every
line. Unknown fields are ignored in every message, so the protocol can grow; an
unknown `type` is an error. The current version is 1 (`pn::kProtocolVersion`).

Wire encoding and decoding live in `src/engine/Protocol.h` / `Protocol.cpp`
(`encodeMessage`, `decodeMessage`). Transports (standard streams, file
descriptors, child processes, TCP) live in `src/io/Transports.h`; they all
implement the three-method `ILineTransport` interface (`sendLine`,
`setLineHandler`, `setCloseHandler`). The generic agent shim, which turns any
`ISutPlugin` into a speaking agent, is `src/engine/AgentServer.h`; the tracker
side is `src/engine/RemotePlugin.h`. `eggembt agent-sim MODEL` is a ready-made
reference agent over the built-in simulated SUT.

The message types, by direction:

| agent → tracker        | tracker → agent  |
| ---------------------- | ---------------- |
| `hello`                | `start_run`      |
| `run_started`          | `stimulate`      |
| `event`                | `post_mortem`    |
| `post_mortem_result`   | `ack`            |
| `fault`                | `stop_run`       |
|                        | `shutdown`       |

## 1. Handshake

The agent speaks first. On connecting, it sends:

```json
{"type":"hello","protocol":1,"name":"drink-agent","snapshot":true,"crash":false,"restart_ms":2000,"sync":true,"initials":["start","drivein-start"]}
```

| field        | required | meaning                                                        |
| ------------ | -------- | -------------------------------------------------------------- |
| `protocol`   | yes      | must be `1`; anything else ends the session with an error      |
| `name`       | no       | free text, shown in the tracker's log                          |
| `snapshot`   | no       | the agent can take non-destructive dumps (default false)       |
| `crash`      | no       | the agent can crash-dump the SUT (default false)               |
| `restart_ms` | no       | typical time to restart the SUT; informational                 |
| `sync`       | no       | the agent can hold the SUT at an event until the tracker acks it (default false; §2, *ack*) |
| `initials`   | no       | names of the model's initial markings this agent can start the SUT in; absent means "no restriction" |

The tracker waits for hello up to `--hello-timeout` (default 10000 ms). The
capabilities decide what it will ever ask for: without `snapshot` it never
requests a snapshot post-mortem, without `crash` never a crash, and without
`sync` it never sends `sync_labels` (the run then goes on unsynchronized and
says why in a note). If `initials` is present, the tracker starts runs only in
the listed markings and rotates over those; an explicit `--initial` the agent
does not list aborts the run with the names the agent does offer. Without
`initials` every initial marking is tried, exactly as before. The version stays
1: every addition is capability-gated and unknown fields are ignored.

## 2. Messages from the tracker

### start_run

```json
{"type":"start_run","run":1,"initial":"start","quiescence_ms":500,"sync_labels":["coffee.served"]}
```

| field           | required | meaning                                                                 |
| --------------- | -------- | ----------------------------------------------------------------------- |
| `run`           | no       | the number of this run; echo it in every event of the run               |
| `initial`       | yes      | name of the model's initial marking to start the SUT in                 |
| `quiescence_ms` | no       | after this much SUT silence, send a `quiescent` event (0: never)        |
| `sync_labels`   | no       | labels to hold the SUT at until an `ack` (§2, *ack*); sent only when the tracker runs with `--sync-events` and hello said `"sync": true` |

`sync_labels` is absent when the run is not synchronized. An agent that gets it
holds the SUT **after** pushing an observed event whose label is in the list,
before letting the SUT take its next move, and sends that event with
`"sync": true` and its `seq` (§3, *event*).

Start (or restart) the SUT in that state and answer with `run_started` — the
tracker waits up to ten seconds. Do not wait for the SUT's first event first;
a run that cannot be started must be reported, not hung.

### stimulate

```json
{"type":"stimulate","label":"coin.insert"}
```

Hand this input (a `controllable` transition's label) to the SUT. The
acknowledgement is the `event` with `kind` `stimulated` you send once the input
has actually been handed over — if it never arrives, the tracker aborts the run
after `--ack-timeout` (default 5000 ms). If you cannot hand the input over at
all, say so with a `fault` message.

The model's reserved lifecycle labels — `start`, `restart`, `stop`, `pause`
and `resume` — arrive here like any other input. Pass them to the SUT's own
control (its start/restart button, its stop/pause command): the point of the
feature is an SUT that the plug-in cannot start or restart from the command
line. The engine, not the plug-in, adjusts the run's position and its
lifecycle gate (`journal.md` §26); the plug-in only acknowledges that the SUT's
control was operated. The engine may send a `restart` (or `start`) before an
ordinary input, because a model whose start/restart has no arcs begins every
run by pressing it.

### post_mortem

```json
{"type":"post_mortem","id":1,"mode":"snapshot"}
```

| field   | required | meaning                                                |
| ------- | -------- | ------------------------------------------------------ |
| `id`    | yes      | echo it in the `post_mortem_result`                    |
| `mode`  | yes      | `snapshot`: non-destructive dump, the SUT keeps running and its events keep arriving. `crash`: end the SUT in a controlled way for a genuine crash dump; the next `start_run` restarts it. |

The tracker waits up to 60 seconds for the result.

### ack

```json
{"type":"ack","run":1,"seq":7}
```

| field | required | meaning                                                          |
| ----- | -------- | ---------------------------------------------------------------- |
| `seq` | yes      | the `seq` of the event the agent is holding the SUT at           |
| `run` | no       | the run number; the server ignores an ack of another run         |

The tracker handled the event: everything the event caused has been done —
including a post-mortem taken for it— and the SUT may continue. The tracker
sends one ack per event that arrived with `"sync": true`, never for any other
event. If the run ends while the SUT is held, no ack comes: `stop_run` (or
`shutdown`, or the closing connection) must release the SUT instead, so it can
be stopped or restarted.

Why: the tracker can take an accurate stack dump at the event only while the
SUT is standing still. Holding it also slows a fast SUT down, which is the
price of that control (doku section 19).

### stop_run

```json
{"type":"stop_run","reason":"finished"}
```

`reason` is `finished` (the run ended normally) or `aborted`. Clean up after
the SUT and stop sending events of this run; be ready for the next
`start_run` immediately. There is no reply to `stop_run` — the reply to the
next `start_run` doubles as the acknowledgement.

### shutdown

```json
{"type":"shutdown"}
```

The session is over. Flush, close the connection, exit cleanly (status 0).
Nothing is persisted between sessions: the next one is a fresh process.

## 3. Messages from the agent

### run_started

```json
{"type":"run_started","ok":true}
```

| field   | required | meaning                                             |
| ------- | -------- | --------------------------------------------------- |
| `ok`    | yes      | whether the SUT was started in the requested state  |
| `error` | no       | why not, when `ok` is false                         |

`ok:false` aborts the run; runs that cannot be started again and again abort
the campaign (three aborted runs in a row by default).

### event

```json
{"type":"event","kind":"observed","label":"coffee.served","run":1,"t":730,"seq":4}
{"type":"event","kind":"observed","label":"coffee.served","run":1,"t":731,"seq":5,"sync":true}
```

| field   | required | meaning                                                                       |
| ------- | -------- | ----------------------------------------------------------------------------- |
| `kind`  | yes      | `observed` (an output or traced internal step of the SUT), `stimulated` (the acknowledgement of an input), `quiescent` (the SUT has been silent for `quiescence_ms`), or `died` (the SUT died on its own) |
| `label` | see text | the label of the transition; required for `observed` and `stimulated`, absent for `quiescent`, and for `died` the death reason if known (a signal, an exit, or a stop reason) |
| `run`   | no       | the run number, echoed from `start_run` (send it; see below)                  |
| `t`     | no       | capture timestamp in milliseconds, from your own clock; the tracker only compares timestamps within one run |
| `seq`   | no       | event number within the run, starting at 0, increasing by one for every event; an `ack` names it |
| `sync`  | no       | `true`: the agent is holding the SUT at this event until the `ack` for this `seq` arrives |
| `more`  | no       | `true`: another event of the same atomic batch follows; the tracker holds the batch until the last event (see below) |
| `note`  | no       | free text recorded with the event: the agent's evidence, never interpreted by the tracker |
| `crash_kind` | no  | on a `died` event, a machine-readable category: `segfault`, `abort`, `bus-error`, `illegal-instruction`, `floating-point-exception`, `bad-system-call`, `signal`, `normal-exit`, or `other` |

An agent that holds the SUT sends `seq` on every event of the run, so the
tracker and the agent number the stream the same way; the second line above is
the synchronized form of the first. A `note` is for the record, not for the
model: it travels into the run log beside the event and survives replay, but
it affects no coverage, belief, or verdict. The `gdb-agent` uses it for the
stdout and stderr of the gdb commands it runs at a breakpoint.

A `died` event is a report of the SUT's own death, not a transition: send
exactly one, then no further events for the run. Put the kind of death in the
label, as precisely as you know it; the `gdb-agent`, for example, sends
`SIGSEGV (Segmentation fault)` for a signal and `process exited with code N`
for a normal exit. The label is the human-readable record; `crash_kind` is
the machine-readable category a report can group by, and an agent that does
not classify its deaths leaves it out. The note is the place for the full
evidence. A normal exit and an exit by signal are different deaths, and an
unrecognised stop reason should still become `died` rather than silence,
because a death that is never reported looks like a hung SUT until a timeout
fires.

Events that belong together can travel as one atomic batch. Mark every event
but the last with `"more": true`; the tracker buffers the batch and pushes it
to its event queue as a unit, so it cannot act on a stimulus acknowledgement
alone while the death that belongs with it is still on the wire. A lone event
is a batch of one. Do not interleave another message with an unfinished
batch; the next `start_run` drops it. Batches are optional: an agent that
sends each event on its own still works, but it must accept that the tracker
may suggest one more input before it sees a death that followed a stimulus.

Rules that matter more than the fields:

- Send each event as soon as it is captured, in capture order. The arrival
  order is the one truth the tracker works with; a race between a suggested
  input and a fast SUT is preserved, not smoothed away.
- The tracker does not answer an ordinary event, so never wait for one.
  Events go on the tracker's asynchronous queue; if that is full it refuses and
  the run is aborted — never dropped silently. The one exception is a
  synchronized event: when `start_run` carried its label in `sync_labels`, hold
  the SUT after pushing it, mark the event `"sync": true` with its `seq`, and
  wait for the matching `ack` (or the end of the run).
- Echo the `run` number. Events carrying an older run number are dropped by
  the tracker as late arrivals of a previous run, so tagging is what keeps a
  stale event from poisoning the next run.

### post_mortem_result

```json
{"type":"post_mortem_result","id":1,"ok":true,"files":["/tmp/core.1234"],"stack":"..."}
```

| field   | required | meaning                                                  |
| ------- | -------- | -------------------------------------------------------- |
| `id`    | yes      | the `post_mortem` request this answers                   |
| `ok`    | yes      | whether a dump was taken                                 |
| `files` | no       | paths of the dump files (core, minidump, stack file, …)  |
| `stack` | no       | the SUT's stack as text, if you can produce one          |
| `error` | no       | why not, when `ok` is false                              |

If the requested mode is impossible for you, answer `ok:false` with the reason
(the session records it as a note); a plug-in that was asked for a crash and
can only take a snapshot may fall back to one and report its files.

### fault

```json
{"type":"fault","run":2,"message":"could not send input \"coin.insert\" to the SUT: connection lost"}
```

An unrecoverable problem of the agent's own: the SUT refused an input, the
connection to the SUT is gone, the tracker sent something unparseable
(`"bad message from the tracker: …"`). The tracker aborts the run. Dying
without a word is also noticed — the closing connection is treated as a fault
without a message — but a fault lets you say why.

Send `run` whenever you know it, especially for a refused input. A fault can
race the end of its run: the tracker may have stopped listening before the
fault arrives. The run number keeps that late fault out of the next run
instead of aborting a healthy one. A fault without `run` comes from an older
agent and is accepted for the current run.

### Missing or extra messages

"Missing" means a message never arrived; "extra" means the agent sent
something the tracker did not ask for. Unknown **fields** are always ignored,
so a newer agent may add fields safely; an unknown message **type** is an
error. The tracker's reactions:

| the agent ... | the tracker ... |
| ------------- | --------------- |
| never sends `hello` | refuses to start the session: "the agent did not say hello within N ms" (exit 3) |
| never answers `start_run` | aborts the run: "the agent did not answer start_run in time" (10 s) |
| never acknowledges a `stimulate` with a matching `stimulated` event | aborts the run after `--ack-timeout` (default 5 s): "the plug-in never reported the input it was asked to send" |
| sends no `observed` event and no `quiescent` event while an output is due | aborts the run after `--idle-timeout` (default 10 s): "no event from the SUT ... although one was expected" — the tracker has no clock of its own |
| sends `quiescent` although every possible state requires an output | ends the run as `deviation`: "no output arrived, but the model requires one in every possible state" |
| sends `quiescent` while only some possible states are quiet | narrows the belief to those states; if all of them are model dead ends the run ends as `quiescence`, otherwise it continues |
| lets the SUT die without sending `Died` | a closed connection is a fault; an in-process plug-in that stays silent trips the idle timeout instead of producing `sut_crashed` |
| reports an `observed` label the model does not know | ends the run as `deviation`: "observed \"x\", which the model does not know" (the expected labels are listed) |
| reports an `observed` label that exists but is not enabled in any possible belief state | ends the run as `deviation`: "observed \"x\", which is not possible in any possible state" |
| reports an unsolicited `stimulated` event, or duplicates one | treats it as Preempted: the belief is unchanged, it is not a fault, and the run continues |
| sends an extra `quiescent` event | same narrowing as above; a spurious report can therefore narrow the belief or produce a wrong quiescence verdict, but never a silent ignore |
| sends events of an older run, or anything after `stop_run` | drops them |
| floods the queue so that an event cannot be stored | aborts the run: "event queue overflow: events were lost" — an event is never dropped silently |
| never answers `post_mortem` | waits 60 s, then records "post-mortem failed: the agent did not deliver the post-mortem in time"; a snapshot run continues without a dump, a crash request may still end the run |
| advertises `snapshot` or `crash` in `hello` but cannot deliver it | the request fails (or falls back to a snapshot when a crash was asked and snapshots were advertised); the run notes the failure |
| sends an unknown message type | treats it as a fault and aborts the run |
| sends unknown fields in a known message | ignores them |

The `Died` row is the one most easily missed: a death that is never reported
looks exactly like a hung SUT until a timeout fires. The queue row is the
opposite: the tracker refuses rather than lose an event and continue with a
false history.

## 4. A run, line by line

Using the drink machine of `examples/drink-machine.json` (left column: agent,
right column: tracker):

```
→ {"type":"hello","protocol":1,"name":"drink-agent","snapshot":true,"crash":false,"restart_ms":2000}
← {"type":"start_run","run":1,"initial":"start","quiescence_ms":500}
→ {"type":"run_started","ok":true}
← {"type":"stimulate","label":"coin.insert"}
→ {"type":"event","kind":"stimulated","label":"coin.insert","run":1,"t":104}
← {"type":"stimulate","label":"button.coffee"}
→ {"type":"event","kind":"stimulated","label":"button.coffee","run":1,"t":210}
→ {"type":"event","kind":"observed","label":"coffee.served","run":1,"t":730}
→ {"type":"event","kind":"quiescent","run":1,"t":1240}
← {"type":"stop_run","reason":"finished"}
← {"type":"start_run","run":2,"initial":"start","quiescence_ms":500}
→ {"type":"run_started","ok":true}
… (further runs, e.g. tea or a deviation)
← {"type":"shutdown"}
```

Everything the agent sent after `shutdown` would be ignored; the tracker then
closes the transport.

A synchronized stretch looks like this (`coffee.served` is in `sync_labels`,
so event number 2 is held):

```
← {"type":"start_run","run":1,"initial":"start","quiescence_ms":500,"sync_labels":["coffee.served"]}
→ {"type":"run_started","ok":true}
→ {"type":"event","kind":"stimulated","label":"coin.insert","run":1,"t":104,"seq":0}
→ {"type":"event","kind":"stimulated","label":"button.coffee","run":1,"t":210,"seq":1}
→ {"type":"event","kind":"observed","label":"coffee.served","run":1,"t":730,"seq":2,"sync":true}
                                     (the SUT is standing still here)
← {"type":"ack","run":1,"seq":2}
→ {"type":"event","kind":"quiescent","run":1,"t":1240,"seq":3}
← {"type":"stop_run","reason":"finished"}
```

## 5. Checklist for agent authors

`examples/agents/ref_agent.cpp` is a complete worked wrapper around a
hand-written coffee machine: the SUT, its `ISutPlugin`, the generic
`AgentServer` and the transport, end to end. `eggembt agent-sim MODEL` is a
ready-made agent around the built-in simulator. `examples/agents/gdb_agent.cpp`
is a different kind of agent: it runs an unmodified, possibly optimised SUT
under gdb, maps labels to breakpoints, and turns a signal stop into `Died`
with a debugger stack and a real core file. Keep the "Missing or extra
messages" table above at hand while adapting any of them.

1. One JSON object per line, flushed immediately, over any byte transport.
   Ignore unknown fields; treat unknown message types as an error and say so
   in a `fault`.
2. Send `hello` before reading anything else. Do nothing to the SUT before
   `start_run`.
3. Answer `start_run` as soon as the SUT is started (or report `ok:false`
   with the reason). Never wait for the SUT's first event first. If the SUT
   cannot be put into every named initial marking of the model, list the ones
   it can realise in hello (`"initials"`); the tracker then never asks for the
   others.
4. Tag every event with the `run` number, stamp `t` at capture, send events in
   capture order, and never wait for an answer to an event.
5. After `quiescence_ms` of SUT silence, send a `quiescent` event (no label).
   The tracker has no clock of its own; without your quiescent event it cannot
   notice a SUT that fell silent while it owed an output.
6. If the SUT dies on its own, send exactly one `died` event with the best
   label you have and the evidence in its note; send no further events of that
   run. Do not wait for a post-mortem request before reporting the death.
7. If `start_run` carried `sync_labels`, number every event of the run with
   `seq`, and hold the SUT after pushing a matching observed event, marked
   `"sync": true`, until the `ack` for that `seq` arrives. Advertise `"sync":
   true` in hello, and release the SUT on `stop_run`/`shutdown`/a closed
   connection even when no ack came.
8. Acknowledge every `stimulate` with a `stimulated` event once the input has
   actually been handed over — not when the SUT has reacted to it.
9. On `post_mortem`, take the dump and answer with the same `id`, the file
   paths, and the stack if you can produce one. Never stop the SUT for a
   snapshot; after a `crash`, expect the next `start_run` to restart it.
10. On `stop_run`, clean up and stop sending events of that run. Keep the
    process alive: the next run starts with a new `start_run`, not a new agent.
11. Report unrecoverable problems with `fault` instead of dying silently.
12. On `shutdown`, exit(0).
13. To try your agent: `eggembt run MODEL --agent "./your-agent MODEL"`, or keep it
    long-lived and use `--connect HOST:PORT` / `--listen [ADDR:]PORT`, or talk
    standard input/output with `--stdio` (the protocol then owns the pipe, so
    the tracker's human-readable output goes to stderr).

## 6. Where the pieces live

| what                              | where                            |
| --------------------------------- | -------------------------------- |
| wire format, encode/decode        | `src/engine/Protocol.h/.cpp`     |
| generic agent shim                | `src/engine/AgentServer.h/.cpp`  |
| tracker-side plug-in              | `src/engine/RemotePlugin.h/.cpp` |
| line transports                   | `src/io/Transports.h/.cpp`       |
| the plug-in interface underneath  | `src/engine/SutPlugin.h`         |
| protocol and transport tests      | `tests/tst_remote.cpp`, `tests/tst_transports.cpp` |
| a working reference agent         | `eggembt agent-sim MODEL`            |
| the debugger agent                | `examples/agents/gdb_agent.cpp`      |

---

The design context for this protocol is `journal.md` §8; synchronized events are
`journal.md` §19 and the initial-marking capability is `journal.md` §41.
Document written on 14 November 2026 by DeepSeek V4.1 Flash; extended
with synchronized events on 18 November 2026 and with `initials` on 26 November
2026 by DeepSeek V4.1 Flash.
