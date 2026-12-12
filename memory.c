/*
 * memory.c
 * Phase 2 memory policies: Best Fit, Worst Fit, Next Fit and Buddy.
 */
#include <string.h>

#include "memory.h"

const char *memory_policy_name(MemoryPolicy policy)
{
    switch (policy) {
    case MEM_WORST_FIT: return "Worst Fit";
    case MEM_NEXT_FIT: return "Next Fit";
    case MEM_BUDDY: return "Buddy";
    case MEM_BEST_FIT: return "Best Fit";
    case MEM_NONE: break;
    }
    return "None";
}

/* ------------------------------------------------------------------ */
/*                 Contiguous policies (Best/Worst/Next)               */
/* ------------------------------------------------------------------ */

static void remove_hole(MemoryManager *m, int index)
{
    memmove(&m->holes[index], &m->holes[index + 1],
            (size_t)(m->holeCount - index - 1) * sizeof(Hole));
    m->holeCount--;
}

static void insert_hole(MemoryManager *m, int index, int start, int size)
{
    memmove(&m->holes[index + 1], &m->holes[index],
            (size_t)(m->holeCount - index) * sizeof(Hole));
    m->holes[index].start = start;
    m->holes[index].size = size;
    m->holeCount++;
}

/* Best Fit: smallest hole that fits; on a tie the lowest address.
 * Holes are scanned in address order and only a strictly smaller hole
 * replaces the current choice, so ties keep the lower address. */
static int choose_best_fit(const MemoryManager *m, int memsize)
{
    int chosen = -1;
    for (int i = 0; i < m->holeCount; i++)
        if (m->holes[i].size >= memsize &&
            (chosen == -1 || m->holes[i].size < m->holes[chosen].size))
            chosen = i;
    return chosen;
}

/* Worst Fit: largest hole that fits; on a tie the lowest address. */
static int choose_worst_fit(const MemoryManager *m, int memsize)
{
    int chosen = -1;
    for (int i = 0; i < m->holeCount; i++)
        if (m->holes[i].size >= memsize &&
            (chosen == -1 || m->holes[i].size > m->holes[chosen].size))
            chosen = i;
    return chosen;
}

/* Next Fit: first fitting hole among the holes that start at or after
 * nextFitStart (in address order), then, after wrapping around, among the
 * holes that start before it. A hole that contains nextFitStart but starts
 * before it is therefore only examined after the wrap, with its full size. */
static int choose_next_fit(const MemoryManager *m, int memsize)
{
    int first = 0; /* index of the first hole starting at or after the pointer */
    while (first < m->holeCount && m->holes[first].start < m->nextFitStart)
        first++;
    for (int i = first; i < m->holeCount; i++)   /* before the wrap  */
        if (m->holes[i].size >= memsize)
            return i;
    for (int i = 0; i < first; i++)              /* after the wrap   */
        if (m->holes[i].size >= memsize)
            return i;
    return -1;
}

static int contiguous_allocate(MemoryManager *m, int memsize, int *start)
{
    int index;
    if (m->policy == MEM_BEST_FIT)
        index = choose_best_fit(m, memsize);
    else if (m->policy == MEM_WORST_FIT)
        index = choose_worst_fit(m, memsize);
    else
        index = choose_next_fit(m, memsize);
    if (index == -1)
        return 0; /* no hole is large enough */

    /* Take memsize bytes from the low end of the hole; the rest stays free. */
    Hole *hole = &m->holes[index];
    *start = hole->start;
    hole->start += memsize;
    hole->size -= memsize;
    if (hole->size == 0)
        remove_hole(m, index);

    if (m->policy == MEM_NEXT_FIT) /* only a success moves the pointer */
        m->nextFitStart = (*start + memsize) % MEMORY_SIZE;
    return 1;
}

/* Puts [start, start+size) back and merges it with touching holes. */
static void contiguous_free(MemoryManager *m, int start, int size)
{
    int index = 0; /* position that keeps the holes sorted by address */
    while (index < m->holeCount && m->holes[index].start < start)
        index++;

    int mergesLeft = index > 0 &&
                     m->holes[index - 1].start + m->holes[index - 1].size == start;
    int mergesRight = index < m->holeCount && start + size == m->holes[index].start;

    if (mergesLeft && mergesRight) {
        m->holes[index - 1].size += size + m->holes[index].size;
        remove_hole(m, index);
    } else if (mergesLeft) {
        m->holes[index - 1].size += size;
    } else if (mergesRight) {
        m->holes[index].start = start;
        m->holes[index].size += size;
    } else {
        insert_hole(m, index, start, size);
    }
}

/* ------------------------------------------------------------------ */
/*                              Buddy                                  */
/* ------------------------------------------------------------------ */

int buddy_block_size(int size)
{
    int block = 1;
    while (block < size)
        block <<= 1;
    return block;
}

static int order_of(int blockSize)
{
    int order = 0;
    while ((1 << order) < blockSize)
        order++;
    return order;
}

static void buddy_mark_free(MemoryManager *m, int address, int order)
{
    m->freeOrderAt[address] = (signed char)order;
    m->freeCount[order]++;
}

static void buddy_unmark_free(MemoryManager *m, int address, int order)
{
    m->freeOrderAt[address] = -1;
    m->freeCount[order]--;
}

/* Lowest-address free block of exactly this order, or -1. Free blocks of
 * order k start at multiples of 2^k, so only those addresses are checked. */
static int buddy_lowest_free(const MemoryManager *m, int order)
{
    if (m->freeCount[order] == 0)
        return -1;
    for (int address = 0; address < MEMORY_SIZE; address += 1 << order)
        if (m->freeOrderAt[address] == order)
            return address;
    return -1;
}

static int buddy_allocate(MemoryManager *m, int memsize, int *start, int *blockSize)
{
    int needed = order_of(buddy_block_size(memsize));

    /* Smallest free block that is large enough; lowest address among those. */
    int order = needed, address = -1;
    while (order < BUDDY_ORDERS && (address = buddy_lowest_free(m, order)) == -1)
        order++;
    if (address == -1)
        return 0;

    buddy_unmark_free(m, address, order);
    /* Split in halves: keep the lower half, give the upper half back. */
    while (order > needed) {
        order--;
        buddy_mark_free(m, address + (1 << order), order);
    }
    *start = address;
    *blockSize = 1 << needed;
    return 1;
}

static void buddy_free(MemoryManager *m, int start, int blockSize)
{
    int address = start, order = order_of(blockSize);
    /* Merge only with the buddy (address XOR size), only if it is free and
     * of the same size; repeat with the merged block. */
    while (order < BUDDY_ORDERS - 1) {
        int buddy = address ^ (1 << order);
        if (m->freeOrderAt[buddy] != order)
            break;
        buddy_unmark_free(m, buddy, order);
        if (buddy < address)
            address = buddy;
        order++;
    }
    buddy_mark_free(m, address, order);
}

/* ------------------------------------------------------------------ */
/*                            Public API                               */
/* ------------------------------------------------------------------ */

void memory_init(MemoryManager *m, MemoryPolicy policy)
{
    memset(m, 0, sizeof *m);
    m->policy = policy;
    m->holes[0].start = 0;
    m->holes[0].size = MEMORY_SIZE;
    m->holeCount = 1;
    m->nextFitStart = 0;
    memset(m->freeOrderAt, -1, sizeof m->freeOrderAt);
    buddy_mark_free(m, 0, BUDDY_ORDERS - 1);
}

int memory_allocate(MemoryManager *m, int memsize, int *start, int *blockSize)
{
    if (memsize < MIN_PROCESS_MEMORY || memsize > MEMORY_SIZE)
        return 0;
    if (m->policy == MEM_BUDDY)
        return buddy_allocate(m, memsize, start, blockSize);
    if (!contiguous_allocate(m, memsize, start))
        return 0;
    *blockSize = memsize;
    return 1;
}

void memory_free(MemoryManager *m, int start, int blockSize)
{
    if (m->policy == MEM_BUDDY)
        buddy_free(m, start, blockSize);
    else
        contiguous_free(m, start, blockSize);
}

int memory_free_bytes(const MemoryManager *m)
{
    int total = 0;
    if (m->policy == MEM_BUDDY) {
        for (int k = 0; k < BUDDY_ORDERS; k++)
            total += m->freeCount[k] << k;
    } else {
        for (int i = 0; i < m->holeCount; i++)
            total += m->holes[i].size;
    }
    return total;
}

int memory_largest_free_block(const MemoryManager *m)
{
    if (m->policy == MEM_BUDDY) {
        for (int k = BUDDY_ORDERS - 1; k >= 0; k--)
            if (m->freeCount[k] > 0)
                return 1 << k;
        return 0;
    }
    int largest = 0;
    for (int i = 0; i < m->holeCount; i++)
        if (m->holes[i].size > largest)
            largest = m->holes[i].size;
    return largest;
}

int memory_is_all_free(const MemoryManager *m)
{
    if (m->policy == MEM_BUDDY)
        return m->freeCount[BUDDY_ORDERS - 1] == 1;
    return m->holeCount == 1 && m->holes[0].start == 0 && m->holes[0].size == MEMORY_SIZE;
}
