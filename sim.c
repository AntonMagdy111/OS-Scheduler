/*
 * sim.c
 * Offline driver for the scheduling engine (no IPC, no real clock).
 * It feeds the engine one second at a time and produces the same
 * scheduler.log / scheduler.perf / memory.log as the full system, instantly.
 * Used for regression tests (tests/run_tests.sh) and for the report.
 *
 * Usage: sim.out [--frag <file>] <processes.txt> <resources.txt> <algorithm 1-4>
 *                [quantum] [context_switch] [memory_policy 1-4]
 *                [log_path] [perf_path] [memory_log_path]
 *
 * --frag writes one line per second with the fragmentation measured after
 * that second's memory events (RR only), for the Phase 2 report.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "process_info.h"
#include "sched_core.h"

int main(int argc, char *argv[])
{
    const char *fragPath = NULL;
    if (argc > 2 && strcmp(argv[1], "--frag") == 0) {
        fragPath = argv[2];
        argv += 2;
        argc -= 2;
    }
    if (argc < 4) {
        fprintf(stderr, "Usage: %s [--frag file] <processes> <resources> <algorithm 1-4> "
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
    if (algorithm == ALGO_RR)
        scheduler_enable_memory(&scheduler, (MemoryPolicy)policy, memoryLog);
    if (fragFile)
        fprintf(fragFile, "#time allocated free largest_free internal external waiting\n");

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
            scheduler.memoryWaitQueue.size > 0) {
            fprintf(stderr, "Error: %d process(es) wait for memory that can never be freed\n",
                    scheduler.memoryWaitQueue.size);
            break;
        }
        if (fragFile) {
            MemoryStats m = scheduler_memory_stats(&scheduler);
            fprintf(fragFile, "%d %d %d %d %d %d %d\n", now, m.allocatedBytes, m.freeBytes,
                    m.largestFreeBlock, m.internal, m.external, m.waiting);
        }
    }

    int exitCode = 0;
    if (scheduler.usesMemory && (!memory_is_all_free(&scheduler.memory) ||
                                 scheduler.memoryWaitQueue.size > 0)) {
        fprintf(stderr, "Error: memory is not one free block of 1024 bytes at the end\n");
        exitCode = 1;
    }
    scheduler_write_perf(&scheduler, perfFile);
    scheduler_destroy(&scheduler);
    fclose(logFile);
    fclose(perfFile);
    if (memoryLog) fclose(memoryLog);
    if (fragFile) fclose(fragFile);
    free_processes(processes, count);
    return exitCode;
}
