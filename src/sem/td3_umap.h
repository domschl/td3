#ifndef TD3_UMAP_H
#define TD3_UMAP_H

#include "core/td3_math.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Exact cosine similarity k-NN search (dot product on L2-normalized vectors).
 * Writes up to k results sorted descending by similarity.
 * Returns actual number of neighbors written.
 */
size_t td3_knn_search(
    const float *embeddings,
    size_t n,
    uint32_t dim,
    const float *query,
    size_t k,
    size_t exclude_idx,
    size_t *out_idx,
    float *out_sim
);

/*
 * Pure-C UMAP 3D projection:
 * - Builds exact top-K cosine neighbor graph (pthread-parallel when n >= 256)
 * - Computes fuzzy simplicial set (rho_i, binary-searched sigma_i, symmetrized edges)
 * - Deterministic 3D init + SGD with negative sampling (a = 1.5769, b = 0.8951)
 * - Normalizes positions into [-12, +12] world units
 * - Assigns deterministic cluster_ids (0..7)
 */
bool td3_umap_fit_3d(
    const float *embeddings,
    size_t n,
    uint32_t dim,
    size_t k_neighbors,
    size_t epochs,
    td3_vec3 *out_pos3d,
    uint32_t *out_cluster_ids
);

/*
 * Localized UMAP update for a single node against its k-NN (used in Phase 4 live edits).
 */
void td3_umap_relax_node(
    const float *embeddings,
    size_t n,
    uint32_t dim,
    size_t node_idx,
    size_t k_neighbors,
    size_t steps,
    td3_vec3 *io_pos3d
);

/*
 * Differential (out-of-sample) UMAP placement: keeps all nodes with anchor_mask[i] == true
 * fixed and places each non-anchor node at the similarity-weighted centroid of its top-k
 * anchor neighbors, assigns its cluster_id by weighted majority vote, and runs local relaxation
 * on the new node alone (never moving anchor nodes). Returns number of nodes placed.
 */
size_t td3_umap_place_incremental(
    const float *embeddings,
    size_t n,
    uint32_t dim,
    const bool *anchor_mask,
    size_t k_neighbors,
    td3_vec3 *io_pos3d,
    uint32_t *io_cluster_ids
);

#endif /* TD3_UMAP_H */
