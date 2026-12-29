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

int main(void) {
    test_utf8_edit_and_nav();
    test_atomic_save();
    TD3_ASSERT_EQ(td3_mem_live_allocs(), 0);
    TD3_ASSERT_EQ(td3_mem_live_bytes(), 0);
    if (g_td3_test_failures != 0) return 1;
    printf("test_editor: OK\n");
    return 0;
}
