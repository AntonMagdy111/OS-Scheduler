/*
 * memory.c
 * Phase 2 memory policies: Best Fit, Worst Fit, Next Fit and Buddy.
 */
#include <stdlib.h>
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

/* ------------------------------------------------------------------ */
/*                  Bonus: compaction (moves few bytes)                */
/* ------------------------------------------------------------------ */

int memory_needed_bytes(const MemoryManager *m, int memsize)
{
    return m->policy == MEM_BUDDY ? buddy_block_size(memsize) : memsize;
}

int memory_fits_after_free(const MemoryManager *m, int start, int size, int memsize)
{
    MemoryManager trial = *m; /* ~5 KB copy; the real manager is untouched */
    int s, b;
    memory_free(&trial, start, size);
    return memory_allocate(&trial, memsize, &s, &b);
}

/* An allocated block in address order; `owner` indexes the caller's array. */
typedef struct {
    int owner;
    int start;
    int size;
} Slot;

static int slot_by_start(const void *a, const void *b)
{
    return ((const Slot *)a)->start - ((const Slot *)b)->start;
}

/* Bytes moved by a plan: the blocks whose address changes. */
static int plan_cost(const Slot *slots, const int *plan, int n)
{
    int cost = 0;
    for (int k = 0; k < n; k++)
        if (plan[k] != slots[k].start)
            cost += slots[k].size;
    return cost;
}

/*
 * Window plan "evacuate": the blocks first..last leave the window and are put
 * into holes outside it (largest block first, each into the smallest outside
 * hole that holds it, lowest address on a tie). The whole window, with its
 * gaps, becomes one hole. Returns 1 if every block found a place.
 */
static int plan_evacuate(const Slot *slots, int n, int first, int last, int *plan)
{
    int holeStart[MEMORY_SIZE + 1], holeFree[MEMORY_SIZE + 1], holes = 0;
    for (int g = 0; g <= n; g++) { /* gap g lies before slot g (gap n after the last) */
        if (g >= first && g <= last + 1)
            continue; /* this gap is part of the window */
        int from = g == 0 ? 0 : slots[g - 1].start + slots[g - 1].size;
        int to = g == n ? MEMORY_SIZE : slots[g].start;
        if (to > from) {
            holeStart[holes] = from;
            holeFree[holes++] = to - from;
        }
    }
    for (int k = 0; k < n; k++)
        plan[k] = slots[k].start;

    int placed[MEMORY_SIZE] = {0};
    for (int round = first; round <= last; round++) {
        int pick = -1; /* largest unplaced block, lowest address on a tie */
        for (int k = first; k <= last; k++)
            if (!placed[k - first] && (pick == -1 || slots[k].size > slots[pick].size))
                pick = k;
        int target = -1;
        for (int h = 0; h < holes; h++)
            if (holeFree[h] >= slots[pick].size &&
                (target == -1 || holeFree[h] < holeFree[target]))
                target = h;
        if (target == -1)
            return 0;
        plan[pick] = holeStart[target];
        holeStart[target] += slots[pick].size;
        holeFree[target] -= slots[pick].size;
        placed[pick - first] = 1;
    }
    return 1;
}

static void rebuild_holes(MemoryManager *m, Slot *slots, int n)
{
    qsort(slots, (size_t)n, sizeof(Slot), slot_by_start);
    m->holeCount = 0;
    int end = 0;
    for (int k = 0; k < n; k++) {
        if (slots[k].start > end) {
            m->holes[m->holeCount].start = end;
            m->holes[m->holeCount++].size = slots[k].start - end;
        }
        end = slots[k].start + slots[k].size;
    }
    if (end < MEMORY_SIZE) {
        m->holes[m->holeCount].start = end;
        m->holes[m->holeCount++].size = MEMORY_SIZE - end;
    }
}

/*
 * Contiguous policies. Memory looks like  gap0 B0 gap1 B1 ... B(n-1) gapN.
 * For every run of neighbouring blocks Bi..Bj two plans are tried; each
 * turns the run (with its gaps) into one hole:
 *   slide   : Bi..Bj move down against B(i-1); the gaps collect after Bj
 *             (a block with no gap before it does not move)
 *   evacuate: Bi..Bj move into holes outside the run; the whole run
 *             (blocks and gaps) becomes the hole
 * The plan with the fewest moved bytes wins (first found on a tie).
 * Sliding up instead of down is never cheaper: if sliding Bi..Bj up moves
 * Bi..Bk, sliding Bi..Bk down makes the same hole and moves no more bytes.
 * Full compaction is "slide" over all blocks, so a plan always exists
 * when enough bytes are free.
 */
static int contiguous_compact(MemoryManager *m, MemBlock *blocks, int n, int memsize, int full)
{
    Slot *slots = malloc((size_t)(n > 0 ? n : 1) * sizeof(Slot));
    int *plan = malloc((size_t)(n > 0 ? n : 1) * sizeof(int));
    int *best = malloc((size_t)(n > 0 ? n : 1) * sizeof(int));
    int gap[MEMORY_SIZE + 2];
    if (!slots || !plan || !best) {
        free(slots); free(plan); free(best);
        return -1;
    }
    for (int k = 0; k < n; k++) {
        slots[k].owner = k;
        slots[k].start = blocks[k].start;
        slots[k].size = blocks[k].size;
    }
    qsort(slots, (size_t)n, sizeof(Slot), slot_by_start);
    for (int g = 0; g <= n; g++) {
        int from = g == 0 ? 0 : slots[g - 1].start + slots[g - 1].size;
        int to = g == n ? MEMORY_SIZE : slots[g].start;
        gap[g] = to - from;
    }

    int bestCost = -1;
    if (full) { /* comparison mode: every block slides down to address 0 */
        int at = 0;
        for (int k = 0; k < n; k++) { best[k] = at; at += slots[k].size; }
        bestCost = plan_cost(slots, best, n);
    }
    for (int i = 0; i < n && !full; i++) {
        int gaps = gap[i], sizes = 0;
        for (int j = i; j < n; j++) {
            gaps += gap[j + 1];
            sizes += slots[j].size;
            if (gaps + sizes < memsize)
                continue; /* even an empty run would be too small */

            if (gaps >= memsize) { /* slide */
                for (int k = 0; k < n; k++) plan[k] = slots[k].start;
                int at = i == 0 ? 0 : slots[i - 1].start + slots[i - 1].size;
                for (int k = i; k <= j; k++) { plan[k] = at; at += slots[k].size; }
                int cost = plan_cost(slots, plan, n);
                if (bestCost < 0 || cost < bestCost) { bestCost = cost; memcpy(best, plan, n * sizeof(int)); }
            }
            if (plan_evacuate(slots, n, i, j, plan)) {
                int cost = plan_cost(slots, plan, n);
                if (bestCost < 0 || cost < bestCost) { bestCost = cost; memcpy(best, plan, n * sizeof(int)); }
            }
            /* Once the gaps alone are enough, a longer run only moves more
             * bytes, so this is the best run that starts at block i. */
            if (gaps >= memsize)
                break;
        }
    }

    if (bestCost >= 0) {
        for (int k = 0; k < n; k++) {
            blocks[slots[k].owner].newStart = best[k];
            slots[k].start = best[k];
        }
        rebuild_holes(m, slots, n);
    }
    free(slots); free(plan); free(best);
    return bestCost;
}

/* Buddy: rebuilds the free lists for "blocks packed at the bottom, the rest free". */
static void buddy_free_range(MemoryManager *m, int from)
{
    while (from < MEMORY_SIZE) {
        int order = BUDDY_ORDERS - 1;
        while ((from & ((1 << order) - 1)) != 0 || from + (1 << order) > MEMORY_SIZE)
            order--;
        buddy_mark_free(m, from, order);
        from += 1 << order;
    }
}

/*
 * Buddy. The request needs one free block of size 2^k. Every aligned window
 * of that size is tried: its allocated blocks are moved into free blocks
 * outside the window (largest first, normal buddy placement), then the empty
 * window is freed and merges with its buddy. The window that moves the
 * fewest bytes wins (lowest address on a tie).
 * If no window works, all blocks are packed from address 0 in decreasing
 * size; each then starts at a multiple of its size, so the buddy rules hold.
 */
static int buddy_compact(MemoryManager *m, MemBlock *blocks, int n, int memsize, int full)
{
    int need = buddy_block_size(memsize);
    if (memory_free_bytes(m) < need)
        return -1;

    int *order = malloc((size_t)(n > 0 ? n : 1) * sizeof(int)); /* largest first */
    int *dest = malloc((size_t)(n > 0 ? n : 1) * sizeof(int));
    int *bestDest = malloc((size_t)(n > 0 ? n : 1) * sizeof(int));
    MemoryManager *trial = malloc(sizeof(MemoryManager));
    MemoryManager *bestManager = malloc(sizeof(MemoryManager));
    if (!order || !dest || !bestDest || !trial || !bestManager) {
        free(order); free(dest); free(bestDest); free(trial); free(bestManager);
        return -1;
    }
    for (int k = 0; k < n; k++)
        order[k] = k;
    for (int a = 1; a < n; a++) { /* insertion sort: size desc, start asc */
        int key = order[a], b = a - 1;
        while (b >= 0 && (blocks[order[b]].size < blocks[key].size ||
                          (blocks[order[b]].size == blocks[key].size &&
                           blocks[order[b]].start > blocks[key].start))) {
            order[b + 1] = order[b];
            b--;
        }
        order[b + 1] = key;
    }

    int bestCost = -1;
    for (int w = 0; !full && w + need <= MEMORY_SIZE; w += need) {
        int cost = 0, usable = 1;
        for (int k = 0; k < n && usable; k++) {
            int s = blocks[k].start, e = s + blocks[k].size;
            if (s < w + need && e > w) {
                if (s < w || e > w + need)
                    usable = 0; /* a bigger block covers the window */
                else
                    cost += blocks[k].size;
            }
        }
        if (!usable || (bestCost >= 0 && cost >= bestCost))
            continue;

        *trial = *m;
        for (int a = w; a < w + need; a++) /* the window's free pieces are reserved */
            if (trial->freeOrderAt[a] >= 0)
                buddy_unmark_free(trial, a, trial->freeOrderAt[a]);
        for (int k = 0; k < n; k++)
            dest[k] = blocks[k].start;
        for (int r = 0; r < n && usable; r++) {
            int k = order[r];
            if (blocks[k].start < w || blocks[k].start >= w + need)
                continue;
            int s, size;
            if (!buddy_allocate(trial, blocks[k].size, &s, &size))
                usable = 0;
            else
                dest[k] = s;
        }
        if (!usable)
            continue;
        buddy_free(trial, w, need); /* the empty window, merged with free buddies */
        bestCost = cost;
        *bestManager = *trial;
        memcpy(bestDest, dest, n * sizeof(int));
    }

    if (bestCost < 0) { /* full repack */
        memcpy(bestManager, m, sizeof *m);
        memset(bestManager->freeOrderAt, -1, sizeof bestManager->freeOrderAt);
        memset(bestManager->freeCount, 0, sizeof bestManager->freeCount);
        int at = 0;
        bestCost = 0;
        for (int r = 0; r < n; r++) {
            int k = order[r];
            bestDest[k] = at;
            if (at != blocks[k].start)
                bestCost += blocks[k].size;
            at += blocks[k].size;
        }
        buddy_free_range(bestManager, at);
    }

    *m = *bestManager;
    for (int k = 0; k < n; k++)
        blocks[k].newStart = bestDest[k];
    free(order); free(dest); free(bestDest); free(trial); free(bestManager);
    return bestCost;
}

int memory_compact(MemoryManager *m, MemBlock *blocks, int count, int memsize, int full)
{
    if (memory_free_bytes(m) < memory_needed_bytes(m, memsize))
        return -1;
    if (m->policy == MEM_BUDDY)
        return buddy_compact(m, blocks, count, memsize, full);
    return contiguous_compact(m, blocks, count, memsize, full);
}
