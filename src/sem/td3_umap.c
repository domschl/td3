#include "sem/td3_umap.h"

#include "core/td3_log.h"
#include "core/td3_mem.h"

#include <math.h>
#include <pthread.h>
#include <string.h>

#define TD3_UMAP_A 1.57694346f
#define TD3_UMAP_B 0.89506088f
#define TD3_UMAP_NUM_CLUSTERS 8u

static float dot_vec(const float *a, const float *b, uint32_t dim) {
    float s = 0.0f;
    for (uint32_t i = 0; i < dim; ++i) {
        s += a[i] * b[i];
    }
    return s;
}

static uint32_t xorshift32(uint32_t *state) {
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

static float rand_float(uint32_t *state) {
    return (float)(xorshift32(state) & 0xFFFFFFu) / (float)0x1000000u;
}

size_t td3_knn_search(
    const float *embeddings,
    size_t n,
    uint32_t dim,
    const float *query,
    size_t k,
    size_t exclude_idx,
    size_t *out_idx,
    float *out_sim
) {
    if (!embeddings || !query || n == 0 || dim == 0 || k == 0) return 0;
    if (k > n) k = n;

    size_t count = 0;
    for (size_t i = 0; i < n; ++i) {
        if (i == exclude_idx) continue;
        float sim = dot_vec(embeddings + i * (size_t)dim, query, dim);

        if (count < k) {
            size_t pos = count++;
            while (pos > 0 && out_sim[pos - 1u] < sim) {
                out_sim[pos] = out_sim[pos - 1u];
                out_idx[pos] = out_idx[pos - 1u];
                pos--;
            }
            out_sim[pos] = sim;
            out_idx[pos] = i;
        } else if (sim > out_sim[k - 1u]) {
            size_t pos = k - 1u;
            while (pos > 0 && out_sim[pos - 1u] < sim) {
                out_sim[pos] = out_sim[pos - 1u];
                out_idx[pos] = out_idx[pos - 1u];
                pos--;
            }
            out_sim[pos] = sim;
            out_idx[pos] = i;
        }
    }
    return count;
}

/* ---------- Parallel exact k-NN graph ---------- */
typedef struct knn_task {
    const float *embeddings;
    size_t n;
    uint32_t dim;
    size_t k;
    size_t start;
    size_t end;
    size_t *knn_idx;
    float *knn_dist;
} knn_task;

static void *knn_worker(void *arg) {
    knn_task *t = (knn_task *)arg;
    for (size_t i = t->start; i < t->end; ++i) {
        size_t *row_idx = t->knn_idx + i * t->k;
        float *row_sim = t->knn_dist + i * t->k;
        size_t got = td3_knn_search(
            t->embeddings, t->n, t->dim,
            t->embeddings + i * (size_t)t->dim,
            t->k, i, row_idx, row_sim
        );
        for (size_t j = 0; j < got; ++j) {
            float d = 1.0f - row_sim[j];
            if (d < 0.0f) d = 0.0f;
            row_sim[j] = d;
        }
        for (size_t j = got; j < t->k; ++j) {
            row_idx[j] = i;
            row_sim[j] = 1.0f;
        }
    }
    return NULL;
}

typedef struct umap_edge {
    uint32_t src;
    uint32_t dst;
    float weight;
} umap_edge;

static float compute_sigma(const float *dists, size_t k, float rho) {
    float target = log2f((float)(k > 1u ? k : 2u));
    float lo = 1e-4f;
    float hi = 64.0f;
    float mid = 1.0f;

    for (int it = 0; it < 24; ++it) {
        mid = 0.5f * (lo + hi);
        float sum = 0.0f;
        for (size_t j = 0; j < k; ++j) {
            float d = dists[j] - rho;
            if (d <= 0.0f) sum += 1.0f;
            else sum += expf(-d / mid);
        }
        if (fabsf(sum - target) < 1e-3f) break;
        if (sum > target) hi = mid;
        else lo = mid;
    }
    return mid > 1e-4f ? mid : 1e-4f;
}

static void assign_clusters_kmeans(const td3_vec3 *pos, size_t n, uint32_t *out_clusters) {
    uint32_t k = TD3_UMAP_NUM_CLUSTERS;
    if (n < k) k = (uint32_t)(n > 0 ? n : 1u);

    td3_vec3 centers[TD3_UMAP_NUM_CLUSTERS];
    for (uint32_t c = 0; c < k; ++c) {
        centers[c] = pos[(c * n) / k];
    }

    for (int it = 0; it < 12; ++it) {
        td3_vec3 sums[TD3_UMAP_NUM_CLUSTERS] = {0};
        size_t counts[TD3_UMAP_NUM_CLUSTERS] = {0};

        for (size_t i = 0; i < n; ++i) {
            uint32_t best = 0;
            float best_d2 = 1e30f;
            for (uint32_t c = 0; c < k; ++c) {
                td3_vec3 d = td3_vec3_sub(pos[i], centers[c]);
                float d2 = td3_vec3_dot(d, d);
                if (d2 < best_d2) {
                    best_d2 = d2;
                    best = c;
                }
            }
            out_clusters[i] = best;
            sums[best] = td3_vec3_add(sums[best], pos[i]);
            counts[best]++;
        }

        for (uint32_t c = 0; c < k; ++c) {
            if (counts[c] > 0) {
                centers[c] = td3_vec3_scale(sums[c], 1.0f / (float)counts[c]);
            }
        }
    }
}

static float clipf(float v, float lo, float hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

bool td3_umap_fit_3d(
    const float *embeddings,
    size_t n,
    uint32_t dim,
    size_t k_neighbors,
    size_t epochs,
    td3_vec3 *out_pos3d,
    uint32_t *out_cluster_ids
) {
    if (!embeddings || !out_pos3d || n == 0 || dim == 0) return false;

    if (n == 1) {
        out_pos3d[0] = (td3_vec3){0.0f, 0.0f, 0.0f};
        if (out_cluster_ids) out_cluster_ids[0] = 0u;
        return true;
    }

    size_t k = k_neighbors > 0 ? k_neighbors : 15u;
    if (k >= n) k = n - 1u;
    if (epochs == 0) epochs = (n > 2000u) ? 160u : 240u;

    size_t *knn_idx = (size_t *)td3_alloc(n * k * sizeof(size_t));
    float *knn_dist = (float *)td3_alloc(n * k * sizeof(float));

    const size_t num_threads = (n >= 256u) ? 4u : 1u;
    if (num_threads > 1u) {
        pthread_t threads[4];
        bool started[4] = {false, false, false, false};
        knn_task tasks[4];
        size_t chunk = (n + num_threads - 1u) / num_threads;
        for (size_t t = 0; t < num_threads; ++t) {
            tasks[t].embeddings = embeddings;
            tasks[t].n = n;
            tasks[t].dim = dim;
            tasks[t].k = k;
            tasks[t].start = t * chunk;
            tasks[t].end = tasks[t].start + chunk;
            if (tasks[t].end > n) tasks[t].end = n;
            tasks[t].knn_idx = knn_idx;
            tasks[t].knn_dist = knn_dist;
            if (pthread_create(&threads[t], NULL, knn_worker, &tasks[t]) == 0) {
                started[t] = true;
            } else {
                td3_log_warn("umap", "pthread_create failed for worker %zu; running inline", t);
                knn_worker(&tasks[t]);
            }
        }
        for (size_t t = 0; t < num_threads; ++t) {
            if (started[t]) {
                pthread_join(threads[t], NULL);
            }
        }
    } else {
        knn_task task = {embeddings, n, dim, k, 0, n, knn_idx, knn_dist};
        knn_worker(&task);
    }

    /* Build directed fuzzy simplicial edge weights */
    size_t edge_cap = n * k;
    umap_edge *edges = (umap_edge *)td3_alloc(edge_cap * sizeof(*edges));
    size_t edge_count = 0;

    for (size_t i = 0; i < n; ++i) {
        const float *dists = knn_dist + i * k;
        const size_t *idxs = knn_idx + i * k;
        float rho = dists[0];
        float sigma = compute_sigma(dists, k, rho);
        for (size_t j = 0; j < k; ++j) {
            float d = dists[j] - rho;
            float w = (d <= 0.0f) ? 1.0f : expf(-d / sigma);
            if (w > 1e-3f && idxs[j] != i) {
                edges[edge_count++] = (umap_edge){(uint32_t)i, (uint32_t)idxs[j], w};
            }
        }
    }

    td3_free(knn_dist);
    td3_free(knn_idx);

    /* Deterministic 3D initialization using hashed random projection of embeddings */
    uint32_t rng = 0xC0FFEE42u;
    for (size_t i = 0; i < n; ++i) {
        const float *ev = embeddings + i * (size_t)dim;
        float x = 0.0f, y = 0.0f, z = 0.0f;
        for (uint32_t d = 0; d < dim; ++d) {
            uint32_t h = d * 2654435761u;
            x += (h & 1u ? ev[d] : -ev[d]);
            y += ((h >> 8) & 1u ? ev[d] : -ev[d]);
            z += ((h >> 16) & 1u ? ev[d] : -ev[d]);
        }
        float s = 1.0f / sqrtf((float)dim);
        out_pos3d[i] = (td3_vec3){
            x * s + (rand_float(&rng) - 0.5f) * 0.2f,
            y * s + (rand_float(&rng) - 0.5f) * 0.2f,
            z * s + (rand_float(&rng) - 0.5f) * 0.2f
        };
    }

    /* UMAP SGD with negative sampling */
    const float a = TD3_UMAP_A;
    const float b = TD3_UMAP_B;
    const size_t neg_samples = 5u;

    for (size_t ep = 0; ep < epochs; ++ep) {
        float alpha = 1.0f * (1.0f - (float)ep / (float)epochs);
        if (alpha < 0.01f) alpha = 0.01f;

        for (size_t e = 0; e < edge_count; ++e) {
            uint32_t u = edges[e].src;
            uint32_t v = edges[e].dst;
            float w = edges[e].weight;
            if (rand_float(&rng) > w) continue;

            /* Attractive step */
            td3_vec3 diff = td3_vec3_sub(out_pos3d[u], out_pos3d[v]);
            float dist_sq = td3_vec3_dot(diff, diff);
            float grad_coeff = 0.0f;
            if (dist_sq > 1e-6f) {
                grad_coeff = -2.0f * a * b * powf(dist_sq, b - 1.0f);
                grad_coeff /= (1.0f + a * powf(dist_sq, b));
            }
            td3_vec3 step = {
                clipf(grad_coeff * diff.x, -4.0f, 4.0f) * alpha,
                clipf(grad_coeff * diff.y, -4.0f, 4.0f) * alpha,
                clipf(grad_coeff * diff.z, -4.0f, 4.0f) * alpha
            };
            out_pos3d[u] = td3_vec3_add(out_pos3d[u], step);
            out_pos3d[v] = td3_vec3_sub(out_pos3d[v], step);

            /* Repulsive negative samples */
            for (size_t ns = 0; ns < neg_samples; ++ns) {
                uint32_t neg = (uint32_t)((size_t)xorshift32(&rng) % n);
                if (neg == u) continue;
                td3_vec3 nd = td3_vec3_sub(out_pos3d[u], out_pos3d[neg]);
                float nd2 = td3_vec3_dot(nd, nd);
                float rep = 2.0f * b / ((0.001f + nd2) * (1.0f + a * powf(nd2, b)));
                td3_vec3 rstep = {
                    clipf(rep * nd.x, -4.0f, 4.0f) * alpha,
                    clipf(rep * nd.y, -4.0f, 4.0f) * alpha,
                    clipf(rep * nd.z, -4.0f, 4.0f) * alpha
                };
                out_pos3d[u] = td3_vec3_add(out_pos3d[u], rstep);
            }
        }
    }

    td3_free(edges);

    /* Center and scale into [-12, +12] */
    td3_vec3 mean = {0.0f, 0.0f, 0.0f};
    for (size_t i = 0; i < n; ++i) {
        mean = td3_vec3_add(mean, out_pos3d[i]);
    }
    mean = td3_vec3_scale(mean, 1.0f / (float)n);

    float max_abs = 1e-4f;
    for (size_t i = 0; i < n; ++i) {
        out_pos3d[i] = td3_vec3_sub(out_pos3d[i], mean);
        float ax = fabsf(out_pos3d[i].x);
        float ay = fabsf(out_pos3d[i].y);
        float az = fabsf(out_pos3d[i].z);
        if (ax > max_abs) max_abs = ax;
        if (ay > max_abs) max_abs = ay;
        if (az > max_abs) max_abs = az;
    }
    float norm_scale = 12.0f / max_abs;
    for (size_t i = 0; i < n; ++i) {
        out_pos3d[i] = td3_vec3_scale(out_pos3d[i], norm_scale);
    }

    if (out_cluster_ids) {
        assign_clusters_kmeans(out_pos3d, n, out_cluster_ids);
    }
    return true;
}

void td3_umap_relax_node(
    const float *embeddings,
    size_t n,
    uint32_t dim,
    size_t node_idx,
    size_t k_neighbors,
    size_t steps,
    td3_vec3 *io_pos3d
) {
    if (!embeddings || !io_pos3d || n < 2 || node_idx >= n) return;
    size_t k = k_neighbors > 0 ? k_neighbors : 12u;
    if (k >= n) k = n - 1u;

    size_t *nidx = (size_t *)td3_alloc(k * sizeof(size_t));
    float *nsim = (float *)td3_alloc(k * sizeof(float));
    size_t got = td3_knn_search(embeddings, n, dim,
                                embeddings + node_idx * (size_t)dim,
                                k, node_idx, nidx, nsim);

    /* Move node smoothly toward weighted k-NN centroid */
    td3_vec3 centroid = {0.0f, 0.0f, 0.0f};
    float wsum = 0.0f;
    for (size_t j = 0; j < got; ++j) {
        float w = nsim[j] > 0.05f ? nsim[j] : 0.05f;
        centroid = td3_vec3_add(centroid, td3_vec3_scale(io_pos3d[nidx[j]], w));
        wsum += w;
    }
    if (wsum > 0.0f) {
        centroid = td3_vec3_scale(centroid, 1.0f / wsum);
        io_pos3d[node_idx] = td3_vec3_add(
            td3_vec3_scale(io_pos3d[node_idx], 0.35f),
            td3_vec3_scale(centroid, 0.65f)
        );
    }

    const float a = TD3_UMAP_A;
    const float b = TD3_UMAP_B;
    for (size_t s = 0; s < steps; ++s) {
        float alpha = 0.25f * (1.0f - (float)s / (float)(steps > 0 ? steps : 1u));
        for (size_t j = 0; j < got; ++j) {
            size_t v = nidx[j];
            td3_vec3 diff = td3_vec3_sub(io_pos3d[node_idx], io_pos3d[v]);
            float d2 = td3_vec3_dot(diff, diff);
            if (d2 < 1e-6f) continue;
            float g = -2.0f * a * b * powf(d2, b - 1.0f) / (1.0f + a * powf(d2, b));
            td3_vec3 delta = {
                clipf(g * diff.x, -2.0f, 2.0f) * alpha,
                clipf(g * diff.y, -2.0f, 2.0f) * alpha,
                clipf(g * diff.z, -2.0f, 2.0f) * alpha
            };
            io_pos3d[node_idx] = td3_vec3_add(io_pos3d[node_idx], delta);
            io_pos3d[v] = td3_vec3_sub(io_pos3d[v], td3_vec3_scale(delta, 0.15f));
        }
    }

    td3_free(nsim);
    td3_free(nidx);
}

static uint32_t umap_hash_u32(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

size_t td3_umap_place_incremental(
    const float *embeddings,
    size_t n,
    uint32_t dim,
    const bool *anchor_mask,
    size_t k_neighbors,
    td3_vec3 *io_pos3d,
    uint32_t *io_cluster_ids
) {
    if (!embeddings || !anchor_mask || !io_pos3d || !io_cluster_ids || n == 0 || dim == 0) {
        return 0;
    }
    size_t k = k_neighbors > 0 ? k_neighbors : 15u;
    if (k > 32u) k = 32u;

    size_t placed = 0;
    const float a = TD3_UMAP_A;
    const float b = TD3_UMAP_B;

    for (size_t u = 0; u < n; ++u) {
        if (anchor_mask[u]) continue;
        const float *qu = embeddings + u * (size_t)dim;

        size_t nb_idx[32];
        float nb_sim[32];
        size_t got = 0;

        for (size_t j = 0; j < n; ++j) {
            if (!anchor_mask[j]) continue;
            float sim = dot_vec(qu, embeddings + j * (size_t)dim, dim);
            if (got < k) {
                size_t p = got++;
                while (p > 0 && nb_sim[p - 1u] < sim) {
                    nb_sim[p] = nb_sim[p - 1u];
                    nb_idx[p] = nb_idx[p - 1u];
                    p--;
                }
                nb_sim[p] = sim;
                nb_idx[p] = j;
            } else if (sim > nb_sim[k - 1u]) {
                size_t p = k - 1u;
                while (p > 0 && nb_sim[p - 1u] < sim) {
                    nb_sim[p] = nb_sim[p - 1u];
                    nb_idx[p] = nb_idx[p - 1u];
                    p--;
                }
                nb_sim[p] = sim;
                nb_idx[p] = j;
            }
        }
        if (got == 0) continue;

        td3_vec3 centroid = {0.0f, 0.0f, 0.0f};
        float wsum = 0.0f;
        float votes[8] = {0};
        for (size_t r = 0; r < got; ++r) {
            float w = nb_sim[r] > 0.05f ? nb_sim[r] : 0.05f;
            w = w * w;
            centroid = td3_vec3_add(centroid, td3_vec3_scale(io_pos3d[nb_idx[r]], w));
            votes[io_cluster_ids[nb_idx[r]] & 7u] += w;
            wsum += w;
        }
        if (wsum > 0.0f) {
            centroid = td3_vec3_scale(centroid, 1.0f / wsum);
        }

        uint32_t hx = umap_hash_u32((uint32_t)(u * 3u + 1u));
        uint32_t hy = umap_hash_u32((uint32_t)(u * 3u + 2u));
        uint32_t hz = umap_hash_u32((uint32_t)(u * 3u + 3u));
        float jx = ((float)(hx & 0xFFFFu) / 65535.0f - 0.5f) * 0.16f;
        float jy = ((float)(hy & 0xFFFFu) / 65535.0f - 0.5f) * 0.16f;
        float jz = ((float)(hz & 0xFFFFu) / 65535.0f - 0.5f) * 0.16f;
        td3_vec3 pos = {centroid.x + jx, centroid.y + jy, centroid.z + jz};

        /* Local attraction steps on new node alone (anchors remain fixed) */
        for (size_t s = 0; s < 16u; ++s) {
            float alpha = 0.18f * (1.0f - (float)s / 16.0f);
            for (size_t r = 0; r < got; ++r) {
                td3_vec3 diff = td3_vec3_sub(pos, io_pos3d[nb_idx[r]]);
                float d2 = td3_vec3_dot(diff, diff);
                if (d2 < 1e-6f) continue;
                float g = -2.0f * a * b * powf(d2, b - 1.0f) / (1.0f + a * powf(d2, b));
                td3_vec3 delta = {
                    clipf(g * diff.x, -1.5f, 1.5f) * alpha,
                    clipf(g * diff.y, -1.5f, 1.5f) * alpha,
                    clipf(g * diff.z, -1.5f, 1.5f) * alpha
                };
                pos = td3_vec3_add(pos, delta);
            }
        }
        io_pos3d[u] = pos;

        uint32_t best_c = 0u;
        float best_v = votes[0];
        for (uint32_t c = 1u; c < 8u; ++c) {
            if (votes[c] > best_v) {
                best_v = votes[c];
                best_c = c;
            }
        }
        io_cluster_ids[u] = best_c;
        placed++;
    }
    return placed;
}
