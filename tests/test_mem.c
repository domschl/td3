#include "core/td3_mem.h"
#include "test_common.h"

#include <stdint.h>
#include <string.h>

static void test_tracked_heap(void) {
    TD3_ASSERT_EQ(td3_mem_live_allocs(), 0);
    TD3_ASSERT_EQ(td3_mem_live_bytes(), 0);

    int *p = (int *)td3_alloc(10 * sizeof(int));
    TD3_ASSERT(p != NULL);
    TD3_ASSERT_EQ(td3_mem_live_allocs(), 1);
    TD3_ASSERT_EQ(td3_mem_live_bytes(), 10 * sizeof(int));
    for (int i = 0; i < 10; ++i) p[i] = i * 3;

    p = (int *)td3_realloc(p, 20 * sizeof(int));
    TD3_ASSERT(p != NULL);
    TD3_ASSERT_EQ(td3_mem_live_allocs(), 1);
    TD3_ASSERT_EQ(td3_mem_live_bytes(), 20 * sizeof(int));
    for (int i = 0; i < 10; ++i) TD3_ASSERT_EQ(p[i], i * 3);

    void *z = td3_calloc(16, sizeof(uint32_t));
    TD3_ASSERT(z != NULL);
    TD3_ASSERT_EQ(td3_mem_live_allocs(), 2);
    for (size_t i = 0; i < 16; ++i) TD3_ASSERT_EQ(((uint32_t *)z)[i], 0);

    td3_free(z);
    td3_free(p);
    TD3_ASSERT_EQ(td3_mem_live_allocs(), 0);
    TD3_ASSERT_EQ(td3_mem_live_bytes(), 0);
}

static void test_arena(void) {
    td3_arena arena;
    td3_arena_init(&arena, 256);

    void *a = td3_arena_alloc(&arena, 13, 8);
    void *b = td3_arena_alloc(&arena, 32, 16);
    TD3_ASSERT(((uintptr_t)a % 8u) == 0);
    TD3_ASSERT(((uintptr_t)b % 16u) == 0);

    td3_arena_mark mark = td3_arena_get_mark(&arena);
    unsigned char *c = (unsigned char *)td3_arena_alloc(&arena, 512, 8); /* forces new chunk */
    memset(c, 0xAB, 512);
    TD3_ASSERT(c[0] == 0xAB && c[511] == 0xAB);

    td3_arena_rewind(&arena, mark);
    unsigned char *d = (unsigned char *)td3_arena_alloc(&arena, 16, 8);
    memset(d, 0x42, 16);
    TD3_ASSERT(d[0] == 0x42);

    td3_arena_reset(&arena);
#ifndef NDEBUG
    TD3_ASSERT_EQ(d[0], 0xDD);
#endif

    td3_arena_destroy(&arena);
    TD3_ASSERT_EQ(td3_mem_live_allocs(), 0);
    TD3_ASSERT_EQ(td3_mem_live_bytes(), 0);
}

static void test_try_alloc(void) {
    TD3_ASSERT_EQ(td3_mem_live_allocs(), 0);
    TD3_ASSERT(td3_try_alloc(SIZE_MAX) == NULL);
    TD3_ASSERT(td3_try_calloc(SIZE_MAX, 2u) == NULL);
    TD3_ASSERT_EQ(td3_mem_live_allocs(), 0);

    void *p = td3_try_alloc(128u);
    TD3_ASSERT(p != NULL);
    memset(p, 0x5A, 128u);
    TD3_ASSERT_EQ(td3_mem_live_allocs(), 1);
    td3_free(p);

    uint32_t *z = (uint32_t *)td3_try_calloc(8u, sizeof(uint32_t));
    TD3_ASSERT(z != NULL);
    TD3_ASSERT_EQ(z[7], 0u);
    td3_free(z);
    TD3_ASSERT_EQ(td3_mem_live_allocs(), 0);
    TD3_ASSERT_EQ(td3_mem_live_bytes(), 0);
}

int main(void) {
    test_tracked_heap();
    test_try_alloc();
    test_arena();
    if (g_td3_test_failures != 0) {
        return 1;
    }
    printf("test_mem: OK\n");
    return 0;
}
