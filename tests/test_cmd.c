#include "core/td3_cmd.h"
#include "core/td3_mem.h"
#include "test_common.h"

#include <stdio.h>
#include <string.h>

int main(void) {
    /* Fuzzy match scoring hierarchy */
    TD3_ASSERT_EQ(td3_fuzzy_match("", "Anything"), 1);
    int s_exact = td3_fuzzy_match("Quantum Mechanics", "quantum mechanics");
    int s_pref  = td3_fuzzy_match("Quant", "Quantum Mechanics");
    int s_sub   = td3_fuzzy_match("Mech", "Quantum Mechanics");
    int s_seq   = td3_fuzzy_match("qtm", "Quantum Mechanics");
    int s_none  = td3_fuzzy_match("zzz", "Quantum Mechanics");
    TD3_ASSERT(s_exact > s_pref);
    TD3_ASSERT(s_pref > s_sub);
    TD3_ASSERT(s_sub > s_seq);
    TD3_ASSERT(s_seq > 0);
    TD3_ASSERT_EQ(s_none, 0);

    /* Command registry & context filtering */
    td3_cmd_registry reg;
    td3_cmd_registry_init(&reg);
    td3_cmd_registry_register_builtins(&reg);
    TD3_ASSERT(reg.count >= 10u);

    size_t idx[32];
    size_t n_none = td3_cmd_registry_filter(&reg, "rename", TD3_WHEN_ALWAYS, idx, 32u);
    TD3_ASSERT_EQ(n_none, 0u);

    size_t n_ren = td3_cmd_registry_filter(&reg, "rename",
                                           TD3_WHEN_CLOUD_MODE | TD3_WHEN_HAS_FOCUSED_DOC, idx, 32u);
    TD3_ASSERT(n_ren >= 1u);
    TD3_ASSERT(strcmp(reg.entries[idx[0]].id, "note.rename") == 0);

    size_t n_font = td3_cmd_registry_filter(&reg, "font", TD3_WHEN_ALWAYS, idx, 32u);
    TD3_ASSERT(n_font >= 3u);
    TD3_ASSERT(strncmp(reg.entries[idx[0]].id, "view.font_", 10u) == 0);
    TD3_ASSERT(strncmp(reg.entries[idx[1]].id, "view.font_", 10u) == 0);
    TD3_ASSERT(strncmp(reg.entries[idx[2]].id, "view.font_", 10u) == 0);

    /* Wikilink autocomplete extraction */
    size_t open_pos = 0, plen = 0;
    const char *pref = NULL;
    bool has_close = false;

    const char *t1 = "See [[Quan";
    TD3_ASSERT(td3_wikilink_ac_extract(t1, strlen(t1), strlen(t1), &open_pos, &pref, &plen, &has_close));
    TD3_ASSERT_EQ(open_pos, 4u);
    TD3_ASSERT_EQ(plen, 4u);
    TD3_ASSERT(memcmp(pref, "Quan", 4u) == 0);
    TD3_ASSERT(!has_close);

    const char *t2 = "See [[";
    TD3_ASSERT(td3_wikilink_ac_extract(t2, strlen(t2), strlen(t2), &open_pos, &pref, &plen, &has_close));
    TD3_ASSERT_EQ(open_pos, 4u);
    TD3_ASSERT_EQ(plen, 0u);
    TD3_ASSERT(!has_close);

    const char *t3 = "See [[Done]] next";
    TD3_ASSERT(!td3_wikilink_ac_extract(t3, strlen(t3), strlen(t3), &open_pos, &pref, &plen, &has_close));

    const char *t4 = "See [[Qu]] end";
    TD3_ASSERT(td3_wikilink_ac_extract(t4, strlen(t4), 8u, &open_pos, &pref, &plen, &has_close));
    TD3_ASSERT_EQ(open_pos, 4u);
    TD3_ASSERT_EQ(plen, 2u);
    TD3_ASSERT(has_close);

    const char *t5 = "See [[\nnew line";
    TD3_ASSERT(!td3_wikilink_ac_extract(t5, strlen(t5), strlen(t5), &open_pos, &pref, &plen, &has_close));

    /* UX Step 3 M2: Help & Settings dynamic markdown generators */
    td3_config cfg;
    td3_config_init_defaults(&cfg);
    size_t hlen = 0, slen = 0;
    char *help_md = td3_generate_help_markdown(&reg, &cfg, &hlen);
    char *set_md = td3_generate_settings_markdown(&cfg, &slen);
    TD3_ASSERT(help_md != NULL && hlen > 100u);
    TD3_ASSERT(strstr(help_md, "Keyboard Shortcuts") != NULL);
    TD3_ASSERT(strstr(help_md, "All Registered Commands") != NULL);
    TD3_ASSERT(set_md != NULL && slen > 100u);
    TD3_ASSERT(strstr(set_md, "Effective Configuration") != NULL);
    TD3_ASSERT(strstr(set_md, "font_size") != NULL);
    td3_free(help_md);
    td3_free(set_md);
    td3_config_destroy(&cfg);

    TD3_ASSERT_EQ(td3_mem_live_allocs(), 0);
    TD3_ASSERT_EQ(td3_mem_live_bytes(), 0);

    if (g_td3_test_failures != 0) return 1;
    printf("test_cmd: OK (%zu builtins)\n", reg.count);
    return 0;
}
