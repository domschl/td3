#include "core/td3_mem.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TD3_MEM_MAGIC 0x5444334D554D454DULL
#define TD3_DEFAULT_CHUNK_SIZE (64u * 1024u)

typedef struct td3_alloc_header {
    uint64_t magic;
    size_t size;
} td3_alloc_header;

static _Atomic size_t g_live_allocs = 0;
static _Atomic size_t g_live_bytes = 0;

static void td3_mem_panic(const char *msg) {
    fprintf(stderr, "td3_mem fatal: %s\n", msg);
    abort();
}

static td3_alloc_header *td3_header_from_ptr(void *ptr) {
    td3_alloc_header *hdr = ((td3_alloc_header *)ptr) - 1;
    if (hdr->magic != TD3_MEM_MAGIC) {
        td3_mem_panic("invalid pointer, double-free, or header corruption");
    }
    return hdr;
}

void *td3_alloc(size_t size) {
    if (size > SIZE_MAX - sizeof(td3_alloc_header)) {
        td3_mem_panic("allocation size overflow");
    }
    size_t total = sizeof(td3_alloc_header) + size;
    td3_alloc_header *hdr = (td3_alloc_header *)malloc(total);
    if (!hdr) {
        td3_mem_panic("out of memory");
    }
    hdr->magic = TD3_MEM_MAGIC;
    hdr->size = size;
    atomic_fetch_add_explicit(&g_live_allocs, 1u, memory_order_relaxed);
    atomic_fetch_add_explicit(&g_live_bytes, size, memory_order_relaxed);
    return (void *)(hdr + 1);
}

void *td3_calloc(size_t count, size_t elem_size) {
    if (elem_size != 0 && count > SIZE_MAX / elem_size) {
        td3_mem_panic("calloc size overflow");
    }
    size_t size = count * elem_size;
    void *ptr = td3_alloc(size);
    if (size > 0) {
        memset(ptr, 0, size);
    }
    return ptr;
}

void *td3_try_alloc(size_t size) {
    if (size > SIZE_MAX - sizeof(td3_alloc_header)) {
        return NULL;
    }
    size_t total = sizeof(td3_alloc_header) + size;
    td3_alloc_header *hdr = (td3_alloc_header *)malloc(total);
    if (!hdr) {
        return NULL;
    }
    hdr->magic = TD3_MEM_MAGIC;
    hdr->size = size;
    atomic_fetch_add_explicit(&g_live_allocs, 1u, memory_order_relaxed);
    atomic_fetch_add_explicit(&g_live_bytes, size, memory_order_relaxed);
    return (void *)(hdr + 1);
}

void *td3_try_calloc(size_t count, size_t elem_size) {
    if (elem_size != 0 && count > SIZE_MAX / elem_size) {
        return NULL;
    }
    size_t size = count * elem_size;
    void *ptr = td3_try_alloc(size);
    if (ptr && size > 0) {
        memset(ptr, 0, size);
    }
    return ptr;
}

void *td3_realloc(void *ptr, size_t new_size) {
    if (!ptr) {
        return td3_alloc(new_size);
    }
    if (new_size == 0) {
        td3_free(ptr);
        return NULL;
    }
    if (new_size > SIZE_MAX - sizeof(td3_alloc_header)) {
        td3_mem_panic("realloc size overflow");
    }
    td3_alloc_header *old_hdr = td3_header_from_ptr(ptr);
    size_t old_size = old_hdr->size;
    size_t total = sizeof(td3_alloc_header) + new_size;
    td3_alloc_header *new_hdr = (td3_alloc_header *)realloc(old_hdr, total);
    if (!new_hdr) {
        td3_mem_panic("out of memory in realloc");
    }
    new_hdr->magic = TD3_MEM_MAGIC;
    new_hdr->size = new_size;
    if (new_size >= old_size) {
        atomic_fetch_add_explicit(&g_live_bytes, new_size - old_size, memory_order_relaxed);
    } else {
        atomic_fetch_sub_explicit(&g_live_bytes, old_size - new_size, memory_order_relaxed);
    }
    return (void *)(new_hdr + 1);
}

void td3_free(void *ptr) {
    if (!ptr) {
        return;
    }
    td3_alloc_header *hdr = td3_header_from_ptr(ptr);
    hdr->magic = 0;
    atomic_fetch_sub_explicit(&g_live_allocs, 1u, memory_order_relaxed);
    atomic_fetch_sub_explicit(&g_live_bytes, hdr->size, memory_order_relaxed);
    free(hdr);
}

size_t td3_mem_live_allocs(void) {
    return atomic_load_explicit(&g_live_allocs, memory_order_relaxed);
}

size_t td3_mem_live_bytes(void) {
    return atomic_load_explicit(&g_live_bytes, memory_order_relaxed);
}

static size_t align_up(size_t value, size_t align) {
    if (align == 0) {
        align = 1;
    }
    size_t mask = align - 1u;
    if (value > SIZE_MAX - mask) {
        td3_mem_panic("arena alignment overflow");
    }
    return (value + mask) & ~mask;
}

static td3_arena_chunk *arena_new_chunk(size_t cap) {
    if (cap > SIZE_MAX - sizeof(td3_arena_chunk)) {
        td3_mem_panic("arena chunk size overflow");
    }
    td3_arena_chunk *chunk = (td3_arena_chunk *)td3_alloc(sizeof(td3_arena_chunk) + cap);
    chunk->next = NULL;
    chunk->cap = cap;
    chunk->used = 0;
    return chunk;
}

void td3_arena_init(td3_arena *arena, size_t default_chunk_size) {
    arena->head = NULL;
    arena->current = NULL;
    arena->default_chunk_size = default_chunk_size > 0 ? default_chunk_size : TD3_DEFAULT_CHUNK_SIZE;
    arena->total_allocated = 0;
}

void *td3_arena_alloc(td3_arena *arena, size_t size, size_t align) {
    if (align == 0) {
        align = sizeof(void *);
    }
    if ((align & (align - 1u)) != 0) {
        td3_mem_panic("arena alignment must be a power of two");
    }

    if (arena->current) {
        uintptr_t base = (uintptr_t)(arena->current->data + arena->current->used);
        uintptr_t aligned = (uintptr_t)align_up((size_t)base, align);
        size_t pad = (size_t)(aligned - base);
        if (pad <= arena->current->cap - arena->current->used &&
            size <= arena->current->cap - arena->current->used - pad) {
            void *out = arena->current->data + arena->current->used + pad;
            arena->current->used += pad + size;
            return out;
        }
    }

    /* Try reusing an existing subsequent chunk before allocating */
    if (arena->current && arena->current->next) {
        td3_arena_chunk *next = arena->current->next;
        while (next) {
            uintptr_t base = (uintptr_t)next->data;
            uintptr_t aligned = (uintptr_t)align_up((size_t)base, align);
            size_t pad = (size_t)(aligned - base);
            if (pad <= next->cap && size <= next->cap - pad) {
                arena->current = next;
                next->used = pad + size;
                return next->data + pad;
            }
            next = next->next;
        }
    }

    size_t needed = size + align;
    size_t chunk_cap = arena->default_chunk_size;
    if (needed > chunk_cap) {
        chunk_cap = needed;
    }

    td3_arena_chunk *chunk = arena_new_chunk(chunk_cap);
    if (!arena->head) {
        arena->head = chunk;
    } else {
        td3_arena_chunk *tail = arena->current ? arena->current : arena->head;
        while (tail->next) {
            tail = tail->next;
        }
        tail->next = chunk;
    }
    arena->current = chunk;
    arena->total_allocated += chunk_cap;

    uintptr_t base = (uintptr_t)chunk->data;
    uintptr_t aligned = (uintptr_t)align_up((size_t)base, align);
    size_t pad = (size_t)(aligned - base);
    chunk->used = pad + size;
    return chunk->data + pad;
}

td3_arena_mark td3_arena_get_mark(const td3_arena *arena) {
    td3_arena_mark mark;
    mark.chunk = arena->current;
    mark.used = arena->current ? arena->current->used : 0;
    return mark;
}

void td3_arena_rewind(td3_arena *arena, td3_arena_mark mark) {
    if (!mark.chunk) {
        td3_arena_reset(arena);
        return;
    }
#ifndef NDEBUG
    if (mark.chunk->used > mark.used) {
        memset(mark.chunk->data + mark.used, 0xDD, mark.chunk->used - mark.used);
    }
    for (td3_arena_chunk *c = mark.chunk->next; c; c = c->next) {
        if (c->used > 0) {
            memset(c->data, 0xDD, c->used);
        }
        c->used = 0;
    }
#else
    for (td3_arena_chunk *c = mark.chunk->next; c; c = c->next) {
        c->used = 0;
    }
#endif
    mark.chunk->used = mark.used;
    arena->current = mark.chunk;
}

void td3_arena_reset(td3_arena *arena) {
    for (td3_arena_chunk *c = arena->head; c; c = c->next) {
#ifndef NDEBUG
        if (c->used > 0) {
            memset(c->data, 0xDD, c->used);
        }
#endif
        c->used = 0;
    }
    arena->current = arena->head;
}

void td3_arena_destroy(td3_arena *arena) {
    td3_arena_chunk *c = arena->head;
    while (c) {
        td3_arena_chunk *next = c->next;
        td3_free(c);
        c = next;
    }
    arena->head = NULL;
    arena->current = NULL;
    arena->total_allocated = 0;
}
