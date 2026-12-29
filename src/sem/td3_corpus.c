#include "sem/td3_corpus.h"

#include "doc/td3_parse.h"

#include <ctype.h>
#include <dirent.h>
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
    size_t *io_chunk_idx
) {
    if (end < start) return;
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
        cur = s_end;
    }
}

static void ingest_file(
    td3_corpus *corpus,
    const char *full_path,
    const char *rel_path,
    int64_t mtime,
    size_t max_chunk_chars,
    td3_arena *scratch
) {
    size_t len = 0;
    char *src = read_file_ro(full_path, &len);
    if (!src) return;

    td3_arena_reset(scratch);
    td3_doc *doc = td3_parse_document(src, len, scratch);

    td3_doc_entry entry;
    memset(&entry, 0, sizeof(entry));
    entry.path = arena_strdup(&corpus->arena, full_path);
    entry.rel_path = arena_strdup(&corpus->arena, rel_path);
    entry.rel_path_hash = td3_fnv1a_64(entry.rel_path, strlen(entry.rel_path));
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
        emit_chunk_range(corpus, doc_idx, entry.title, src, body_start, (uint32_t)len, max_chunk_chars, &chunk_idx);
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
                emit_chunk_range(corpus, doc_idx, entry.title, src, c_start, c_end, max_chunk_chars, &chunk_idx);
                c_start = b->byte_start;
                c_end = b->byte_end;
            } else {
                if (!has_content) c_start = b->byte_start;
                if (b->byte_end > c_end) c_end = b->byte_end;
                has_content = true;
            }
        }
        if (has_content) {
            emit_chunk_range(corpus, doc_idx, entry.title, src, c_start, c_end, max_chunk_chars, &chunk_idx);
        }
    }

    entry.chunk_count = chunk_idx;
    push_doc(corpus, &entry);
    td3_free(src);
}

static void scan_dir_rec(
    td3_corpus *corpus,
    const char *dir_path,
    const char *rel_prefix,
    size_t max_docs,
    size_t max_chunk_chars,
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
                scan_dir_rec(corpus, full_path, rel_path, max_docs, max_chunk_chars, depth + 1, scratch);
            } else if (S_ISREG(st.st_mode) && has_md_ext(name)) {
                ingest_file(corpus, full_path, rel_path, (int64_t)st.st_mtime, max_chunk_chars, scratch);
            }
        }

        td3_free(rel_path);
        td3_free(full_path);
    }

    closedir(d);
}

td3_corpus *td3_corpus_scan(const char *root_dir, size_t max_docs, size_t max_chunk_chars) {
    if (!root_dir || !root_dir[0]) return NULL;
    if (max_chunk_chars == 0) max_chunk_chars = TD3_DEFAULT_CHUNK_CHARS;

    td3_corpus *corpus = (td3_corpus *)td3_calloc(1, sizeof(*corpus));
    td3_arena_init(&corpus->arena, 256u * 1024u);
    corpus->root_dir = arena_strdup(&corpus->arena, root_dir);

    td3_arena scratch;
    td3_arena_init(&scratch, 128u * 1024u);

    scan_dir_rec(corpus, root_dir, "", max_docs, max_chunk_chars, 0, &scratch);
    td3_arena_destroy(&scratch);

    /* Build wikilink lookup maps */
    idx_map_init(&corpus->uuid_map, &corpus->uuid_map_cap, corpus->doc_count + 16u);
    idx_map_init(&corpus->title_map, &corpus->title_map_cap, corpus->doc_count * 2u + 32u);

    for (size_t i = 0; i < corpus->doc_count; ++i) {
        const td3_doc_entry *e = &corpus->docs[i];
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

    return corpus;
}

void td3_corpus_destroy(td3_corpus *corpus) {
    if (!corpus) return;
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
