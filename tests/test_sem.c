#include "core/td3_mem.h"
#include "sem/td3_cache.h"
#include "sem/td3_corpus.h"
#include "sem/td3_embed.h"
#include "sem/td3_umap.h"
#include "test_common.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void write_text_file(const char *path, const char *content) {
    FILE *f = fopen(path, "wb");
    TD3_ASSERT(f != NULL);
    if (!f) return;
    fwrite(content, 1, strlen(content), f);
    fclose(f);
}

static void test_corpus_cache_and_knn(void) {
    char tmpl[] = "/tmp/td3_test_sem_XXXXXX";
    char *dir = mkdtemp(tmpl);
    TD3_ASSERT(dir != NULL);
    if (!dir) return;

    char p[512];
    snprintf(p, sizeof(p), "%s/alpha.md", dir);
    write_text_file(p,
        "---\nuuid: uuid-alpha\ntitle: Alpha Note\ncontext: alpha.md\ntags: [math]\n---\n"
        "# Alpha Note\n\nLinear algebra and eigenvalues with [[uuid-beta]] and [[Gamma Note]].\n");

    snprintf(p, sizeof(p), "%s/beta.md", dir);
    write_text_file(p,
        "---\nuuid: uuid-beta\ntitle: Beta Note\ncontext: beta.md\n---\n"
        "# Beta Note\n\n## Section One\n\n"
        "Vulkan graphics pipelines and shaders for 3D visualization.\n\n"
        "## Section Two\n\n"
        "More details on Wayland swapchains and fractional scaling.\n");

    snprintf(p, sizeof(p), "%s/gamma.md", dir);
    write_text_file(p,
        "---\nuuid: uuid-gamma\ntitle: Gamma Note\ncontext: gamma.md\n---\n"
        "# Gamma Note\n\nMarkdown parsing and LaTeX equation layout.\n");

    /* Scan with small max_chunk_chars so beta.md splits into >= 2 chunks */
    td3_corpus *c = td3_corpus_scan(dir, 0, 120u);
    TD3_ASSERT(c != NULL);
    TD3_ASSERT_EQ(c->doc_count, 3);
    TD3_ASSERT(c->node_count >= 4);

    /* Wikilink resolution */
    TD3_ASSERT(td3_corpus_resolve_wikilink(c, "uuid-beta") >= 0);
    TD3_ASSERT(td3_corpus_resolve_wikilink(c, "Gamma Note") >= 0);
    TD3_ASSERT(td3_corpus_resolve_wikilink(c, "nonexistent-note") == -1);

    /* Mock embeddings */
    td3_embed_provider *emb = td3_embed_mock_create(32u);
    uint32_t dim = 32u;
    TD3_ASSERT(td3_corpus_alloc_embeddings(c, dim));
    for (size_t i = 0; i < c->node_count; ++i) {
        size_t tlen = 0;
        char *txt = td3_corpus_read_chunk_text(c, i, &tlen);
        TD3_ASSERT(txt != NULL);
        const char *arr[1] = {txt};
        size_t lens[1] = {tlen};
        TD3_ASSERT(td3_embed_batch(emb, arr, lens, 1u, c->embeddings + i * dim, &dim));
        td3_free(txt);
    }

    /* Set fake 3D positions & save binary cache */
    for (size_t i = 0; i < c->node_count; ++i) {
        c->nodes[i].pos3d = (td3_vec3){(float)i + 1.0f, 2.0f, -1.0f};
        c->nodes[i].cluster_id = (uint32_t)(i % 3);
    }
    char cache_file[512];
    snprintf(cache_file, sizeof(cache_file), "%s/cache.td3cache", dir);
    TD3_ASSERT(td3_cache_save(cache_file, c));

    /* Reload into fresh corpus and verify cache hit */
    td3_corpus *c2 = td3_corpus_scan(dir, 0, 120u);
    bool *mask = NULL;
    bool has_layout = false;
    size_t matched = td3_cache_load_merge(cache_file, c2, &mask, &has_layout);
    TD3_ASSERT_EQ(matched, c->node_count);
    TD3_ASSERT(has_layout);
    TD3_ASSERT_NEAR(c2->nodes[0].pos3d.x, 1.0f, 1e-5);
    td3_free(mask);

    /* Exact k-NN check */
    size_t nn_idx[2];
    float nn_sim[2];
    size_t got = td3_knn_search(c2->embeddings, c2->node_count, c2->embed_dim,
                                c2->embeddings, 2u, 0u, nn_idx, nn_sim);
    TD3_ASSERT_EQ(got, 2);
    TD3_ASSERT(nn_sim[0] >= nn_sim[1]);

    td3_embed_destroy(emb);
    td3_corpus_destroy(c2);
    td3_corpus_destroy(c);

    /* Clean up temp dir */
    snprintf(p, sizeof(p), "%s/alpha.md", dir); remove(p);
    snprintf(p, sizeof(p), "%s/beta.md", dir); remove(p);
    snprintf(p, sizeof(p), "%s/gamma.md", dir); remove(p);
    remove(cache_file);
    rmdir(dir);
}

static void test_umap_clusters(void) {
    const size_t per_cluster = 12u;
    const size_t n = per_cluster * 3u;
    const uint32_t dim = 16u;
    float *embs = (float *)td3_calloc(n * dim, sizeof(float));

    uint32_t rng = 0x55AA1122u;
    for (size_t i = 0; i < n; ++i) {
        size_t c = i / per_cluster;
        float *v = embs + i * dim;
        for (uint32_t d = 0; d < dim; ++d) {
            rng = rng * 1664525u + 1013904223u;
            v[d] = (((float)(rng & 0xFFFFu) / 32767.5f) - 1.0f) * 0.15f;
        }
        v[c * 4u + 0u] += 2.0f;
        v[c * 4u + 1u] += 2.0f;
        td3_vec_l2_normalize(v, dim);
    }

    td3_vec3 *pos = (td3_vec3 *)td3_alloc(n * sizeof(td3_vec3));
    uint32_t *cls = (uint32_t *)td3_alloc(n * sizeof(uint32_t));
    TD3_ASSERT(td3_umap_fit_3d(embs, n, dim, 8u, 120u, pos, cls));

    for (size_t i = 0; i < n; ++i) {
        TD3_ASSERT(isfinite(pos[i].x) && isfinite(pos[i].y) && isfinite(pos[i].z));
    }

    double intra = 0.0, inter = 0.0;
    size_t intra_n = 0, inter_n = 0;
    for (size_t i = 0; i < n; ++i) {
        for (size_t j = i + 1u; j < n; ++j) {
            float d = td3_vec3_len(td3_vec3_sub(pos[i], pos[j]));
            if (i / per_cluster == j / per_cluster) {
                intra += d;
                intra_n++;
            } else {
                inter += d;
                inter_n++;
            }
        }
    }
    TD3_ASSERT(intra / (double)intra_n < inter / (double)inter_n);

    td3_free(cls);
    td3_free(pos);
    td3_free(embs);
}

static void test_oversized_block_and_masked_cache(void) {
    char tmpl[] = "/tmp/td3_test_big_XXXXXX";
    char *dir = mkdtemp(tmpl);
    TD3_ASSERT(dir != NULL);
    if (!dir) return;

    char p[512];
    snprintf(p, sizeof(p), "%s/huge.md", dir);
    char big[3005];
    for (int i = 0; i < 3000; ++i) {
        big[i] = (char)('a' + ((i * 7 + (i / 17)) % 26));
    }
    big[3000] = '\0';
    write_text_file(p, big);

    td3_corpus *c = td3_corpus_scan(dir, 0, 200u);
    TD3_ASSERT(c != NULL);
    TD3_ASSERT(c->node_count >= 15);
    for (size_t i = 0; i < c->node_count; ++i) {
        size_t span = c->nodes[i].byte_end - c->nodes[i].byte_start;
        TD3_ASSERT(span > 0 && span <= 200u);
    }

    TD3_ASSERT(td3_corpus_alloc_embeddings(c, 8u));
    bool *valid = (bool *)td3_calloc(c->node_count, sizeof(bool));
    valid[0] = true;
    valid[2] = true;
    char cache_file[512];
    snprintf(cache_file, sizeof(cache_file), "%s/partial.td3cache", dir);
    TD3_ASSERT(td3_cache_save_masked(cache_file, c, valid));

    td3_corpus *c2 = td3_corpus_scan(dir, 0, 200u);
    bool *mask = NULL;
    bool has_layout = false;
    size_t matched = td3_cache_load_merge(cache_file, c2, &mask, &has_layout);
    TD3_ASSERT_EQ(matched, 2);
    TD3_ASSERT(!has_layout);
    TD3_ASSERT(mask[0] && !mask[1] && mask[2]);

    td3_free(mask);
    td3_free(valid);
    td3_corpus_destroy(c2);
    td3_corpus_destroy(c);

    remove(p);
    remove(cache_file);
    rmdir(dir);
}

static void test_autolinks(void) {
    char tmpl[] = "/tmp/td3_test_al_XXXXXX";
    char *dir = mkdtemp(tmpl);
    TD3_ASSERT(dir != NULL);
    if (!dir) return;

    char p1[512], p2[544], p3[544];
    snprintf(p1, sizeof(p1), "%s/machine.md", dir);
    write_text_file(p1, "---\ntitle: Machine\n---\n# Machine\n");
    snprintf(p2, sizeof(p2), "%s/ml.md", dir);
    write_text_file(p2, "---\ntitle: Machine Learning\n---\n# Machine Learning\n");
    snprintf(p3, sizeof(p3), "%s/note.md", dir);
    write_text_file(p3,
        "---\ntitle: Note\n---\n"
        "# Machine Learning\n\n"
        "Compare Machine Learning, Machine, Machinery, machine, Note, and `Machine`.\n");

    td3_corpus *c = td3_corpus_scan(dir, 0, 512u);
    TD3_ASSERT(c != NULL && c->doc_count == 3);
    int64_t self_idx = td3_corpus_resolve_wikilink(c, "Note");
    TD3_ASSERT(self_idx >= 0);

    const char *src =
        "# Machine Learning\n\n"
        "Compare Machine Learning, Machine, Machinery, machine, Note, and `Machine`.\n";
    td3_arena arena;
    td3_arena_init(&arena, 32u * 1024u);
    td3_doc *doc = td3_parse_document(src, strlen(src), &arena);
    td3_corpus_apply_autolinks(c, self_idx, doc, &arena);

    /* Heading must NOT be auto-linked */
    td3_block *hb = doc->first_block;
    TD3_ASSERT(hb && hb->kind == TD3_BLK_HEADING);
    for (td3_inline *inl = hb->inlines; inl; inl = inl->next) {
        TD3_ASSERT(inl->kind != TD3_INL_WIKILINK);
    }

    /* Paragraph must auto-link "Machine Learning" (longest) and "Machine", skipping Machinery/machine/Note/code */
    td3_block *pb = hb->next;
    TD3_ASSERT(pb && pb->kind == TD3_BLK_PARAGRAPH);
    int wl_count = 0;
    bool saw_ml = false, saw_m = false;
    for (td3_inline *inl = pb->inlines; inl; inl = inl->next) {
        if (inl->kind == TD3_INL_WIKILINK) {
            wl_count++;
            if (inl->target && strcmp(inl->target, "Machine Learning") == 0) saw_ml = true;
            if (inl->target && strcmp(inl->target, "Machine") == 0) saw_m = true;
        }
    }
    TD3_ASSERT_EQ(wl_count, 2);
    TD3_ASSERT(saw_ml);
    TD3_ASSERT(saw_m);

    td3_arena_destroy(&arena);
    td3_corpus_destroy(c);
    remove(p1);
    remove(p2);
    remove(p3);
    rmdir(dir);
}

static void test_region_labels(void) {
    char tmpl[] = "/tmp/td3_test_reg_XXXXXX";
    char *dir = mkdtemp(tmpl);
    TD3_ASSERT(dir != NULL);
    if (!dir) return;

    char p1[512], p2[512], p3[512], p4[512];
    snprintf(p1, sizeof(p1), "%s/v1.md", dir);
    write_text_file(p1, "---\ntitle: Vulkan Shaders Guide\n---\n# Vulkan Pipelines\n");
    snprintf(p2, sizeof(p2), "%s/v2.md", dir);
    write_text_file(p2, "---\ntitle: Vulkan Swapchain Setup\n---\n# Vulkan Buffers\n");
    snprintf(p3, sizeof(p3), "%s/t1.md", dir);
    write_text_file(p3, "---\ntitle: Tibetan Grammar Overview\n---\n# Tibetan Script\n");
    snprintf(p4, sizeof(p4), "%s/t2.md", dir);
    write_text_file(p4, "---\ntitle: Tibetan Meditation Practice\n---\n# Tibetan Texts\n");

    td3_corpus *c = td3_corpus_scan(dir, 0, 512u);
    TD3_ASSERT(c != NULL && c->doc_count == 4);
    for (size_t i = 0; i < c->node_count; ++i) {
        const char *title = c->docs[c->nodes[i].doc_idx].title;
        if (title && strstr(title, "Vulkan")) {
            c->nodes[i].cluster_id = 0u;
            c->nodes[i].pos3d = (td3_vec3){-5.0f, 0.0f, 0.0f};
        } else {
            c->nodes[i].cluster_id = 1u;
            c->nodes[i].pos3d = (td3_vec3){5.0f, 0.0f, 0.0f};
        }
    }

    td3_region_label regions[TD3_MAX_REGIONS];
    size_t rc = td3_corpus_compute_regions(c, regions, TD3_MAX_REGIONS);
    TD3_ASSERT(rc == TD3_MAX_REGIONS);
    TD3_ASSERT(regions[0].node_count > 0 && strstr(regions[0].label, "Vulkan") != NULL);
    TD3_ASSERT(regions[1].node_count > 0 && strstr(regions[1].label, "Tibetan") != NULL);
    TD3_ASSERT_NEAR(regions[0].centroid.x, -5.0f, 1e-4);
    TD3_ASSERT_NEAR(regions[1].centroid.x, 5.0f, 1e-4);

    td3_corpus_destroy(c);
    remove(p1);
    remove(p2);
    remove(p3);
    remove(p4);
    rmdir(dir);
}

static void test_subregion_labels(void) {
    char tmpl[] = "/tmp/td3_test_sub_XXXXXX";
    char *dir = mkdtemp(tmpl);
    TD3_ASSERT(dir != NULL);
    if (!dir) return;

    const char *names[6] = {"a1.md", "a2.md", "b1.md", "b2.md", "c1.md", "c2.md"};
    const char *contents[6] = {
        "---\ntitle: Vulkan Shaders\n---\n# Vulkan\n",
        "---\ntitle: Vulkan Pipelines\n---\n# Vulkan\n",
        "---\ntitle: Wayland Protocols\n---\n# Wayland\n",
        "---\ntitle: Wayland Surfaces\n---\n# Wayland\n",
        "---\ntitle: Audio Mixing\n---\n# Audio\n",
        "---\ntitle: Audio Synthesis\n---\n# Audio\n",
    };
    char p[512];
    for (int i = 0; i < 6; ++i) {
        snprintf(p, sizeof(p), "%s/%s", dir, names[i]);
        write_text_file(p, contents[i]);
    }

    td3_corpus *c = td3_corpus_scan(dir, 0, 512u);
    TD3_ASSERT(c != NULL && c->doc_count == 6);
    for (size_t i = 0; i < c->node_count; ++i) {
        const char *title = c->docs[c->nodes[i].doc_idx].title;
        c->nodes[i].cluster_id = 0u;
        if (title && strstr(title, "Vulkan")) c->nodes[i].pos3d = (td3_vec3){-10.0f, 0.0f, 0.0f};
        else if (title && strstr(title, "Wayland")) c->nodes[i].pos3d = (td3_vec3){0.0f, 10.0f, 0.0f};
        else c->nodes[i].pos3d = (td3_vec3){10.0f, 0.0f, 0.0f};
    }

    td3_region_label subs[TD3_MAX_SUB_REGIONS];
    size_t sc = td3_corpus_compute_subregions(c, subs, TD3_MAX_SUB_REGIONS);
    TD3_ASSERT_EQ(sc, TD3_MAX_SUB_REGIONS);
    bool saw_vulkan = false, saw_wayland = false, saw_audio = false;
    for (uint32_t k = 0; k < 3u; ++k) {
        TD3_ASSERT_EQ(subs[k].cluster_id, 0u);
        TD3_ASSERT(subs[k].node_count > 0);
        if (strstr(subs[k].label, "Vulkan")) saw_vulkan = true;
        if (strstr(subs[k].label, "Wayland")) saw_wayland = true;
        if (strstr(subs[k].label, "Audio")) saw_audio = true;
    }
    TD3_ASSERT(saw_vulkan && saw_wayland && saw_audio);

    td3_corpus_destroy(c);
    for (int i = 0; i < 6; ++i) {
        snprintf(p, sizeof(p), "%s/%s", dir, names[i]);
        remove(p);
    }
    rmdir(dir);
}

static void test_hybrid_search(void) {
    char tmpl[] = "/tmp/td3_test_hyb_XXXXXX";
    char *dir = mkdtemp(tmpl);
    TD3_ASSERT(dir != NULL);
    if (!dir) return;

    char p1[512], p2[512];
    snprintf(p1, sizeof(p1), "%s/wvb.md", dir);
    write_text_file(p1, "---\ntitle: Wernher von Braun\n---\n# Wernher von Braun\nRocket engineer.\n");
    snprintf(p2, sizeof(p2), "%s/book.md", dir);
    write_text_file(p2, "---\ntitle: Space Travel Book\n---\n# Space Travel Book\nYouth reading.\n");

    td3_corpus *c = td3_corpus_scan(dir, 0, 512u);
    TD3_ASSERT(c != NULL && c->doc_count == 2);
    TD3_ASSERT(td3_corpus_alloc_embeddings(c, 4u));
    float qvec[4] = {1.0f, 0.0f, 0.0f, 0.0f};
    for (size_t i = 0; i < c->node_count; ++i) {
        const char *title = c->docs[c->nodes[i].doc_idx].title;
        float *ev = c->embeddings + i * 4u;
        if (title && strstr(title, "Wernher")) {
            ev[0] = 0.2f; ev[1] = 0.98f; ev[2] = 0.0f; ev[3] = 0.0f;
        } else {
            ev[0] = 1.0f; ev[1] = 0.0f; ev[2] = 0.0f; ev[3] = 0.0f;
        }
    }

    size_t hits[5];
    float scores[5];
    size_t n = td3_corpus_hybrid_search(c, "wernher von braun", qvec, 5u, hits, scores);
    TD3_ASSERT_EQ(n, 2);
    TD3_ASSERT(strcmp(c->docs[c->nodes[hits[0]].doc_idx].title, "Wernher von Braun") == 0);
    TD3_ASSERT(strcmp(c->docs[c->nodes[hits[1]].doc_idx].title, "Space Travel Book") == 0);

    size_t ln = td3_corpus_hybrid_search(c, "Wernher von Braun", NULL, 5u, hits, scores);
    TD3_ASSERT_EQ(ln, 1);
    TD3_ASSERT(strcmp(c->docs[c->nodes[hits[0]].doc_idx].title, "Wernher von Braun") == 0);

    td3_corpus_destroy(c);
    remove(p1);
    remove(p2);
    rmdir(dir);
}

static void test_file_tree(void) {
    char tmpl[] = "/tmp/td3_test_tree_XXXXXX";
    char *dir = mkdtemp(tmpl);
    TD3_ASSERT(dir != NULL);
    if (!dir) return;

    char sub[512];
    snprintf(sub, sizeof(sub), "%s/zeta", dir);
    mkdir(sub, 0755);

    char p1[512], p2[544], p3[544];
    snprintf(p1, sizeof(p1), "%s/root_a.md", dir);
    write_text_file(p1, "---\ntitle: Root A\n---\n# Root A\n");
    snprintf(p2, sizeof(p2), "%s/child_b.md", sub);
    write_text_file(p2, "---\ntitle: Child B\n---\n# Child B\n");
    snprintf(p3, sizeof(p3), "%s/child_a.md", sub);
    write_text_file(p3, "---\ntitle: Child A\n---\n# Child A\n");

    td3_corpus *c = td3_corpus_scan(dir, 0, 512u);
    TD3_ASSERT(c != NULL && c->doc_count == 3);
    td3_file_tree *tree = td3_file_tree_build(c);
    TD3_ASSERT(tree != NULL);

    /* Collapsed by default: folder 'zeta' comes before file 'Root A' */
    int32_t vis[16];
    size_t vc = td3_file_tree_visible(tree, vis, 16u);
    TD3_ASSERT_EQ(vc, 2);
    TD3_ASSERT(tree->nodes[vis[0]].is_dir && strcmp(tree->nodes[vis[0]].name, "zeta") == 0);
    TD3_ASSERT(!tree->nodes[vis[1]].is_dir && strcmp(tree->nodes[vis[1]].name, "Root A") == 0);

    /* Reveal Child B: auto-expands 'zeta' and shows sorted children */
    int64_t cb_doc = td3_corpus_resolve_wikilink(c, "Child B");
    TD3_ASSERT(cb_doc >= 0);
    int32_t ni = td3_file_tree_reveal_doc(tree, cb_doc);
    TD3_ASSERT(ni >= 0);
    vc = td3_file_tree_visible(tree, vis, 16u);
    TD3_ASSERT_EQ(vc, 4);
    TD3_ASSERT(strcmp(tree->nodes[vis[1]].name, "Child A") == 0);
    TD3_ASSERT(strcmp(tree->nodes[vis[2]].name, "Child B") == 0);

    /* Filtered view: only matching doc + ancestor folder, without mutating expanded */
    bool mask[3] = {false, false, false};
    mask[cb_doc] = true;
    int32_t zeta_idx = vis[0];
    tree->nodes[zeta_idx].expanded = false;
    vc = td3_file_tree_visible_filtered(tree, mask, vis, 16u);
    TD3_ASSERT_EQ(vc, 2);
    TD3_ASSERT(tree->nodes[vis[0]].is_dir && strcmp(tree->nodes[vis[0]].name, "zeta") == 0);
    TD3_ASSERT(!tree->nodes[vis[1]].is_dir && strcmp(tree->nodes[vis[1]].name, "Child B") == 0);
    TD3_ASSERT(!tree->nodes[zeta_idx].expanded);

    /* Adding an empty nested folder expands parents and appears sorted first */
    int32_t empty_di = td3_file_tree_add_dir(tree, "alpha/empty_sub");
    TD3_ASSERT(empty_di >= 0);
    vc = td3_file_tree_visible(tree, vis, 16u);
    TD3_ASSERT(vc >= 2u);
    TD3_ASSERT(tree->nodes[vis[0]].is_dir && strcmp(tree->nodes[vis[0]].name, "alpha") == 0);
    TD3_ASSERT(tree->nodes[vis[1]].is_dir && strcmp(tree->nodes[vis[1]].name, "empty_sub") == 0);

    td3_file_tree_destroy(tree);
    td3_corpus_destroy(c);
    remove(p1);
    remove(p2);
    remove(p3);
    rmdir(sub);
    rmdir(dir);
}

static void test_umap_incremental(void) {
    const size_t n = 22u;
    const uint32_t dim = 8u;
    float *emb = (float *)td3_calloc(n * dim, sizeof(float));
    td3_vec3 pos[22];
    uint32_t cls[22];
    bool anchor[22];

    for (size_t i = 0; i < 10u; ++i) {
        emb[i * dim + 0u] = 1.0f;
        pos[i] = (td3_vec3){-6.0f, (float)i * 0.1f, 0.0f};
        cls[i] = 2u;
        anchor[i] = true;
    }
    for (size_t i = 10u; i < 20u; ++i) {
        emb[i * dim + 1u] = 1.0f;
        pos[i] = (td3_vec3){6.0f, (float)(i - 10u) * 0.1f, 0.0f};
        cls[i] = 5u;
        anchor[i] = true;
    }
    /* New node 20 matches cluster 2; new node 21 matches cluster 5 */
    emb[20u * dim + 0u] = 1.0f;
    pos[20u] = (td3_vec3){0.0f, 0.0f, 0.0f};
    cls[20u] = 0u;
    anchor[20u] = false;

    emb[21u * dim + 1u] = 1.0f;
    pos[21u] = (td3_vec3){0.0f, 0.0f, 0.0f};
    cls[21u] = 0u;
    anchor[21u] = false;

    size_t placed = td3_umap_place_incremental(emb, n, dim, anchor, 5u, pos, cls);
    TD3_ASSERT_EQ(placed, 2u);
    /* Anchors must stay untouched */
    TD3_ASSERT(fabsf(pos[0].x - (-6.0f)) < 1e-5f && cls[0] == 2u);
    TD3_ASSERT(fabsf(pos[10].x - 6.0f) < 1e-5f && cls[10] == 5u);
    /* New nodes must land near their respective cluster and inherit cluster_id */
    TD3_ASSERT(pos[20].x < -4.0f && cls[20] == 2u);
    TD3_ASSERT(pos[21].x > 4.0f && cls[21] == 5u);

    td3_free(emb);
}

static void test_add_doc(void) {
    char tmpl[] = "/tmp/td3_test_add_XXXXXX";
    char *dir = mkdtemp(tmpl);
    TD3_ASSERT(dir != NULL);
    if (!dir) return;

    char p1[512];
    snprintf(p1, sizeof(p1), "%s/first.md", dir);
    write_text_file(p1, "---\ntitle: First\n---\n# First\n");

    td3_corpus *c = td3_corpus_scan(dir, 0, 512u);
    TD3_ASSERT(c != NULL && c->doc_count == 1u);
    TD3_ASSERT(td3_corpus_alloc_embeddings(c, 8u));

    const char *src =
        "---\ncontext: sub\ncreation_date: '2026-01-01T00:00:00+00:00'\nuuid: 1234-5678\n---\n\n# Brand New\n";
    char p2[512];
    snprintf(p2, sizeof(p2), "%s/sub/brand_new.md", dir);
    int64_t di = td3_corpus_add_doc(c, p2, "sub/brand_new.md", src, strlen(src),
                                    (td3_vec3){1.0f, 2.0f, 3.0f}, 3u);
    TD3_ASSERT_EQ(di, 1);
    TD3_ASSERT_EQ(c->doc_count, 2u);
    TD3_ASSERT_EQ(c->node_count, 2u);
    TD3_ASSERT_EQ(td3_corpus_resolve_wikilink(c, "1234-5678"), 1);
    TD3_ASSERT_EQ(td3_corpus_resolve_wikilink(c, "brand_new"), 1);

    td3_file_tree *tree = td3_file_tree_build(c);
    TD3_ASSERT(tree != NULL && td3_file_tree_reveal_doc(tree, 1) >= 0);
    td3_file_tree_destroy(tree);

    /* Refresh doc with a new heading/title updates wikilink lookup */
    const char *upd =
        "---\ncontext: sub\ncreation_date: '2026-01-01T00:00:00+00:00'\nuuid: 9999-aaaa\n---\n\n# Renamed Heading\n";
    bool tchg = td3_corpus_refresh_doc(c, 1, upd, strlen(upd));
    TD3_ASSERT(tchg);
    TD3_ASSERT_EQ(td3_corpus_resolve_wikilink(c, "9999-aaaa"), 1);
    TD3_ASSERT_EQ(td3_corpus_resolve_wikilink(c, "Renamed Heading"), 1);

    td3_corpus_destroy(c);
    remove(p1);
    rmdir(dir);
}

static void test_multi_root_and_overlap(void) {
    char t1[] = "/tmp/td3_mr_a_XXXXXX";
    char t2[] = "/tmp/td3_mr_b_XXXXXX";
    TD3_ASSERT(mkdtemp(t1) != NULL && mkdtemp(t2) != NULL);

    char p1[512], p2[512];
    snprintf(p1, sizeof(p1), "%s/short.md", t1);
    write_text_file(p1, "# Short\n\nHello wiki.\n");

    /* Single long paragraph > 120 chars to exercise mid-section chunk_overlap */
    snprintf(p2, sizeof(p2), "%s/long.md", t2);
    char long_buf[512];
    memset(long_buf, 'a', 400);
    long_buf[400] = '\0';
    for (size_t i = 20; i < 400; i += 20) long_buf[i] = ' ';
    write_text_file(p2, long_buf);

    td3_corpus_root roots[2];
    memset(roots, 0, sizeof(roots));
    snprintf(roots[0].name, sizeof(roots[0].name), "Wiki");
    snprintf(roots[0].root_dir, sizeof(roots[0].root_dir), "%s", t1);
    roots[0].max_chunk_chars = 1800u;
    roots[0].chunk_overlap = 0u;
    roots[0].enabled = true;
    roots[0].allow_auto_run = true;

    snprintf(roots[1].name, sizeof(roots[1].name), "Books");
    snprintf(roots[1].root_dir, sizeof(roots[1].root_dir), "%s", t2);
    roots[1].max_chunk_chars = 120u;
    roots[1].chunk_overlap = 30u;
    roots[1].enabled = true;
    roots[1].allow_auto_run = false;

    td3_corpus *c = td3_corpus_scan_multi(roots, 2u, 0u);
    TD3_ASSERT(c != NULL && c->doc_count == 2u && c->root_count == 2u);

    int64_t di_wiki = td3_corpus_resolve_wikilink(c, "Short");
    int64_t di_book = td3_corpus_resolve_wikilink(c, "long");
    TD3_ASSERT(di_wiki >= 0 && di_book >= 0);
    TD3_ASSERT(td3_corpus_doc_allow_autorun(c, di_wiki) == true);
    TD3_ASSERT(td3_corpus_doc_allow_autorun(c, di_book) == false);
    TD3_ASSERT(strcmp(td3_corpus_doc_root(c, di_book), t2) == 0);

    /* Verify mid-section overlap exists between consecutive chunks of long.md */
    TD3_ASSERT(c->docs[di_book].chunk_count >= 3u);
    size_t f0 = c->docs[di_book].first_chunk;
    TD3_ASSERT(c->nodes[f0 + 1u].byte_start < c->nodes[f0].byte_end);
    TD3_ASSERT(c->nodes[f0 + 1u].byte_start > c->nodes[f0].byte_start);

    /* Multi-root file tree groups docs under Wiki and Books */
    td3_file_tree *ft = td3_file_tree_build(c);
    TD3_ASSERT(ft != NULL);
    int top_dirs = 0;
    for (int32_t ni = ft->first_root; ni >= 0; ni = ft->nodes[ni].next_sibling) {
        if (ft->nodes[ni].is_dir) top_dirs++;
    }
    TD3_ASSERT_EQ(top_dirs, 2);
    td3_file_tree_destroy(ft);

    td3_corpus_destroy(c);
    remove(p1); rmdir(t1);
    remove(p2); rmdir(t2);
}

static void test_corrupt_cache_rejection(void) {
    char tmpl[] = "/tmp/td3_test_badc_XXXXXX";
    char *dir = mkdtemp(tmpl);
    TD3_ASSERT(dir != NULL);
    if (!dir) return;

    char p1[512], cache_file[544];
    snprintf(p1, sizeof(p1), "%s/a.md", dir);
    write_text_file(p1, "# A\nHello world\n");
    snprintf(cache_file, sizeof(cache_file), "%s/bad.td3cache", dir);

    td3_corpus *c = td3_corpus_scan(dir, 0, 512u);
    TD3_ASSERT(c != NULL && c->node_count >= 1u);

    /* (a) Truncated cache file */
    FILE *f = fopen(cache_file, "wb");
    TD3_ASSERT(f != NULL);
    if (f) {
        const char stub[8] = "TD3C\x01\x00\x00";
        fwrite(stub, 1u, sizeof(stub), f);
        fclose(f);
    }
    bool *mask = NULL;
    bool has_layout = false;
    TD3_ASSERT_EQ(td3_cache_load_merge(cache_file, c, &mask, &has_layout), 0u);
    TD3_ASSERT(!has_layout);
    td3_free(mask);

    /* (b) Corrupt header with absurd node_count */
    struct {
        uint32_t magic;
        uint32_t version;
        uint32_t embed_dim;
        uint32_t reserved;
        uint64_t node_count;
    } hdr = { 0x43334454u, 1u, 4u, 0u, 0x7FFFFFFFull };
    f = fopen(cache_file, "wb");
    TD3_ASSERT(f != NULL);
    if (f) {
        fwrite(&hdr, sizeof(hdr), 1u, f);
        fclose(f);
    }
    mask = NULL;
    TD3_ASSERT_EQ(td3_cache_load_merge(cache_file, c, &mask, &has_layout), 0u);
    td3_free(mask);

    /* (c) Cache containing NaN in pos3d */
    TD3_ASSERT(td3_corpus_alloc_embeddings(c, 4u));
    c->nodes[0].pos3d.x = NAN;
    TD3_ASSERT(td3_cache_save(cache_file, c));
    mask = NULL;
    TD3_ASSERT_EQ(td3_cache_load_merge(cache_file, c, &mask, &has_layout), 0u);
    td3_free(mask);

    td3_corpus_destroy(c);
    remove(cache_file);
    remove(p1);
    rmdir(dir);
}

int main(void) {
    test_corpus_cache_and_knn();
    test_oversized_block_and_masked_cache();
    test_autolinks();
    test_region_labels();
    test_subregion_labels();
    test_hybrid_search();
    test_file_tree();
    test_umap_clusters();
    test_umap_incremental();
    test_add_doc();
    test_multi_root_and_overlap();
    test_corrupt_cache_rejection();
    TD3_ASSERT_EQ(td3_mem_live_allocs(), 0);
    TD3_ASSERT_EQ(td3_mem_live_bytes(), 0);
    if (g_td3_test_failures != 0) return 1;
    printf("test_sem: OK\n");
    return 0;
}
