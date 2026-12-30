#ifndef TD3_CONFIG_H
#define TD3_CONFIG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TD3_CONFIG_MAX_LINK_HANDLERS 16u
#define TD3_CONFIG_MAX_EXT_COMMANDS  32u
#define TD3_CONFIG_MAX_CMD_ARGS      16u
#define TD3_CONFIG_MAX_RUNNERS       16u
#define TD3_CONFIG_MAX_CORPORA       16u
#define TD3_CONFIG_FONT_SIZE_MIN     12u
#define TD3_CONFIG_FONT_SIZE_MAX     48u

typedef struct td3_link_handler {
    char scheme[32];
    char command[256];
} td3_link_handler;

typedef struct td3_exec_runner {
    char lang[32];
    char argv[TD3_CONFIG_MAX_CMD_ARGS][256];
    size_t argc;
} td3_exec_runner;

typedef struct td3_corpus_cfg {
    char name[64];
    char dir[1024];
    bool enabled;
    size_t max_chunk_chars;
    size_t chunk_overlap;
    bool allow_auto_run;
} td3_corpus_cfg;

typedef struct td3_ext_command {
    char id[64];
    char title[128];
    char output[24]; /* "none", "toast", "panel", "reload_doc" */
    char argv[TD3_CONFIG_MAX_CMD_ARGS][256];
    size_t argc;
} td3_ext_command;

typedef struct td3_config {
    char config_path[1024];

    /* [corpus] */
    char corpus_dir[1024];
    size_t max_chunk_chars;

    /* [embed] */
    char embed_host[256];
    uint16_t embed_port;
    char embed_model[128];
    bool embed_mock;

    /* [document] */
    char template_path[1024];
    bool filename_is_h1;
    bool auto_save;
    uint32_t font_size;
    char font_serif[128];
    char font_mono[128];
    bool code_header;
    char code_visibility[24]; /* "all" (default) | "hide_autorun" | "results_only" */

    /* [links] & [links.handlers] */
    bool open_external_links;
    td3_link_handler link_handlers[TD3_CONFIG_MAX_LINK_HANDLERS];
    size_t link_handler_count;

    /* [[commands]] */
    td3_ext_command ext_commands[TD3_CONFIG_MAX_EXT_COMMANDS];
    size_t ext_command_count;

    /* [exec] & [exec.runners] */
    bool exec_enabled;
    char exec_auto_run[16]; /* "never" (default) | "on_open" */
    char exec_result_mode[16]; /* "save" (default) | "volatile" */
    uint32_t exec_timeout_sec;
    size_t exec_max_output;
    td3_exec_runner exec_runners[TD3_CONFIG_MAX_RUNNERS];
    size_t exec_runner_count;

    /* [[corpora]] */
    td3_corpus_cfg corpora[TD3_CONFIG_MAX_CORPORA];
    size_t corpus_count;
} td3_config;

void td3_config_init_defaults(td3_config *cfg);
void td3_config_destroy(td3_config *cfg);

bool td3_config_expand_tilde(const char *in, char *out, size_t out_cap);
bool td3_config_parse_url(const char *url, char *out_host, size_t host_cap, uint16_t *out_port);
bool td3_config_default_path(char *out, size_t out_cap);

bool td3_config_load_str(td3_config *cfg, const char *toml, size_t len);
bool td3_config_load_file(td3_config *cfg, const char *path);

const char *td3_config_find_link_handler(const td3_config *cfg, const char *scheme);
const td3_exec_runner *td3_config_find_exec_runner(const td3_config *cfg, const char *lang);
uint32_t td3_config_clamp_font_size(uint32_t px);

bool td3_config_ensure_default_template(const char *template_path, bool filename_is_h1);

/* If `cfg->config_path` does not exist on disk, creates parent dirs and atomically writes
   a self-documenting TOML config seeded with durable fields from `cfg` (never overwriting
   an existing file, and never persisting ephemeral flags like embed_mock).
   Returns true if a new config file was created, false if it already existed or failed. */
bool td3_config_create_default_file(const td3_config *cfg);
bool td3_config_save_file(const td3_config *cfg);

#endif /* TD3_CONFIG_H */
