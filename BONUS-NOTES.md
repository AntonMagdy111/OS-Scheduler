# Phase 2 bonus: compaction and swapping (reference implementation)


Base: the Phase 2  (`phase2`), plus the bonus.

## Build and run

    make
    make run        # RR asks: quantum, context switch, memory policy, then bonus mechanism
    ./process_generator.out processes.txt resources.txt 2 3 1 4 1   # RR q=3 cs=1, Best Fit, compaction
    ./process_generator.out processes.txt resources.txt 2 3 1 4 2   # same with swapping
    make test       # all 85 cases offline (54 Phase 1 + 15 Phase 2 + 16 bonus)
    bash tests/run_tests.sh --ipc bonus_compact_slide bonus_swap_basic   # real clock

Bonus mechanism: 0 = none, 1 = compaction, 2 = swapping. Only one can be chosen
per run, so the two never run together. It applies to RR only; SJF and HPF do
not ask for it. With 0 every output is the same as Phase 2.

Offline tools (`sim.out`), for the report:

    ./sim.out --bonus 1 --stats stats.txt processes.txt resources.txt 2 3 1 4
    ./sim.out --bonus 1 --full-compaction --stats full.txt processes.txt resources.txt 2 3 1 4
    ./sim.out --bonus 2 --frag frag.txt processes.txt resources.txt 2 3 1 3
    # stats: finish time, compactions, bytes moved, swap-outs/ins, bytes swapped,
    #        average memory used, average external fragmentation, average wait-queue length
    # frag columns: time allocated free largest_free internal external waiting swapping

## New memory.log lines

The four Phase 2 lines are unchanged. The bonus adds:

    At time t moved m bytes of process p from a to b, now c to d       (compaction)
    At time t swapped out m bytes of process p from a to b             (write ended, block freed)
    At time t swapped in m bytes of process p from a to b              (read ended, process Ready)

A process that is read back gets a normal "allocated" line when its block is
reserved, and "swapped in" one second later.

## 1. Compaction

**Trigger.** A request fails although the free bytes in total are enough
(Buddy: enough for the rounded block). This happens at an arrival or during
the wait-queue scan. If the free bytes are not enough, compaction cannot help
and is not tried; the process waits as in Phase 2.

**What moves.** Every allocated block may move. Like all Phase 2 memory
operations, moving takes no CPU time. Copying at most 1024 bytes inside RAM
takes microseconds, much less than one clock second. The cost is measured in
bytes moved, and the algorithm keeps it as small as it can.

**Cheapest plan, contiguous policies** (`contiguous_compact` in `memory.c`).
Memory is `gap0 B0 gap1 B1 ... gapN`. For each run of neighbouring blocks
Bi..Bj two plans are tried:

- *slide*: Bi..Bj move down against B(i-1). The gaps join after Bj. A block
  with no gap before it does not move.
- *evacuate*: Bi..Bj move into holes outside the run (largest block first,
  each into the smallest outside hole that holds it). The whole run, blocks
  and gaps, becomes one hole.

The plan with the fewest moved bytes wins. For each start i only the first
run that is large enough is needed, because a longer run never moves less.
Sliding up is never tried: if sliding Bi..Bj up moves Bi..Bk, sliding Bi..Bk
down makes the same hole and moves no more bytes. Full compaction is one of
the slide plans, so a plan always exists when enough bytes are free.

**Cheapest plan, Buddy** (`buddy_compact`). The request needs one free block
of 2^k. Every aligned 2^k window is tried. Its blocks are moved into free
blocks outside it with the normal buddy rules, then the empty window is freed
and merges with its buddy. The cheapest window wins. If no window can be
emptied, every block is packed from address 0 in decreasing size. Each block
then starts at a multiple of its size, so the buddy rules still hold.

**Why this design.** With this trigger a process is admitted exactly when the
free bytes are enough, so fragmentation never blocks anyone. Eager full
compaction after every free gives the same schedule, because admission
depends only on the free bytes, but it moves far more data. The lazy, cheapest
plan gets the same benefit for the least copying.

**Data structures.** The same sorted hole array and buddy free map as Phase
2. A plan is an array of new start addresses. The cost of a plan is the sum
of the sizes of the blocks whose address changes.

## 2. Swapping

**Model.** The disk is a separate device. A transfer (memory to disk or back)
takes `SWAP_TIME` = 1 second and does not use the CPU. A process keeps its
block while it is written out, and gets a block before it is read back.
`process.out` needs no change: a process that is swapped out was already
stopped (it was Ready).

**Trigger** (`consider_swap_out`, once per second, after the arrivals):

- the head W of the memory wait queue has no memory,
- no swap-out is in progress (one disk write at a time, which avoids mass
  eviction), and
- the swap will not leave the CPU idle: something runs, a switch is in
  progress, or another process stays Ready.

**Victim.** A Ready process (never the running one) that:

- has run since it last got memory. This protection means every process
  makes progress between two swaps, so nothing ping-pongs or starves.
- has more remaining time than W. The short job goes first, as in SRTF,
  which lowers the average waiting time.
- frees a hole where W fits. This is checked on a copy of the memory
  manager, so it works for all four policies.

Among these, the one with the most remaining time is chosen. On a tie, the one
farthest back in the Ready queue is chosen, because it would wait longest
anyway.

**Same-second order** (the Phase 2 order plus two steps):

1. the running process's events, finish (free);
2. swap-outs that end now free their blocks;
3. swap-ins that end now: those processes join Ready;
4. if anything was freed, one scan of the wait queue (a swapped-out process
   that gets memory starts its read-back);
5. processes swapped out in this second join the tail of the wait queue, so
   none comes back in the same second;
6. arrivals in ID order;
7. the swap-out decision;
8. switch end, quantum expiry, next process (as in Phase 2).

A swapped-out process is waiting, so its time on disk counts as waiting time
in `scheduler.log` and `.perf`. No new `scheduler.log` states are used.

**Threshold choice.** A process can be required to have `SWAP_MIN_GAIN` more
seconds of remaining time than W before it may be swapped out. This was
measured with values 0, 3, 8 and 20 (150 random runs × 4 policies each).
0 gave the best Avg WTA. Larger values cut the number of swaps but lost up to
about 7 WTA points, so 0 is used.

## 3. Results

300 random contended inputs (20–60 processes, 30% long jobs of 15–40 s,
memsize 1–256, q = 2..4, cs = 1), the same inputs for every row. Averages per
run:

| Policy | Mechanism | CPU % | Avg WTA | Avg wait | Memory used (bytes) | External frag. | Wait queue | Bytes moved | Swap-outs |
|---|---|---|---|---|---|---|---|---|---|
| Worst | none | 71.1 | 54.70 | 264.3 | 787 | 107.9 | 9.70 | 0 | 0 |
| Worst | compaction | 71.1 | 51.95 | 261.9 | 881 | 38.8 | 8.88 | 4451 | 0 |
| Worst | full compaction | 71.1 | 51.95 | 261.9 | 881 | 36.6 | 8.88 | 7846 | 0 |
| Worst | swapping | 71.0 | 44.49 | 243.7 | 783 | 102.4 | 8.36 | 0 | 6.4 |
| Next | none | 71.1 | 54.23 | 263.1 | 783 | 110.6 | 9.66 | 0 | 0 |
| Next | compaction | 71.1 | 51.95 | 261.9 | 881 | 39.0 | 8.88 | 4453 | 0 |
| Next | swapping | 71.0 | 44.59 | 244.3 | 785 | 102.7 | 8.39 | 0 | 6.3 |
| Buddy | none | 71.0 | 57.48 | 265.3 | 880 | 54.5 | 11.24 | 0 | 0 |
| Buddy | compaction | 71.0 | 56.94 | 264.8 | 909 | 35.7 | 11.03 | 138 | 0 |
| Buddy | full compaction | 71.0 | 56.94 | 264.8 | 909 | 34.0 | 11.03 | 971 | 0 |
| Buddy | swapping | 71.0 | 43.17 | 235.4 | 877 | 55.9 | 9.31 | 0 | 11.4 |
| Best | none | 71.0 | 54.34 | 264.1 | 789 | 104.9 | 9.67 | 0 | 0 |
| Best | compaction | 71.1 | 51.95 | 261.9 | 881 | 39.0 | 8.88 | 4496 | 0 |
| Best | swapping | 71.1 | 44.72 | 244.5 | 792 | 97.4 | 8.36 | 0 | 6.4 |

What this shows:

- **Compaction** raises memory use (about 787 to 881 bytes) and cuts external
  fragmentation by about 64% (about 108 to 39 bytes). Avg WTA improves by up
  to 5% (about 1% with Buddy, whose rounding already limits fragmentation). The cheapest plan gives the same schedule as full compaction while
  moving 43% fewer bytes, and 86% fewer with Buddy. With compaction, Worst,
  Next and Best Fit give the same schedule, because admission depends only on
  the free bytes.
- **Swapping** gives the largest gain in Avg WTA: 18–25%, with average waiting
  time 7–11% lower. The cost, measured on 200 inputs with Worst Fit and
  Buddy: long jobs (runtime ≥ 15 s) get 3–7% worse WTA and the latest
  turnaround grows by 3–4%. Std WTA falls by 21–34% and the worst WTA by
  20–31%, so the spread between processes shrinks.
- **CPU utilization** does not change. Under RR the CPU is never idle while a
  process is in memory, and the swap rule never leaves the CPU idle, so the
  idle time comes from context switches and gaps between arrivals.
- **Trade-off seen in the 60-process stress input** (`bonus_stress60_*`):
  compaction admits more processes at once, so more of them share the RR
  CPU, and Avg WTA rose slightly (57.93 to 58.54 with Worst Fit) while memory
  use rose from 881 to 956 bytes. Its runtimes are all short and similar
  (1–12 s), so swapping found only 3 useful swaps there and its averages did
  not change.

## 4. Tests (16 new, `tests/bonus_*`, each with why.txt)

| Case | What it checks |
|---|---|
| bonus_compact_slide | 10-byte slide instead of 724 bytes for full compaction |
| bonus_compact_evacuate | moving a small block into a far hole beats sliding |
| bonus_compact_buddy | cheapest aligned window (64 bytes moved) |
| bonus_compact_buddy_repack | no window works: full repack in decreasing size |
| bonus_compact_truly_full | not enough free bytes: no compaction, Phase 2 behaviour |
| bonus_compact_not_needed | same outputs as Phase 2 when compaction is never needed |
| bonus_swap_basic | short job gets in by swapping out a long one; swap-in later |
| bonus_swap_not_worth_it | waiting process is the longest: no swap, same as Phase 2 |
| bonus_swap_buddy | victims whose block cannot make room are skipped |
| bonus_swap_two_waiters | one swap-out at a time; protection; Next Fit wrap on swap-in |
| bonus_swap_victim_choice | most remaining time; tie goes to the back of the Ready queue |
| bonus_stress60_{compaction_worst, compaction_buddy, swapping_next, swapping_best} | 60 processes |
| bonus_sjf_ignores_bonus | SJF with the bonus selector: no change, no memory.log |

How the expected outputs were checked:

- An independent JavaScript model of the rules was written from this
  description, not from the C. With compaction it models memory as a byte
  count (admit when the free bytes are enough); with swapping it has its own
  address model. On 950 random inputs × 4 policies × 4 modes (none,
  compaction, full compaction, swapping), the C and the models agree on all
  15,200 runs, all with AddressSanitizer and UBSan on.
- A replay checker reads every `memory.log` and checks that it is physically
  possible: no overlaps, Buddy blocks aligned, moves of one second applied
  together, everything freed once, memory empty at the end.
- All 85 cases pass offline and on the real clock with IPC, each run in its
  own namespace, with no IPC objects left over.
- 12 planted bugs were tried against the bonus tests; 10 make tests fail. The
  other two: "a read-back process keeps its swapped flag" has no effect,
  because the flag is set again before it can matter. "Swap may leave the CPU
  idle" needs a state that 20,000 targeted random inputs never reached, so
  that guard is kept as a safety net without a test.

## Assumptions to confirm with the TA

- Compaction takes no CPU time, like the other Phase 2 memory operations;
  its cost is reported as bytes moved.
- A swap transfer takes 1 second on a disk that works in parallel with the
  CPU.
- New memory.log lines for moves and swaps; the four Phase 2 lines are
  unchanged.
- Time a process spends swapped out counts as waiting time.
