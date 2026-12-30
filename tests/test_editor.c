#include "test_common.h"

#include "doc/td3_editor.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

static void test_utf8_edit_and_nav(void) {
    td3_editor ed;
    td3_editor_init(&ed);
    const char *init = "Hello ü\nབོད་\n日本語";
    td3_editor_load(&ed, "", 0, init, strlen(init));
    TD3_ASSERT(!ed.dirty);
    TD3_ASSERT_EQ(ed.cursor, 0);

    td3_editor_move_end(&ed, false);
    TD3_ASSERT(ed.cursor == strlen("Hello ü"));
    TD3_ASSERT(td3_editor_backspace(&ed));
    TD3_ASSERT(strncmp(ed.text, "Hello \n", 7u) == 0);
    TD3_ASSERT(ed.dirty);

    TD3_ASSERT(td3_editor_undo(&ed));
    TD3_ASSERT(strcmp(ed.text, init) == 0);
    TD3_ASSERT(td3_editor_redo(&ed));
    TD3_ASSERT(strncmp(ed.text, "Hello \n", 7u) == 0);
    TD3_ASSERT(td3_editor_undo(&ed));

    /* Multi-line down/up preserving codepoint column */
    td3_editor_set_cursor(&ed, 2u, false);
    td3_editor_move_down(&ed, false);
    TD3_ASSERT(ed.cursor > strlen("Hello ü\n"));
    td3_editor_move_down(&ed, false);
    td3_editor_move_home(&ed, false);
    TD3_ASSERT(strncmp(ed.text + ed.cursor, "日本語", strlen("日本語")) == 0);
    TD3_ASSERT(td3_editor_delete(&ed));
    TD3_ASSERT(strncmp(ed.text + ed.cursor, "本語", strlen("本語")) == 0);

    /* Selection replace & select-all */
    td3_editor_select_all(&ed);
    TD3_ASSERT(td3_editor_has_selection(&ed));
    TD3_ASSERT(td3_editor_insert(&ed, "OK", 2u));
    TD3_ASSERT(strcmp(ed.text, "OK") == 0);
    TD3_ASSERT(td3_editor_undo(&ed));
    TD3_ASSERT(ed.len > 2u);

    td3_editor_destroy(&ed);
}

static void test_atomic_save(void) {
    char path[] = "/tmp/td3_editor_test_XXXXXX";
    int fd = mkstemp(path);
    TD3_ASSERT(fd >= 0);
    if (fd < 0) return;
    close(fd);

    td3_editor ed;
    td3_editor_init(&ed);
    td3_editor_load(&ed, path, 1, "abc", 3u);
    td3_editor_move_end(&ed, false);
    TD3_ASSERT(td3_editor_insert(&ed, " def", 4u));
    TD3_ASSERT(ed.dirty);
    TD3_ASSERT(td3_editor_save_atomic(&ed));
    TD3_ASSERT(!ed.dirty);

    FILE *f = fopen(path, "rb");
    TD3_ASSERT(f != NULL);
    char buf[64] = {0};
    size_t nr = fread(buf, 1u, sizeof(buf) - 1u, f);
    fclose(f);
    TD3_ASSERT_EQ(nr, 7u);
    TD3_ASSERT(strcmp(buf, "abc def") == 0);

    td3_editor_destroy(&ed);
    remove(path);
}

static void test_template_rendering(void) {
    char uuid[37];
    td3_generate_uuid_v4(uuid);
    TD3_ASSERT_EQ(strlen(uuid), 36u);
    TD3_ASSERT(uuid[8] == '-' && uuid[13] == '-' && uuid[14] == '4' && uuid[18] == '-' && uuid[23] == '-');

    char ts[40];
    td3_format_timestamp_iso8601(ts);
    TD3_ASSERT(strlen(ts) >= 20u && ts[4] == '-' && ts[7] == '-' && ts[10] == 'T');

    char tpath[] = "/tmp/td3_tmpl_test_XXXXXX";
    int fd = mkstemp(tpath);
    TD3_ASSERT(fd >= 0);
    if (fd < 0) return;
    const char *tmpl = "---\ncontext: {{rel-path}}\ncreation_date: '{{timestamp}}'\nuuid: {{uuid}}\n---\n\n# {{title}}\n";
    ssize_t wr = write(fd, tmpl, strlen(tmpl));
    TD3_ASSERT_EQ(wr, (ssize_t)strlen(tmpl));
    close(fd);

    size_t rlen = 0;
    char *rendered = td3_render_doc_template(tpath, "Notes/Personal", "My Note", &rlen);
    TD3_ASSERT(rendered != NULL && rlen > 0);
    TD3_ASSERT(strstr(rendered, "context: Notes/Personal") != NULL);
    TD3_ASSERT(strstr(rendered, "# My Note") != NULL);
    TD3_ASSERT(strstr(rendered, "{{") == NULL);
    td3_free(rendered);
    remove(tpath);

    /* Fallback when template doesn't exist */
    char *fb = td3_render_doc_template("/tmp/td3_nonexistent_template.md", "Notes", "Fallback", &rlen);
    TD3_ASSERT(fb != NULL && strcmp(fb, "# Fallback\n\n") == 0);
    td3_free(fb);
}

static void test_wikilink_ac_apply(void) {
    td3_editor ed;
    td3_editor_init(&ed);

    /* Without existing closing ]] */
    const char *s1 = "See [[Qu";
    td3_editor_load(&ed, "t.md", 0, s1, strlen(s1));
    td3_editor_set_cursor(&ed, strlen(s1), false);
    size_t c1 = td3_wikilink_ac_apply(&ed, 4u, false, "Quantum Mechanics");
    TD3_ASSERT(strcmp(ed.text, "See [[Quantum Mechanics]]") == 0);
    TD3_ASSERT_EQ(c1, strlen("See [[Quantum Mechanics]]"));
    TD3_ASSERT_EQ(ed.cursor, c1);
    TD3_ASSERT(td3_editor_undo(&ed));
    TD3_ASSERT(strcmp(ed.text, "See [[Qu") == 0);

    /* With existing closing ]] */
    const char *s2 = "See [[Qu]] end";
    td3_editor_load(&ed, "t.md", 0, s2, strlen(s2));
    td3_editor_set_cursor(&ed, 8u, false);
    size_t c2 = td3_wikilink_ac_apply(&ed, 4u, true, "Quantum");
    TD3_ASSERT(strcmp(ed.text, "See [[Quantum]] end") == 0);
    TD3_ASSERT_EQ(c2, 15u);
    TD3_ASSERT_EQ(ed.cursor, 15u);
    TD3_ASSERT(td3_editor_undo(&ed));
    TD3_ASSERT(strcmp(ed.text, "See [[Qu]] end") == 0);

    td3_editor_destroy(&ed);
}

static void test_load_aliased_path(void) {
    char path[] = "/tmp/td3_alias_test_XXXXXX";
    int fd = mkstemp(path);
    TD3_ASSERT(fd >= 0);
    if (fd < 0) return;
    close(fd);

    td3_editor ed;
    td3_editor_init(&ed);
    td3_editor_load(&ed, path, 0, "initial", 7u);
    td3_editor_load(&ed, ed.path, 0, "updated", 7u);
    TD3_ASSERT(strcmp(ed.path, path) == 0);
    ed.dirty = true;
    TD3_ASSERT(td3_editor_save_atomic(&ed));

    td3_editor_destroy(&ed);
    remove(path);
}

int main(void) {
    test_utf8_edit_and_nav();
    test_atomic_save();
    test_template_rendering();
    test_wikilink_ac_apply();
    test_load_aliased_path();
    TD3_ASSERT_EQ(td3_mem_live_allocs(), 0);
    TD3_ASSERT_EQ(td3_mem_live_bytes(), 0);
    if (g_td3_test_failures != 0) return 1;
    printf("test_editor: OK\n");
    return 0;
}
