#include "sem/td3_cache.h"

#include "core/td3_log.h"
#include "core/td3_mem.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define TD3_CACHE_MAGIC     0x43334454u /* "TD3C" */
#define TD3_CACHE_VERSION   1u
#define TD3_CACHE_MAX_NODES 2000000u
#define TD3_CACHE_MAX_DIM   16384u

typedef struct cache_header {
    uint32_t magic;
    uint32_t version;
    uint32_t embed_dim;
    uint32_t reserved;
    uint64_t node_count;
} cache_header;

typedef struct cache_record {
    uint64_t rel_path_hash;
    uint64_t chunk_hash;
    float pos3d[3];
    uint32_t cluster_id;
} cache_record;

typedef struct rec_slot {
    uint64_t key_hash;
    size_t idx;
    bool occupied;
} rec_slot;

static uint64_t combine_hash(uint64_t a, uint64_t b) {
    uint64_t h = a ^ (b + 0x9e3779b97f4a7c15ULL + (a << 6) + (a >> 2));
    return h;
}

static bool ensure_dir(const char *path) {
    if (mkdir(path, 0755) == 0 || errno == EEXIST) {
        return true;
    }
    return false;
}

bool td3_cache_path_for_dir(const char *root_dir, char *out_path, size_t out_cap) {
    if (!root_dir || !out_path || out_cap == 0) return false;
    const char *xdg = getenv("XDG_CACHE_HOME");
    const char *home = getenv("HOME");
    char base[512];

    if (xdg && xdg[0]) {
        snprintf(base, sizeof(base), "%s/td3", xdg);
        ensure_dir(xdg);
    } else if (home && home[0]) {
        char dot_cache[512];
        snprintf(dot_cache, sizeof(dot_cache), "%s/.cache", home);
        ensure_dir(dot_cache);
        snprintf(base, sizeof(base), "%s/.cache/td3", home);
    } else {
        snprintf(base, sizeof(base), ".cache/td3");
        ensure_dir(".cache");
    }
    ensure_dir(base);

    uint64_t h = td3_fnv1a_64(root_dir, strlen(root_dir));
    int n = snprintf(out_path, out_cap, "%s/%016llx.td3cache", base, (unsigned long long)h);
    return n > 0 && (size_t)n < out_cap;
}

bool td3_cache_path_for_corpus(const td3_corpus *corpus, char *out_path, size_t out_cap) {
    if (!corpus || !out_path || out_cap == 0) return false;
    if (corpus->root_count <= 1u &&
        (corpus->root_count == 0u || corpus->roots[0].chunk_overlap == 0u)) {
        return td3_cache_path_for_dir(corpus->root_dir, out_path, out_cap);
    }
    char key[4096];
    size_t w = 0;
    for (size_t i = 0; i < corpus->root_count && w + 64u < sizeof(key); ++i) {
        int n = snprintf(key + w, sizeof(key) - w, "%s|%zu|%zu\n",
                         corpus->roots[i].root_dir,
                         corpus->roots[i].max_chunk_chars,
                         corpus->roots[i].chunk_overlap);
        if (n > 0) w += (size_t)n;
    }
    char dummy[512];
    if (!td3_cache_path_for_dir(corpus->root_dir, dummy, sizeof(dummy))) return false;
    const char *sl = strrchr(dummy, '/');
    if (!sl) return false;
    size_t dlen = (size_t)(sl - dummy);
    uint64_t h = td3_fnv1a_64(key, w);
    int n = snprintf(out_path, out_cap, "%.*s/%016llx.td3cache", (int)dlen, dummy, (unsigned long long)h);
    return n > 0 && (size_t)n < out_cap;
}

size_t td3_cache_load_merge(
    const char *cache_path,
    td3_corpus *corpus,
    bool **out_matched_mask,
    bool *out_has_layout
) {
    if (out_has_layout) *out_has_layout = false;
    if (!corpus) return 0;

    bool *mask = (bool *)td3_calloc(corpus->node_count > 0 ? corpus->node_count : 1u, sizeof(bool));
    if (out_matched_mask) *out_matched_mask = mask;

    if (!cache_path || !cache_path[0]) {
        if (!out_matched_mask) td3_free(mask);
        return 0;
    }

    FILE *f = fopen(cache_path, "rb");
    if (!f) {
        if (!out_matched_mask) td3_free(mask);
        return 0;
    }

    cache_header hdr;
    struct stat st;
    if (fstat(fileno(f), &st) != 0 || st.st_size < (off_t)sizeof(hdr)) {
        td3_log_warn("cache", "invalid or unreadable cache file '%s'", cache_path);
        fclose(f);
        if (!out_matched_mask) td3_free(mask);
        return 0;
    }

    if (fread(&hdr, sizeof(hdr), 1, f) != 1 ||
        hdr.magic != TD3_CACHE_MAGIC ||
        hdr.version != TD3_CACHE_VERSION ||
        hdr.embed_dim == 0 ||
        hdr.embed_dim > TD3_CACHE_MAX_DIM ||
        hdr.node_count == 0 ||
        hdr.node_count > TD3_CACHE_MAX_NODES) {
        td3_log_warn("cache", "corrupt or incompatible cache header in '%s'", cache_path);
        fclose(f);
        if (!out_matched_mask) td3_free(mask);
        return 0;
    }

    size_t n = (size_t)hdr.node_count;
    uint64_t rec_bytes = (uint64_t)n * (uint64_t)sizeof(cache_record);
    uint64_t emb_floats_u64 = (uint64_t)n * (uint64_t)hdr.embed_dim;
    uint64_t emb_bytes = emb_floats_u64 * (uint64_t)sizeof(float);
    uint64_t expected_sz = (uint64_t)sizeof(hdr) + rec_bytes + emb_bytes;
    if (emb_floats_u64 > SIZE_MAX / sizeof(float) ||
        rec_bytes > SIZE_MAX ||
        expected_sz != (uint64_t)st.st_size) {
        td3_log_warn("cache", "truncated or size-mismatched cache '%s' (expected %llu, got %lld bytes)",
                     cache_path, (unsigned long long)expected_sz, (long long)st.st_size);
        fclose(f);
        if (!out_matched_mask) td3_free(mask);
        return 0;
    }

    cache_record *recs = (cache_record *)td3_try_alloc((size_t)rec_bytes);
    if (!recs) {
        td3_log_err("cache", "out of memory loading cache records from '%s'", cache_path);
        fclose(f);
        if (!out_matched_mask) td3_free(mask);
        return 0;
    }
    if (fread(recs, sizeof(*recs), n, f) != n) {
        td3_log_warn("cache", "short read on cache records in '%s'", cache_path);
        td3_free(recs);
        fclose(f);
        if (!out_matched_mask) td3_free(mask);
        return 0;
    }

    size_t emb_floats = (size_t)emb_floats_u64;
    float *embs = (float *)td3_try_alloc((size_t)emb_bytes);
    if (!embs) {
        td3_log_err("cache", "out of memory loading cache embeddings from '%s'", cache_path);
        td3_free(recs);
        fclose(f);
        if (!out_matched_mask) td3_free(mask);
        return 0;
    }
    if (fread(embs, sizeof(float), emb_floats, f) != emb_floats) {
        td3_log_warn("cache", "short read on cache embeddings in '%s'", cache_path);
        td3_free(embs);
        td3_free(recs);
        fclose(f);
        if (!out_matched_mask) td3_free(mask);
        return 0;
    }
    fclose(f);

    /* Reject caches containing NaN/Inf in positions or embeddings */
    for (size_t i = 0; i < n; ++i) {
        if (!isfinite(recs[i].pos3d[0]) || !isfinite(recs[i].pos3d[1]) || !isfinite(recs[i].pos3d[2])) {
            td3_log_warn("cache", "non-finite pos3d in cache '%s' at record %zu; ignoring cache", cache_path, i);
            td3_free(embs);
            td3_free(recs);
            if (!out_matched_mask) td3_free(mask);
            return 0;
        }
    }
    for (size_t i = 0; i < emb_floats; ++i) {
        if (!isfinite(embs[i])) {
            td3_log_warn("cache", "non-finite embedding value in cache '%s'; ignoring cache", cache_path);
            td3_free(embs);
            td3_free(recs);
            if (!out_matched_mask) td3_free(mask);
            return 0;
        }
    }

    if (!td3_corpus_alloc_embeddings(corpus, hdr.embed_dim)) {
        td3_free(embs);
        td3_free(recs);
        if (!out_matched_mask) td3_free(mask);
        return 0;
    }

    size_t map_cap = 64u;
    while (map_cap < n * 2u) map_cap <<= 1u;
    rec_slot *map = (rec_slot *)td3_calloc(map_cap, sizeof(*map));
    size_t map_mask = map_cap - 1u;

    for (size_t i = 0; i < n; ++i) {
        uint64_t kh = combine_hash(recs[i].rel_path_hash, recs[i].chunk_hash);
        size_t slot = (size_t)kh & map_mask;
        for (size_t j = 0; j < map_cap; ++j) {
            rec_slot *s = &map[(slot + j) & map_mask];
            if (!s->occupied) {
                s->occupied = true;
                s->key_hash = kh;
                s->idx = i;
                break;
            }
        }
    }

    size_t matched = 0;
    size_t nonzero_pos = 0;
    for (size_t i = 0; i < corpus->node_count; ++i) {
        td3_chunk_node *cn = &corpus->nodes[i];
        const td3_doc_entry *doc = &corpus->docs[cn->doc_idx];
        uint64_t kh = combine_hash(doc->rel_path_hash, cn->chunk_hash);
        size_t slot = (size_t)kh & map_mask;
        for (size_t j = 0; j < map_cap; ++j) {
            const rec_slot *s = &map[(slot + j) & map_mask];
            if (!s->occupied) break;
            if (s->key_hash == kh) {
                const cache_record *r = &recs[s->idx];
                if (r->rel_path_hash == doc->rel_path_hash && r->chunk_hash == cn->chunk_hash) {
                    cn->pos3d = (td3_vec3){r->pos3d[0], r->pos3d[1], r->pos3d[2]};
                    cn->cluster_id = r->cluster_id;
                    if (cn->pos3d.x != 0.0f || cn->pos3d.y != 0.0f || cn->pos3d.z != 0.0f) {
                        nonzero_pos++;
                    }
                    memcpy(
                        corpus->embeddings + i * (size_t)hdr.embed_dim,
                        embs + s->idx * (size_t)hdr.embed_dim,
                        (size_t)hdr.embed_dim * sizeof(float)
                    );
                    mask[i] = true;
                    matched++;
                    break;
                }
            }
        }
    }

    td3_free(map);
    td3_free(embs);
    td3_free(recs);
    if (out_has_layout) {
        *out_has_layout = (corpus->node_count > 0 && matched == corpus->node_count && nonzero_pos > 0);
    }
    if (!out_matched_mask) td3_free(mask);
    return matched;
}

bool td3_cache_save_masked(const char *cache_path, const td3_corpus *corpus, const bool *valid_mask) {
    if (!cache_path || !cache_path[0] || !corpus || !corpus->embeddings || corpus->embed_dim == 0) {
        return false;
    }

    size_t out_count = 0;
    for (size_t i = 0; i < corpus->node_count; ++i) {
        if (valid_mask && !valid_mask[i]) continue;
        if (corpus->docs[corpus->nodes[i].doc_idx].deleted) continue;
        out_count++;
    }

    size_t tmp_len = strlen(cache_path) + 32u;
    char *tmp_path = (char *)td3_alloc(tmp_len);
    snprintf(tmp_path, tmp_len, "%s.tmp.%ld", cache_path, (long)getpid());

    FILE *f = fopen(tmp_path, "wb");
    if (!f) {
        td3_log_errno("cache", "open temp cache", tmp_path);
        td3_free(tmp_path);
        return false;
    }

    cache_header hdr = {
        .magic = TD3_CACHE_MAGIC,
        .version = TD3_CACHE_VERSION,
        .embed_dim = corpus->embed_dim,
        .reserved = 0,
        .node_count = (uint64_t)out_count,
    };
    bool ok = fwrite(&hdr, sizeof(hdr), 1, f) == 1;

    if (ok && out_count > 0) {
        cache_record *recs = (cache_record *)td3_alloc(out_count * sizeof(*recs));
        size_t w = 0;
        for (size_t i = 0; i < corpus->node_count; ++i) {
            if (valid_mask && !valid_mask[i]) continue;
            const td3_chunk_node *cn = &corpus->nodes[i];
            const td3_doc_entry *doc = &corpus->docs[cn->doc_idx];
            if (doc->deleted) continue;
            recs[w].rel_path_hash = doc->rel_path_hash;
            recs[w].chunk_hash = cn->chunk_hash;
            recs[w].pos3d[0] = cn->pos3d.x;
            recs[w].pos3d[1] = cn->pos3d.y;
            recs[w].pos3d[2] = cn->pos3d.z;
            recs[w].cluster_id = cn->cluster_id;
            w++;
        }
        ok = fwrite(recs, sizeof(*recs), out_count, f) == out_count;
        td3_free(recs);
    }

    if (ok && out_count > 0) {
        if (!valid_mask && out_count == corpus->node_count) {
            size_t emb_floats = out_count * (size_t)corpus->embed_dim;
            ok = fwrite(corpus->embeddings, sizeof(float), emb_floats, f) == emb_floats;
        } else {
            for (size_t i = 0; i < corpus->node_count && ok; ++i) {
                if (valid_mask && !valid_mask[i]) continue;
                if (corpus->docs[corpus->nodes[i].doc_idx].deleted) continue;
                ok = fwrite(corpus->embeddings + i * (size_t)corpus->embed_dim,
                            sizeof(float), corpus->embed_dim, f) == corpus->embed_dim;
            }
        }
    }

    if (ok && fflush(f) != 0) {
        td3_log_errno("cache", "fflush", tmp_path);
        ok = false;
    }
    if (ok && fsync(fileno(f)) != 0) {
        td3_log_errno("cache", "fsync", tmp_path);
        ok = false;
    }
    if (fclose(f) != 0) {
        td3_log_errno("cache", "fclose", tmp_path);
        ok = false;
    }
    if (ok) {
        if (rename(tmp_path, cache_path) != 0) {
            td3_log_errno("cache", "rename cache", cache_path);
            remove(tmp_path);
            ok = false;
        }
    } else {
        remove(tmp_path);
    }
    td3_free(tmp_path);
    return ok;
}

bool td3_cache_save(const char *cache_path, const td3_corpus *corpus) {
    return td3_cache_save_masked(cache_path, corpus, NULL);
}
