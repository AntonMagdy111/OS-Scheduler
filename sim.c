/*
 * sim.c
 * Offline driver for the scheduling engine (no IPC, no real clock).
 * It feeds the engine one second at a time and produces the same
 * scheduler.log / scheduler.perf / memory.log as the full system, instantly.
 * Used for regression tests (tests/run_tests.sh) and for the report.
 *
 * Usage: sim.out [options] <processes.txt> <resources.txt> <algorithm 1-4>
 *                [quantum] [context_switch] [memory_policy 1-4]
 *                [log_path] [perf_path] [memory_log_path]
 * Options (before the positional arguments, any order):
 *   --frag <file>      one line per second with the fragmentation measured
 *                      after that second's memory events (RR only)
 *   --bonus <0|1|2>    Phase 2 bonus: 0 none, 1 compaction, 2 swapping (RR only)
 *   --full-compaction  classic full compaction instead of the cheapest plan
 *                      (only to compare the two)
 *   --stats <file>     bonus counters and averages at the end of the run
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "process_info.h"
#include "sched_core.h"

int main(int argc, char *argv[])
{
    const char *fragPath = NULL, *statsPath = NULL;
    int bonus = BONUS_NONE, fullCompaction = 0;
    while (argc > 1 && strncmp(argv[1], "--", 2) == 0) {
        if (strcmp(argv[1], "--full-compaction") == 0) {
            fullCompaction = 1;
            argv += 1;
            argc -= 1;
            continue;
        }
        if (argc < 3)
            break;
        if (strcmp(argv[1], "--frag") == 0)
            fragPath = argv[2];
        else if (strcmp(argv[1], "--stats") == 0)
            statsPath = argv[2];
        else if (strcmp(argv[1], "--bonus") == 0)
            bonus = atoi(argv[2]);
        else
            break;
        argv += 2;
        argc -= 2;
    }
    if (argc < 4 || bonus < BONUS_NONE || bonus > BONUS_SWAPPING) {
        fprintf(stderr, "Usage: %s [--frag file] [--bonus 0|1|2] [--full-compaction] [--stats file] "
                        "<processes> <resources> <algorithm 1-4> "
                        "[quantum] [context_switch] [memory_policy 1-4] [log] [perf] [memory_log]\n",
                argv[0]);
        return 1;
    }
    const char *processesPath = argv[1];
    const char *resourcesPath = argv[2];
    Algorithm algorithm = (Algorithm)atoi(argv[3]);
    int quantum = argc > 4 ? atoi(argv[4]) : 1;
    int contextSwitch = (algorithm == ALGO_RR && argc > 5) ? atoi(argv[5]) : 1;
    int policy = argc > 6 ? atoi(argv[6]) : MEM_WORST_FIT;
    const char *logPath = argc > 7 ? argv[7] : "scheduler.log";
    const char *perfPath = argc > 8 ? argv[8] : "scheduler.perf";
    const char *memoryLogPath = argc > 9 ? argv[9] : "memory.log";

    if (algorithm < ALGO_SJF || algorithm > ALGO_HPF_AGING || quantum <= 0 || contextSwitch < 0 ||
        policy < MEM_WORST_FIT || policy > MEM_BEST_FIT) {
        fprintf(stderr, "Invalid algorithm/quantum/context switch/memory policy\n");
        return 1;
    }

    ProcessInfo *processes = NULL;
    int count = load_processes(processesPath, &processes);
    if (count < 0) {
        fprintf(stderr, "Cannot open %s\n", processesPath);
        return 1;
    }
    if (load_resources(resourcesPath, processes, count) < 0)
        fprintf(stderr, "Note: %s not found, running without resources\n", resourcesPath);
    if (algorithm == ALGO_RR && !check_memory_sizes(processes, count)) {
        free_processes(processes, count);
        return 1;
    }

    FILE *logFile = fopen(logPath, "w");
    FILE *perfFile = fopen(perfPath, "w");
    /* memory.log is created/truncated for RR only */
    FILE *memoryLog = algorithm == ALGO_RR ? fopen(memoryLogPath, "w") : NULL;
    FILE *fragFile = (fragPath && algorithm == ALGO_RR) ? fopen(fragPath, "w") : NULL;
    if (!logFile || !perfFile || (algorithm == ALGO_RR && !memoryLog)) {
        fprintf(stderr, "Cannot create output files\n");
        if (logFile) fclose(logFile);
        if (perfFile) fclose(perfFile);
        if (memoryLog) fclose(memoryLog);
        free_processes(processes, count);
        return 1;
    }

    Scheduler scheduler;
    if (!scheduler_init(&scheduler, algorithm, quantum, contextSwitch, logFile, NULL)) {
        fprintf(stderr, "Out of memory\n");
        fclose(logFile);
        fclose(perfFile);
        if (memoryLog) fclose(memoryLog);
        free_processes(processes, count);
        return 1;
    }
    if (algorithm == ALGO_RR) {
        scheduler_enable_memory(&scheduler, (MemoryPolicy)policy, memoryLog);
        scheduler_enable_bonus(&scheduler, (BonusMechanism)bonus, fullCompaction);
    }
    if (fragFile)
        fprintf(fragFile, "#time allocated free largest_free internal external waiting swapping\n");
    long sumAllocated = 0, sumExternal = 0, sumWaiting = 0, seconds = 0;

    int nextProcess = 0;
    for (int now = 1; nextProcess < count || !scheduler_is_idle(&scheduler); now++) {
        int first = nextProcess;
        while (nextProcess < count && processes[nextProcess].arrival <= now)
            nextProcess++;
        scheduler_tick(&scheduler, now, &processes[first], nextProcess - first);
        /* Phase 2 guard: with every request <= 256 bytes this cannot happen, so
         * it means a memory-manager bug. Stop instead of waiting forever. */
        if (nextProcess == count && scheduler.usesMemory && scheduler.running == NULL &&
            !scheduler.switching && scheduler.readyQueue.size == 0 &&
            scheduler.swapOutQueue.size == 0 && scheduler.swapInQueue.size == 0 &&
            scheduler.memoryWaitQueue.size > 0) {
            fprintf(stderr, "Error: %d process(es) wait for memory that can never be freed\n",
                    scheduler.memoryWaitQueue.size);
            break;
        }
        MemoryStats m = scheduler_memory_stats(&scheduler);
        sumAllocated += m.allocatedBytes;
        sumExternal += m.external;
        sumWaiting += m.waiting;
        seconds++;
        if (fragFile)
            fprintf(fragFile, "%d %d %d %d %d %d %d %d\n", now, m.allocatedBytes, m.freeBytes,
                    m.largestFreeBlock, m.internal, m.external, m.waiting, m.swapping);
    }

    int exitCode = 0;
    if (scheduler.usesMemory && (!memory_is_all_free(&scheduler.memory) ||
                                 scheduler.memoryWaitQueue.size > 0)) {
        fprintf(stderr, "Error: memory is not one free block of 1024 bytes at the end\n");
        exitCode = 1;
    }
    scheduler_write_perf(&scheduler, perfFile);
    if (statsPath) {
        FILE *stats = fopen(statsPath, "w");
        if (stats) {
            double n = seconds > 0 ? (double)seconds : 1.0;
            fprintf(stats, "bonus %s\n", bonus_name(scheduler.bonus));
            fprintf(stats, "finish_time %d\n", scheduler.lastFinishTime);
            fprintf(stats, "compactions %ld\nbytes_moved %ld\n", scheduler.compactions, scheduler.bytesMoved);
            fprintf(stats, "swap_outs %ld\nswap_ins %ld\nbytes_swapped %ld\n",
                    scheduler.swapOuts, scheduler.swapIns, scheduler.bytesSwapped);
            fprintf(stats, "avg_memory_used %.2f\navg_external %.2f\navg_waiting_queue %.2f\n",
                    sumAllocated / n, sumExternal / n, sumWaiting / n);
            fclose(stats);
        }
    }
    scheduler_destroy(&scheduler);
    fclose(logFile);
    fclose(perfFile);
    if (memoryLog) fclose(memoryLog);
    if (fragFile) fclose(fragFile);
    free_processes(processes, count);
    return exitCode;
}
