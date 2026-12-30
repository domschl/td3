#include "core/td3_config.h"
#include "core/td3_mem.h"
#include "doc/td3_exec.h"
#include "test_common.h"

#include <stdio.h>
#include <string.h>

int main(void) {
    /* Fence info parsing */
    td3_fence_exec_opts opts;
    TD3_ASSERT(td3_exec_parse_fence_info("python :run :format=markdown", 28u, &opts));
    TD3_ASSERT(strcmp(opts.lang, "python") == 0);
    TD3_ASSERT(opts.runnable && !opts.autorun);
    TD3_ASSERT_EQ(opts.format, TD3_EXEC_FMT_MARKDOWN);

    TD3_ASSERT(td3_exec_parse_fence_info("maxima :autorun :format=latex", 29u, &opts));
    TD3_ASSERT(strcmp(opts.lang, "maxima") == 0);
    TD3_ASSERT(opts.runnable && opts.autorun);
    TD3_ASSERT_EQ(opts.format, TD3_EXEC_FMT_LATEX);

    /* Policy gating for :autorun */
    td3_config cfg;
    td3_config_init_defaults(&cfg);
    TD3_ASSERT(!td3_exec_should_autorun(&cfg, true, &opts)); /* default auto_run="never" */
    strcpy(cfg.exec_auto_run, "on_open");
    TD3_ASSERT(!td3_exec_should_autorun(&cfg, false, &opts)); /* corpus disallows */
    TD3_ASSERT(td3_exec_should_autorun(&cfg, true, &opts));   /* both opt in */
    opts.autorun = false;
    TD3_ASSERT(!td3_exec_should_autorun(&cfg, true, &opts));  /* plain :run never autoruns */

    /* :hide, :show, :save, :volatile flags & policy */
    TD3_ASSERT(td3_exec_parse_fence_info("python :autorun :hide :volatile", 31u, &opts));
    TD3_ASSERT(opts.autorun && opts.force_hide && opts.force_volatile && !opts.force_save);
    TD3_ASSERT(td3_exec_is_volatile(&cfg, &opts));

    strcpy(cfg.exec_result_mode, "volatile");
    TD3_ASSERT(td3_exec_parse_fence_info("python :run :save", 17u, &opts));
    TD3_ASSERT(opts.force_save && !td3_exec_is_volatile(&cfg, &opts));
    TD3_ASSERT(td3_exec_parse_fence_info("python :run", 11u, &opts));
    TD3_ASSERT(td3_exec_is_volatile(&cfg, &opts));
    strcpy(cfg.exec_result_mode, "save");

    /* Result sentinel splice & replace */
    const char *doc = "```bash :run\necho hi\n```\nAfter.\n";
    size_t fence_end = strlen("```bash :run\necho hi\n```\n");
    size_t len1 = 0;
    char *s1 = td3_exec_splice_result(doc, strlen(doc), fence_end, TD3_EXEC_FMT_TEXT, "hi\n", 3u, &len1);
    TD3_ASSERT(s1 != NULL);
    TD3_ASSERT(strstr(s1, "<!-- td3:result -->") != NULL);
    TD3_ASSERT(strstr(s1, "```text\nhi\n```") != NULL);
    TD3_ASSERT(strstr(s1, "After.") != NULL);

    /* Replace existing sentinel block with latex output */
    size_t len2 = 0;
    char *s2 = td3_exec_splice_result(s1, len1, fence_end, TD3_EXEC_FMT_LATEX, "x^2\n", 4u, &len2);
    TD3_ASSERT(s2 != NULL);
    TD3_ASSERT(strstr(s2, "$$\nx^2\n$$") != NULL);
    TD3_ASSERT(strstr(s2, "```text") == NULL);
    TD3_ASSERT(strstr(s2, "After.") != NULL);
    td3_free(s1);
    td3_free(s2);

    /* Real fast bash execution */
    const td3_exec_runner *bash = td3_config_find_exec_runner(&cfg, "bash");
    TD3_ASSERT(bash != NULL);
    td3_exec_result res;
    TD3_ASSERT(td3_exec_run_block(bash, "echo hello_td3", 14u, NULL, "/tmp", 5u, 4096u, &res));
    TD3_ASSERT(res.ok && !res.timed_out && res.exit_code == 0);
    TD3_ASSERT(res.output != NULL && strstr(res.output, "hello_td3") != NULL);
    td3_exec_result_destroy(&res);

    /* Non-zero exit code */
    TD3_ASSERT(td3_exec_run_block(bash, "exit 7", 6u, NULL, "/tmp", 5u, 4096u, &res));
    TD3_ASSERT(!res.ok && !res.timed_out && res.exit_code == 7);
    td3_exec_result_destroy(&res);

    /* Timeout termination */
    TD3_ASSERT(td3_exec_run_block(bash, "sleep 5", 7u, NULL, "/tmp", 1u, 4096u, &res));
    TD3_ASSERT(!res.ok && res.timed_out);
    td3_exec_result_destroy(&res);

    td3_config_destroy(&cfg);
    TD3_ASSERT_EQ(td3_mem_live_allocs(), 0);
    TD3_ASSERT_EQ(td3_mem_live_bytes(), 0);

    if (g_td3_test_failures != 0) return 1;
    printf("test_exec: OK\n");
    return 0;
}
