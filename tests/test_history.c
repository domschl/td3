#include "core/td3_history.h"
#include "core/td3_mem.h"
#include "test_common.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void test_visit_back_forward(void) {
    td3_history h;
    td3_history_init(&h);

    td3_history_visit(&h, "/a.md", 100);
    td3_history_visit(&h, "/b.md", 200);
    td3_history_visit(&h, "/c.md", 300);
    TD3_ASSERT_EQ(h.mru_count, 3u);
    TD3_ASSERT(strcmp(h.mru[0].path, "/c.md") == 0);
    TD3_ASSERT(strcmp(h.mru[2].path, "/a.md") == 0);

    const char *b1 = td3_history_back(&h);
    TD3_ASSERT(b1 && strcmp(b1, "/b.md") == 0);
    const char *b2 = td3_history_back(&h);
    TD3_ASSERT(b2 && strcmp(b2, "/a.md") == 0);
    TD3_ASSERT(td3_history_back(&h) == NULL);

    const char *f1 = td3_history_forward(&h);
    TD3_ASSERT(f1 && strcmp(f1, "/b.md") == 0);

    /* Visiting a new doc truncates forward tail */
    td3_history_visit(&h, "/d.md", 400);
    TD3_ASSERT(td3_history_forward(&h) == NULL);
    TD3_ASSERT(strcmp(h.mru[0].path, "/d.md") == 0);
    TD3_ASSERT_EQ(h.mru_count, 4u);

    /* Consecutive duplicate visit collapses cleanly */
    td3_history_visit(&h, "/d.md", 405);
    TD3_ASSERT_EQ(h.trail_count, 3u);

    /* Rename and remove */
    td3_history_rename(&h, "/b.md", "/b_renamed.md");
    TD3_ASSERT(strcmp(td3_history_back(&h), "/b_renamed.md") == 0);
    td3_history_remove(&h, "/d.md");
    TD3_ASSERT(strcmp(h.mru[0].path, "/c.md") == 0);
}

static void test_persistence_roundtrip(void) {
    char tmpl[] = "/tmp/td3_hist_XXXXXX";
    char *dir = mkdtemp(tmpl);
    TD3_ASSERT(dir != NULL);
    if (!dir) return;

    char p[512];
    snprintf(p, sizeof(p), "%s/history.tsv", dir);

    td3_history h1;
    td3_history_init(&h1);
    td3_history_visit(&h1, "/wiki/one.md", 1000);
    td3_history_visit(&h1, "/wiki/two.md", 2000);
    TD3_ASSERT(td3_history_save(&h1, p));

    td3_history h2;
    TD3_ASSERT(td3_history_load(&h2, p));
    TD3_ASSERT_EQ(h2.mru_count, 2u);
    TD3_ASSERT(strcmp(h2.mru[0].path, "/wiki/two.md") == 0);
    TD3_ASSERT(strcmp(h2.mru[1].path, "/wiki/one.md") == 0);
    TD3_ASSERT(strcmp(td3_history_back(&h2), "/wiki/two.md") == 0);

    td3_history_clear(&h2);
    TD3_ASSERT_EQ(h2.mru_count, 0u);
    TD3_ASSERT(td3_history_save(&h2, p));

    remove(p);
    rmdir(dir);
}

static void test_format_age(void) {
    char buf[32];
    td3_history_format_age(1000, 1020, buf, sizeof(buf));
    TD3_ASSERT(strcmp(buf, "just now") == 0);
    td3_history_format_age(1000, 1600, buf, sizeof(buf));
    TD3_ASSERT(strcmp(buf, "10m ago") == 0);
    td3_history_format_age(1000, 8200, buf, sizeof(buf));
    TD3_ASSERT(strcmp(buf, "2h ago") == 0);
    td3_history_format_age(1000, 1000 + 3 * 86400, buf, sizeof(buf));
    TD3_ASSERT(strcmp(buf, "3d ago") == 0);
}

int main(void) {
    test_visit_back_forward();
    test_persistence_roundtrip();
    test_format_age();
    TD3_ASSERT_EQ(td3_mem_live_allocs(), 0);
    TD3_ASSERT_EQ(td3_mem_live_bytes(), 0);
    if (g_td3_test_failures != 0) return 1;
    printf("test_history: OK\n");
    return 0;
}
