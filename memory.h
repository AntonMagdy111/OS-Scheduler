/*
 * memory.h
 * Phase 2: contiguous memory manager for Round Robin.
 *
 * Memory is 1024 bytes (addresses 0..1023). One MemoryManager implements
 * the four policies of the Phase 2 document:
 *
 *   1 = Worst Fit, 2 = Next Fit, 3 = Buddy, 4 = Best Fit
 *
 * The module only manages addresses. It does not know about processes,
 * queues or time; sched_core.c decides when to allocate and free, and writes
 * memory.log.
 */
#ifndef MEMORY_H
#define MEMORY_H

#define MEMORY_SIZE 1024        /* total memory in bytes                  */
#define MIN_PROCESS_MEMORY 1    /* smallest valid memsize                 */
#define MAX_PROCESS_MEMORY 256  /* largest valid memsize                  */
#define BUDDY_ORDERS 11         /* block sizes 2^0 .. 2^10 (= 1024)       */

typedef enum {
    MEM_NONE = 0,      /* SJF / HPF: memory is not used               */
    MEM_WORST_FIT = 1,
    MEM_NEXT_FIT = 2,
    MEM_BUDDY = 3,
    MEM_BEST_FIT = 4
} MemoryPolicy;

/* A free hole of the contiguous policies: bytes [start, start + size - 1]. */
typedef struct {
    int start;
    int size;
} Hole;

typedef struct {
    MemoryPolicy policy;

    /* ---- Best / Worst / Next Fit ----
     * Free holes sorted by start address. Holes are always maximal:
     * two holes never touch, because a free merges with both neighbours. */
    Hole holes[MEMORY_SIZE / 2 + 1];
    int holeCount;
    int nextFitStart; /* where the next Next Fit search begins         */

    /* ---- Buddy ----
     * freeOrderAt[a] = k when a free block of size 2^k starts at address a,
     * otherwise -1. freeCount[k] = number of free blocks of size 2^k.
     * A free block of size 2^k always starts at a multiple of 2^k, and its
     * buddy starts at a XOR 2^k. */
    signed char freeOrderAt[MEMORY_SIZE];
    int freeCount[BUDDY_ORDERS];
} MemoryManager;

/* Starts with the whole memory as one free block. */
void memory_init(MemoryManager *memory, MemoryPolicy policy);

/*
 * Tries to allocate `memsize` bytes with the selected policy.
 * On success returns 1 and sets *start and *blockSize (the bytes actually
 * reserved: memsize for the contiguous policies, the rounded power of two
 * for Buddy). On failure returns 0 and changes nothing.
 */
int memory_allocate(MemoryManager *memory, int memsize, int *start, int *blockSize);

/* Frees a block returned by memory_allocate (merging free neighbours). */
void memory_free(MemoryManager *memory, int start, int blockSize);

int memory_free_bytes(const MemoryManager *memory);
int memory_largest_free_block(const MemoryManager *memory); /* 0 if none */

/* 1 when all memory is one free block of 1024 bytes. */
int memory_is_all_free(const MemoryManager *memory);

/* Smallest power of two >= size (Buddy block size). */
int buddy_block_size(int size);

const char *memory_policy_name(MemoryPolicy policy);

/* ------------------------------------------------------------------ */
/*                    Bonus: compaction support                        */
/* ------------------------------------------------------------------ */

/* One allocated block as the caller sees it. memory_compact() fills newStart. */
typedef struct {
    int start;
    int size;     /* bytes reserved (memoryBlockSize)                 */
    int newStart; /* address after compaction (== start if not moved) */
} MemBlock;

/*
 * Called after memory_allocate(memsize) failed. `blocks` lists every
 * allocated block (any order). Relocates blocks so that a later
 * memory_allocate(memsize) succeeds, moving as few bytes as it can, and
 * rebuilds the free structures.
 *
 *   full = 0 : cheapest plan (the bonus mechanism)
 *   full = 1 : classic full compaction, kept only for the comparison
 *
 * Returns the number of bytes moved, or -1 (nothing changed) when the free
 * bytes are not enough even after compaction.
 */
int memory_compact(MemoryManager *memory, MemBlock *blocks, int count, int memsize, int full);

/* Bytes a request really occupies: memsize, or the rounded block for Buddy. */
int memory_needed_bytes(const MemoryManager *memory, int memsize);

/* Bonus swapping: would memsize fit if [start, start+size) were freed? Read-only. */
int memory_fits_after_free(const MemoryManager *memory, int start, int size, int memsize);

#endif
