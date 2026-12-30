#include "sem/td3_fileops.h"

#include "core/td3_log.h"
#include "core/td3_mem.h"
#include "doc/td3_parse.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static bool str_eq_ci_n(const char *a, size_t alen, const char *b, size_t blen) {
    if (alen != blen) return false;
    for (size_t i = 0; i < alen; ++i) {
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return false;
    }
    return true;
}

static char *read_file_all(const char *path, size_t *out_len) {
    if (out_len) *out_len = 0;
    if (!path || !path[0]) return NULL;
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    long sz = ftell(f);
    if (sz < 0 || sz > 64L * 1024L * 1024L) {
        fclose(f);
        return NULL;
    }
    rewind(f);
    char *buf = (char *)td3_alloc((size_t)sz + 1u);
    size_t got = (sz > 0) ? fread(buf, 1u, (size_t)sz, f) : 0u;
    fclose(f);
    buf[got] = '\0';
    if (out_len) *out_len = got;
    return buf;
}

bool td3_write_file_atomic(const char *path, const char *data, size_t len) {
    if (!path || !path[0]) return false;
    size_t tmp_cap = strlen(path) + 32u;
    char *tmp = (char *)td3_alloc(tmp_cap);
    snprintf(tmp, tmp_cap, "%s.td3tmp.%ld", path, (long)getpid());

    FILE *f = fopen(tmp, "wb");
    if (!f) {
        td3_log_errno("fileops", "open temp file", tmp);
        td3_free(tmp);
        return false;
    }
    bool ok = (len == 0) || (fwrite(data, 1u, len, f) == len);
    if (!ok) td3_log_errno("fileops", "fwrite", tmp);
    if (ok && fflush(f) != 0) {
        td3_log_errno("fileops", "fflush", tmp);
        ok = false;
    }
    if (ok && fsync(fileno(f)) != 0) {
        td3_log_errno("fileops", "fsync", tmp);
        ok = false;
    }
    if (fclose(f) != 0) {
        td3_log_errno("fileops", "fclose", tmp);
        ok = false;
    }
    if (ok) {
        if (rename(tmp, path) != 0) {
            td3_log_errno("fileops", "rename", path);
            remove(tmp);
            ok = false;
        }
    } else {
        remove(tmp);
    }
    td3_free(tmp);
    return ok;
}

static bool rename_or_copy_file(const char *src, const char *dst) {
    if (!src || !dst || !src[0] || !dst[0]) return false;
    if (rename(src, dst) == 0) {
        return true;
    }
    if (errno != EXDEV) {
        td3_log_errno("fileops", "rename", dst);
        return false;
    }
    /* Cross-device move (e.g. XDG Trash on another mount): copy atomically, then unlink */
    size_t len = 0;
    char *buf = read_file_all(src, &len);
    if (!buf) {
        td3_log_errno("fileops", "read for cross-device move", src);
        return false;
    }
    bool wrote = td3_write_file_atomic(dst, buf, len);
    td3_free(buf);
    if (!wrote) {
        return false;
    }
    if (unlink(src) != 0) {
        td3_log_errno("fileops", "unlink after cross-device copy", src);
        (void)unlink(dst);
        return false;
    }
    return true;
}

typedef struct wl_span {
    uint32_t start;
    uint32_t end;
    const char *target;
    size_t target_len;
} wl_span;

typedef struct wl_vec {
    wl_span *items;
    size_t count;
    size_t cap;
} wl_vec;

static void wl_vec_push(wl_vec *v, wl_span sp) {
    if (v->count == v->cap) {
        size_t ncap = v->cap ? v->cap * 2u : 16u;
        v->items = (wl_span *)td3_realloc(v->items, ncap * sizeof(*v->items));
        v->cap = ncap;
    }
    v->items[v->count++] = sp;
}

static void collect_wl_inlines(wl_vec *v, const td3_inline *inl) {
    for (const td3_inline *it = inl; it; it = it->next) {
        if (it->kind == TD3_INL_WIKILINK && it->target && it->target_len > 0 &&
            it->content_end >= it->content_start) {
            wl_vec_push(v, (wl_span){
                .start = it->content_start,
                .end = it->content_end,
                .target = it->target,
                .target_len = it->target_len,
            });
        }
        if (it->first_child) {
            collect_wl_inlines(v, it->first_child);
        }
    }
}

static void collect_wl_blocks(wl_vec *v, const td3_block *blk) {
    for (const td3_block *b = blk; b; b = b->next) {
        if (b->inlines) collect_wl_inlines(v, b->inlines);
        if (b->first_child) collect_wl_blocks(v, b->first_child);
        if (b->kind == TD3_BLK_TABLE && b->table_cells) {
            size_t total = b->table_rows * b->table_cols;
            for (size_t i = 0; i < total; ++i) {
                if (b->table_cells[i].inlines) {
                    collect_wl_inlines(v, b->table_cells[i].inlines);
                }
            }
        }
    }
}

char *td3_rewrite_explicit_wikilinks(
    const td3_corpus *corpus,
    int64_t target_doc_idx,
    const char *old_title,
    const char *new_title,
    const char *src,
    size_t src_len,
    size_t *out_len,
    size_t *out_rewrites
) {
    if (out_len) *out_len = 0;
    if (out_rewrites) *out_rewrites = 0;
    if (!src || !new_title || !new_title[0]) return NULL;

    td3_arena arena;
    td3_arena_init(&arena, 64u * 1024u);
    td3_doc *doc = td3_parse_document(src, src_len, &arena);
    if (!doc) {
        td3_arena_destroy(&arena);
        return NULL;
    }

    wl_vec spans = {0};
    collect_wl_blocks(&spans, doc->first_block);

    /* Ensure spans are sorted by start offset */
    for (size_t i = 1; i < spans.count; ++i) {
        wl_span k = spans.items[i];
        size_t j = i;
        while (j > 0 && spans.items[j - 1u].start > k.start) {
            spans.items[j] = spans.items[j - 1u];
            j--;
        }
        spans.items[j] = k;
    }

    const char *target_uuid = NULL;
    if (corpus && target_doc_idx >= 0 && (size_t)target_doc_idx < corpus->doc_count) {
        target_uuid = corpus->docs[target_doc_idx].uuid;
    }
    size_t old_tlen = old_title ? strlen(old_title) : 0u;
    size_t new_tlen = strlen(new_title);

    size_t cap = src_len + 64u;
    char *out = (char *)td3_alloc(cap);
    size_t w = 0;
    size_t pos = 0;
    size_t rewrites = 0;

    for (size_t i = 0; i < spans.count; ++i) {
        const wl_span *sp = &spans.items[i];
        if (sp->start < pos || sp->end > src_len) continue;

        /* Trim whitespace around target base (before any #section) */
        const char *t = sp->target;
        size_t tlen = sp->target_len;
        const char *hash = (const char *)memchr(t, '#', tlen);
        size_t base_raw_len = hash ? (size_t)(hash - t) : tlen;
        size_t lead = 0;
        while (lead < base_raw_len && (t[lead] == ' ' || t[lead] == '\t')) lead++;
        size_t trail = base_raw_len;
        while (trail > lead && (t[trail - 1u] == ' ' || t[trail - 1u] == '\t')) trail--;
        const char *base = t + lead;
        size_t base_len = trail - lead;
        if (base_len == 0) continue;

        /* Never rewrite UUID-based wikilinks */
        if (target_uuid && target_uuid[0] &&
            strlen(target_uuid) == base_len &&
            memcmp(target_uuid, base, base_len) == 0) {
            continue;
        }

        bool match = false;
        if (corpus && target_doc_idx >= 0) {
            char bbuf[512];
            size_t bl = base_len < sizeof(bbuf) - 1u ? base_len : sizeof(bbuf) - 1u;
            memcpy(bbuf, base, bl);
            bbuf[bl] = '\0';
            if (td3_corpus_resolve_wikilink(corpus, bbuf) == target_doc_idx) {
                match = true;
            }
        }
        if (!match && old_tlen > 0 && str_eq_ci_n(base, base_len, old_title, old_tlen)) {
            match = true;
        }
        if (!match) continue;

        /* Preserve exact #fragment and |alias from original inner slice */
        const char *inner = src + sp->start;
        size_t inner_len = sp->end - sp->start;
        const char *pipe = (const char *)memchr(inner, '|', inner_len);
        size_t frag_off = hash ? (size_t)(hash - t) : inner_len;
        size_t tail_off = inner_len;
        if (pipe) {
            size_t pipe_off = (size_t)(pipe - inner);
            tail_off = pipe_off;
            if (frag_off > pipe_off) frag_off = pipe_off;
        } else if (frag_off > inner_len) {
            frag_off = inner_len;
        }
        const char *suffix = inner + (frag_off < tail_off ? frag_off : tail_off);
        size_t suffix_len = (inner_len - (size_t)(suffix - inner));

        size_t need = (sp->start - pos) + new_tlen + suffix_len + 1u;
        if (w + need > cap) {
            cap = (w + need) * 2u;
            out = (char *)td3_realloc(out, cap);
        }
        memcpy(out + w, src + pos, sp->start - pos);
        w += (sp->start - pos);
        memcpy(out + w, new_title, new_tlen);
        w += new_tlen;
        if (suffix_len > 0) {
            memcpy(out + w, suffix, suffix_len);
            w += suffix_len;
        }
        pos = sp->end;
        rewrites++;
    }

    td3_free(spans.items);
    td3_arena_destroy(&arena);

    if (rewrites == 0) {
        td3_free(out);
        return NULL;
    }

    size_t rem = src_len - pos;
    if (w + rem + 1u > cap) {
        cap = w + rem + 1u;
        out = (char *)td3_realloc(out, cap);
    }
    if (rem > 0) {
        memcpy(out + w, src + pos, rem);
        w += rem;
    }
    out[w] = '\0';
    if (out_len) *out_len = w;
    if (out_rewrites) *out_rewrites = rewrites;
    return out;
}

char *td3_frontmatter_update_context(
    const char *src,
    size_t src_len,
    const char *new_rel_dir,
    size_t *out_len
) {
    if (out_len) *out_len = 0;
    if (!src || src_len < 7u || !new_rel_dir) return NULL;
    if (memcmp(src, "---", 3u) != 0) return NULL;
    size_t p = 3u;
    if (p < src_len && src[p] == '\r') p++;
    if (p >= src_len || src[p] != '\n') return NULL;
    p++;

    size_t fm_start = p;
    size_t fm_end = 0;
    bool found_end = false;
    while (p < src_len) {
        const char *nl = (const char *)memchr(src + p, '\n', src_len - p);
        size_t line_end = nl ? (size_t)(nl - src) : src_len;
        size_t line_len = line_end - p;
        if (line_len > 0 && src[p + line_len - 1u] == '\r') line_len--;
        if (line_len == 3u && memcmp(src + p, "---", 3u) == 0) {
            fm_end = p;
            found_end = true;
            break;
        }
        p = nl ? (line_end + 1u) : src_len;
    }
    if (!found_end) return NULL;

    /* Find existing `context:` line inside [fm_start, fm_end) */
    size_t ctx_start = 0, ctx_end = 0;
    bool has_ctx = false;
    p = fm_start;
    while (p < fm_end) {
        const char *nl = (const char *)memchr(src + p, '\n', fm_end - p);
        size_t line_end = nl ? (size_t)(nl - src) : fm_end;
        size_t line_len = line_end - p;
        if (line_len >= 8u && memcmp(src + p, "context:", 8u) == 0) {
            ctx_start = p;
            ctx_end = line_end;
            has_ctx = true;
            break;
        }
        p = nl ? (line_end + 1u) : fm_end;
    }

    char line_buf[1056];
    int lwritten = snprintf(line_buf, sizeof(line_buf), "context: %s", new_rel_dir);
    if (lwritten < 0) return NULL;
    size_t new_line_len = (size_t)lwritten;

    if (has_ctx) {
        size_t old_len = ctx_end - ctx_start;
        if (old_len > 0 && src[ctx_end - 1u] == '\r') old_len--;
        if (old_len == new_line_len && memcmp(src + ctx_start, line_buf, new_line_len) == 0) {
            return NULL; /* Unchanged */
        }
        size_t total = src_len - (ctx_end - ctx_start) + new_line_len;
        char *out = (char *)td3_alloc(total + 1u);
        memcpy(out, src, ctx_start);
        memcpy(out + ctx_start, line_buf, new_line_len);
        memcpy(out + ctx_start + new_line_len, src + ctx_end, src_len - ctx_end);
        out[total] = '\0';
        if (out_len) *out_len = total;
        return out;
    } else {
        /* Insert `context: <new_rel_dir>\n` right before closing `---` */
        size_t total = src_len + new_line_len + 1u;
        char *out = (char *)td3_alloc(total + 1u);
        memcpy(out, src, fm_end);
        memcpy(out + fm_end, line_buf, new_line_len);
        out[fm_end + new_line_len] = '\n';
        memcpy(out + fm_end + new_line_len + 1u, src + fm_end, src_len - fm_end);
        out[total] = '\0';
        if (out_len) *out_len = total;
        return out;
    }
}

static void mkdir_p_ops(const char *path) {
    if (!path || !path[0]) return;
    char tmp[1024];
    size_t len = strlen(path);
    if (len >= sizeof(tmp)) return;
    memcpy(tmp, path, len + 1u);
    for (char *p = tmp + 1; *p; ++p) {
        if (*p == '/') {
            *p = '\0';
            (void)mkdir(tmp, 0755);
            *p = '/';
        }
    }
    (void)mkdir(tmp, 0755);
}

static void percent_encode_path(const char *in, char *out, size_t out_cap) {
    static const char hex[] = "0123456789ABCDEF";
    size_t o = 0;
    for (const unsigned char *p = (const unsigned char *)in; *p && o + 4u < out_cap; ++p) {
        unsigned char c = *p;
        if (isalnum(c) || c == '/' || c == '-' || c == '_' || c == '.' || c == '~') {
            out[o++] = (char)c;
        } else {
            out[o++] = '%';
            out[o++] = hex[(c >> 4) & 0x0Fu];
            out[o++] = hex[c & 0x0Fu];
        }
    }
    out[o] = '\0';
}

bool td3_trash_file(const char *abs_path, const char *trash_root_override) {
    if (!abs_path || !abs_path[0]) return false;
    char trash_root[512];
    if (trash_root_override && trash_root_override[0]) {
        snprintf(trash_root, sizeof(trash_root), "%s", trash_root_override);
    } else {
        const char *xdg = getenv("XDG_DATA_HOME");
        const char *home = getenv("HOME");
        if (xdg && xdg[0]) {
            snprintf(trash_root, sizeof(trash_root), "%s/Trash", xdg);
        } else if (home && home[0]) {
            snprintf(trash_root, sizeof(trash_root), "%s/.local/share/Trash", home);
        } else {
            return false;
        }
    }
    char files_dir[600], info_dir[600];
    snprintf(files_dir, sizeof(files_dir), "%s/files", trash_root);
    snprintf(info_dir, sizeof(info_dir), "%s/info", trash_root);
    mkdir_p_ops(files_dir);
    mkdir_p_ops(info_dir);

    const char *base = strrchr(abs_path, '/');
    base = base ? (base + 1) : abs_path;

    char dst_name[512];
    char dst_file[1200];
    char dst_info[1200];
    struct stat st;
    snprintf(dst_name, sizeof(dst_name), "%s", base);
    snprintf(dst_file, sizeof(dst_file), "%s/%s", files_dir, dst_name);
    for (int n = 1; stat(dst_file, &st) == 0 && n < 1000; ++n) {
        snprintf(dst_name, sizeof(dst_name), "%s.%d", base, n);
        snprintf(dst_file, sizeof(dst_file), "%s/%s", files_dir, dst_name);
    }
    snprintf(dst_info, sizeof(dst_info), "%s/%s.trashinfo", info_dir, dst_name);

    char enc[1200];
    percent_encode_path(abs_path, enc, sizeof(enc));
    time_t now = time(NULL);
    struct tm lt;
    localtime_r(&now, &lt);
    char tbuf[32];
    strftime(tbuf, sizeof(tbuf), "%Y-%m-%dT%H:%M:%S", &lt);

    char info_body[1400];
    int ilen = snprintf(info_body, sizeof(info_body),
                        "[Trash Info]\nPath=%s\nDeletionDate=%s\n", enc, tbuf);
    if (ilen <= 0 || !td3_write_file_atomic(dst_info, info_body, (size_t)ilen)) {
        return false;
    }
    if (!rename_or_copy_file(abs_path, dst_file)) {
        remove(dst_info);
        return false;
    }
    return true;
}

static bool valid_rel_dir(const char *dir) {
    if (!dir) return false;
    if (dir[0] == '\0') return true;
    if (dir[0] == '/') return false;
    for (const char *c = dir; *c; ++c) {
        if ((unsigned char)*c < 0x20u || (unsigned char)*c == 0x7fu) return false;
    }
    const char *p = dir;
    while (*p) {
        const char *sl = strchr(p, '/');
        size_t seg = sl ? (size_t)(sl - p) : strlen(p);
        if (seg == 2u && p[0] == '.' && p[1] == '.') return false;
        if (!sl) break;
        p = sl + 1u;
    }
    return true;
}

static char *arena_dup_c(td3_arena *arena, const char *s) {
    size_t n = strlen(s);
    char *p = (char *)td3_arena_alloc(arena, n + 1u, 1u);
    memcpy(p, s, n + 1u);
    return p;
}

static void extract_stem_buf(const char *name, char *out, size_t out_cap) {
    size_t n = strlen(name);
    if (n >= 3u && strcmp(name + n - 3u, ".md") == 0) n -= 3u;
    if (n >= out_cap) n = out_cap - 1u;
    memcpy(out, name, n);
    out[n] = '\0';
}

static void set_err(char *buf, size_t cap, const char *msg) {
    if (!buf || cap == 0) return;
    snprintf(buf, cap, "%s", msg ? msg : "error");
}

bool td3_fileops_rename(
    td3_corpus *corpus,
    int64_t doc_idx,
    const char *new_name,
    bool rewrite_wikilinks,
    td3_rename_result *out_res
) {
    if (out_res) memset(out_res, 0, sizeof(*out_res));
    if (!corpus || doc_idx < 0 || (size_t)doc_idx >= corpus->doc_count) {
        if (out_res) set_err(out_res->error, sizeof(out_res->error), "Invalid document");
        return false;
    }
    if (!new_name || !new_name[0] || strchr(new_name, '/') || strstr(new_name, "..")) {
        if (out_res) set_err(out_res->error, sizeof(out_res->error), "Invalid filename");
        return false;
    }
    td3_doc_entry *doc = &corpus->docs[doc_idx];
    if (doc->deleted) {
        if (out_res) set_err(out_res->error, sizeof(out_res->error), "Document is deleted");
        return false;
    }

    char fname[256];
    size_t nlen = strlen(new_name);
    if (nlen >= 3u && strcmp(new_name + nlen - 3u, ".md") == 0) {
        snprintf(fname, sizeof(fname), "%s", new_name);
    } else {
        snprintf(fname, sizeof(fname), "%s.md", new_name);
    }

    char new_stem[256];
    extract_stem_buf(fname, new_stem, sizeof(new_stem));
    if (!new_stem[0]) {
        if (out_res) set_err(out_res->error, sizeof(out_res->error), "Empty filename");
        return false;
    }

    char rel_dir[512] = {0};
    const char *sl = strrchr(doc->rel_path, '/');
    if (sl) {
        size_t dl = (size_t)(sl - doc->rel_path);
        if (dl >= sizeof(rel_dir)) dl = sizeof(rel_dir) - 1u;
        memcpy(rel_dir, doc->rel_path, dl);
        rel_dir[dl] = '\0';
    }

    char new_rel[1024];
    char new_abs[1536];
    const char *doc_root = td3_corpus_doc_root(corpus, doc_idx);
    if (rel_dir[0]) {
        snprintf(new_rel, sizeof(new_rel), "%s/%s", rel_dir, fname);
    } else {
        snprintf(new_rel, sizeof(new_rel), "%s", fname);
    }
    snprintf(new_abs, sizeof(new_abs), "%s/%s", doc_root, new_rel);

    if (strcmp(new_abs, doc->path) == 0) {
        if (out_res) out_res->ok = true;
        return true;
    }
    struct stat st;
    if (stat(new_abs, &st) == 0) {
        if (out_res) set_err(out_res->error, sizeof(out_res->error), "A file with that name already exists");
        return false;
    }

    /* Snapshot old metadata & backlink list BEFORE renaming */
    char old_title[256];
    snprintf(old_title, sizeof(old_title), "%s", doc->title ? doc->title : "");
    size_t bl_count = doc->backlink_count;
    int64_t *bl_snap = NULL;
    if (bl_count > 0) {
        bl_snap = (int64_t *)td3_alloc(bl_count * sizeof(int64_t));
        memcpy(bl_snap, doc->backlinks, bl_count * sizeof(int64_t));
    }

    if (rename(doc->path, new_abs) != 0) {
        td3_free(bl_snap);
        if (out_res) set_err(out_res->error, sizeof(out_res->error), strerror(errno));
        return false;
    }

    if (rewrite_wikilinks && bl_snap) {
        for (size_t i = 0; i < bl_count; ++i) {
            int64_t rdi = bl_snap[i];
            if (rdi < 0 || (size_t)rdi >= corpus->doc_count || rdi == doc_idx) continue;
            td3_doc_entry *ref = &corpus->docs[rdi];
            if (ref->deleted || !ref->path) continue;
            size_t rlen = 0;
            char *rsrc = read_file_all(ref->path, &rlen);
            if (!rsrc) continue;
            size_t nout_len = 0, rew = 0;
            char *rewritten = td3_rewrite_explicit_wikilinks(
                corpus, doc_idx, old_title, new_stem, rsrc, rlen, &nout_len, &rew
            );
            td3_free(rsrc);
            if (rewritten && rew > 0) {
                if (td3_write_file_atomic(ref->path, rewritten, nout_len)) {
                    ref->content_hash = td3_fnv1a_64(rewritten, nout_len);
                    struct stat rst;
                    if (stat(ref->path, &rst) == 0) ref->mtime = (int64_t)rst.st_mtime;
                    if (out_res) {
                        out_res->docs_updated++;
                        out_res->links_updated += rew;
                        if (out_res->updated_doc_count < TD3_FILEOPS_MAX_UPDATED) {
                            out_res->updated_docs[out_res->updated_doc_count++] = rdi;
                        }
                    }
                }
                td3_free(rewritten);
            }
        }
    }
    td3_free(bl_snap);

    doc->path = arena_dup_c(&corpus->arena, new_abs);
    doc->rel_path = arena_dup_c(&corpus->arena, new_rel);
    doc->rel_path_hash = td3_fnv1a_64(doc->rel_path, strlen(doc->rel_path));
    doc->title = arena_dup_c(&corpus->arena, new_stem);
    if (doc->first_chunk < corpus->node_count) {
        corpus->nodes[doc->first_chunk].heading = doc->title;
    }
    td3_corpus_rebuild_maps(corpus);

    if (out_res) out_res->ok = true;
    return true;
}

bool td3_fileops_move(
    td3_corpus *corpus,
    int64_t doc_idx,
    const char *new_rel_dir,
    char *err_buf,
    size_t err_cap
) {
    if (!corpus || doc_idx < 0 || (size_t)doc_idx >= corpus->doc_count) {
        set_err(err_buf, err_cap, "Invalid document");
        return false;
    }
    if (!new_rel_dir) new_rel_dir = "";
    if (!valid_rel_dir(new_rel_dir)) {
        set_err(err_buf, err_cap, "Invalid target folder");
        return false;
    }
    td3_doc_entry *doc = &corpus->docs[doc_idx];
    if (doc->deleted) {
        set_err(err_buf, err_cap, "Document is deleted");
        return false;
    }

    const char *base = strrchr(doc->rel_path, '/');
    base = base ? (base + 1) : doc->rel_path;

    char clean_dir[512];
    snprintf(clean_dir, sizeof(clean_dir), "%s", new_rel_dir);
    size_t dlen = strlen(clean_dir);
    while (dlen > 0 && clean_dir[dlen - 1u] == '/') clean_dir[--dlen] = '\0';

    char new_rel[1024];
    char new_abs[1536];
    char target_dir_abs[1024];
    const char *doc_root = td3_corpus_doc_root(corpus, doc_idx);
    if (clean_dir[0]) {
        snprintf(target_dir_abs, sizeof(target_dir_abs), "%s/%s", doc_root, clean_dir);
        snprintf(new_rel, sizeof(new_rel), "%s/%s", clean_dir, base);
    } else {
        snprintf(target_dir_abs, sizeof(target_dir_abs), "%s", doc_root);
        snprintf(new_rel, sizeof(new_rel), "%s", base);
    }
    snprintf(new_abs, sizeof(new_abs), "%s/%s", doc_root, new_rel);

    if (strcmp(new_abs, doc->path) == 0) {
        return true;
    }
    struct stat st;
    if (stat(new_abs, &st) == 0) {
        set_err(err_buf, err_cap, "Destination file already exists");
        return false;
    }

    mkdir_p_ops(target_dir_abs);
    if (!rename_or_copy_file(doc->path, new_abs)) {
        set_err(err_buf, err_cap, strerror(errno));
        return false;
    }

    /* Update YAML frontmatter context: atomically if present */
    size_t flen = 0;
    char *src = read_file_all(new_abs, &flen);
    if (src) {
        size_t ulen = 0;
        char *upd = td3_frontmatter_update_context(src, flen, clean_dir, &ulen);
        if (upd) {
            if (td3_write_file_atomic(new_abs, upd, ulen)) {
                doc->content_hash = td3_fnv1a_64(upd, ulen);
                doc->context = arena_dup_c(&corpus->arena, clean_dir);
                if (doc->first_chunk < corpus->node_count) {
                    corpus->nodes[doc->first_chunk].chunk_hash = doc->content_hash;
                }
            }
            td3_free(upd);
        }
        td3_free(src);
    }
    if (stat(new_abs, &st) == 0) {
        doc->mtime = (int64_t)st.st_mtime;
    }

    doc->path = arena_dup_c(&corpus->arena, new_abs);
    doc->rel_path = arena_dup_c(&corpus->arena, new_rel);
    doc->rel_path_hash = td3_fnv1a_64(doc->rel_path, strlen(doc->rel_path));
    td3_corpus_rebuild_maps(corpus);
    return true;
}

bool td3_fileops_delete(
    td3_corpus *corpus,
    int64_t doc_idx,
    const char *trash_root_override,
    char *err_buf,
    size_t err_cap
) {
    if (!corpus || doc_idx < 0 || (size_t)doc_idx >= corpus->doc_count) {
        set_err(err_buf, err_cap, "Invalid document");
        return false;
    }
    td3_doc_entry *doc = &corpus->docs[doc_idx];
    if (doc->deleted) return true;

    if (!td3_trash_file(doc->path, trash_root_override)) {
        set_err(err_buf, err_cap, "Failed to move file to Trash");
        return false;
    }
    doc->deleted = true;
    td3_corpus_update_doc_backlinks(corpus, doc_idx, NULL, 0u);
    td3_corpus_rebuild_maps(corpus);
    return true;
}
