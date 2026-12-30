#include "core/td3_mem.h"
#include "sem/td3_cache.h"
#include "sem/td3_corpus.h"
#include "sem/td3_fileops.h"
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

static void test_rewrite_explicit_wikilinks(void) {
    const char *src =
        "---\n"
        "uuid: aaa-111\n"
        "context: notes\n"
        "---\n"
        "See [[Alpha]] and [[Alpha#Section One]] and [[Alpha|Custom Label]].\n"
        "Plain prose Alpha must stay untouched (no autolink rewrite).\n"
        "Inline code `[[Alpha]]` must stay untouched.\n"
        "```\n"
        "[[Alpha]] inside code fence\n"
        "```\n"
        "UUID link [[12345678-1234-4123-8123-123456789abc]] stays untouched.\n";

    size_t out_len = 0, rew = 0;
    char *out = td3_rewrite_explicit_wikilinks(NULL, -1, "Alpha", "Beta", src, strlen(src), &out_len, &rew);
    TD3_ASSERT(out != NULL);
    TD3_ASSERT_EQ(rew, 3u);
    TD3_ASSERT(strstr(out, "See [[Beta]] and [[Beta#Section One]] and [[Beta|Custom Label]].") != NULL);
    TD3_ASSERT(strstr(out, "Plain prose Alpha must stay untouched") != NULL);
    TD3_ASSERT(strstr(out, "`[[Alpha]]`") != NULL);
    TD3_ASSERT(strstr(out, "[[Alpha]] inside code fence") != NULL);
    TD3_ASSERT(strstr(out, "[[12345678-1234-4123-8123-123456789abc]]") != NULL);
    td3_free(out);
}

static void test_frontmatter_update_context(void) {
    const char *src =
        "---\n"
        "uuid: 1111-2222\n"
        "context: old/dir\n"
        "creation_date: 2026-01-01T00:00:00+00:00\n"
        "tags: [a, b]\n"
        "---\n"
        "\n"
        "Body text.\n";
    size_t out_len = 0;
    char *out = td3_frontmatter_update_context(src, strlen(src), "new/sub", &out_len);
    TD3_ASSERT(out != NULL);
    TD3_ASSERT(strstr(out, "context: new/sub\n") != NULL);
    TD3_ASSERT(strstr(out, "uuid: 1111-2222\n") != NULL);
    TD3_ASSERT(strstr(out, "tags: [a, b]\n") != NULL);
    TD3_ASSERT(strstr(out, "Body text.\n") != NULL);
    td3_free(out);

    /* Unchanged returns NULL */
    TD3_ASSERT(td3_frontmatter_update_context(src, strlen(src), "old/dir", &out_len) == NULL);
}

static void test_corpus_fileops_e2e(void) {
    char tmp[] = "/tmp/td3_fops_XXXXXX";
    TD3_ASSERT(mkdtemp(tmp) != NULL);
    char trash_dir[512];
    snprintf(trash_dir, sizeof(trash_dir), "%s/.trash", tmp);
    char notes_dir[512];
    snprintf(notes_dir, sizeof(notes_dir), "%s/notes", tmp);
    mkdir(notes_dir, 0755);

    char p_a[600], p_b[600];
    snprintf(p_a, sizeof(p_a), "%s/Alpha.md", notes_dir);
    snprintf(p_b, sizeof(p_b), "%s/Beta.md", notes_dir);

    const char *a_txt = "---\nuuid: u-alpha\ncontext: notes\n---\n\nAbout Alpha.\n";
    const char *b_txt = "---\nuuid: u-beta\ncontext: notes\n---\n\nLink to [[Alpha]], [[Alpha#Top|Go]], and [[u-alpha]].\n";
    TD3_ASSERT(td3_write_file_atomic(p_a, a_txt, strlen(a_txt)));
    TD3_ASSERT(td3_write_file_atomic(p_b, b_txt, strlen(b_txt)));

    td3_corpus *c = td3_corpus_scan(tmp, 100u, 1800u);
    TD3_ASSERT(c != NULL && c->doc_count == 2u);
    int64_t idx_a = td3_corpus_resolve_wikilink(c, "Alpha");
    int64_t idx_b = td3_corpus_resolve_wikilink(c, "Beta");
    TD3_ASSERT(idx_a >= 0 && idx_b >= 0);
    TD3_ASSERT_EQ(td3_corpus_backlink_count(c, idx_a), 1u);

    /* Rename Alpha -> Gamma with explicit wikilink rewriting */
    td3_rename_result rr;
    TD3_ASSERT(td3_fileops_rename(c, idx_a, "Gamma", true, &rr));
    TD3_ASSERT(rr.ok);
    TD3_ASSERT_EQ(rr.docs_updated, 1u);
    TD3_ASSERT_EQ(rr.links_updated, 2u); /* [[Alpha]] and [[Alpha#Top|Go]], NOT [[u-alpha]] */
    TD3_ASSERT_EQ(td3_corpus_resolve_wikilink(c, "Gamma"), idx_a);
    TD3_ASSERT_EQ(td3_corpus_resolve_wikilink(c, "Alpha"), -1);

    size_t blen = 0;
    char *b_after = read_all(p_b, &blen);
    TD3_ASSERT(b_after != NULL);
    TD3_ASSERT(strstr(b_after, "[[Gamma]]") != NULL);
    TD3_ASSERT(strstr(b_after, "[[Gamma#Top|Go]]") != NULL);
    TD3_ASSERT(strstr(b_after, "[[u-alpha]]") != NULL);
    td3_free(b_after);

    /* Move Gamma to archive/ */
    char err[128] = {0};
    TD3_ASSERT(td3_fileops_move(c, idx_a, "archive", err, sizeof(err)));
    char p_gamma_moved[600];
    snprintf(p_gamma_moved, sizeof(p_gamma_moved), "%s/archive/Gamma.md", tmp);
    size_t glen = 0;
    char *g_after = read_all(p_gamma_moved, &glen);
    TD3_ASSERT(g_after != NULL && strstr(g_after, "context: archive") != NULL);
    td3_free(g_after);

    /* Delete Gamma to temp Trash (tombstone) */
    TD3_ASSERT(td3_fileops_delete(c, idx_a, trash_dir, err, sizeof(err)));
    TD3_ASSERT(c->docs[idx_a].deleted);
    TD3_ASSERT_EQ(td3_corpus_resolve_wikilink(c, "Gamma"), -1);

    char trash_info[700];
    snprintf(trash_info, sizeof(trash_info), "%s/info/Gamma.md.trashinfo", trash_dir);
    struct stat st;
    TD3_ASSERT(stat(trash_info, &st) == 0);

    td3_file_tree *ft = td3_file_tree_build(c);
    TD3_ASSERT(ft != NULL);
    TD3_ASSERT(ft->doc_to_node[idx_a] == -1);
    TD3_ASSERT(ft->doc_to_node[idx_b] >= 0);
    td3_file_tree_destroy(ft);

    size_t hit_ni[4];
    float hit_sc[4];
    size_t hc = td3_corpus_hybrid_search(c, "Gamma", NULL, 4u, hit_ni, hit_sc);
    TD3_ASSERT_EQ(hc, 0u);

    /* Cache save skips deleted docs cleanly */
    TD3_ASSERT(td3_corpus_alloc_embeddings(c, 4u));
    char cp[600];
    snprintf(cp, sizeof(cp), "%s/test.cache", tmp);
    TD3_ASSERT(td3_cache_save(cp, c));

    td3_corpus_destroy(c);

    /* Best-effort temp cleanup */
    char cmd[700];
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", tmp);
    int rc = system(cmd);
    (void)rc;
}

static void test_control_char_path_rejection(void) {
    char tmpl[] = "/tmp/td3_fops_ctrl_XXXXXX";
    char *tmp = mkdtemp(tmpl);
    TD3_ASSERT(tmp != NULL);
    if (!tmp) return;

    char p[512];
    snprintf(p, sizeof(p), "%s/a.md", tmp);
    TD3_ASSERT(td3_write_file_atomic(p, "# A\n", 4u));

    td3_corpus *c = td3_corpus_scan(tmp, 0, 512u);
    TD3_ASSERT(c != NULL && c->doc_count == 1);
    char err[128] = {0};
    TD3_ASSERT(!td3_fileops_move(c, 0, "bad\ndir", err, sizeof(err)));
    TD3_ASSERT(!td3_fileops_move(c, 0, "../escape", err, sizeof(err)));

    td3_corpus_destroy(c);
    remove(p);
    rmdir(tmp);
}

int main(void) {
    test_rewrite_explicit_wikilinks();
    test_frontmatter_update_context();
    test_corpus_fileops_e2e();
    test_control_char_path_rejection();

    TD3_ASSERT_EQ(td3_mem_live_allocs(), 0);
    TD3_ASSERT_EQ(td3_mem_live_bytes(), 0);
    if (g_td3_test_failures != 0) return 1;
    printf("test_fileops: OK\n");
    return 0;
}
