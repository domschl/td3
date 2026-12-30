#ifndef TD3_CORPUS_H
#define TD3_CORPUS_H

#include "core/td3_math.h"
#include "core/td3_mem.h"
#include "doc/td3_parse.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TD3_MAX_CORPUS_ROOTS 16u

typedef struct td3_corpus_root {
    char name[64];
    char root_dir[1024];
    size_t max_chunk_chars;
    size_t chunk_overlap;
    bool enabled;
    bool allow_auto_run;
} td3_corpus_root;

typedef struct td3_doc_entry {
    char *path;
    char *rel_path;
    char *uuid;
    char *title;
    char *creation_date;
    char *context;
    uint64_t rel_path_hash;
    uint64_t content_hash;
    int64_t mtime;
    size_t first_chunk;
    size_t chunk_count;
    uint16_t corpus_id;
    bool deleted;
    int64_t *backlinks;
    size_t backlink_count;
    size_t backlink_cap;
} td3_doc_entry;

typedef struct td3_chunk_node {
    size_t doc_idx;
    size_t chunk_idx;
    uint32_t byte_start;
    uint32_t byte_end;
    uint64_t chunk_hash;
    char *heading;
    td3_vec3 pos3d;
    uint32_t cluster_id;
} td3_chunk_node;

typedef struct td3_idx_slot {
    uint64_t hash;
    const char *key;
    int64_t doc_idx;
    bool occupied;
} td3_idx_slot;

typedef struct td3_corpus {
    char *root_dir;
    td3_corpus_root roots[TD3_MAX_CORPUS_ROOTS];
    size_t root_count;
    td3_arena arena;

    td3_doc_entry *docs;
    size_t doc_count;
    size_t doc_cap;

    td3_chunk_node *nodes;
    size_t node_count;
    size_t node_cap;

    float *embeddings; /* node_count * embed_dim, L2-normalized */
    uint32_t embed_dim;

    td3_idx_slot *uuid_map;
    size_t uuid_map_cap;
    td3_idx_slot *title_map;
    size_t title_map_cap;
} td3_corpus;

uint64_t td3_fnv1a_64(const void *data, size_t len);
uint64_t td3_fnv1a_64_lower(const char *s, size_t len);

/* Strictly read-only scan of root_dir (single root) or multiple roots for .md files */
td3_corpus *td3_corpus_scan(const char *root_dir, size_t max_docs, size_t max_chunk_chars);
td3_corpus *td3_corpus_scan_multi(const td3_corpus_root *roots, size_t root_count, size_t max_docs);
const char *td3_corpus_doc_root(const td3_corpus *corpus, int64_t doc_idx);
bool td3_corpus_doc_allow_autorun(const td3_corpus *corpus, int64_t doc_idx);
void td3_corpus_destroy(td3_corpus *corpus);

bool td3_corpus_alloc_embeddings(td3_corpus *corpus, uint32_t embed_dim);
int64_t td3_corpus_add_doc(
    td3_corpus *corpus,
    const char *abs_path,
    const char *rel_path,
    const char *content,
    size_t content_len,
    td3_vec3 initial_pos,
    uint32_t initial_cluster
);
bool td3_corpus_refresh_doc(
    td3_corpus *corpus,
    int64_t doc_idx,
    const char *content,
    size_t content_len
);
int64_t td3_corpus_resolve_wikilink(const td3_corpus *corpus, const char *target);
void td3_corpus_rebuild_maps(td3_corpus *corpus);
void td3_corpus_build_backlinks(td3_corpus *corpus);
void td3_corpus_update_doc_backlinks(
    td3_corpus *corpus,
    int64_t src_doc_idx,
    const char *content,
    size_t content_len
);
size_t td3_corpus_backlink_count(const td3_corpus *corpus, int64_t doc_idx);

/* Rewrite plain-text spans matching corpus document titles (longest-to-shortest) into TD3_INL_WIKILINK */
void td3_corpus_apply_autolinks(
    const td3_corpus *corpus,
    int64_t self_doc_idx,
    td3_doc *doc,
    td3_arena *arena
);

/* Read [byte_start, byte_end) strictly read-only; caller frees with td3_free() */
char *td3_corpus_read_chunk_text(const td3_corpus *corpus, size_t node_idx, size_t *out_len);

#define TD3_MAX_REGIONS             8u
#define TD3_SUB_REGIONS_PER_CLUSTER 3u
#define TD3_MAX_SUB_REGIONS         (TD3_MAX_REGIONS * TD3_SUB_REGIONS_PER_CLUSTER)

typedef struct td3_region_label {
    uint32_t cluster_id;
    size_t node_count;
    td3_vec3 centroid;
    char label[128];
} td3_region_label;

/* Compute c-TF-IDF region captions and 3D centroids for each cluster */
size_t td3_corpus_compute_regions(
    const td3_corpus *corpus,
    td3_region_label *out_regions,
    size_t max_regions
);

/* Split each cluster into 3 spatial sub-clusters with c-TF-IDF captions (inheriting parent cluster_id) */
size_t td3_corpus_compute_subregions(
    const td3_corpus *corpus,
    td3_region_label *out_subs,
    size_t max_subs
);

/* Hybrid lexical (exact/substring/all-words title & heading) + semantic search, unique by doc */
size_t td3_corpus_hybrid_search(
    const td3_corpus *corpus,
    const char *query,
    const float *query_embedding,
    size_t max_hits,
    size_t *out_node_idx,
    float *out_score
);

typedef struct td3_tree_node {
    char *name;
    char *rel_path;
    bool is_dir;
    bool expanded;
    int64_t doc_idx;      /* >= 0 for files, -1 for dirs */
    int32_t parent;
    int32_t first_child;
    int32_t next_sibling;
    uint32_t depth;
} td3_tree_node;

typedef struct td3_file_tree {
    td3_arena arena;
    td3_tree_node *nodes;
    size_t node_count;
    size_t node_cap;
    int32_t first_root;
    int32_t *doc_to_node;
    size_t doc_count;
} td3_file_tree;

td3_file_tree *td3_file_tree_build(const td3_corpus *corpus);
void td3_file_tree_destroy(td3_file_tree *tree);
int32_t td3_file_tree_add_dir(td3_file_tree *tree, const char *rel_dir);
int32_t td3_file_tree_reveal_doc(td3_file_tree *tree, int64_t doc_idx);
size_t td3_file_tree_visible(const td3_file_tree *tree, int32_t *out_indices, size_t max_out);
size_t td3_file_tree_visible_filtered(
    const td3_file_tree *tree,
    const bool *doc_mask,
    int32_t *out_indices,
    size_t max_out
);

#endif /* TD3_CORPUS_H */
