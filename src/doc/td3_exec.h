#ifndef TD3_EXEC_H
#define TD3_EXEC_H

#include "core/td3_config.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TD3_RESULT_START_SENTINEL "<!-- td3:result -->"
#define TD3_RESULT_END_SENTINEL   "<!-- /td3:result -->"

typedef enum td3_exec_format {
    TD3_EXEC_FMT_TEXT = 0,
    TD3_EXEC_FMT_MARKDOWN = 1,
    TD3_EXEC_FMT_LATEX = 2
} td3_exec_format;

typedef struct td3_fence_exec_opts {
    char lang[32];
    bool runnable;       /* :run or :autorun present */
    bool autorun;        /* :autorun present */
    bool force_hide;     /* :hide present */
    bool force_show;     /* :show present */
    bool force_save;     /* :save present */
    bool force_volatile; /* :volatile present */
    td3_exec_format format;
} td3_fence_exec_opts;

typedef struct td3_exec_result {
    bool ok;
    bool timed_out;
    int exit_code;
    char *output;
    size_t output_len;
} td3_exec_result;

bool td3_exec_parse_fence_info(const char *info, size_t info_len, td3_fence_exec_opts *out);
bool td3_exec_should_autorun(
    const td3_config *cfg,
    bool corpus_allow_autorun,
    const td3_fence_exec_opts *opts
);
bool td3_exec_is_volatile(
    const td3_config *cfg,
    const td3_fence_exec_opts *opts
);

bool td3_exec_run_block(
    const td3_exec_runner *runner,
    const char *code,
    size_t code_len,
    const char *doc_path,
    const char *doc_dir,
    uint32_t timeout_sec,
    size_t max_output_bytes,
    td3_exec_result *out
);
void td3_exec_result_destroy(td3_exec_result *res);

/* Formats raw output inside <!-- td3:result --> ... <!-- /td3:result --> and splices
   immediately after `fence_byte_end` in `src` (replacing any existing sentinel block
   following `fence_byte_end`). Returns newly td3_alloc()'d buffer. */
char *td3_exec_splice_result(
    const char *src,
    size_t src_len,
    size_t fence_byte_end,
    td3_exec_format fmt,
    const char *output,
    size_t output_len,
    size_t *out_len
);

#endif /* TD3_EXEC_H */
