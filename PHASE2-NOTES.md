# Phase 2 reference (memory management)


Base: commit 69e878e of AntonMagdy111/OS-Scheduler, plus Phase 2.

## Build and run

    make                    # build everything
    make run                # menu; RR asks quantum, context switch, then memory policy
    ./process_generator.out processes.txt resources.txt 2 3 1 3   # RR q=3 cs=1, policy 3 (Buddy)
    make test               # all 69 test cases offline (54 Phase 1 + 15 Phase 2)
    bash tests/run_tests.sh --ipc p2_doc_example_buddy            # one case on the real clock

Memory policy: 1 = Worst Fit, 2 = Next Fit, 3 = Buddy, 4 = Best Fit.

Fragmentation per second (for report section 4), RR only:

    ./sim.out --frag frag.txt processes.txt resources.txt 2 3 1 4
    # columns: time allocated free largest_free internal external waiting

## What changed

- memory.c / memory.h: new. The four policies and frees with merging.
- sched_core.c / .h: allocate at arrival, free at finish, memory wait queue,
  one scan after a free, in the document's same-second order.
- pcb.h: memsize, memoryStart, memoryBlockSize, STATE_WAITING_MEMORY.
- process_info.h / input.c: optional 5th column memsize (1..256).
- headers.h: memsize in GeneratorMessage.
- process_generator.c: memory-policy question for RR, 6th CLI argument.
- scheduler.c: memory.log for RR only, policy argument.
- sim.c: policy, memory.log path, --frag, guard against waiting forever.
- tests/: 15 new p2_* cases (each has why.txt). Every Phase 1 input now has a
  memsize column (1..256). The 12 small RR cases use sizes that never change
  the order, so their scheduler.log is the same as in Phase 1; they rotate the
  four policies. stress100_rr_q2 uses Best Fit and processes wait for memory
  (up to 82 at once), so its expected outputs were regenerated.
- processes.txt and test_generator.c now use the 5-column format.

REPORT.md is still the Phase 1 report and was not changed.
