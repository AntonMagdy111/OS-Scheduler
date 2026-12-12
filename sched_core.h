/*
 * sched_core.h
 * The scheduling engine. It is a deterministic, tick-driven state machine:
 * the caller feeds it one clock second at a time together with the processes
 * that arrive at that second. The engine decides what runs, writes
 * scheduler.log and collects statistics for scheduler.perf.
 *
 * All OS work (fork, SIGSTOP/SIGCONT, shared memory, waiting for the
 * termination message) is delegated to hooks, so the same engine is used by
 * the real IPC scheduler (scheduler.c) and by the offline simulator (sim.c).
 */
#ifndef SCHED_CORE_H
#define SCHED_CORE_H

#include <stdio.h>

#include "data_structures.h"
#include "memory.h"
#include "pcb.h"
#include "process_info.h"
#include "resource.h"

typedef enum {
    ALGO_SJF = 1,      /* Shortest Job First (non-preemptive)              */
    ALGO_RR = 2,       /* Round Robin                                      */
    ALGO_HPF = 3,      /* Preemptive HPF with priority inheritance         */
    ALGO_HPF_AGING = 4 /* Bonus: HPF with priority aging and demotion      */
} Algorithm;

/* Phase 2 bonus: at most one mechanism per run (RR with memory only). */
typedef enum {
    BONUS_NONE = 0,
    BONUS_COMPACTION = 1, /* relocate blocks when fragmentation blocks a request */
    BONUS_SWAPPING = 2    /* move a Ready process to disk to admit a waiting one */
} BonusMechanism;

/* Seconds one swap transfer (memory <-> disk) takes. The disk works in
 * parallel with the CPU, so a transfer does not occupy the CPU. */
#define SWAP_TIME 1

/* OS-level callbacks. Any of them may be NULL. */
typedef struct {
    void (*onStart)(PCB *pcb, void *context);   /* first dispatch: fork it      */
    void (*onResume)(PCB *pcb, void *context);  /* later dispatch: SIGCONT      */
    void (*onStop)(PCB *pcb, void *context);    /* preempted/blocked: SIGSTOP   */
    void (*onExecute)(PCB *pcb, void *context); /* executed one more second     */
    void (*onFinish)(PCB *pcb, void *context);  /* remaining = 0: await notice  */
    void *context;
} SchedulerHooks;

typedef struct {
    /* configuration */
    Algorithm algorithm;
    int quantum;           /* RR only                                   */
    int contextSwitchTime; /* 1 for SJF/HPF, user input for RR          */
    int usesResources;     /* resources.txt is used by HPF only         */
    FILE *logFile;
    SchedulerHooks hooks;

    /* CPU state */
    int currentTime;
    PCB *running;
    int quantumEnd;   /* RR: time at which the running quantum expires */
    int switching;    /* 1 while a context switch is in progress       */
    int switchEnd;    /* time the context switch completes             */
    PCB *switchTarget;/* process chosen to run after the switch        */
    int cpuReleasedAt;/* last time a process left the CPU              */

    /* ready structures */
    MinHeap readyHeap;    /* SJF / HPF */
    FifoQueue readyQueue; /* RR        */

    ResourceTable resources;

    /* memory (Phase 2, RR only) */
    int usesMemory;            /* 1 after scheduler_enable_memory()       */
    MemoryManager memory;
    FILE *memoryLog;           /* memory.log                              */
    FifoQueue memoryWaitQueue; /* processes waiting for memory, in order  */
    int memoryFreedNow;        /* a block was freed during this second    */

    /* bonus (Phase 2) */
    BonusMechanism bonus;
    int fullCompaction;        /* comparison only: classic full compaction */
    FifoQueue swapOutQueue;    /* transfers to disk in progress, by end time */
    FifoQueue swapInQueue;     /* transfers from disk in progress           */
    long compactions;          /* times compaction ran                      */
    long bytesMoved;           /* reserved bytes relocated by compaction    */
    long swapOuts;
    long swapIns;
    long bytesSwapped;         /* reserved bytes written + read             */

    /* all processes that arrived and did not finish yet */
    PCB *liveHead;
    int liveCount;

    /* statistics */
    int finishedCount;
    long totalRuntime;
    long totalWaiting;
    int lastFinishTime;
    double *wtaValues;
    int wtaCapacity;
} Scheduler;

int  scheduler_init(Scheduler *scheduler, Algorithm algorithm, int quantum,
                    int contextSwitchTime, FILE *logFile, const SchedulerHooks *hooks);

/*
 * Phase 2: turns on memory management with the given policy (RR only).
 * Call it right after scheduler_init(). memoryLog receives memory.log lines.
 */
void scheduler_enable_memory(Scheduler *scheduler, MemoryPolicy policy, FILE *memoryLog);

/* Phase 2 bonus: selects compaction or swapping (call after enable_memory).
 * fullCompaction = 1 only for the comparison against classic compaction. */
void scheduler_enable_bonus(Scheduler *scheduler, BonusMechanism bonus, int fullCompaction);
const char *bonus_name(BonusMechanism bonus);

/* Phase 2 fragmentation at this moment (for the report). */
typedef struct {
    int allocatedBytes;   /* sum of reserved blocks                      */
    int freeBytes;
    int largestFreeBlock;
    int internal;         /* sum of (block size - memsize)               */
    int external;         /* freeBytes - largestFreeBlock                */
    int waiting;          /* processes in the memory wait queue          */
    int swapping;         /* bonus: transfers in progress                */
} MemoryStats;
MemoryStats scheduler_memory_stats(const Scheduler *scheduler);

/* Simulates clock second `now` with the given arrivals (any order). */
void scheduler_tick(Scheduler *scheduler, int now, const ProcessInfo *arrivals, int arrivalCount);

/* Non-zero when no arrived process is still alive (waiting for memory counts as alive). */
int  scheduler_is_idle(const Scheduler *scheduler);

void scheduler_write_perf(const Scheduler *scheduler, FILE *out);

/* Calls visitor for each live PCB (used for emergency cleanup). */
void scheduler_for_each_live(Scheduler *scheduler, void (*visitor)(PCB *, void *), void *context);

void scheduler_destroy(Scheduler *scheduler);

const char *algorithm_name(Algorithm algorithm);

#endif
