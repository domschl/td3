#include "sem/td3_corpus.h"

#include "doc/td3_parse.h"

#include <ctype.h>
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define TD3_DEFAULT_CHUNK_CHARS 2400u

uint64_t td3_fnv1a_64(const void *data, size_t len) {
    const unsigned char *p = (const unsigned char *)data;
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < len; ++i) {
        h ^= (uint64_t)p[i];
        h *= 1099511628211ULL;
    }
    return h;
}

uint64_t td3_fnv1a_64_lower(const char *s, size_t len) {
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < len; ++i) {
        h ^= (uint64_t)(unsigned char)tolower((unsigned char)s[i]);
        h *= 1099511628211ULL;
    }
    return h;
}

static char *arena_strdup(td3_arena *arena, const char *s) {
    if (!s) return NULL;
    size_t len = strlen(s);
    char *out = (char *)td3_arena_alloc(arena, len + 1u, 1u);
    memcpy(out, s, len + 1u);
    return out;
}

static char *arena_strndup(td3_arena *arena, const char *s, size_t len) {
    char *out = (char *)td3_arena_alloc(arena, len + 1u, 1u);
    if (len > 0) memcpy(out, s, len);
    out[len] = '\0';
    return out;
}

static bool has_md_ext(const char *name) {
    size_t len = strlen(name);
    if (len < 3u) return false;
    return name[len - 3u] == '.' &&
           tolower((unsigned char)name[len - 2u]) == 'm' &&
           tolower((unsigned char)name[len - 1u]) == 'd';
}

static char *extract_stem(td3_arena *arena, const char *rel_path) {
    const char *slash = strrchr(rel_path, '/');
    const char *base = slash ? slash + 1u : rel_path;
    size_t len = strlen(base);
    if (len > 3u && has_md_ext(base)) {
        len -= 3u;
    }
    return arena_strndup(arena, base, len);
}

static bool str_eq_ci(const char *a, const char *b) {
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static void idx_map_init(td3_idx_slot **map, size_t *cap, size_t initial_cap) {
    size_t c = 64u;
    while (c < initial_cap * 2u) c <<= 1u;
    *map = (td3_idx_slot *)td3_calloc(c, sizeof(**map));
    *cap = c;
}

static void idx_map_put(td3_idx_slot *map, size_t cap, const char *key, int64_t doc_idx, bool ci) {
    if (!key || !key[0] || cap == 0) return;
    size_t len = strlen(key);
    uint64_t h = ci ? td3_fnv1a_64_lower(key, len) : td3_fnv1a_64(key, len);
    size_t mask = cap - 1u;
    size_t idx = (size_t)h & mask;
    for (size_t i = 0; i < cap; ++i) {
        td3_idx_slot *s = &map[(idx + i) & mask];
        if (!s->occupied) {
            s->occupied = true;
            s->hash = h;
            s->key = key;
            s->doc_idx = doc_idx;
            return;
        }
        if (s->hash == h && (ci ? str_eq_ci(s->key, key) : strcmp(s->key, key) == 0)) {
            return; /* keep first entry */
        }
    }
}

static int64_t idx_map_get(const td3_idx_slot *map, size_t cap, const char *key, bool ci) {
    if (!map || !key || !key[0] || cap == 0) return -1;
    size_t len = strlen(key);
    uint64_t h = ci ? td3_fnv1a_64_lower(key, len) : td3_fnv1a_64(key, len);
    size_t mask = cap - 1u;
    size_t idx = (size_t)h & mask;
    for (size_t i = 0; i < cap; ++i) {
        const td3_idx_slot *s = &map[(idx + i) & mask];
        if (!s->occupied) return -1;
        if (s->hash == h && (ci ? str_eq_ci(s->key, key) : strcmp(s->key, key) == 0)) {
            return s->doc_idx;
        }
    }
    return -1;
}

static void push_doc(td3_corpus *corpus, const td3_doc_entry *e) {
    if (corpus->doc_count == corpus->doc_cap) {
        size_t ncap = corpus->doc_cap ? corpus->doc_cap * 2u : 256u;
        corpus->docs = (td3_doc_entry *)td3_realloc(corpus->docs, ncap * sizeof(*corpus->docs));
        corpus->doc_cap = ncap;
    }
    corpus->docs[corpus->doc_count++] = *e;
}

static void push_node(td3_corpus *corpus, const td3_chunk_node *n) {
    if (corpus->node_count == corpus->node_cap) {
        size_t ncap = corpus->node_cap ? corpus->node_cap * 2u : 512u;
        corpus->nodes = (td3_chunk_node *)td3_realloc(corpus->nodes, ncap * sizeof(*corpus->nodes));
        corpus->node_cap = ncap;
    }
    corpus->nodes[corpus->node_count++] = *n;
}

static char *read_file_ro(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    long sz = ftell(f);
    if (sz < 0) {
        fclose(f);
        return NULL;
    }
    fseek(f, 0, SEEK_SET);
    char *buf = (char *)td3_alloc((size_t)sz + 1u);
    size_t got = (sz > 0) ? fread(buf, 1, (size_t)sz, f) : 0;
    fclose(f);
    buf[got] = '\0';
    *out_len = got;
    return buf;
}

static void extract_heading_label(td3_arena *arena, const char *src, uint32_t start, uint32_t end, const char *fallback, char **out) {
    size_t pos = start;
    while (pos < end && isspace((unsigned char)src[pos])) pos++;
    if (pos < end && src[pos] == '#') {
        while (pos < end && src[pos] == '#') pos++;
        while (pos < end && isspace((unsigned char)src[pos])) pos++;
        size_t le = pos;
        while (le < end && src[le] != '\n' && src[le] != '\r') le++;
        size_t hlen = le - pos;
        if (hlen > 64u) hlen = 64u;
        if (hlen > 0) {
            *out = arena_strndup(arena, src + pos, hlen);
            return;
        }
    }
    *out = arena_strdup(arena, fallback ? fallback : "untitled");
}

static uint32_t utf8_backup(const char *src, uint32_t start, uint32_t pos) {
    while (pos > start && (((unsigned char)src[pos]) & 0xC0u) == 0x80u) {
        pos--;
    }
    return pos;
}

static void emit_chunk_range(
    td3_corpus *corpus,
    size_t doc_idx,
    const char *fallback_title,
    const char *src,
    uint32_t start,
    uint32_t end,
    size_t max_chunk_chars,
    size_t chunk_overlap,
    size_t *io_chunk_idx
) {
    if (end < start) return;
    if (chunk_overlap > max_chunk_chars / 2u) {
        chunk_overlap = max_chunk_chars / 2u;
    }
    if (end == start) {
        td3_chunk_node cn;
        memset(&cn, 0, sizeof(cn));
        cn.doc_idx = doc_idx;
        cn.chunk_idx = (*io_chunk_idx)++;
        cn.byte_start = start;
        cn.byte_end = end;
        cn.chunk_hash = td3_fnv1a_64(src + start, 0);
        cn.heading = arena_strdup(&corpus->arena, fallback_title ? fallback_title : "untitled");
        push_node(corpus, &cn);
        return;
    }

    uint32_t cur = start;
    while (cur < end) {
        uint32_t avail = end - cur;
        uint32_t s_end = end;
        if ((size_t)avail > max_chunk_chars) {
            uint32_t limit = cur + (uint32_t)max_chunk_chars;
            s_end = utf8_backup(src, cur, limit);
            if (s_end <= cur) s_end = limit;

            /* Prefer splitting right after whitespace in the last 25% of the window */
            uint32_t win_lo = cur + (uint32_t)((max_chunk_chars * 3u) / 4u);
            for (uint32_t p = s_end; p > win_lo; --p) {
                unsigned char c = (unsigned char)src[p - 1u];
                if (c == '\n' || c == ' ' || c == '\t' || c == '\r') {
                    s_end = p;
                    break;
                }
            }
        }
        td3_chunk_node cn;
        memset(&cn, 0, sizeof(cn));
        cn.doc_idx = doc_idx;
        cn.chunk_idx = (*io_chunk_idx)++;
        cn.byte_start = cur;
        cn.byte_end = s_end;
        cn.chunk_hash = td3_fnv1a_64(src + cur, s_end - cur);
        extract_heading_label(&corpus->arena, src, cur, s_end, fallback_title, &cn.heading);
        push_node(corpus, &cn);
        if (s_end >= end || chunk_overlap == 0u) {
            cur = s_end;
        } else {
            uint32_t ov = (uint32_t)chunk_overlap;
            uint32_t next_cur = (s_end > cur + ov) ? (s_end - ov) : (cur + 1u);
            next_cur = utf8_backup(src, cur + 1u, next_cur);
            if (next_cur <= cur) next_cur = s_end;
            cur = next_cur;
        }
    }
}

static void ingest_file(
    td3_corpus *corpus,
    uint16_t corpus_id,
    const char *full_path,
    const char *rel_path,
    const char *hash_key_rel,
    int64_t mtime,
    size_t max_chunk_chars,
    size_t chunk_overlap,
    td3_arena *scratch
) {
    size_t len = 0;
    char *src = read_file_ro(full_path, &len);
    if (!src) return;

    td3_arena_reset(scratch);
    td3_doc *doc = td3_parse_document(src, len, scratch);

    td3_doc_entry entry;
    memset(&entry, 0, sizeof(entry));
    entry.corpus_id = corpus_id;
    entry.path = arena_strdup(&corpus->arena, full_path);
    entry.rel_path = arena_strdup(&corpus->arena, rel_path);
    entry.rel_path_hash = td3_fnv1a_64(hash_key_rel, strlen(hash_key_rel));
    entry.content_hash = td3_fnv1a_64(src, len);
    entry.mtime = mtime;

    if (doc->frontmatter.present) {
        if (doc->frontmatter.uuid) entry.uuid = arena_strdup(&corpus->arena, doc->frontmatter.uuid);
        if (doc->frontmatter.creation_date) entry.creation_date = arena_strdup(&corpus->arena, doc->frontmatter.creation_date);
        if (doc->frontmatter.context) entry.context = arena_strdup(&corpus->arena, doc->frontmatter.context);
        if (doc->frontmatter.title) entry.title = arena_strdup(&corpus->arena, doc->frontmatter.title);
    }
    if (!entry.title || !entry.title[0]) {
        /* Try first H1 heading */
        for (const td3_block *b = doc->first_block; b; b = b->next) {
            if (b->kind == TD3_BLK_HEADING && b->heading_level == 1 && b->content_end > b->content_start) {
                size_t hl = b->content_end - b->content_start;
                if (hl > 96u) hl = 96u;
                entry.title = arena_strndup(&corpus->arena, src + b->content_start, hl);
                break;
            }
        }
    }
    if (!entry.title || !entry.title[0]) {
        entry.title = extract_stem(&corpus->arena, rel_path);
    }

    size_t doc_idx = corpus->doc_count;
    entry.first_chunk = corpus->node_count;

    uint32_t body_start = doc->frontmatter.present ? doc->frontmatter.byte_end : 0u;
    size_t chunk_idx = 0;

    if (!doc->first_block) {
        emit_chunk_range(corpus, doc_idx, entry.title, src, body_start, (uint32_t)len,
                         max_chunk_chars, chunk_overlap, &chunk_idx);
    } else {
        uint32_t c_start = doc->first_block->byte_start;
        uint32_t c_end = doc->first_block->byte_end;
        bool has_content = false;

        for (const td3_block *b = doc->first_block; b; b = b->next) {
            bool split_here = false;
            if (has_content) {
                size_t cur_size = c_end - c_start;
                size_t next_size = b->byte_end - c_start;
                if (next_size > max_chunk_chars) {
                    split_here = true;
                } else if (b->kind == TD3_BLK_HEADING && b->heading_level <= 2 && cur_size >= max_chunk_chars / 3u) {
                    split_here = true;
                }
            }
            if (split_here) {
                emit_chunk_range(corpus, doc_idx, entry.title, src, c_start, c_end,
                                 max_chunk_chars, chunk_overlap, &chunk_idx);
                c_start = b->byte_start;
                c_end = b->byte_end;
            } else {
                if (!has_content) c_start = b->byte_start;
                if (b->byte_end > c_end) c_end = b->byte_end;
                has_content = true;
            }
        }
        if (has_content) {
            emit_chunk_range(corpus, doc_idx, entry.title, src, c_start, c_end,
                             max_chunk_chars, chunk_overlap, &chunk_idx);
        }
    }

    entry.chunk_count = chunk_idx;
    push_doc(corpus, &entry);
    td3_free(src);
}

static void scan_dir_rec(
    td3_corpus *corpus,
    uint16_t corpus_id,
    const char *root_name,
    bool qualify_hash,
    const char *dir_path,
    const char *rel_prefix,
    size_t max_docs,
    size_t max_chunk_chars,
    size_t chunk_overlap,
    int depth,
    td3_arena *scratch
) {
    if (depth > 16) return;
    if (max_docs > 0 && corpus->doc_count >= max_docs) return;

    DIR *d = opendir(dir_path);
    if (!d) return;

    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (max_docs > 0 && corpus->doc_count >= max_docs) break;
        const char *name = ent->d_name;
        if (name[0] == '.') continue; /* skip ., .., .git, .obsidian, hidden */

        size_t full_len = strlen(dir_path) + 1u + strlen(name) + 1u;
        char *full_path = (char *)td3_alloc(full_len);
        snprintf(full_path, full_len, "%s/%s", dir_path, name);

        size_t rel_len = (rel_prefix[0] ? strlen(rel_prefix) + 1u : 0u) + strlen(name) + 1u;
        char *rel_path = (char *)td3_alloc(rel_len);
        if (rel_prefix[0]) {
            snprintf(rel_path, rel_len, "%s/%s", rel_prefix, name);
        } else {
            snprintf(rel_path, rel_len, "%s", name);
        }

        struct stat st;
        if (stat(full_path, &st) == 0) {
            if (S_ISDIR(st.st_mode)) {
                scan_dir_rec(corpus, corpus_id, root_name, qualify_hash, full_path, rel_path,
                             max_docs, max_chunk_chars, chunk_overlap, depth + 1, scratch);
            } else if (S_ISREG(st.st_mode) && has_md_ext(name)) {
                if (qualify_hash && root_name && root_name[0]) {
                    size_t hk_len = strlen(root_name) + 1u + strlen(rel_path) + 1u;
                    char *hk = (char *)td3_alloc(hk_len);
                    snprintf(hk, hk_len, "%s/%s", root_name, rel_path);
                    ingest_file(corpus, corpus_id, full_path, rel_path, hk,
                                (int64_t)st.st_mtime, max_chunk_chars, chunk_overlap, scratch);
                    td3_free(hk);
                } else {
                    ingest_file(corpus, corpus_id, full_path, rel_path, rel_path,
                                (int64_t)st.st_mtime, max_chunk_chars, chunk_overlap, scratch);
                }
            }
        }

        td3_free(rel_path);
        td3_free(full_path);
    }

    closedir(d);
}

td3_corpus *td3_corpus_scan_multi(const td3_corpus_root *roots, size_t root_count, size_t max_docs) {
    if (!roots || root_count == 0) return NULL;
    if (root_count > TD3_MAX_CORPUS_ROOTS) root_count = TD3_MAX_CORPUS_ROOTS;

    size_t enabled_count = 0;
    const char *first_dir = NULL;
    for (size_t r = 0; r < root_count; ++r) {
        if (roots[r].enabled && roots[r].root_dir[0]) {
            if (!first_dir) first_dir = roots[r].root_dir;
            enabled_count++;
        }
    }
    if (enabled_count == 0 || !first_dir) return NULL;

    td3_corpus *corpus = (td3_corpus *)td3_calloc(1, sizeof(*corpus));
    td3_arena_init(&corpus->arena, 256u * 1024u);
    corpus->root_dir = arena_strdup(&corpus->arena, first_dir);
    bool qualify = (enabled_count > 1u);

    td3_arena scratch;
    td3_arena_init(&scratch, 128u * 1024u);

    for (size_t r = 0; r < root_count; ++r) {
        if (!roots[r].enabled || !roots[r].root_dir[0]) continue;
        uint16_t cid = (uint16_t)corpus->root_count;
        corpus->roots[corpus->root_count] = roots[r];
        if (!corpus->roots[corpus->root_count].name[0]) {
            const char *base = strrchr(roots[r].root_dir, '/');
            base = base ? (base + 1) : roots[r].root_dir;
            snprintf(corpus->roots[corpus->root_count].name, sizeof(corpus->roots[0].name), "%.63s", base);
        }
        size_t mcc = roots[r].max_chunk_chars ? roots[r].max_chunk_chars : TD3_DEFAULT_CHUNK_CHARS;
        corpus->roots[corpus->root_count].max_chunk_chars = mcc;
        corpus->root_count++;

        scan_dir_rec(corpus, cid, corpus->roots[cid].name, qualify,
                     corpus->roots[cid].root_dir, "", max_docs, mcc,
                     corpus->roots[cid].chunk_overlap, 0, &scratch);
    }
    td3_arena_destroy(&scratch);

    /* Build wikilink lookup maps */
    idx_map_init(&corpus->uuid_map, &corpus->uuid_map_cap, corpus->doc_count + 16u);
    idx_map_init(&corpus->title_map, &corpus->title_map_cap, corpus->doc_count * 2u + 32u);

    for (size_t i = 0; i < corpus->doc_count; ++i) {
        const td3_doc_entry *e = &corpus->docs[i];
        if (e->deleted) continue;
        if (e->uuid && e->uuid[0]) {
            idx_map_put(corpus->uuid_map, corpus->uuid_map_cap, e->uuid, (int64_t)i, false);
        }
        if (e->title && e->title[0]) {
            idx_map_put(corpus->title_map, corpus->title_map_cap, e->title, (int64_t)i, true);
        }
        char *stem = extract_stem(&corpus->arena, e->rel_path);
        if (stem && stem[0]) {
            idx_map_put(corpus->title_map, corpus->title_map_cap, stem, (int64_t)i, true);
        }
    }

    td3_corpus_build_backlinks(corpus);
    return corpus;
}

td3_corpus *td3_corpus_scan(const char *root_dir, size_t max_docs, size_t max_chunk_chars) {
    if (!root_dir || !root_dir[0]) return NULL;
    td3_corpus_root r;
    memset(&r, 0, sizeof(r));
    snprintf(r.name, sizeof(r.name), "root");
    snprintf(r.root_dir, sizeof(r.root_dir), "%s", root_dir);
    r.max_chunk_chars = max_chunk_chars ? max_chunk_chars : TD3_DEFAULT_CHUNK_CHARS;
    r.chunk_overlap = 0u;
    r.enabled = true;
    r.allow_auto_run = false;
    return td3_corpus_scan_multi(&r, 1u, max_docs);
}

const char *td3_corpus_doc_root(const td3_corpus *corpus, int64_t doc_idx) {
    if (!corpus || doc_idx < 0 || (size_t)doc_idx >= corpus->doc_count) return NULL;
    uint16_t cid = corpus->docs[doc_idx].corpus_id;
    if (cid < corpus->root_count && corpus->roots[cid].root_dir[0]) {
        return corpus->roots[cid].root_dir;
    }
    return corpus->root_dir;
}

bool td3_corpus_doc_allow_autorun(const td3_corpus *corpus, int64_t doc_idx) {
    if (!corpus || doc_idx < 0 || (size_t)doc_idx >= corpus->doc_count) return false;
    uint16_t cid = corpus->docs[doc_idx].corpus_id;
    if (cid < corpus->root_count) {
        return corpus->roots[cid].allow_auto_run;
    }
    return false;
}

static char *arena_dup_slice(td3_arena *arena, const char *s, size_t len);

void td3_corpus_rebuild_maps(td3_corpus *corpus) {
    if (!corpus) return;
    td3_free(corpus->uuid_map);
    td3_free(corpus->title_map);
    corpus->uuid_map = NULL;
    corpus->title_map = NULL;
    corpus->uuid_map_cap = 0;
    corpus->title_map_cap = 0;

    idx_map_init(&corpus->uuid_map, &corpus->uuid_map_cap, corpus->doc_count + 16u);
    idx_map_init(&corpus->title_map, &corpus->title_map_cap, corpus->doc_count * 2u + 32u);
    for (size_t i = 0; i < corpus->doc_count; ++i) {
        const td3_doc_entry *e = &corpus->docs[i];
        if (e->deleted) continue;
        if (e->uuid && e->uuid[0]) {
            idx_map_put(corpus->uuid_map, corpus->uuid_map_cap, e->uuid, (int64_t)i, false);
        }
        if (e->title && e->title[0]) {
            idx_map_put(corpus->title_map, corpus->title_map_cap, e->title, (int64_t)i, true);
        }
        char *stem = extract_stem(&corpus->arena, e->rel_path);
        if (stem && stem[0]) {
            idx_map_put(corpus->title_map, corpus->title_map_cap, stem, (int64_t)i, true);
        }
    }
}

static void doc_add_backlink(td3_doc_entry *dst, int64_t src_doc_idx) {
    for (size_t i = 0; i < dst->backlink_count; ++i) {
        if (dst->backlinks[i] == src_doc_idx) return;
    }
    if (dst->backlink_count == dst->backlink_cap) {
        size_t ncap = dst->backlink_cap ? dst->backlink_cap * 2u : 8u;
        dst->backlinks = (int64_t *)td3_realloc(dst->backlinks, ncap * sizeof(int64_t));
        dst->backlink_cap = ncap;
    }
    dst->backlinks[dst->backlink_count++] = src_doc_idx;
}

static void collect_backlinks_inlines(td3_corpus *corpus, int64_t src_doc_idx, const td3_inline *inl) {
    for (const td3_inline *it = inl; it; it = it->next) {
        if (it->kind == TD3_INL_WIKILINK && it->target && it->target[0]) {
            int64_t dst = td3_corpus_resolve_wikilink(corpus, it->target);
            if (dst >= 0 && (size_t)dst < corpus->doc_count && dst != src_doc_idx &&
                !corpus->docs[dst].deleted) {
                doc_add_backlink(&corpus->docs[dst], src_doc_idx);
            }
        }
        if (it->first_child) {
            collect_backlinks_inlines(corpus, src_doc_idx, it->first_child);
        }
    }
}

static void collect_backlinks_blocks(td3_corpus *corpus, int64_t src_doc_idx, const td3_block *blk) {
    for (const td3_block *b = blk; b; b = b->next) {
        if (b->inlines) collect_backlinks_inlines(corpus, src_doc_idx, b->inlines);
        if (b->first_child) collect_backlinks_blocks(corpus, src_doc_idx, b->first_child);
        if (b->kind == TD3_BLK_TABLE && b->table_cells) {
            size_t total = b->table_rows * b->table_cols;
            for (size_t i = 0; i < total; ++i) {
                if (b->table_cells[i].inlines) {
                    collect_backlinks_inlines(corpus, src_doc_idx, b->table_cells[i].inlines);
                }
            }
        }
    }
}

void td3_corpus_build_backlinks(td3_corpus *corpus) {
    if (!corpus) return;
    for (size_t i = 0; i < corpus->doc_count; ++i) {
        corpus->docs[i].backlink_count = 0;
    }
    td3_arena scratch;
    td3_arena_init(&scratch, 64u * 1024u);
    for (size_t i = 0; i < corpus->doc_count; ++i) {
        if (corpus->docs[i].deleted || !corpus->docs[i].path) continue;
        size_t len = 0;
        char *src = read_file_ro(corpus->docs[i].path, &len);
        if (!src) continue;
        td3_arena_reset(&scratch);
        td3_doc *doc = td3_parse_document(src, len, &scratch);
        if (doc) collect_backlinks_blocks(corpus, (int64_t)i, doc->first_block);
        td3_free(src);
    }
    td3_arena_destroy(&scratch);
}

void td3_corpus_update_doc_backlinks(
    td3_corpus *corpus,
    int64_t src_doc_idx,
    const char *content,
    size_t content_len
) {
    if (!corpus || src_doc_idx < 0 || (size_t)src_doc_idx >= corpus->doc_count) return;
    for (size_t i = 0; i < corpus->doc_count; ++i) {
        td3_doc_entry *d = &corpus->docs[i];
        for (size_t j = 0; j < d->backlink_count; ) {
            if (d->backlinks[j] == src_doc_idx) {
                d->backlinks[j] = d->backlinks[--d->backlink_count];
            } else {
                j++;
            }
        }
    }
    if (!content || content_len == 0 || corpus->docs[src_doc_idx].deleted) return;
    td3_arena scratch;
    td3_arena_init(&scratch, 32u * 1024u);
    td3_doc *doc = td3_parse_document(content, content_len, &scratch);
    if (doc) collect_backlinks_blocks(corpus, src_doc_idx, doc->first_block);
    td3_arena_destroy(&scratch);
}

size_t td3_corpus_backlink_count(const td3_corpus *corpus, int64_t doc_idx) {
    if (!corpus || doc_idx < 0 || (size_t)doc_idx >= corpus->doc_count) return 0;
    return corpus->docs[doc_idx].backlink_count;
}

int64_t td3_corpus_add_doc(
    td3_corpus *corpus,
    const char *abs_path,
    const char *rel_path,
    const char *content,
    size_t content_len,
    td3_vec3 initial_pos,
    uint32_t initial_cluster
) {
    if (!corpus || !abs_path || !abs_path[0] || !rel_path || !rel_path[0]) {
        return -1;
    }
    if (!content) content = "";

    td3_arena scratch;
    td3_arena_init(&scratch, 32u * 1024u);
    td3_doc *parsed = td3_parse_document(content, content_len, &scratch);

    if (corpus->doc_count == corpus->doc_cap) {
        size_t ncap = corpus->doc_cap ? corpus->doc_cap * 2u : 64u;
        corpus->docs = (td3_doc_entry *)td3_realloc(corpus->docs, ncap * sizeof(*corpus->docs));
        corpus->doc_cap = ncap;
    }
    size_t doc_idx = corpus->doc_count++;
    td3_doc_entry *e = &corpus->docs[doc_idx];
    memset(e, 0, sizeof(*e));
    e->path = arena_dup_slice(&corpus->arena, abs_path, strlen(abs_path));
    e->rel_path = arena_dup_slice(&corpus->arena, rel_path, strlen(rel_path));
    e->rel_path_hash = td3_fnv1a_64(e->rel_path, strlen(e->rel_path));
    e->content_hash = td3_fnv1a_64(content, content_len);
    e->first_chunk = corpus->node_count;
    e->chunk_count = 1u;

    if (parsed) {
        if (parsed->frontmatter.uuid && parsed->frontmatter.uuid[0]) {
            e->uuid = arena_dup_slice(&corpus->arena, parsed->frontmatter.uuid, strlen(parsed->frontmatter.uuid));
        }
        if (parsed->frontmatter.creation_date && parsed->frontmatter.creation_date[0]) {
            e->creation_date = arena_dup_slice(&corpus->arena, parsed->frontmatter.creation_date,
                                               strlen(parsed->frontmatter.creation_date));
        }
        if (parsed->frontmatter.context && parsed->frontmatter.context[0]) {
            e->context = arena_dup_slice(&corpus->arena, parsed->frontmatter.context,
                                         strlen(parsed->frontmatter.context));
        }
        if (parsed->frontmatter.title && parsed->frontmatter.title[0]) {
            e->title = arena_dup_slice(&corpus->arena, parsed->frontmatter.title,
                                       strlen(parsed->frontmatter.title));
        }
    }
    if (!e->title || !e->title[0]) {
        e->title = extract_stem(&corpus->arena, e->rel_path);
    }

    if (corpus->node_count == corpus->node_cap) {
        size_t ncap = corpus->node_cap ? corpus->node_cap * 2u : 128u;
        corpus->nodes = (td3_chunk_node *)td3_realloc(corpus->nodes, ncap * sizeof(*corpus->nodes));
        corpus->node_cap = ncap;
    }
    size_t node_idx = corpus->node_count++;
    td3_chunk_node *cn = &corpus->nodes[node_idx];
    memset(cn, 0, sizeof(*cn));
    cn->doc_idx = doc_idx;
    cn->chunk_idx = 0u;
    cn->byte_start = 0u;
    cn->byte_end = (uint32_t)content_len;
    cn->chunk_hash = e->content_hash;
    cn->heading = e->title;
    cn->pos3d = initial_pos;
    cn->cluster_id = initial_cluster;

    if (corpus->embeddings && corpus->embed_dim > 0) {
        size_t old_floats = node_idx * (size_t)corpus->embed_dim;
        size_t new_floats = corpus->node_count * (size_t)corpus->embed_dim;
        corpus->embeddings = (float *)td3_realloc(corpus->embeddings, new_floats * sizeof(float));
        memset(corpus->embeddings + old_floats, 0, (size_t)corpus->embed_dim * sizeof(float));
    }

    td3_corpus_rebuild_maps(corpus);
    if (content && content_len > 0) {
        td3_corpus_update_doc_backlinks(corpus, (int64_t)doc_idx, content, content_len);
    }
    td3_arena_destroy(&scratch);
    return (int64_t)doc_idx;
}

bool td3_corpus_refresh_doc(
    td3_corpus *corpus,
    int64_t doc_idx,
    const char *content,
    size_t content_len
) {
    if (!corpus || doc_idx < 0 || (size_t)doc_idx >= corpus->doc_count) return false;
    if (!content) content = "";

    td3_doc_entry *e = &corpus->docs[doc_idx];
    uint64_t new_hash = td3_fnv1a_64(content, content_len);
    e->content_hash = new_hash;
    if (e->first_chunk < corpus->node_count) {
        corpus->nodes[e->first_chunk].chunk_hash = new_hash;
        if (e->chunk_count == 1u) {
            corpus->nodes[e->first_chunk].byte_end = (uint32_t)content_len;
        }
    }

    td3_arena scratch;
    td3_arena_init(&scratch, 32u * 1024u);
    td3_doc *parsed = td3_parse_document(content, content_len, &scratch);

    bool title_changed = false;
    bool map_dirty = false;
    if (parsed) {
        char heading_buf[256] = {0};
        const char *new_title = parsed->frontmatter.title;
        if (!new_title || !new_title[0]) {
            for (const td3_block *b = parsed->first_block; b; b = b->next) {
                if (b->kind == TD3_BLK_HEADING && b->inlines) {
                    size_t w = 0;
                    for (const td3_inline *inl = b->inlines; inl && w + 1u < sizeof(heading_buf); inl = inl->next) {
                        if (inl->text && inl->text_len > 0) {
                            size_t cp = inl->text_len;
                            if (w + cp >= sizeof(heading_buf)) cp = sizeof(heading_buf) - 1u - w;
                            memcpy(heading_buf + w, inl->text, cp);
                            w += cp;
                        }
                    }
                    heading_buf[w] = '\0';
                    if (w > 0) new_title = heading_buf;
                    break;
                }
            }
        }
        if (new_title && new_title[0]) {
            if (!e->title || strcmp(e->title, new_title) != 0) {
                e->title = arena_dup_slice(&corpus->arena, new_title, strlen(new_title));
                if (e->first_chunk < corpus->node_count) {
                    corpus->nodes[e->first_chunk].heading = e->title;
                }
                title_changed = true;
                map_dirty = true;
            }
        }
        if (parsed->frontmatter.uuid && parsed->frontmatter.uuid[0]) {
            if (!e->uuid || strcmp(e->uuid, parsed->frontmatter.uuid) != 0) {
                e->uuid = arena_dup_slice(&corpus->arena, parsed->frontmatter.uuid,
                                          strlen(parsed->frontmatter.uuid));
                map_dirty = true;
            }
        }
    }
    if (map_dirty) {
        td3_corpus_rebuild_maps(corpus);
    }
    td3_corpus_update_doc_backlinks(corpus, doc_idx, content, content_len);
    td3_arena_destroy(&scratch);
    return title_changed;
}

void td3_corpus_destroy(td3_corpus *corpus) {
    if (!corpus) return;
    for (size_t i = 0; i < corpus->doc_count; ++i) {
        td3_free(corpus->docs[i].backlinks);
    }
    td3_free(corpus->uuid_map);
    td3_free(corpus->title_map);
    td3_free(corpus->embeddings);
    td3_free(corpus->nodes);
    td3_free(corpus->docs);
    td3_arena_destroy(&corpus->arena);
    td3_free(corpus);
}

bool td3_corpus_alloc_embeddings(td3_corpus *corpus, uint32_t embed_dim) {
    if (!corpus || embed_dim == 0) return false;
    if (corpus->embeddings && corpus->embed_dim == embed_dim) {
        return true;
    }
    td3_free(corpus->embeddings);
    corpus->embed_dim = embed_dim;
    size_t total = corpus->node_count * (size_t)embed_dim;
    if (total == 0) {
        corpus->embeddings = NULL;
        return true;
    }
    corpus->embeddings = (float *)td3_calloc(total, sizeof(float));
    return corpus->embeddings != NULL;
}

int64_t td3_corpus_resolve_wikilink(const td3_corpus *corpus, const char *target) {
    if (!corpus || !target || !target[0]) return -1;
    while (*target == ' ' || *target == '\t') target++;
    const char *hash = strchr(target, '#');
    size_t len = hash ? (size_t)(hash - target) : strlen(target);
    while (len > 0 && (target[len - 1u] == ' ' || target[len - 1u] == '\t')) len--;
    if (len == 0) return -1;

    char clean[512];
    if (len >= sizeof(clean)) len = sizeof(clean) - 1u;
    memcpy(clean, target, len);
    clean[len] = '\0';

    int64_t hit = idx_map_get(corpus->uuid_map, corpus->uuid_map_cap, clean, false);
    if (hit >= 0) return hit;
    return idx_map_get(corpus->title_map, corpus->title_map_cap, clean, true);
}

static int64_t idx_map_get_exact_span(
    const td3_idx_slot *map,
    size_t cap,
    const char *s,
    size_t len,
    const char **out_key
) {
    if (!map || !s || len == 0 || cap == 0) return -1;
    uint64_t h = td3_fnv1a_64_lower(s, len);
    size_t mask = cap - 1u;
    size_t idx = (size_t)h & mask;
    for (size_t i = 0; i < cap; ++i) {
        const td3_idx_slot *sl = &map[(idx + i) & mask];
        if (!sl->occupied) return -1;
        if (sl->hash == h && strlen(sl->key) == len && memcmp(sl->key, s, len) == 0) {
            if (out_key) *out_key = sl->key;
            return sl->doc_idx;
        }
    }
    return -1;
}

static bool is_autolink_delim(unsigned char c) {
    if (c <= 0x20u) return true;
    switch (c) {
        case '.': case ',': case ';': case ':': case '!': case '?':
        case '(': case ')': case '[': case ']': case '{': case '}':
        case '<': case '>': case '/': case '"': case '\'': case '`':
            return true;
        default:
            return false;
    }
}

static char *arena_dup_slice(td3_arena *arena, const char *s, size_t len) {
    char *p = (char *)td3_arena_alloc(arena, len + 1u, 1u);
    if (len > 0) memcpy(p, s, len);
    p[len] = '\0';
    return p;
}

typedef struct al_match {
    size_t start;
    size_t end;
    const char *target;
} al_match;

static td3_inline *autolink_text_node(
    const td3_corpus *corpus,
    int64_t self_doc_idx,
    td3_inline *inl,
    td3_arena *arena
) {
    if (!inl->text || inl->text_len < 4u) return inl;
    const char *text = inl->text;
    size_t len = inl->text_len;

    /* Collect word boundaries */
    size_t wcap = 64u;
    size_t nwords = 0;
    size_t *wstart = (size_t *)td3_alloc(wcap * sizeof(size_t));
    size_t *wend = (size_t *)td3_alloc(wcap * sizeof(size_t));

    size_t pos = 0;
    while (pos < len) {
        while (pos < len && is_autolink_delim((unsigned char)text[pos])) pos++;
        if (pos >= len) break;
        size_t ws = pos;
        while (pos < len && !is_autolink_delim((unsigned char)text[pos])) pos++;
        if (nwords == wcap) {
            wcap *= 2u;
            wstart = (size_t *)td3_realloc(wstart, wcap * sizeof(size_t));
            wend = (size_t *)td3_realloc(wend, wcap * sizeof(size_t));
        }
        wstart[nwords] = ws;
        wend[nwords] = pos;
        nwords++;
    }

    if (nwords == 0) {
        td3_free(wstart);
        td3_free(wend);
        return inl;
    }

    al_match *matches = NULL;
    size_t mcount = 0;
    size_t mcap = 0;

    for (size_t i = 0; i < nwords; ) {
        size_t max_n = nwords - i;
        if (max_n > 8u) max_n = 8u;
        bool matched = false;
        for (size_t n = max_n; n >= 1u; --n) {
            size_t ms = wstart[i];
            size_t me = wend[i + n - 1u];
            size_t slen = me - ms;
            if (slen < 4u) continue;
            const char *mkey = NULL;
            int64_t di = idx_map_get_exact_span(corpus->title_map, corpus->title_map_cap,
                                                text + ms, slen, &mkey);
            if (di >= 0 && di != self_doc_idx && mkey) {
                if (mcount == mcap) {
                    mcap = mcap ? mcap * 2u : 8u;
                    matches = (al_match *)td3_realloc(matches, mcap * sizeof(*matches));
                }
                matches[mcount++] = (al_match){ms, me, mkey};
                i += n;
                matched = true;
                break;
            }
        }
        if (!matched) i++;
    }

    td3_free(wstart);
    td3_free(wend);

    if (mcount == 0) {
        td3_free(matches);
        return inl;
    }

    td3_inline *head = NULL;
    td3_inline *tail = NULL;
    td3_inline *orig_next = inl->next;
    uint32_t base = inl->byte_start;
    size_t cur = 0;

    for (size_t m = 0; m < mcount; ++m) {
        if (matches[m].start > cur) {
            size_t tl = matches[m].start - cur;
            td3_inline *tn = (td3_inline *)td3_arena_alloc(arena, sizeof(*tn), _Alignof(td3_inline));
            memset(tn, 0, sizeof(*tn));
            tn->kind = TD3_INL_TEXT;
            tn->byte_start = base + (uint32_t)cur;
            tn->byte_end = base + (uint32_t)matches[m].start;
            tn->content_start = tn->byte_start;
            tn->content_end = tn->byte_end;
            tn->text = arena_dup_slice(arena, text + cur, tl);
            tn->text_len = tl;
            if (!head) head = tn;
            else tail->next = tn;
            tail = tn;
        }
        size_t wl_len = matches[m].end - matches[m].start;
        td3_inline *wn = (td3_inline *)td3_arena_alloc(arena, sizeof(*wn), _Alignof(td3_inline));
        memset(wn, 0, sizeof(*wn));
        wn->kind = TD3_INL_WIKILINK;
        wn->byte_start = base + (uint32_t)matches[m].start;
        wn->byte_end = base + (uint32_t)matches[m].end;
        wn->content_start = wn->byte_start;
        wn->content_end = wn->byte_end;
        wn->text = arena_dup_slice(arena, text + matches[m].start, wl_len);
        wn->text_len = wl_len;
        wn->target = matches[m].target;
        wn->target_len = strlen(matches[m].target);
        if (!head) head = wn;
        else tail->next = wn;
        tail = wn;
        cur = matches[m].end;
    }

    if (cur < len) {
        size_t tl = len - cur;
        td3_inline *tn = (td3_inline *)td3_arena_alloc(arena, sizeof(*tn), _Alignof(td3_inline));
        memset(tn, 0, sizeof(*tn));
        tn->kind = TD3_INL_TEXT;
        tn->byte_start = base + (uint32_t)cur;
        tn->byte_end = base + (uint32_t)len;
        tn->content_start = tn->byte_start;
        tn->content_end = tn->byte_end;
        tn->text = arena_dup_slice(arena, text + cur, tl);
        tn->text_len = tl;
        if (!head) head = tn;
        else tail->next = tn;
        tail = tn;
    }

    td3_free(matches);
    tail->next = orig_next;
    return head;
}

static td3_inline *autolink_inlines(
    const td3_corpus *corpus,
    int64_t self_doc_idx,
    td3_inline *inl,
    td3_arena *arena
) {
    td3_inline *head = NULL;
    td3_inline **prev_next = &head;
    while (inl) {
        td3_inline *next = inl->next;
        if (inl->kind == TD3_INL_TEXT) {
            td3_inline *rep = autolink_text_node(corpus, self_doc_idx, inl, arena);
            *prev_next = rep;
            td3_inline *walk = rep;
            while (walk->next && walk->next != next) walk = walk->next;
            prev_next = &walk->next;
        } else {
            if (inl->kind == TD3_INL_STRONG || inl->kind == TD3_INL_EM || inl->kind == TD3_INL_STRIKE) {
                inl->first_child = autolink_inlines(corpus, self_doc_idx, inl->first_child, arena);
            }
            *prev_next = inl;
            prev_next = &inl->next;
        }
        inl = next;
    }
    return head;
}

static void autolink_blocks(
    const td3_corpus *corpus,
    int64_t self_doc_idx,
    td3_block *blk,
    td3_arena *arena
) {
    for (; blk; blk = blk->next) {
        switch (blk->kind) {
            case TD3_BLK_PARAGRAPH:
            case TD3_BLK_LIST_ITEM:
                blk->inlines = autolink_inlines(corpus, self_doc_idx, blk->inlines, arena);
                break;
            case TD3_BLK_BLOCKQUOTE:
            case TD3_BLK_LIST:
                autolink_blocks(corpus, self_doc_idx, blk->first_child, arena);
                break;
            case TD3_BLK_TABLE:
                for (size_t r = 1u; r < blk->table_rows; ++r) {
                    for (size_t c = 0; c < blk->table_cols; ++c) {
                        td3_table_cell *tc = &blk->table_cells[r * blk->table_cols + c];
                        tc->inlines = autolink_inlines(corpus, self_doc_idx, tc->inlines, arena);
                    }
                }
                break;
            case TD3_BLK_HEADING:
            case TD3_BLK_CODE_FENCE:
            case TD3_BLK_MATH_DISPLAY:
            case TD3_BLK_HR:
                break;
        }
    }
}

void td3_corpus_apply_autolinks(
    const td3_corpus *corpus,
    int64_t self_doc_idx,
    td3_doc *doc,
    td3_arena *arena
) {
    if (!corpus || !corpus->title_map || !doc || !arena) return;
    autolink_blocks(corpus, self_doc_idx, doc->first_block, arena);
}

char *td3_corpus_read_chunk_text(const td3_corpus *corpus, size_t node_idx, size_t *out_len) {
    if (!corpus || node_idx >= corpus->node_count) return NULL;
    const td3_chunk_node *cn = &corpus->nodes[node_idx];
    const td3_doc_entry *doc = &corpus->docs[cn->doc_idx];
    if (cn->byte_end < cn->byte_start) return NULL;

    FILE *f = fopen(doc->path, "rb");
    if (!f) return NULL;
    size_t span = (size_t)(cn->byte_end - cn->byte_start);
    if (fseek(f, (long)cn->byte_start, SEEK_SET) != 0) {
        fclose(f);
        return NULL;
    }
    char *buf = (char *)td3_alloc(span + 1u);
    size_t got = (span > 0) ? fread(buf, 1, span, f) : 0;
    fclose(f);
    buf[got] = '\0';
    if (out_len) *out_len = got;
    return buf;
}

static bool is_region_stopword(const char *w) {
    static const char *const stops[] = {
        "the", "and", "for", "with", "from", "that", "this", "into", "over", "about",
        "are", "was", "were", "has", "have", "had", "not", "but", "can", "will",
        "all", "its", "our", "out", "new", "use", "using", "via", "how", "why", "what",
        "der", "die", "das", "und", "ein", "eine", "einer", "eines", "einem", "einen",
        "mit", "von", "vom", "für", "auf", "aus", "den", "dem", "des", "ist", "sind",
        "nicht", "auch", "wie", "bei", "nach", "über", "unter", "zum", "zur", "als",
        "notes", "note", "wiki", "docs", "doc", "index", "readme", "untitled", "draft",
        "http", "https", "www", "com", "org", "html", "pdf", "png", "jpg", "jpeg",
        "section", "chapter", "part", "page", "file", "list", "info", "data",
        NULL
    };
    for (size_t i = 0; stops[i]; ++i) {
        if (strcmp(w, stops[i]) == 0) return true;
    }
    return false;
}

typedef struct reg_term {
    bool occupied;
    uint64_t hash;
    char key[40];
    char display[40];
    uint32_t tf[TD3_MAX_SUB_REGIONS];
    uint32_t last_doc[TD3_MAX_SUB_REGIONS];
    uint32_t df_docs;
    uint32_t last_df_doc;
} reg_term;

static void reg_term_insert(
    reg_term *table,
    size_t cap,
    const char *raw,
    size_t len,
    uint32_t bucket,
    uint32_t doc_stamp
) {
    if (len < 3u || len >= 39u || bucket >= TD3_MAX_SUB_REGIONS) return;
    bool has_letter = false;
    char key[40];
    char disp[40];
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)raw[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c >= 0x80u) has_letter = true;
        key[i] = (char)((c >= 'A' && c <= 'Z') ? (c + 32u) : c);
        disp[i] = (char)c;
    }
    key[len] = '\0';
    disp[len] = '\0';
    if (!has_letter || is_region_stopword(key)) return;
    if (disp[0] >= 'a' && disp[0] <= 'z') disp[0] = (char)(disp[0] - 32);

    uint64_t h = td3_fnv1a_64(key, len);
    size_t mask = cap - 1u;
    size_t idx = (size_t)h & mask;
    for (size_t i = 0; i < cap; ++i) {
        reg_term *t = &table[(idx + i) & mask];
        if (!t->occupied) {
            t->occupied = true;
            t->hash = h;
            memcpy(t->key, key, len + 1u);
            memcpy(t->display, disp, len + 1u);
            t->tf[bucket] = 1u;
            t->last_doc[bucket] = doc_stamp;
            t->df_docs = 1u;
            t->last_df_doc = doc_stamp;
            return;
        }
        if (t->hash == h && strcmp(t->key, key) == 0) {
            if (t->last_doc[bucket] != doc_stamp) {
                t->last_doc[bucket] = doc_stamp;
                t->tf[bucket]++;
            }
            if (t->last_df_doc != doc_stamp) {
                t->last_df_doc = doc_stamp;
                t->df_docs++;
            }
            return;
        }
    }
}

static bool is_reg_tok_sep(unsigned char c) {
    if (c <= 0x20u) return true;
    if (c < 0x80u) {
        return !((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                 (c >= '0' && c <= '9') || c == '-' || c == '_');
    }
    return false;
}

static void reg_extract_tokens(
    reg_term *table,
    size_t cap,
    const char *text,
    uint32_t bucket,
    uint32_t doc_stamp
) {
    if (!text || !text[0]) return;
    size_t i = 0;
    while (text[i]) {
        while (text[i] && is_reg_tok_sep((unsigned char)text[i])) i++;
        if (!text[i]) break;
        size_t s = i;
        while (text[i] && !is_reg_tok_sep((unsigned char)text[i])) i++;
        size_t l = i - s;
        if (l >= 3u && l < 39u) {
            while (l > 0 && (text[s] == '-' || text[s] == '_')) { s++; l--; }
            while (l > 0 && (text[s + l - 1u] == '-' || text[s + l - 1u] == '_')) { l--; }
            if (l >= 3u && !(l == 2u && text[s] == 'm' && text[s + 1u] == 'd')) {
                reg_term_insert(table, cap, text + s, l, bucket, doc_stamp);
            }
        }
    }
}

static void compute_bucket_labels(
    const td3_corpus *corpus,
    const uint32_t *node_bucket,
    size_t num_buckets,
    td3_region_label *out_labels
) {
    memset(out_labels, 0, num_buckets * sizeof(*out_labels));
    for (size_t i = 0; i < corpus->node_count; ++i) {
        uint32_t b = node_bucket[i];
        if (b >= num_buckets) continue;
        const td3_chunk_node *cn = &corpus->nodes[i];
        out_labels[b].centroid.x += cn->pos3d.x;
        out_labels[b].centroid.y += cn->pos3d.y;
        out_labels[b].centroid.z += cn->pos3d.z;
        out_labels[b].node_count++;
    }
    for (size_t b = 0; b < num_buckets; ++b) {
        if (out_labels[b].node_count > 0) {
            float inv = 1.0f / (float)out_labels[b].node_count;
            out_labels[b].centroid.x *= inv;
            out_labels[b].centroid.y *= inv;
            out_labels[b].centroid.z *= inv;
        }
    }

    size_t table_cap = 16384u;
    while (table_cap < corpus->doc_count * 8u && table_cap < 262144u) table_cap *= 2u;
    reg_term *table = (reg_term *)td3_calloc(table_cap, sizeof(*table));

    size_t total_docs = corpus->doc_count > 0 ? corpus->doc_count : 1u;
    for (size_t d = 0; d < corpus->doc_count; ++d) {
        const td3_doc_entry *de = &corpus->docs[d];
        if (de->first_chunk >= corpus->node_count) continue;
        uint32_t b = node_bucket[de->first_chunk];
        if (b >= num_buckets) continue;
        uint32_t stamp = (uint32_t)(d + 1u);
        reg_extract_tokens(table, table_cap, de->title, b, stamp);
        reg_extract_tokens(table, table_cap, de->context, b, stamp);
        reg_extract_tokens(table, table_cap, corpus->nodes[de->first_chunk].heading, b, stamp);
        if (de->rel_path) {
            const char *slash = strrchr(de->rel_path, '/');
            if (slash) {
                char dir_buf[256];
                size_t dl = (size_t)(slash - de->rel_path);
                if (dl >= sizeof(dir_buf)) dl = sizeof(dir_buf) - 1u;
                memcpy(dir_buf, de->rel_path, dl);
                dir_buf[dl] = '\0';
                reg_extract_tokens(table, table_cap, dir_buf, b, stamp);
            }
        }
    }

    for (size_t b = 0; b < num_buckets; ++b) {
        if (out_labels[b].node_count == 0) continue;
        const reg_term *best[3] = {NULL, NULL, NULL};
        float best_score[3] = {0.0f, 0.0f, 0.0f};

        for (size_t i = 0; i < table_cap; ++i) {
            const reg_term *t = &table[i];
            if (!t->occupied || t->tf[b] == 0) continue;
            uint32_t spread = 0;
            for (size_t k = 0; k < num_buckets; ++k) {
                if (t->tf[k] > 0) spread++;
            }
            if (spread == 0) spread = 1u;
            float idf = logf(1.0f + (float)total_docs / (1.0f + (float)t->df_docs));
            float score = (float)t->tf[b] * idf / (float)spread;
            for (int slot = 0; slot < 3; ++slot) {
                if (score > best_score[slot]) {
                    for (int m = 2; m > slot; --m) {
                        best[m] = best[m - 1];
                        best_score[m] = best_score[m - 1];
                    }
                    best[slot] = t;
                    best_score[slot] = score;
                    break;
                }
            }
        }

        if (best[0]) {
            size_t pos = 0;
            for (int k = 0; k < 3 && best[k]; ++k) {
                if (k > 0 && pos + 4u < sizeof(out_labels[b].label)) {
                    memcpy(out_labels[b].label + pos, " · ", 4u);
                    pos += 4u;
                }
                size_t tl = strlen(best[k]->display);
                if (pos + tl + 1u >= sizeof(out_labels[b].label)) break;
                memcpy(out_labels[b].label + pos, best[k]->display, tl);
                pos += tl;
            }
            out_labels[b].label[pos] = '\0';
        } else {
            float best_d2 = 1e30f;
            const char *fb_title = NULL;
            for (size_t i = 0; i < corpus->node_count; ++i) {
                if (node_bucket[i] != (uint32_t)b) continue;
                const td3_chunk_node *cn = &corpus->nodes[i];
                float dx = cn->pos3d.x - out_labels[b].centroid.x;
                float dy = cn->pos3d.y - out_labels[b].centroid.y;
                float dz = cn->pos3d.z - out_labels[b].centroid.z;
                float d2 = dx * dx + dy * dy + dz * dz;
                if (d2 < best_d2 && corpus->docs[cn->doc_idx].title) {
                    best_d2 = d2;
                    fb_title = corpus->docs[cn->doc_idx].title;
                }
            }
            if (fb_title) {
                snprintf(out_labels[b].label, sizeof(out_labels[b].label), "%s", fb_title);
            }
        }
    }

    td3_free(table);
}

size_t td3_corpus_compute_regions(
    const td3_corpus *corpus,
    td3_region_label *out_regions,
    size_t max_regions
) {
    if (!corpus || !out_regions || max_regions == 0 || corpus->node_count == 0) return 0;
    size_t rc = max_regions < TD3_MAX_REGIONS ? max_regions : TD3_MAX_REGIONS;
    uint32_t *buckets = (uint32_t *)td3_alloc(corpus->node_count * sizeof(uint32_t));
    for (size_t i = 0; i < corpus->node_count; ++i) {
        uint32_t c = corpus->nodes[i].cluster_id & (TD3_MAX_REGIONS - 1u);
        buckets[i] = (c < rc) ? c : UINT32_MAX;
    }
    compute_bucket_labels(corpus, buckets, rc, out_regions);
    for (size_t c = 0; c < rc; ++c) {
        out_regions[c].cluster_id = (uint32_t)c;
    }
    td3_free(buckets);
    return rc;
}

static float dist2_vec3(td3_vec3 a, td3_vec3 b) {
    float dx = a.x - b.x;
    float dy = a.y - b.y;
    float dz = a.z - b.z;
    return dx * dx + dy * dy + dz * dz;
}

size_t td3_corpus_compute_subregions(
    const td3_corpus *corpus,
    td3_region_label *out_subs,
    size_t max_subs
) {
    if (!corpus || !out_subs || max_subs == 0 || corpus->node_count == 0) return 0;
    size_t sc = max_subs < TD3_MAX_SUB_REGIONS ? max_subs : TD3_MAX_SUB_REGIONS;
    uint32_t *buckets = (uint32_t *)td3_alloc(corpus->node_count * sizeof(uint32_t));
    for (size_t i = 0; i < corpus->node_count; ++i) buckets[i] = UINT32_MAX;

    size_t *members = (size_t *)td3_alloc(corpus->node_count * sizeof(size_t));
    uint32_t *assign = (uint32_t *)td3_alloc(corpus->node_count * sizeof(uint32_t));

    for (uint32_t c = 0; c < TD3_MAX_REGIONS; ++c) {
        uint32_t base_b = c * TD3_SUB_REGIONS_PER_CLUSTER;
        if (base_b + TD3_SUB_REGIONS_PER_CLUSTER > sc) break;

        size_t mcount = 0;
        td3_vec3 mean = {0.0f, 0.0f, 0.0f};
        for (size_t i = 0; i < corpus->node_count; ++i) {
            if ((corpus->nodes[i].cluster_id & (TD3_MAX_REGIONS - 1u)) == c) {
                members[mcount++] = i;
                mean.x += corpus->nodes[i].pos3d.x;
                mean.y += corpus->nodes[i].pos3d.y;
                mean.z += corpus->nodes[i].pos3d.z;
            }
        }
        if (mcount < TD3_SUB_REGIONS_PER_CLUSTER) continue;

        float inv = 1.0f / (float)mcount;
        mean.x *= inv;
        mean.y *= inv;
        mean.z *= inv;

        /* Deterministic farthest-point seeding for 3 sub-centroids */
        td3_vec3 ctr[TD3_SUB_REGIONS_PER_CLUSTER];
        size_t s0 = 0;
        float best_d = -1.0f;
        for (size_t m = 0; m < mcount; ++m) {
            float d = dist2_vec3(corpus->nodes[members[m]].pos3d, mean);
            if (d > best_d) { best_d = d; s0 = m; }
        }
        ctr[0] = corpus->nodes[members[s0]].pos3d;

        size_t s1 = 0;
        best_d = -1.0f;
        for (size_t m = 0; m < mcount; ++m) {
            float d = dist2_vec3(corpus->nodes[members[m]].pos3d, ctr[0]);
            if (d > best_d) { best_d = d; s1 = m; }
        }
        ctr[1] = corpus->nodes[members[s1]].pos3d;

        size_t s2 = 0;
        best_d = -1.0f;
        for (size_t m = 0; m < mcount; ++m) {
            td3_vec3 p = corpus->nodes[members[m]].pos3d;
            float d0 = dist2_vec3(p, ctr[0]);
            float d1 = dist2_vec3(p, ctr[1]);
            float dm = d0 < d1 ? d0 : d1;
            if (dm > best_d) { best_d = dm; s2 = m; }
        }
        ctr[2] = corpus->nodes[members[s2]].pos3d;

        /* 8 iterations of Lloyd's 3-means */
        for (int it = 0; it < 8; ++it) {
            td3_vec3 sum[TD3_SUB_REGIONS_PER_CLUSTER] = {{0}};
            size_t cnt[TD3_SUB_REGIONS_PER_CLUSTER] = {0};
            for (size_t m = 0; m < mcount; ++m) {
                td3_vec3 p = corpus->nodes[members[m]].pos3d;
                uint32_t best_k = 0;
                float bd = dist2_vec3(p, ctr[0]);
                for (uint32_t k = 1u; k < TD3_SUB_REGIONS_PER_CLUSTER; ++k) {
                    float d = dist2_vec3(p, ctr[k]);
                    if (d < bd) { bd = d; best_k = k; }
                }
                assign[m] = best_k;
                sum[best_k].x += p.x;
                sum[best_k].y += p.y;
                sum[best_k].z += p.z;
                cnt[best_k]++;
            }
            for (uint32_t k = 0; k < TD3_SUB_REGIONS_PER_CLUSTER; ++k) {
                if (cnt[k] > 0) {
                    float kin = 1.0f / (float)cnt[k];
                    ctr[k].x = sum[k].x * kin;
                    ctr[k].y = sum[k].y * kin;
                    ctr[k].z = sum[k].z * kin;
                }
            }
        }

        for (size_t m = 0; m < mcount; ++m) {
            buckets[members[m]] = base_b + assign[m];
        }
    }

    td3_free(assign);
    td3_free(members);
    compute_bucket_labels(corpus, buckets, sc, out_subs);
    for (size_t b = 0; b < sc; ++b) {
        out_subs[b].cluster_id = (uint32_t)(b / TD3_SUB_REGIONS_PER_CLUSTER);
    }
    td3_free(buckets);
    return sc;
}

static bool ci_contains_span(const char *hay, const char *needle, size_t nlen) {
    if (!hay || !needle || nlen == 0) return false;
    size_t hlen = strlen(hay);
    if (hlen < nlen) return false;
    for (size_t i = 0; i + nlen <= hlen; ++i) {
        bool ok = true;
        for (size_t j = 0; j < nlen; ++j) {
            if (tolower((unsigned char)hay[i + j]) != tolower((unsigned char)needle[j])) {
                ok = false;
                break;
            }
        }
        if (ok) return true;
    }
    return false;
}

static bool ci_all_words_match(const char *hay, const char *query, size_t qlen) {
    if (!hay || !query || qlen == 0) return false;
    size_t i = 0;
    size_t words = 0;
    while (i < qlen) {
        while (i < qlen && isspace((unsigned char)query[i])) i++;
        if (i >= qlen) break;
        size_t s = i;
        while (i < qlen && !isspace((unsigned char)query[i])) i++;
        if (!ci_contains_span(hay, query + s, i - s)) return false;
        words++;
    }
    return words > 0;
}

size_t td3_corpus_hybrid_search(
    const td3_corpus *corpus,
    const char *query,
    const float *query_embedding,
    size_t max_hits,
    size_t *out_node_idx,
    float *out_score
) {
    if (!corpus || !query || max_hits == 0 || !out_node_idx || !out_score) return 0;
    while (*query && isspace((unsigned char)*query)) query++;
    size_t qlen = strlen(query);
    while (qlen > 0 && isspace((unsigned char)query[qlen - 1u])) qlen--;
    if (qlen == 0) return 0;

    char qbuf[512];
    if (qlen >= sizeof(qbuf)) qlen = sizeof(qbuf) - 1u;
    memcpy(qbuf, query, qlen);
    qbuf[qlen] = '\0';

    int64_t exact_doc = td3_corpus_resolve_wikilink(corpus, qbuf);
    bool use_vec = (query_embedding != NULL && corpus->embeddings != NULL && corpus->embed_dim > 0);
    size_t count = 0;

    for (size_t d = 0; d < corpus->doc_count; ++d) {
        const td3_doc_entry *de = &corpus->docs[d];
        if (de->deleted || de->chunk_count == 0 || de->first_chunk >= corpus->node_count) continue;

        float title_boost = 0.0f;
        bool is_exact = ((int64_t)d == exact_doc) || (de->title && str_eq_ci(de->title, qbuf));
        if (is_exact) {
            title_boost = 2.0f;
        } else if (ci_contains_span(de->title, qbuf, qlen)) {
            title_boost = 0.55f;
        } else if (ci_all_words_match(de->title, qbuf, qlen)) {
            title_boost = 0.35f;
        }

        float best_doc_score = -1e9f;
        size_t best_node = de->first_chunk;
        float best_lex = title_boost;

        size_t end_c = de->first_chunk + de->chunk_count;
        if (end_c > corpus->node_count) end_c = corpus->node_count;
        for (size_t ni = de->first_chunk; ni < end_c; ++ni) {
            const td3_chunk_node *cn = &corpus->nodes[ni];
            float head_boost = ci_contains_span(cn->heading, qbuf, qlen) ? 0.20f : 0.0f;
            float lex = title_boost + head_boost;
            float sim = 0.0f;
            if (use_vec) {
                const float *ev = corpus->embeddings + ni * (size_t)corpus->embed_dim;
                for (uint32_t k = 0; k < corpus->embed_dim; ++k) {
                    sim += ev[k] * query_embedding[k];
                }
            }
            float score = sim + lex;
            if (lex > best_lex) best_lex = lex;
            if (score > best_doc_score) {
                best_doc_score = score;
                best_node = ni;
            }
        }
        /* For exact title matches, open at the top of the document */
        if (is_exact) {
            best_node = de->first_chunk;
        }
        if (!use_vec && best_lex <= 0.0f) continue;

        if (count < max_hits) {
            size_t p = count++;
            while (p > 0 && out_score[p - 1u] < best_doc_score) {
                out_score[p] = out_score[p - 1u];
                out_node_idx[p] = out_node_idx[p - 1u];
                p--;
            }
            out_score[p] = best_doc_score;
            out_node_idx[p] = best_node;
        } else if (best_doc_score > out_score[max_hits - 1u]) {
            size_t p = max_hits - 1u;
            while (p > 0 && out_score[p - 1u] < best_doc_score) {
                out_score[p] = out_score[p - 1u];
                out_node_idx[p] = out_node_idx[p - 1u];
                p--;
            }
            out_score[p] = best_doc_score;
            out_node_idx[p] = best_node;
        }
    }

    return count;
}

static int str_cmp_ci(const char *a, const char *b) {
    while (*a && *b) {
        int ca = tolower((unsigned char)*a);
        int cb = tolower((unsigned char)*b);
        if (ca != cb) return ca - cb;
        a++;
        b++;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

static int32_t tree_add_node(
    td3_file_tree *tree,
    const char *name,
    size_t name_len,
    const char *rel_path,
    size_t rel_len,
    bool is_dir,
    int64_t doc_idx,
    int32_t parent,
    uint32_t depth
) {
    if (tree->node_count == tree->node_cap) {
        size_t ncap = tree->node_cap ? tree->node_cap * 2u : 256u;
        tree->nodes = (td3_tree_node *)td3_realloc(tree->nodes, ncap * sizeof(*tree->nodes));
        tree->node_cap = ncap;
    }
    int32_t idx = (int32_t)tree->node_count++;
    td3_tree_node *n = &tree->nodes[idx];
    memset(n, 0, sizeof(*n));
    n->name = arena_dup_slice(&tree->arena, name, name_len);
    n->rel_path = arena_dup_slice(&tree->arena, rel_path, rel_len);
    n->is_dir = is_dir;
    n->expanded = false;
    n->doc_idx = doc_idx;
    n->parent = parent;
    n->first_child = -1;
    n->next_sibling = -1;
    n->depth = depth;

    /* Insert sorted: folders first, then files, case-insensitive alphabetical */
    int32_t *head = (parent < 0) ? &tree->first_root : &tree->nodes[parent].first_child;
    int32_t *link = head;
    while (*link >= 0) {
        const td3_tree_node *cur = &tree->nodes[*link];
        if (n->is_dir && !cur->is_dir) break;
        if (n->is_dir == cur->is_dir && str_cmp_ci(n->name, cur->name) < 0) break;
        link = &tree->nodes[*link].next_sibling;
    }
    n->next_sibling = *link;
    *link = idx;
    return idx;
}

static int32_t tree_find_child_dir(const td3_file_tree *tree, int32_t parent, const char *name, size_t len) {
    int32_t cur = (parent < 0) ? tree->first_root : tree->nodes[parent].first_child;
    while (cur >= 0) {
        const td3_tree_node *n = &tree->nodes[cur];
        if (!n->is_dir) break; /* folders come first */
        if (strlen(n->name) == len && memcmp(n->name, name, len) == 0) {
            return cur;
        }
        cur = n->next_sibling;
    }
    return -1;
}

td3_file_tree *td3_file_tree_build(const td3_corpus *corpus) {
    if (!corpus) return NULL;
    td3_file_tree *tree = (td3_file_tree *)td3_calloc(1, sizeof(*tree));
    td3_arena_init(&tree->arena, 64u * 1024u);
    tree->first_root = -1;
    tree->doc_count = corpus->doc_count;
    if (corpus->doc_count > 0) {
        tree->doc_to_node = (int32_t *)td3_alloc(corpus->doc_count * sizeof(int32_t));
        for (size_t i = 0; i < corpus->doc_count; ++i) tree->doc_to_node[i] = -1;
    }

    for (size_t d = 0; d < corpus->doc_count; ++d) {
        if (corpus->docs[d].deleted) continue;
        const char *rp = corpus->docs[d].rel_path;
        if (!rp || !rp[0]) continue;
        size_t rlen = strlen(rp);
        size_t pos = 0;
        int32_t parent = -1;
        uint32_t depth = 0;

        if (corpus->root_count > 1u && corpus->docs[d].corpus_id < corpus->root_count) {
            const char *rn = corpus->roots[corpus->docs[d].corpus_id].name;
            size_t rnl = strlen(rn);
            if (rnl > 0) {
                int32_t rdir = tree_find_child_dir(tree, -1, rn, rnl);
                if (rdir < 0) {
                    rdir = tree_add_node(tree, rn, rnl, rn, rnl, true, -1, -1, 0u);
                }
                parent = rdir;
                depth = 1u;
            }
        }

        while (pos < rlen) {
            const char *slash = strchr(rp + pos, '/');
            if (slash) {
                size_t slen = (size_t)(slash - (rp + pos));
                if (slen > 0) {
                    int32_t dir_idx = tree_find_child_dir(tree, parent, rp + pos, slen);
                    if (dir_idx < 0) {
                        dir_idx = tree_add_node(tree, rp + pos, slen, rp, (size_t)(slash - rp),
                                                true, -1, parent, depth);
                    }
                    parent = dir_idx;
                    depth++;
                }
                pos = (size_t)(slash - rp) + 1u;
            } else {
                const char *title = corpus->docs[d].title;
                const char *fname = (title && title[0]) ? title : (rp + pos);
                size_t flen = (title && title[0]) ? strlen(title) : (rlen - pos);
                int32_t fi = tree_add_node(tree, fname, flen, rp, rlen, false, (int64_t)d, parent, depth);
                tree->doc_to_node[d] = fi;
                break;
            }
        }
    }
    return tree;
}

void td3_file_tree_destroy(td3_file_tree *tree) {
    if (!tree) return;
    td3_free(tree->doc_to_node);
    td3_free(tree->nodes);
    td3_arena_destroy(&tree->arena);
    td3_free(tree);
}

int32_t td3_file_tree_add_dir(td3_file_tree *tree, const char *rel_dir) {
    if (!tree || !rel_dir || !rel_dir[0]) return -1;
    size_t rlen = strlen(rel_dir);
    size_t pos = 0;
    int32_t parent = -1;
    uint32_t depth = 0;

    while (pos < rlen) {
        while (pos < rlen && rel_dir[pos] == '/') pos++;
        if (pos >= rlen) break;
        size_t seg_end = pos;
        while (seg_end < rlen && rel_dir[seg_end] != '/') seg_end++;
        size_t slen = seg_end - pos;
        if (slen > 0) {
            if (parent >= 0) {
                tree->nodes[parent].expanded = true;
            }
            int32_t dir_idx = tree_find_child_dir(tree, parent, rel_dir + pos, slen);
            if (dir_idx < 0) {
                dir_idx = tree_add_node(tree, rel_dir + pos, slen, rel_dir, seg_end,
                                        true, -1, parent, depth);
            }
            parent = dir_idx;
            depth++;
        }
        pos = seg_end;
    }
    return parent;
}

int32_t td3_file_tree_reveal_doc(td3_file_tree *tree, int64_t doc_idx) {
    if (!tree || doc_idx < 0 || (size_t)doc_idx >= tree->doc_count) return -1;
    int32_t ni = tree->doc_to_node[doc_idx];
    if (ni < 0 || (size_t)ni >= tree->node_count) return -1;
    int32_t p = tree->nodes[ni].parent;
    while (p >= 0) {
        tree->nodes[p].expanded = true;
        p = tree->nodes[p].parent;
    }
    return ni;
}

static void tree_collect_visible(
    const td3_file_tree *tree,
    int32_t idx,
    int32_t *out_indices,
    size_t max_out,
    size_t *io_count
) {
    while (idx >= 0 && *io_count < max_out) {
        out_indices[(*io_count)++] = idx;
        const td3_tree_node *n = &tree->nodes[idx];
        if (n->is_dir && n->expanded && n->first_child >= 0) {
            tree_collect_visible(tree, n->first_child, out_indices, max_out, io_count);
        }
        idx = n->next_sibling;
    }
}

size_t td3_file_tree_visible(const td3_file_tree *tree, int32_t *out_indices, size_t max_out) {
    if (!tree || !out_indices || max_out == 0) return 0;
    size_t count = 0;
    tree_collect_visible(tree, tree->first_root, out_indices, max_out, &count);
    return count;
}

static void tree_collect_filtered(
    const td3_file_tree *tree,
    int32_t idx,
    const bool *keep,
    int32_t *out_indices,
    size_t max_out,
    size_t *io_count
) {
    while (idx >= 0 && *io_count < max_out) {
        const td3_tree_node *n = &tree->nodes[idx];
        if (keep[idx]) {
            out_indices[(*io_count)++] = idx;
            if (n->is_dir && n->first_child >= 0) {
                tree_collect_filtered(tree, n->first_child, keep, out_indices, max_out, io_count);
            }
        }
        idx = n->next_sibling;
    }
}

size_t td3_file_tree_visible_filtered(
    const td3_file_tree *tree,
    const bool *doc_mask,
    int32_t *out_indices,
    size_t max_out
) {
    if (!tree || !out_indices || max_out == 0) return 0;
    if (!doc_mask) return td3_file_tree_visible(tree, out_indices, max_out);
    if (tree->node_count == 0) return 0;

    bool *keep = (bool *)td3_calloc(tree->node_count, sizeof(bool));
    for (size_t d = 0; d < tree->doc_count; ++d) {
        if (!doc_mask[d]) continue;
        int32_t ni = tree->doc_to_node[d];
        if (ni < 0 || (size_t)ni >= tree->node_count) continue;
        keep[ni] = true;
        int32_t p = tree->nodes[ni].parent;
        while (p >= 0 && (size_t)p < tree->node_count && !keep[p]) {
            keep[p] = true;
            p = tree->nodes[p].parent;
        }
    }

    size_t count = 0;
    tree_collect_filtered(tree, tree->first_root, keep, out_indices, max_out, &count);
    td3_free(keep);
    return count;
}
