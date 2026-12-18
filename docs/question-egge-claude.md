## Egge's question to Claude

I am using ant colony optimization in a model-based tester. Regarding ant movement and selection, do you have ideas? Namely, most ACO papers are about the travelling salesman problem, and it does not quite apply to my case, where there is no local optimum, but, rather, Eggetest tries to optimize the expansion of the state space with regard to the coverage of the state space. Which ACO variant  would you recommend?

## Claude's answer to Egge

Opening the uploaded PDF and the Petri net notes.

Egge, I'll start by reading your uploaded paper and your project notes so my recommendation fits your setup.

Egge, my short answer is that no single TSP-derived variant is the right one, and your own Section 5 mostly gets there already. I read the text of all 67 pages but did not read Sections 10.7–16 closely. The three figures on pp. 26–28 I know only from their captions, not as images.

Your results show the variants differ by about 2% (MMAS +1.8%, PACS +1.2%, GACS −24%), while the T-suffix layer gave about 2.9× coverage on the fork. So the representation of "where the ant is" matters far more than the variant. I would keep classic with the MMAS bounds and spend effort on the following.

1. Treat it as foraging with depleting food, not tour construction.
Your reward disappears once an edge is covered, so the problem is non-stationary. The literature that fits better than TSP ACO is ant-robot coverage and exploration (Wagner, Lindenbaum and Bruckstein's Node Counting and Edge Ant Walk, and Korf's LRTA*), plus ACO for dynamic problems. The common idea is a repelling mark on visited places, not an attractive trail on good ones. I am recalling these from memory, so verify the citations before using them.

2. Add ACS's local update, which you have not implemented.
Your Section 5 discusses ACS only as a TSP result. What transfers is its local update: each traversal pulls the edge's pheromone toward a baseline, so successive ants diversify instead of piling onto the same trail. For coverage that is a visit-count penalty applied during the walk, rather than only the saturation wipe afterwards. ACS's pseudo-random-proportional rule (exploit the best edge with probability q0, otherwise sample) is also a cheap exploration knob. Both fit your lookup structure.

3. Replace fixed-depth back-propagation with a bootstrapped backup.
Your D = 5, γ = 0.7 scheme is truncated credit assignment. Ant-Q (Gambardella and Dorigo) updates τ(e) toward r + γ·max τ(next). Credit then travels arbitrarily far, and it shrinks automatically when the downstream goals are covered. On the explored graph your suggester's backward Dijkstra already computes this exactly. The ants' unique contribution is what cannot be computed: learned SUT behaviour and catastrophes on a lazily growing graph.

4. Fix saturation with statistics, not accumulators.
Section 9.1 says "more walking is not more learning" because a and r hit τmax. If each edge, or each (marking, suffix) pair, keeps outcome counts, such as visits, catastrophes and targets reached, then the catastrophe rate is a probability that never saturates. UCB or Thompson sampling on it gives principled exploration, and a shared edge with a 30% crash rate stays distinguishable from a safe one. MMAS's own τmax is adaptive in the original, so a fixed cap of 10 is the weakest part of the transfer.

5. Treat model growth like a dynamic-ACO event.
When the graph grows, P-ACO-style partial resets or pheromone smoothing are standard remedies. Your GACS stagnation smoothing is a version of that, but it lost 24% in your test, so I would try it triggered by growth events rather than by reward stagnation.

If you want one experiment, I would run ACS local update plus a count-based novelty term against classic on the 32,252-state pipeline, at equal CPU, as your protocol demands. Since the local update is cheaper per choice than GACS's candidate list, it should not lose runs to overhead.

## Claude's pseudocode

Egge, here is a sketch in the notation of your Section 4. I did not read how your current ν(e) is defined. If it is already a count-based term, replace it with the one below, and don't multiply the two together.

```
Parameters (new):
  xi    = 0.1     # ACS local-update rate
  a0    = 0       # baseline the local update pulls toward (tau_min under MMAS)
  q0    = 0.3     # probability of greedy exploitation (0 = pure sampling, as now)
  kappa = 1.0     # novelty exponent
  eta   = 0.5     # weight of virtual (ant) visits relative to real coverage
  mode  = SCRATCH # SCRATCH or PERSISTENT (see note below)

State:
  n_cov(e)   : definite real-run coverage count of edge e   (from the coverage DB)
  n_ant(e)   : virtual visits by ants; reset at the start of each colony iteration

novelty(e):
  return (1 + n_cov(e) + eta * n_ant(e)) ^ (-kappa)

weight(e, s, H):                       # replaces Equation (4.1) for input edges
  attract = a(e) + a_plus(e) + b(e)
  repel   = r(e) + g(e) + r_plus(e)
  return (attract + 0.1) * novelty(e) * exp(-lambda * repel)

choose_input_edge(s, H):
  pool = E_C(s)                        # tester inputs only; E_O keeps its own rule
  w[e] = weight(e, s, H)  for e in pool
  if all w == 0: return uniform(pool)
  if rand() < q0: return argmax_e w[e]           # exploit
  return sample(pool, prob ~ w[e])               # explore, as before

local_update(e):                       # called right after an ant traverses e
  n_ant(e) += 1
  if mode == PERSISTENT:
    a(e) = (1 - xi) * a(e) + xi * a0             # true ACS; erodes real deposits
  # mode == SCRATCH: n_ant alone provides the diversification

ant_walk(start):                       # inside Algorithm 1, lines 7-20
  s = start; H = (kappa0, ..., kappa0)
  for step in 1..40:
    expand s if needed (budget rules unchanged)
    if E_C(s) and E_O(s) both non-empty and rand() < p_env:
      e = choose_env_edge(s)           # no pheromone, no local update
    else:
      e = choose_input_edge(s, H)
      local_update(e)
    s = target(e); H = H . h(t_e)
    apply arrival rule (i)-(v); break if it stops the ant
```

Notes on the design choices:

- **SCRATCH vs PERSISTENT.** I would test SCRATCH first. The persistent form is closer to published ACS, but it also decays the real deposits, such as your catastrophe lessons of up to 9.0. SCRATCH keeps the diversification within one colony iteration and leaves the learned channels alone. If PERSISTENT helps, apply it to the attract channel only, never to the repel channel.
- **Novelty from coverage.** The `n_cov` term does not saturate at τmax, which addresses Section 9.1 for the attract side. It also makes the saturation wipe less necessary, because a heavily covered edge loses weight gradually.
- **q0 needs care.** Greedy picks can walk straight into a known-bad region if the repel term is not strong enough. The exp(−λ·repel) factor should handle it, but check the fork benchmark first.
- **Cost.** One counter increment per step and one extra power per candidate edge, so the cost per choice should be close to classic.

Suggested protocol, following your factorial rule: on the 32,252-state pipeline, run classic, SCRATCH, PERSISTENT, and SCRATCH with q0 = 0.3 on the same seeds and the same 120 s budget. Report markings and edges per CPU-second and at equal run counts, as you did in Table 3. Run one pass with the T-suffix on, since the fork benchmark showed that this is where the large gains were.