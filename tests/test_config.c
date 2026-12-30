#include "core/td3_config.h"
#include "core/td3_mem.h"
#include "test_common.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char *read_all(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    rewind(f);
    char *buf = (char *)td3_alloc((size_t)sz + 1u);
    size_t got = (sz > 0) ? fread(buf, 1u, (size_t)sz, f) : 0u;
    fclose(f);
    buf[got] = '\0';
    if (out_len) *out_len = got;
    return buf;
}

int main(void) {
    td3_config cfg;
    td3_config_init_defaults(&cfg);
    TD3_ASSERT_EQ(cfg.max_chunk_chars, 1800u);
    TD3_ASSERT(strcmp(cfg.embed_host, "127.0.0.1") == 0);
    TD3_ASSERT_EQ(cfg.embed_port, 8180u);
    TD3_ASSERT(cfg.filename_is_h1 == true);
    TD3_ASSERT_EQ(cfg.font_size, 22u);
    TD3_ASSERT(cfg.open_external_links == true);

    /* URL parsing */
    char host[128];
    uint16_t port = 0;
    TD3_ASSERT(td3_config_parse_url("http://localhost:9001/v1/embeddings", host, sizeof(host), &port));
    TD3_ASSERT(strcmp(host, "localhost") == 0);
    TD3_ASSERT_EQ(port, 9001u);

    port = 8180u;
    TD3_ASSERT(td3_config_parse_url("http://127.0.0.1", host, sizeof(host), &port));
    TD3_ASSERT(strcmp(host, "127.0.0.1") == 0);
    TD3_ASSERT_EQ(port, 8180u);

    /* Tilde expansion */
    char exp[512];
    const char *home = getenv("HOME");
    TD3_ASSERT(td3_config_expand_tilde("~/Wiki", exp, sizeof(exp)));
    if (home && home[0]) {
        char expect[512];
        snprintf(expect, sizeof(expect), "%s/Wiki", home);
        TD3_ASSERT(strcmp(exp, expect) == 0);
    }

    /* Full TOML parse */
    const char *toml =
        "# Sample td3 config\n"
        "[corpus]\n"
        "dir = \"~/MyWiki\" # trailing comment\n"
        "max_chunk_chars = 2400\n"
        "\n"
        "[embed]\n"
        "url = \"http://192.168.1.5:8282\"\n"
        "model = 'CustomEmbed_Q4'\n"
        "mock = true\n"
        "\n"
        "[document]\n"
        "template = \"~/.config/td3/custom.md\"\n"
        "filename_is_h1 = false\n"
        "font_size = 99\n"
        "font_serif = \"Liberation Serif\"\n"
        "font_mono = \"JetBrains Mono\"\n"
        "\n"
        "[links]\n"
        "open_external = false\n"
        "\n"
        "[links.handlers]\n"
        "calibre = \"calibre\"\n"
        "mailto = \"xdg-email\"\n"
        "\n"
        "[[commands]]\n"
        "id = \"knrs.check_file\"\n"
        "title = \"knrs: Check Current Note\"\n"
        "exec = [\"uv\", \"run\", \"knrs\", \"check-wiki\", \"--file\", \"{{doc.path}}\"]\n"
        "output = \"panel\"\n";

    TD3_ASSERT(td3_config_load_str(&cfg, toml, strlen(toml)));
    TD3_ASSERT_EQ(cfg.max_chunk_chars, 2400u);
    TD3_ASSERT(strcmp(cfg.embed_host, "192.168.1.5") == 0);
    TD3_ASSERT_EQ(cfg.embed_port, 8282u);
    TD3_ASSERT(strcmp(cfg.embed_model, "CustomEmbed_Q4") == 0);
    TD3_ASSERT(cfg.embed_mock == true);
    TD3_ASSERT(cfg.filename_is_h1 == false);
    TD3_ASSERT_EQ(cfg.font_size, TD3_CONFIG_FONT_SIZE_MAX); /* clamped */
    TD3_ASSERT(strcmp(cfg.font_serif, "Liberation Serif") == 0);
    TD3_ASSERT(strcmp(cfg.font_mono, "JetBrains Mono") == 0);
    TD3_ASSERT(cfg.open_external_links == false);
    TD3_ASSERT_EQ(cfg.link_handler_count, 2u);
    const char *ch = td3_config_find_link_handler(&cfg, "CALIBRE");
    TD3_ASSERT(ch != NULL && strcmp(ch, "calibre") == 0);
    TD3_ASSERT_EQ(cfg.ext_command_count, 1u);
    TD3_ASSERT(strcmp(cfg.ext_commands[0].id, "knrs.check_file") == 0);
    TD3_ASSERT(strcmp(cfg.ext_commands[0].output, "panel") == 0);
    TD3_ASSERT_EQ(cfg.ext_commands[0].argc, 6u);
    TD3_ASSERT(strcmp(cfg.ext_commands[0].argv[5], "{{doc.path}}") == 0);

    /* Font size lower clamp */
    TD3_ASSERT_EQ(td3_config_clamp_font_size(4u), TD3_CONFIG_FONT_SIZE_MIN);
    TD3_ASSERT_EQ(td3_config_clamp_font_size(0u), 22u);

    /* Default template generation in temp dir (does not overwrite existing) */
    char tmpdir[] = "/tmp/td3_cfg_test_XXXXXX";
    TD3_ASSERT(mkdtemp(tmpdir) != NULL);

    char tmpl_h1[512];
    snprintf(tmpl_h1, sizeof(tmpl_h1), "%s/sub/template_h1.md", tmpdir);
    TD3_ASSERT(td3_config_ensure_default_template(tmpl_h1, true));
    size_t l1 = 0;
    char *b1 = read_all(tmpl_h1, &l1);
    TD3_ASSERT(b1 != NULL && l1 > 0);
    TD3_ASSERT(strstr(b1, "uuid: {{uuid}}") != NULL);
    TD3_ASSERT(strstr(b1, "# {{title}}") == NULL);
    td3_free(b1);

    /* Calling again with filename_is_h1=false must NOT overwrite */
    TD3_ASSERT(td3_config_ensure_default_template(tmpl_h1, false));
    char *b1b = read_all(tmpl_h1, &l1);
    TD3_ASSERT(b1b != NULL && strstr(b1b, "# {{title}}") == NULL);
    td3_free(b1b);

    char tmpl_no[512];
    snprintf(tmpl_no, sizeof(tmpl_no), "%s/template_no.md", tmpdir);
    TD3_ASSERT(td3_config_ensure_default_template(tmpl_no, false));
    char *b2 = read_all(tmpl_no, &l1);
    TD3_ASSERT(b2 != NULL && strstr(b2, "# {{title}}") != NULL);
    td3_free(b2);

    /* Cleanup temp files */
    unlink(tmpl_h1);
    char subdir[512];
    snprintf(subdir, sizeof(subdir), "%s/sub", tmpdir);
    rmdir(subdir);
    unlink(tmpl_no);
    rmdir(tmpdir);

    /* First-run default config creation & round-trip */
    char cdir[] = "/tmp/td3_cfg_gen_XXXXXX";
    TD3_ASSERT(mkdtemp(cdir) != NULL);
    td3_config gen;
    td3_config_init_defaults(&gen);
    snprintf(gen.config_path, sizeof(gen.config_path), "%s/nested/config.toml", cdir);
    snprintf(gen.corpus_dir, sizeof(gen.corpus_dir), "/tmp/my_wiki");
    snprintf(gen.embed_host, sizeof(gen.embed_host), "127.0.0.1");
    gen.embed_port = 9123u;
    snprintf(gen.embed_model, sizeof(gen.embed_model), "TestEmbed_Q8");
    gen.font_size = 24u;
    gen.embed_mock = true; /* Must NOT be persisted */

    TD3_ASSERT(td3_config_create_default_file(&gen));
    /* Second call must return false and not overwrite */
    TD3_ASSERT(!td3_config_create_default_file(&gen));

    size_t glen = 0;
    char *gtxt = read_all(gen.config_path, &glen);
    TD3_ASSERT(gtxt != NULL && glen > 0);
    TD3_ASSERT(strstr(gtxt, "dir = \"/tmp/my_wiki\"") != NULL);
    TD3_ASSERT(strstr(gtxt, "url = \"http://127.0.0.1:9123\"") != NULL);
    TD3_ASSERT(strstr(gtxt, "model = \"TestEmbed_Q8\"") != NULL);
    TD3_ASSERT(strstr(gtxt, "font_size = 24") != NULL);
    TD3_ASSERT(strstr(gtxt, "mock = true") == NULL);
    TD3_ASSERT(strstr(gtxt, "calibre = \"calibre\"") != NULL);
    TD3_ASSERT(strstr(gtxt, "[exec.runners]") != NULL);
    TD3_ASSERT(strstr(gtxt, "python = [\"python3\", \"-c\", \"{{code}}\"]") != NULL);
    TD3_ASSERT(strstr(gtxt, "bash = [") != NULL);
    TD3_ASSERT(strstr(gtxt, "maxima = [") != NULL);
    TD3_ASSERT(strstr(gtxt, "# [[corpora]]") != NULL);
    td3_free(gtxt);

    td3_config rt;
    td3_config_init_defaults(&rt);
    TD3_ASSERT(td3_config_load_file(&rt, gen.config_path));
    TD3_ASSERT(strcmp(rt.corpus_dir, "/tmp/my_wiki") == 0);
    TD3_ASSERT_EQ(rt.embed_port, 9123u);
    TD3_ASSERT(strcmp(rt.embed_model, "TestEmbed_Q8") == 0);
    TD3_ASSERT_EQ(rt.font_size, 24u);
    TD3_ASSERT(rt.embed_mock == false);
    td3_config_destroy(&rt);
    td3_config_destroy(&gen);

    /* UX Step 3 M3/M4: [exec], [exec.runners], and [[corpora]] parsing */
    td3_config s3;
    td3_config_init_defaults(&s3);
    const char *s3_toml =
        "[exec]\n"
        "enabled = true\n"
        "auto_run = \"on_open\"\n"
        "result_mode = \"volatile\"\n"
        "timeout_sec = 30\n"
        "\n"
        "[document]\n"
        "code_header = false\n"
        "auto_save = false\n"
        "code_visibility = \"hide_autorun\"\n"
        "\n"
        "[exec.runners]\n"
        "python = [\"uv\", \"run\", \"python\", \"-c\", \"{{code}}\"]\n"
        "\n"
        "[[corpora]]\n"
        "name = \"Wiki\"\n"
        "dir = \"~/Wiki\"\n"
        "enabled = true\n"
        "max_chunk_chars = 1800\n"
        "chunk_overlap = 0\n"
        "allow_auto_run = true\n"
        "\n"
        "[[corpora]]\n"
        "name = \"Books\"\n"
        "dir = \"~/Books\"\n"
        "enabled = false\n"
        "max_chunk_chars = 3000\n"
        "chunk_overlap = 400\n"
        "allow_auto_run = false\n";
    TD3_ASSERT(td3_config_load_str(&s3, s3_toml, strlen(s3_toml)));
    TD3_ASSERT(strcmp(s3.exec_auto_run, "on_open") == 0);
    TD3_ASSERT(strcmp(s3.exec_result_mode, "volatile") == 0);
    TD3_ASSERT(s3.code_header == false);
    TD3_ASSERT(s3.auto_save == false);
    TD3_ASSERT(strcmp(s3.code_visibility, "hide_autorun") == 0);
    TD3_ASSERT_EQ(s3.exec_timeout_sec, 30u);
    const td3_exec_runner *pyr = td3_config_find_exec_runner(&s3, "py");
    TD3_ASSERT(pyr != NULL && pyr->argc == 5u && strcmp(pyr->argv[0], "uv") == 0);
    TD3_ASSERT_EQ(s3.corpus_count, 2u);
    TD3_ASSERT(strcmp(s3.corpora[0].name, "Wiki") == 0 && s3.corpora[0].allow_auto_run == true);
    TD3_ASSERT(strcmp(s3.corpora[1].name, "Books") == 0 && s3.corpora[1].enabled == false && s3.corpora[1].chunk_overlap == 400u);

    /* Save & reload preserves custom [exec.runners] override */
    char rt_dir[] = "/tmp/td3_cfg_rt_XXXXXX";
    TD3_ASSERT(mkdtemp(rt_dir) != NULL);
    snprintf(s3.config_path, sizeof(s3.config_path), "%s/config.toml", rt_dir);
    TD3_ASSERT(td3_config_save_file(&s3));
    td3_config s3_rt;
    td3_config_init_defaults(&s3_rt);
    TD3_ASSERT(td3_config_load_file(&s3_rt, s3.config_path));
    const td3_exec_runner *pyr_rt = td3_config_find_exec_runner(&s3_rt, "python");
    TD3_ASSERT(pyr_rt != NULL && pyr_rt->argc == 5u && strcmp(pyr_rt->argv[0], "uv") == 0);
    TD3_ASSERT_EQ(s3_rt.corpus_count, 2u);
    td3_config_destroy(&s3_rt);
    unlink(s3.config_path);
    rmdir(rt_dir);
    td3_config_destroy(&s3);

    unlink(gen.config_path);
    char nested[512];
    snprintf(nested, sizeof(nested), "%s/nested", cdir);
    rmdir(nested);
    rmdir(cdir);

    td3_config_destroy(&cfg);

    TD3_ASSERT_EQ(td3_mem_live_allocs(), 0);
    TD3_ASSERT_EQ(td3_mem_live_bytes(), 0);

    if (g_td3_test_failures != 0) return 1;
    printf("test_config: OK\n");
    return 0;
}
