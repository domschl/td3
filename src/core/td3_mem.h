#ifndef TD3_MEM_H
#define TD3_MEM_H

#include <stddef.h>
#include <stdint.h>

/* Tracked heap allocator with magic canary checks */
void *td3_alloc(size_t size);
void *td3_calloc(size_t count, size_t elem_size);
void *td3_try_alloc(size_t size);
void *td3_try_calloc(size_t count, size_t elem_size);
void *td3_realloc(void *ptr, size_t new_size);
void  td3_free(void *ptr);

size_t td3_mem_live_allocs(void);
size_t td3_mem_live_bytes(void);

/* Bump / arena allocator for fast per-frame and per-block allocations */
typedef struct td3_arena_chunk {
    struct td3_arena_chunk *next;
    size_t cap;
    size_t used;
    unsigned char data[];
} td3_arena_chunk;

typedef struct td3_arena {
    td3_arena_chunk *head;
    td3_arena_chunk *current;
    size_t default_chunk_size;
    size_t total_allocated;
} td3_arena;

typedef struct td3_arena_mark {
    td3_arena_chunk *chunk;
    size_t used;
} td3_arena_mark;

void td3_arena_init(td3_arena *arena, size_t default_chunk_size);
void *td3_arena_alloc(td3_arena *arena, size_t size, size_t align);
td3_arena_mark td3_arena_get_mark(const td3_arena *arena);
void td3_arena_rewind(td3_arena *arena, td3_arena_mark mark);
void td3_arena_reset(td3_arena *arena);
void td3_arena_destroy(td3_arena *arena);

#endif /* TD3_MEM_H */
