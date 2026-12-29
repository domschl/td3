#include "core/td3_math.h"
#include "core/td3_mem.h"
#include "doc/td3_layout.h"
#include "doc/td3_parse.h"
#include "gfx/td3_vulkan.h"
#include "platform/td3_wayland.h"
#include "sem/td3_cache.h"
#include "sem/td3_corpus.h"
#include "sem/td3_embed.h"
#include "sem/td3_umap.h"
#include "text/td3_font.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifndef TD3_SHADER_DIR
#define TD3_SHADER_DIR "shaders"
#endif

#define TD3_CLOUD_DOC_SLOTS 96u
#define TD3_MAX_CLOUD_CARDS 48u
#define TD3_MAX_MID_CARDS   160u

static const char *g_demo_markdown =
    "---\n"
    "uuid: 550e8400-e29b-41d4-a716-446655440000\n"
    "creation_date: 2026-12-27\n"
    "context: demo/phase1-showcase.md\n"
    "title: td3 Phase 1 Showcase\n"
    "tags: [td3, markdown, latex, vulkan]\n"
    "---\n"
    "# td3 — Unified VBOX / HBOX / GRID Engine\n"
    "\n"
    "This document is parsed by our custom **zero-dependency C** GFM+LaTeX parser and laid out with TeX-style `(width, height, depth)` boxes. Inline math like $E = mc^2$ and $\\alpha + \\beta = \\gamma$ shares the same baseline as prose. Raw HTML like <b>literal</b> is never rendered.\n"
    "\n"
    "Links: [[EmbeddingGemma-2]] and [[UMAP Projection|UMAP in 3D]], plus `inline $not_math$ code` and ~~old ideas~~.\n"
    "\n"
    "## Display Mathematics\n"
    "\n"
    "$$\n"
    "\\frac{1}{\\sqrt{2\\pi\\sigma^2}} + \\sum_{i=1}^{n} x_i^2 = \\begin{pmatrix} a & b \\\\ c & d \\end{pmatrix}\n"
    "$$\n"
    "\n"
    "> Unified layout means prose, tables, code blocks, and equations share one geometry and hit-testing tree.\n"
    "\n"
    "## Tasks & Lists\n"
    "\n"
    "- [x] Native Wayland + Vulkan shell (Phase 0)\n"
    "- [x] Custom GFM + LaTeX parser & box-model layout (Phase 1)\n"
    "- [x] Corpus ingestion + EmbeddingGemma-2 + UMAP 3D cloud (Phase 2)\n"
    "- [ ] Obsidian-style Live Preview editor (Phase 3)\n"
    "\n"
    "## Comparison Table\n"
    "\n"
    "| Subsystem | Library | Status |\n"
    "| :--- | :---: | ---: |\n"
    "| Markdown | Custom C | Done |\n"
    "| Layout | VBOX/HBOX/GRID | Done |\n"
    "| Embeddings | llama-server :8180 | Done |\n"
    "\n"
    "```c\n"
    "td3_doc *doc = td3_parse_document(src, len, &arena);\n"
    "td3_box *root = td3_layout_document(doc, &fonts, 760.0f, &arena);\n"
    "```\n"
    "\n"
    "---\n"
    "Launch 3D Cloud Mode with `--dir ~/Docs/Wiki` (or `--mock-embed` offline).\n";

static const td3_vec4 g_cluster_colors[8] = {
    {0.35f, 0.78f, 0.98f, 0.95f},
    {0.98f, 0.65f, 0.28f, 0.95f},
    {0.58f, 0.92f, 0.45f, 0.95f},
    {0.85f, 0.52f, 0.96f, 0.95f},
    {0.98f, 0.42f, 0.48f, 0.95f},
    {0.35f, 0.92f, 0.80f, 0.95f},
    {0.95f, 0.88f, 0.35f, 0.95f},
    {0.62f, 0.70f, 0.98f, 0.95f},
};

static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static bool contains_ci(const char *hay, const char *needle) {
    if (!hay || !needle || !needle[0]) return false;
    size_t nlen = strlen(needle);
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

static char *read_file_readonly(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        return NULL;
    }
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

static void emit_solid_quad_2d(
    td3_grid_vertex *out,
    size_t *io_count,
    size_t max_verts,
    float x0,
    float y0,
    float x1,
    float y1,
    td3_vec4 col
) {
    if (*io_count + 6 > max_verts) return;
    size_t i = *io_count;
    out[i++] = (td3_grid_vertex){{x0, y0, 0.0f}, col};
    out[i++] = (td3_grid_vertex){{x1, y0, 0.0f}, col};
    out[i++] = (td3_grid_vertex){{x1, y1, 0.0f}, col};
    out[i++] = (td3_grid_vertex){{x0, y0, 0.0f}, col};
    out[i++] = (td3_grid_vertex){{x1, y1, 0.0f}, col};
    out[i++] = (td3_grid_vertex){{x0, y1, 0.0f}, col};
    *io_count = i;
}

static size_t emit_hud_text(
    td3_font_face *face,
    td3_arena *arena,
    const char *text,
    float x,
    float y,
    td3_vec4 color,
    td3_text_vertex *out,
    size_t max_verts
) {
    td3_shaped_glyph *glyphs = NULL;
    size_t gcount = 0;
    if (!td3_font_shape_utf8(face, text, strlen(text), arena, &glyphs, &gcount, NULL)) {
        return 0;
    }
    size_t v = 0;
    for (size_t i = 0; i < gcount && v + 6 <= max_verts; ++i) {
        if (glyphs[i].w <= 0.0f || glyphs[i].h <= 0.0f) continue;
        float x0 = x + glyphs[i].x;
        float y0 = y + glyphs[i].y;
        float x1 = x0 + glyphs[i].w;
        float y1 = y0 + glyphs[i].h;
        float u0 = glyphs[i].u0, v0 = glyphs[i].v0;
        float u1 = glyphs[i].u1, v1 = glyphs[i].v1;
        out[v++] = (td3_text_vertex){{x0, y0, 0.0f}, {u0, v0}, color};
        out[v++] = (td3_text_vertex){{x1, y0, 0.0f}, {u1, v0}, color};
        out[v++] = (td3_text_vertex){{x1, y1, 0.0f}, {u1, v1}, color};
        out[v++] = (td3_text_vertex){{x0, y0, 0.0f}, {u0, v0}, color};
        out[v++] = (td3_text_vertex){{x1, y1, 0.0f}, {u1, v1}, color};
        out[v++] = (td3_text_vertex){{x0, y1, 0.0f}, {u0, v1}, color};
    }
    return v;
}

static void emit_solid_quad_3d(
    td3_grid_vertex *out,
    size_t *io_count,
    size_t max_verts,
    td3_vec3 p0,
    td3_vec3 p1,
    td3_vec3 p2,
    td3_vec3 p3,
    td3_vec4 col
) {
    if (*io_count + 6 > max_verts) return;
    size_t i = *io_count;
    out[i++] = (td3_grid_vertex){p0, col};
    out[i++] = (td3_grid_vertex){p1, col};
    out[i++] = (td3_grid_vertex){p2, col};
    out[i++] = (td3_grid_vertex){p0, col};
    out[i++] = (td3_grid_vertex){p2, col};
    out[i++] = (td3_grid_vertex){p3, col};
    *io_count = i;
}

static size_t emit_label_2d_screen(
    td3_font_face *face,
    td3_arena *arena,
    const char *text,
    td3_vec3 world_pos,
    td3_mat4 view_proj,
    uint32_t vp_x,
    uint32_t vp_w,
    uint32_t fb_h,
    bool has_occluder,
    float occ_x0,
    float occ_y0,
    float occ_x1,
    float occ_y1,
    td3_vec4 color,
    td3_text_vertex *out,
    size_t cur_v,
    size_t max_verts
) {
    td3_vec4 clip = td3_mat4_mul_vec4(view_proj, (td3_vec4){world_pos.x, world_pos.y, world_pos.z, 1.0f});
    if (clip.w <= 0.1f) return cur_v;
    float ndc_x = clip.x / clip.w;
    float ndc_y = clip.y / clip.w;
    if (ndc_x < -1.05f || ndc_x > 1.05f || ndc_y < -1.05f || ndc_y > 1.05f) return cur_v;

    float sx = (float)vp_x + (ndc_x * 0.5f + 0.5f) * (float)vp_w + 6.0f;
    float sy = (ndc_y * 0.5f + 0.5f) * (float)fb_h + 4.0f;
    if (has_occluder && sx >= occ_x0 - 16.0f && sx <= occ_x1 + 16.0f &&
        sy >= occ_y0 - 16.0f && sy <= occ_y1 + 16.0f) {
        return cur_v;
    }
    size_t added = emit_hud_text(face, arena, text, sx, sy, color, out + cur_v, max_verts - cur_v);
    return cur_v + added;
}

static size_t build_grid_lines(td3_grid_vertex *out, size_t max_verts) {
    size_t v = 0;
    const int half = 12;
    td3_vec4 grid_col = {0.18f, 0.22f, 0.28f, 0.55f};
    for (int i = -half; i <= half && v + 4 <= max_verts; ++i) {
        float p = (float)i;
        out[v++] = (td3_grid_vertex){{p, 0.0f, (float)-half}, grid_col};
        out[v++] = (td3_grid_vertex){{p, 0.0f, (float)half}, grid_col};
        out[v++] = (td3_grid_vertex){{(float)-half, 0.0f, p}, grid_col};
        out[v++] = (td3_grid_vertex){{(float)half, 0.0f, p}, grid_col};
    }
    return v;
}

/* ---------- LRU cache of laid-out 3D document cards ---------- */
typedef struct cloud_doc_slot {
    int64_t doc_idx;
    uint64_t last_frame;
    char *src;
    td3_arena arena;
    td3_doc *doc;
    td3_box *layout;
} cloud_doc_slot;

static void cloud_doc_cache_init(cloud_doc_slot *slots, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        slots[i].doc_idx = -1;
        slots[i].last_frame = 0;
        slots[i].src = NULL;
        td3_arena_init(&slots[i].arena, 128u * 1024u);
        slots[i].doc = NULL;
        slots[i].layout = NULL;
    }
}

static void cloud_doc_cache_destroy(cloud_doc_slot *slots, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        td3_free(slots[i].src);
        td3_arena_destroy(&slots[i].arena);
        slots[i].src = NULL;
        slots[i].doc = NULL;
        slots[i].layout = NULL;
        slots[i].doc_idx = -1;
    }
}

static td3_box *cloud_doc_cache_get(
    cloud_doc_slot *slots,
    size_t count,
    int64_t doc_idx,
    uint64_t frame_num,
    const td3_font_set *fonts,
    const td3_corpus *corpus,
    bool allow_load,
    bool *out_did_load
) {
    if (out_did_load) *out_did_load = false;
    if (doc_idx < 0 || (size_t)doc_idx >= corpus->doc_count) return NULL;

    for (size_t i = 0; i < count; ++i) {
        if (slots[i].doc_idx == doc_idx) {
            slots[i].last_frame = frame_num;
            return slots[i].layout;
        }
    }
    if (!allow_load) return NULL;

    /* Evict oldest slot */
    size_t victim = 0;
    uint64_t oldest = UINT64_MAX;
    for (size_t i = 0; i < count; ++i) {
        if (slots[i].doc_idx < 0) {
            victim = i;
            break;
        }
        if (slots[i].last_frame < oldest) {
            oldest = slots[i].last_frame;
            victim = i;
        }
    }

    cloud_doc_slot *s = &slots[victim];
    size_t flen = 0;
    char *buf = read_file_readonly(corpus->docs[doc_idx].path, &flen);
    if (!buf) return NULL;

    td3_free(s->src);
    s->src = buf;
    td3_arena_reset(&s->arena);
    s->doc = td3_parse_document(s->src, flen, &s->arena);
    s->layout = td3_layout_document(s->doc, fonts, 660.0f, &s->arena);
    s->doc_idx = doc_idx;
    s->last_frame = frame_num;
    if (out_did_load) *out_did_load = true;
    return s->layout;
}

static size_t utf8_safe_trim(const char *s, size_t max_len) {
    while (max_len > 0 && (((unsigned char)s[max_len]) & 0xC0u) == 0x80u) {
        max_len--;
    }
    return max_len;
}

static bool embed_one_with_retry(
    td3_corpus *corpus,
    size_t node_idx,
    const char *text,
    size_t len,
    td3_embed_provider *provider
) {
    size_t cur_len = len;
    for (;;) {
        uint32_t dim = corpus->embed_dim;
        if (dim == 0) {
            float probe_buf[4096];
            const char *t[1] = {text};
            size_t l[1] = {cur_len};
            if (td3_embed_batch(provider, t, l, 1u, probe_buf, &dim) && dim > 0) {
                if (!td3_corpus_alloc_embeddings(corpus, dim)) return false;
                memcpy(corpus->embeddings + node_idx * (size_t)dim, probe_buf, (size_t)dim * sizeof(float));
                if (cur_len < len) {
                    fprintf(stderr, "td3: truncated oversized chunk (%s) from %zu to %zu bytes\n",
                            corpus->docs[corpus->nodes[node_idx].doc_idx].rel_path, len, cur_len);
                }
                return true;
            }
        } else {
            const char *t[1] = {text};
            size_t l[1] = {cur_len};
            if (td3_embed_batch(provider, t, l, 1u, corpus->embeddings + node_idx * (size_t)dim, &dim)) {
                if (cur_len < len) {
                    fprintf(stderr, "td3: truncated oversized chunk (%s) from %zu to %zu bytes\n",
                            corpus->docs[corpus->nodes[node_idx].doc_idx].rel_path, len, cur_len);
                }
                return true;
            }
        }

        if (cur_len <= 256u) {
            return false;
        }
        size_t next_len = utf8_safe_trim(text, cur_len / 2u);
        if (next_len == 0 || next_len >= cur_len) next_len = cur_len / 2u;
        cur_len = next_len;
    }
}

static bool embed_missing_chunks(
    td3_corpus *corpus,
    const bool *matched,
    td3_embed_provider *provider,
    const char *cache_path
) {
    const size_t max_batch_items = 16u;
    const size_t max_batch_chars = 10000u;
    const size_t checkpoint_every = 1024u;

    bool *valid = (bool *)td3_calloc(corpus->node_count > 0 ? corpus->node_count : 1u, sizeof(bool));
    size_t *missing = (size_t *)td3_alloc((corpus->node_count > 0 ? corpus->node_count : 1u) * sizeof(size_t));
    size_t miss_count = 0;
    for (size_t i = 0; i < corpus->node_count; ++i) {
        if (matched && matched[i]) valid[i] = true;
        else missing[miss_count++] = i;
    }
    if (miss_count == 0) {
        td3_free(missing);
        td3_free(valid);
        return true;
    }

    fprintf(stderr, "td3: embedding %zu uncached chunk(s)...\n", miss_count);
    size_t done = 0;
    size_t since_ckpt = 0;

    while (done < miss_count) {
        const char *texts[16];
        size_t lens[16];
        char *owned[16] = {0};
        size_t n = 0;
        size_t batch_chars = 0;

        while (n < max_batch_items && done + n < miss_count) {
            size_t node_idx = missing[done + n];
            size_t tlen = 0;
            char *buf = td3_corpus_read_chunk_text(corpus, node_idx, &tlen);
            const char *txt = buf;
            if (!buf || tlen == 0) {
                const char *title = corpus->docs[corpus->nodes[node_idx].doc_idx].title;
                txt = title ? title : "untitled";
                tlen = strlen(txt);
            }
            if (n > 0 && batch_chars + tlen > max_batch_chars) {
                td3_free(buf);
                break;
            }
            owned[n] = buf;
            texts[n] = txt;
            lens[n] = tlen;
            batch_chars += tlen;
            n++;
        }

        uint32_t dim = corpus->embed_dim;
        bool ok = false;
        if (dim == 0) {
            ok = embed_one_with_retry(corpus, missing[done], texts[0], lens[0], provider);
            if (ok) {
                valid[missing[done]] = true;
                done++;
                since_ckpt++;
                if (n > 1u) {
                    dim = corpus->embed_dim;
                    float *batch_vecs = (float *)td3_alloc((n - 1u) * (size_t)dim * sizeof(float));
                    bool bok = td3_embed_batch(provider, texts + 1u, lens + 1u, n - 1u, batch_vecs, &dim);
                    if (bok) {
                        for (size_t b = 1; b < n; ++b) {
                            memcpy(corpus->embeddings + missing[done] * (size_t)dim,
                                   batch_vecs + (b - 1u) * (size_t)dim,
                                   (size_t)dim * sizeof(float));
                            valid[missing[done]] = true;
                            done++;
                            since_ckpt++;
                        }
                    } else {
                        for (size_t b = 1; b < n; ++b) {
                            if (!embed_one_with_retry(corpus, missing[done], texts[b], lens[b], provider)) {
                                ok = false;
                                break;
                            }
                            valid[missing[done]] = true;
                            done++;
                            since_ckpt++;
                        }
                    }
                    td3_free(batch_vecs);
                }
            }
        } else {
            float *batch_vecs = (float *)td3_alloc(n * (size_t)dim * sizeof(float));
            ok = td3_embed_batch(provider, texts, lens, n, batch_vecs, &dim);
            if (ok) {
                for (size_t b = 0; b < n; ++b) {
                    memcpy(corpus->embeddings + missing[done] * (size_t)dim,
                           batch_vecs + b * (size_t)dim,
                           (size_t)dim * sizeof(float));
                    valid[missing[done]] = true;
                    done++;
                    since_ckpt++;
                }
            } else {
                fprintf(stderr, "td3: batch failed at %zu/%zu (%zu items, %zu chars); retrying one-by-one\n",
                        done, miss_count, n, batch_chars);
                ok = true;
                for (size_t b = 0; b < n; ++b) {
                    if (!embed_one_with_retry(corpus, missing[done], texts[b], lens[b], provider)) {
                        ok = false;
                        break;
                    }
                    valid[missing[done]] = true;
                    done++;
                    since_ckpt++;
                }
            }
            td3_free(batch_vecs);
        }

        for (size_t b = 0; b < n; ++b) td3_free(owned[b]);

        if (!ok) {
            fprintf(stderr, "td3: embedding failed at %zu/%zu (checkpointing progress)\n", done, miss_count);
            if (cache_path && cache_path[0] && corpus->embed_dim > 0) {
                td3_cache_save_masked(cache_path, corpus, valid);
            }
            td3_free(missing);
            td3_free(valid);
            return false;
        }
        if (since_ckpt >= checkpoint_every && cache_path && cache_path[0] && corpus->embed_dim > 0) {
            if (td3_cache_save_masked(cache_path, corpus, valid)) {
                fprintf(stderr, "td3: checkpointed %zu/%zu chunks\n", done, miss_count);
            }
            since_ckpt = 0;
        } else if (done % 128u == 0 || done == miss_count) {
            fprintf(stderr, "td3: embedded %zu/%zu chunks\n", done, miss_count);
        }
    }

    td3_free(missing);
    td3_free(valid);
    return true;
}

typedef struct card_candidate {
    size_t node_idx;
    int64_t doc_idx;
    float dist;
    bool is_selected;
} card_candidate;

typedef struct app_opts {
    const char *dir_path;
    const char *file_path;
    size_t max_docs;
    bool mock_embed;
    bool relayout;
    const char *host;
    uint16_t port;
    const char *model;
} app_opts;

static bool parse_args(int argc, char **argv, app_opts *opts) {
    memset(opts, 0, sizeof(*opts));
    opts->host = "127.0.0.1";
    opts->port = 8180u;
    opts->model = "EmbeddingGemma-2_Q8";

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--dir") == 0 && i + 1 < argc) {
            opts->dir_path = argv[++i];
        } else if (strcmp(argv[i], "--max-docs") == 0 && i + 1 < argc) {
            opts->max_docs = (size_t)strtoul(argv[++i], NULL, 10);
        } else if (strcmp(argv[i], "--mock-embed") == 0) {
            opts->mock_embed = true;
        } else if (strcmp(argv[i], "--relayout") == 0) {
            opts->relayout = true;
        } else if (strcmp(argv[i], "--host") == 0 && i + 1 < argc) {
            opts->host = argv[++i];
        } else if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            opts->port = (uint16_t)strtoul(argv[++i], NULL, 10);
        } else if (strcmp(argv[i], "--model") == 0 && i + 1 < argc) {
            opts->model = argv[++i];
        } else if (argv[i][0] == '-') {
            fprintf(stderr, "Usage: %s [--dir <path>] [--max-docs N] [--mock-embed] [--relayout] [--host H] [--port P] [--model M] [file.md]\n", argv[0]);
            return false;
        } else {
            opts->file_path = argv[i];
        }
    }
    return true;
}

int main(int argc, char **argv) {
    app_opts opts;
    if (!parse_args(argc, argv, &opts)) {
        return 1;
    }

    td3_corpus *corpus = NULL;
    td3_embed_provider *embedder = NULL;
    char cache_path[512] = {0};

    if (opts.dir_path) {
        fprintf(stderr, "td3: scanning '%s' (read-only)...\n", opts.dir_path);
        corpus = td3_corpus_scan(opts.dir_path, opts.max_docs, 2400u);
        if (!corpus || corpus->node_count == 0) {
            fprintf(stderr, "td3: no markdown documents found in '%s'\n", opts.dir_path);
            td3_corpus_destroy(corpus);
            return 1;
        }
        fprintf(stderr, "td3: found %zu docs (%zu chunk nodes)\n", corpus->doc_count, corpus->node_count);

        embedder = opts.mock_embed
            ? td3_embed_mock_create(64u)
            : td3_embed_http_create(opts.host, opts.port, opts.model);

        td3_cache_path_for_dir(opts.dir_path, cache_path, sizeof(cache_path));
        bool *matched = NULL;
        bool has_layout = false;
        size_t hit_count = td3_cache_load_merge(cache_path, corpus, &matched, &has_layout);
        fprintf(stderr, "td3: cache %s (%zu/%zu chunks matched)\n",
                cache_path, hit_count, corpus->node_count);

        if (hit_count < corpus->node_count) {
            if (!embed_missing_chunks(corpus, matched, embedder, cache_path)) {
                td3_free(matched);
                td3_embed_destroy(embedder);
                td3_corpus_destroy(corpus);
                return 1;
            }
            has_layout = false;
        }
        td3_free(matched);

        if (!has_layout || opts.relayout) {
            fprintf(stderr, "td3: computing UMAP 3D layout for %zu nodes...\n", corpus->node_count);
            td3_vec3 *pos = (td3_vec3 *)td3_alloc(corpus->node_count * sizeof(td3_vec3));
            uint32_t *cls = (uint32_t *)td3_alloc(corpus->node_count * sizeof(uint32_t));
            td3_umap_fit_3d(corpus->embeddings, corpus->node_count, corpus->embed_dim, 15u, 0u, pos, cls);
            for (size_t i = 0; i < corpus->node_count; ++i) {
                corpus->nodes[i].pos3d = pos[i];
                corpus->nodes[i].cluster_id = cls[i];
            }
            td3_free(cls);
            td3_free(pos);
            if (td3_cache_save(cache_path, corpus)) {
                fprintf(stderr, "td3: saved cache to %s\n", cache_path);
            }
        }
    }

    td3_font_system *font_sys = td3_font_system_create();
    if (!font_sys) {
        fprintf(stderr, "td3: failed to initialize font system\n");
        td3_embed_destroy(embedder);
        td3_corpus_destroy(corpus);
        return 1;
    }

    td3_font_set fonts;
    if (!td3_font_set_init(&fonts, font_sys, 2048u)) {
        fprintf(stderr, "td3: failed to initialize system font set\n");
        td3_font_system_destroy(font_sys);
        td3_embed_destroy(embedder);
        td3_corpus_destroy(corpus);
        return 1;
    }

    td3_arena single_arena;
    td3_arena_init(&single_arena, 128u * 1024u);
    char *single_buf = NULL;
    td3_doc *single_doc = NULL;
    td3_box *single_layout = NULL;
    const char *single_label = "demo/phase1-showcase.md";
    bool single_mode_2d = false;

    if (!corpus) {
        const char *doc_src = g_demo_markdown;
        size_t doc_len = strlen(g_demo_markdown);
        if (opts.file_path) {
            single_buf = read_file_readonly(opts.file_path, &doc_len);
            if (!single_buf) {
                fprintf(stderr, "td3: failed to open '%s'\n", opts.file_path);
                td3_arena_destroy(&single_arena);
                td3_font_set_destroy(&fonts);
                td3_font_system_destroy(font_sys);
                return 1;
            }
            doc_src = single_buf;
            single_label = opts.file_path;
        }
        single_doc = td3_parse_document(doc_src, doc_len, &single_arena);
        single_layout = td3_layout_document(single_doc, &fonts, 780.0f, &single_arena);
    }

    cloud_doc_slot doc_cache[TD3_CLOUD_DOC_SLOTS];
    cloud_doc_cache_init(doc_cache, TD3_CLOUD_DOC_SLOTS);

    td3_wayland *wl = td3_wl_create(corpus ? "td3 — Split Cloud View" : "td3 — Document View", 1440, 860);
    if (!wl) {
        cloud_doc_cache_destroy(doc_cache, TD3_CLOUD_DOC_SLOTS);
        td3_arena_destroy(&single_arena);
        td3_font_set_destroy(&fonts);
        td3_font_system_destroy(font_sys);
        td3_free(single_buf);
        td3_embed_destroy(embedder);
        td3_corpus_destroy(corpus);
        return 1;
    }

    td3_vulkan *vk = td3_vk_create(wl, fonts.atlas, TD3_SHADER_DIR);
    if (!vk) {
        td3_wl_destroy(wl);
        cloud_doc_cache_destroy(doc_cache, TD3_CLOUD_DOC_SLOTS);
        td3_arena_destroy(&single_arena);
        td3_font_set_destroy(&fonts);
        td3_font_system_destroy(font_sys);
        td3_free(single_buf);
        td3_embed_destroy(embedder);
        td3_corpus_destroy(corpus);
        return 1;
    }

    td3_camera cam;
    td3_camera_init(&cam);
    cam.target = (td3_vec3){0.0f, 2.6f, 0.0f};
    cam.yaw = 0.0f;
    cam.pitch = 0.12f;
    cam.distance = 8.5f;

    td3_fly_camera fly_cam;
    td3_fly_camera_init(&fly_cam, (td3_vec3){0.0f, 5.0f, 22.0f}, 0.0f, -0.22f);
    bool autopilot = false;
    td3_vec3 auto_goal_pos = fly_cam.pos;
    td3_vec3 auto_look_at = {0.0f, 0.0f, 0.0f};
    float nearest_dist = 15.0f;
    td3_vec3 last_full_vis[TD3_MAX_CLOUD_CARDS];
    size_t last_full_nodes[TD3_MAX_CLOUD_CARDS];
    size_t last_full_count = 0;

    td3_arena frame_arena;
    td3_arena_init(&frame_arena, 128u * 1024u);

    const size_t max_lines = 16384u;
    const size_t max_pts = 65536u;
    const size_t max_rects = 131072u;
    const size_t max_text = 524288u;
    td3_grid_vertex *line_verts = (td3_grid_vertex *)td3_alloc(max_lines * sizeof(*line_verts));
    td3_grid_vertex *point_verts = (td3_grid_vertex *)td3_alloc(max_pts * sizeof(*point_verts));
    td3_rect_vert *tmp_rects = (td3_rect_vert *)td3_alloc(max_rects * sizeof(*tmp_rects));
    td3_glyph_vert *tmp_text = (td3_glyph_vert *)td3_alloc(max_text * sizeof(*tmp_text));
    td3_grid_vertex *r3_buf = (td3_grid_vertex *)td3_alloc(max_rects * sizeof(*r3_buf));
    td3_text_vertex *t3_buf = (td3_text_vertex *)td3_alloc(max_text * sizeof(*t3_buf));
    td3_grid_vertex *left_r_buf = (td3_grid_vertex *)td3_alloc(max_rects * sizeof(*left_r_buf));
    td3_text_vertex *left_t_buf = (td3_text_vertex *)td3_alloc(max_text * sizeof(*left_t_buf));
    td3_grid_vertex *hud_r_buf = (td3_grid_vertex *)td3_alloc(1024u * sizeof(*hud_r_buf));
    td3_text_vertex *hud_t_buf = (td3_text_vertex *)td3_alloc(16384u * sizeof(*hud_t_buf));

    size_t base_grid_lines = build_grid_lines(line_verts, max_lines);

    int64_t selected_node = corpus ? 0 : -1;
    int64_t last_selected_doc = -1;
    bool left_pane_open = true;
    float left_scroll_y = 0.0f;

    bool search_active = false;
    char search_buf[128] = {0};
    size_t search_len = 0;
    size_t hit_indices[15];
    float hit_sims[15];
    size_t hit_count = 0;
    bool *search_mask = corpus ? (bool *)td3_calloc(corpus->node_count, sizeof(bool)) : NULL;

    uint64_t frame_num = 0;
    double last_t = now_sec();
    double fps_t = last_t;
    int fps_frames = 0;
    double fps_val = 0.0;

    while (td3_wl_poll_events(wl)) {
        frame_num++;
        double now = now_sec();
        float dt = (float)(now - last_t);
        if (dt > 0.1f) dt = 0.1f;
        last_t = now;

        fps_frames++;
        if (now - fps_t >= 0.5) {
            fps_val = (double)fps_frames / (now - fps_t);
            fps_frames = 0;
            fps_t = now;
        }

        uint32_t fb_w = 1, fb_h = 1;
        td3_wl_fb_size(wl, &fb_w, &fb_h);

        uint32_t split_x = 0;
        if (corpus && left_pane_open && selected_node >= 0 && fb_w > 640u) {
            split_x = (uint32_t)((float)fb_w * 0.44f);
            if (split_x < 420u) split_x = 420u;
            if (split_x > fb_w - 320u) split_x = fb_w - 320u;
        }
        uint32_t right_w = fb_w > split_x ? (fb_w - split_x) : 1u;
        float right_aspect = (float)right_w / (float)fb_h;

        td3_wl_input in;
        td3_wl_consume_input(wl, &in);
        bool over_left = (split_x > 0 && in.pointer_fb_x < (float)split_x);

        if (search_active) {
            if (in.key_escape) {
                search_active = false;
            } else if (in.key_backspace) {
                if (search_len > 0) search_buf[--search_len] = '\0';
            } else if (in.key_enter) {
                search_active = false;
                if (corpus && search_len > 0 && embedder && corpus->embed_dim > 0) {
                    float qvec[4096];
                    uint32_t qdim = corpus->embed_dim;
                    const char *qtexts[1] = {search_buf};
                    size_t qlens[1] = {search_len};
                    if (td3_embed_batch(embedder, qtexts, qlens, 1u, qvec, &qdim)) {
                        hit_count = td3_knn_search(corpus->embeddings, corpus->node_count, corpus->embed_dim,
                                                   qvec, 15u, SIZE_MAX, hit_indices, hit_sims);
                        memset(search_mask, 0, corpus->node_count * sizeof(bool));
                        for (size_t h = 0; h < hit_count; ++h) search_mask[hit_indices[h]] = true;
                        if (hit_count > 0) {
                            selected_node = (int64_t)hit_indices[0];
                            td3_vec3 tp = corpus->nodes[hit_indices[0]].pos3d;
                            td3_vec3 fwd_cur;
                            td3_fly_camera_basis(&fly_cam, &fwd_cur, NULL, NULL);
                            auto_look_at = tp;
                            auto_goal_pos = td3_vec3_sub(tp, td3_vec3_scale(fwd_cur, 5.2f));
                            autopilot = true;
                        }
                    }
                }
            } else if (in.text_len > 0) {
                size_t avail = sizeof(search_buf) - 1u - search_len;
                size_t copy = in.text_len < avail ? in.text_len : avail;
                memcpy(search_buf + search_len, in.text_buf, copy);
                search_len += copy;
                search_buf[search_len] = '\0';
                if (corpus) {
                    memset(search_mask, 0, corpus->node_count * sizeof(bool));
                    hit_count = 0;
                    for (size_t i = 0; i < corpus->node_count; ++i) {
                        const td3_chunk_node *cn = &corpus->nodes[i];
                        const td3_doc_entry *de = &corpus->docs[cn->doc_idx];
                        if (contains_ci(de->title, search_buf) || contains_ci(cn->heading, search_buf)) {
                            search_mask[i] = true;
                            if (hit_count < 15u) hit_indices[hit_count++] = i;
                        }
                    }
                }
            }
        } else {
            if (in.key_escape) {
                if (corpus && nearest_dist < 4.5f) {
                    td3_vec3 fwd_cur;
                    td3_fly_camera_basis(&fly_cam, &fwd_cur, NULL, NULL);
                    auto_look_at = td3_vec3_add(fly_cam.pos, td3_vec3_scale(fwd_cur, 4.0f));
                    auto_goal_pos = td3_vec3_sub(fly_cam.pos, td3_vec3_scale(fwd_cur, 10.0f));
                    autopilot = true;
                } else {
                    break;
                }
            }
            if (in.key_slash && corpus) {
                search_active = true;
            }
            if (in.toggle_mode) {
                if (corpus) left_pane_open = !left_pane_open;
                else single_mode_2d = !single_mode_2d;
            }
            if (in.key_enter && corpus && selected_node >= 0 && (size_t)selected_node < corpus->node_count) {
                td3_vec3 tp = corpus->nodes[selected_node].pos3d;
                td3_vec3 fwd_cur;
                td3_fly_camera_basis(&fly_cam, &fwd_cur, NULL, NULL);
                auto_look_at = tp;
                auto_goal_pos = td3_vec3_sub(tp, td3_vec3_scale(fwd_cur, 3.6f));
                autopilot = true;
            }

            if (corpus) {
                float prox_speed = nearest_dist * 0.70f;
                if (prox_speed < 0.75f) prox_speed = 0.75f;
                if (prox_speed > 22.0f) prox_speed = 22.0f;

                if (over_left) {
                    left_scroll_y += in.scroll_dy * 36.0f;
                } else {
                    if (in.orbit_dx != 0.0f || in.orbit_dy != 0.0f) {
                        autopilot = false;
                        if (in.key_alt && selected_node >= 0 && (size_t)selected_node < corpus->node_count) {
                            td3_fly_camera_orbit_pivot(&fly_cam, corpus->nodes[selected_node].pos3d,
                                                       in.orbit_dx * 0.005f, in.orbit_dy * 0.005f);
                        } else {
                            td3_fly_camera_look(&fly_cam, in.orbit_dx * 0.0038f, -in.orbit_dy * 0.0038f);
                        }
                    }
                    if (in.pan_dx != 0.0f || in.pan_dy != 0.0f) {
                        autopilot = false;
                        td3_vec3 r_ax, u_ax;
                        td3_fly_camera_basis(&fly_cam, NULL, &r_ax, &u_ax);
                        float ps = prox_speed * 0.0022f;
                        fly_cam.pos = td3_vec3_add(fly_cam.pos, td3_vec3_scale(r_ax, -in.pan_dx * ps));
                        fly_cam.pos = td3_vec3_add(fly_cam.pos, td3_vec3_scale(u_ax, in.pan_dy * ps));
                    }
                    if (in.scroll_dy != 0.0f) {
                        autopilot = false;
                        float local_x = in.pointer_fb_x - (float)split_x;
                        float ndc_x = (local_x / (float)right_w) * 2.0f - 1.0f;
                        float ndc_y = (in.pointer_fb_y / (float)fb_h) * 2.0f - 1.0f;
                        td3_vec3 ray = td3_fly_camera_ray(&fly_cam, ndc_x, ndc_y, right_aspect);
                        fly_cam.vel = td3_vec3_add(fly_cam.vel, td3_vec3_scale(ray, -in.scroll_dy * prox_speed * 1.9f));
                    }
                }
                if (in.key_page_down) left_scroll_y += 520.0f * dt;
                if (in.key_page_up) left_scroll_y -= 520.0f * dt;
                if (left_scroll_y < 0.0f) left_scroll_y = 0.0f;

                float boost = in.key_shift ? 3.0f : 1.0f;
                float accel = prox_speed * boost * 6.5f;
                float fwd_in = (in.key_w ? 1.0f : 0.0f) - (in.key_s ? 1.0f : 0.0f);
                float rgt_in = (in.key_d ? 1.0f : 0.0f) - (in.key_a ? 1.0f : 0.0f);
                float up_in = (in.key_space ? 1.0f : 0.0f) - (in.key_ctrl ? 1.0f : 0.0f);
                float roll_in = (in.key_e ? 1.0f : 0.0f) - (in.key_q ? 1.0f : 0.0f);
                if (roll_in != 0.0f) {
                    autopilot = false;
                    td3_fly_camera_rotate_local(&fly_cam, 0.0f, 0.0f, roll_in * 1.8f * dt);
                }
                if (in.key_h) {
                    autopilot = false;
                    td3_fly_camera_level_horizon(&fly_cam, 1.0f - expf(-6.0f * dt));
                }
                if (fwd_in != 0.0f || rgt_in != 0.0f || up_in != 0.0f) {
                    autopilot = false;
                    td3_vec3 f_ax, r_ax, u_ax;
                    td3_fly_camera_basis(&fly_cam, &f_ax, &r_ax, &u_ax);
                    td3_vec3 wish = td3_vec3_add(td3_vec3_scale(f_ax, fwd_in),
                                                 td3_vec3_add(td3_vec3_scale(r_ax, rgt_in),
                                                              td3_vec3_scale(u_ax, up_in)));
                    wish = td3_vec3_normalize(wish);
                    fly_cam.vel = td3_vec3_add(fly_cam.vel, td3_vec3_scale(wish, accel * dt));
                }
            } else if (single_mode_2d && single_layout) {
                left_scroll_y += in.scroll_dy * 32.0f;
                if (left_scroll_y < 0.0f) left_scroll_y = 0.0f;
                float max_s = single_layout->height > 400.0f ? single_layout->height - 400.0f : 0.0f;
                if (left_scroll_y > max_s) left_scroll_y = max_s;
            } else {
                if (in.orbit_dx != 0.0f || in.orbit_dy != 0.0f) {
                    td3_camera_orbit(&cam, in.orbit_dx * 0.005f, in.orbit_dy * 0.005f);
                }
                if (in.pan_dx != 0.0f || in.pan_dy != 0.0f) {
                    td3_camera_pan(&cam, in.pan_dx, in.pan_dy);
                }
                if (in.scroll_dy != 0.0f) {
                    td3_camera_zoom(&cam, -in.scroll_dy);
                }
            }
        }

        if (corpus) {
            if (autopilot) {
                float alerp = 1.0f - expf(-5.5f * dt);
                fly_cam.pos = td3_vec3_add(fly_cam.pos, td3_vec3_scale(td3_vec3_sub(auto_goal_pos, fly_cam.pos), alerp));
                td3_vec3 cur_up;
                td3_fly_camera_basis(&fly_cam, NULL, NULL, &cur_up);
                td3_vec3 look = td3_vec3_normalize(td3_vec3_sub(auto_look_at, fly_cam.pos));
                td3_quat target_ori = td3_quat_look_rotation(look, cur_up);
                fly_cam.ori = td3_quat_slerp(fly_cam.ori, target_ori, alerp);
                fly_cam.vel = (td3_vec3){0.0f, 0.0f, 0.0f};
                if (td3_vec3_len(td3_vec3_sub(auto_goal_pos, fly_cam.pos)) < 0.06f) {
                    autopilot = false;
                }
            } else {
                fly_cam.pos = td3_vec3_add(fly_cam.pos, td3_vec3_scale(fly_cam.vel, dt));
                float damp = expf(-7.0f * dt);
                fly_cam.vel = td3_vec3_scale(fly_cam.vel, damp);
            }
        }

        td3_mat4 view_proj = corpus
            ? td3_mat4_mul(td3_fly_camera_proj(&fly_cam, right_aspect), td3_fly_camera_view(&fly_cam))
            : td3_mat4_mul(td3_camera_proj(&cam, right_aspect), td3_camera_view(&cam));
        td3_mat4 hud_proj = td3_mat4_ortho_vk(0.0f, (float)fb_w, 0.0f, (float)fb_h, -1.0f, 1.0f);

        /* Spatial picking inside the right 3D cloud pane (respects fanned-out Tier-3 positions) */
        if (corpus && !over_left && (in.click_event || in.double_click)) {
            float best_d2 = 22.0f * 22.0f;
            int64_t best_i = -1;
            for (size_t i = 0; i < corpus->node_count; ++i) {
                td3_vec3 wp = corpus->nodes[i].pos3d;
                for (size_t f = 0; f < last_full_count; ++f) {
                    if (last_full_nodes[f] == i) { wp = last_full_vis[f]; break; }
                }
                td3_vec4 clip = td3_mat4_mul_vec4(view_proj, (td3_vec4){wp.x, wp.y, wp.z, 1.0f});
                if (clip.w <= 0.1f) continue;
                float sx = (float)split_x + ((clip.x / clip.w) * 0.5f + 0.5f) * (float)right_w;
                float sy = ((clip.y / clip.w) * 0.5f + 0.5f) * (float)fb_h;
                float dx = sx - in.click_x;
                float dy = sy - in.click_y;
                float d2 = dx * dx + dy * dy;
                if (d2 < best_d2) {
                    best_d2 = d2;
                    best_i = (int64_t)i;
                }
            }
            if (best_i >= 0) {
                selected_node = best_i;
                td3_vec3 tp = corpus->nodes[best_i].pos3d;
                td3_vec3 fwd_cur;
                td3_fly_camera_basis(&fly_cam, &fwd_cur, NULL, NULL);
                auto_look_at = tp;
                float vdist = in.double_click ? 3.2f : 6.2f;
                auto_goal_pos = td3_vec3_sub(tp, td3_vec3_scale(fwd_cur, vdist));
                autopilot = true;
            }
        }

        td3_arena_reset(&frame_arena);
        td3_frame_data frame = {
            .view_proj = view_proj,
            .hud_proj = hud_proj,
            .split_x = split_x,
        };

        if (corpus) {
            size_t lcount = base_grid_lines;
            size_t pcount = 0;
            size_t r3_count = 0, t3_count = 0;
            size_t lr_count = 0, lt_count = 0;
            size_t hr_count = 0, ht_count = 0;
            int loads_this_frame = 0;

            /* Top HUD bar & pane divider */
            emit_solid_quad_2d(hud_r_buf, &hr_count, 1024u, 0.0f, 0.0f, (float)fb_w, 42.0f,
                               (td3_vec4){0.04f, 0.05f, 0.07f, 0.96f});
            if (split_x > 0) {
                emit_solid_quad_2d(hud_r_buf, &hr_count, 1024u, 0.0f, 42.0f, (float)split_x, (float)fb_h,
                                   (td3_vec4){0.058f, 0.068f, 0.090f, 1.0f});
                emit_solid_quad_2d(hud_r_buf, &hr_count, 1024u, (float)split_x - 1.0f, 42.0f, (float)split_x + 1.0f, (float)fb_h,
                                   (td3_vec4){0.26f, 0.32f, 0.42f, 1.0f});
            }

            td3_vec3 cam_pos = fly_cam.pos;
            td3_vec3 fwd, right, up;
            td3_fly_camera_basis(&fly_cam, &fwd, &right, &up);
            td3_vec3 down = td3_vec3_scale(up, -1.0f);

            /* Gather Tier-2 mid-zoom candidates & update proximity-scaled nearest_dist */
            card_candidate mid_cands[TD3_MAX_MID_CARDS];
            size_t mid_count = 0;
            bool *is_card_node = (bool *)td3_arena_alloc(&frame_arena, corpus->node_count * sizeof(bool), 1u);
            memset(is_card_node, 0, corpus->node_count * sizeof(bool));

            float min_d = 1e9f;
            for (size_t i = 0; i < corpus->node_count; ++i) {
                float d = td3_vec3_len(td3_vec3_sub(cam_pos, corpus->nodes[i].pos3d));
                if (d < min_d) min_d = d;
                if (d > 18.0f) continue;
                bool is_sel = ((int64_t)i == selected_node);
                if (mid_count < TD3_MAX_MID_CARDS) {
                    size_t pos = mid_count++;
                    while (pos > 0 && mid_cands[pos - 1u].dist > d) {
                        mid_cands[pos] = mid_cands[pos - 1u];
                        pos--;
                    }
                    mid_cands[pos] = (card_candidate){i, (int64_t)corpus->nodes[i].doc_idx, d, is_sel};
                } else if (d < mid_cands[TD3_MAX_MID_CARDS - 1u].dist || is_sel) {
                    size_t pos = TD3_MAX_MID_CARDS - 1u;
                    while (pos > 0 && mid_cands[pos - 1u].dist > d) {
                        mid_cands[pos] = mid_cands[pos - 1u];
                        pos--;
                    }
                    mid_cands[pos] = (card_candidate){i, (int64_t)corpus->nodes[i].doc_idx, d, is_sel};
                }
            }
            if (min_d < 0.6f) min_d = 0.6f;
            if (min_d > 25.0f) min_d = 25.0f;
            nearest_dist = min_d;

            /* Promote Tier-3 close-up candidates (actual rendered Markdown/LaTeX content) */
            bool has_sel_occ = false;
            float occ_x0 = 0.0f, occ_y0 = 0.0f, occ_x1 = 0.0f, occ_y1 = 0.0f;
            bool card_shown_sel = false;

            card_candidate full_cands[TD3_MAX_CLOUD_CARDS];
            size_t full_count = 0;
            bool is_full_node[TD3_MAX_MID_CARDS] = {0};

            if (selected_node >= 0 && (size_t)selected_node < corpus->node_count) {
                const td3_chunk_node *scn = &corpus->nodes[selected_node];
                int64_t sel_doc_idx = (int64_t)scn->doc_idx;
                if (sel_doc_idx != last_selected_doc) {
                    last_selected_doc = sel_doc_idx;
                    left_scroll_y = 0.0f;
                }

                /* Left 2D document pane */
                if (split_x > 0) {
                    bool did = false;
                    td3_box *active_layout = cloud_doc_cache_get(
                        doc_cache, TD3_CLOUD_DOC_SLOTS, sel_doc_idx, frame_num,
                        &fonts, corpus, true, &did
                    );
                    if (did) loads_this_frame++;
                    if (active_layout) {
                        float max_s = active_layout->height > 400.0f ? active_layout->height - 400.0f : 0.0f;
                        if (left_scroll_y > max_s) left_scroll_y = max_s;
                        size_t dr = 0, dt_c = 0;
                        float ox = ((float)split_x - active_layout->width) * 0.5f;
                        if (ox < 24.0f) ox = 24.0f;
                        td3_layout_emit_2d(active_layout, ox, 66.0f - left_scroll_y,
                                           tmp_rects, max_rects, &dr, tmp_text, max_text, &dt_c);
                        for (size_t i = 0; i < dr; ++i) {
                            left_r_buf[i] = (td3_grid_vertex){tmp_rects[i].pos, tmp_rects[i].color};
                        }
                        for (size_t i = 0; i < dt_c; ++i) {
                            left_t_buf[i] = (td3_text_vertex){tmp_text[i].pos, tmp_text[i].uv, tmp_text[i].color};
                        }
                        lr_count = dr;
                        lt_count = dt_c;
                    }
                }

                /* k-NN neighbors (offset lines slightly behind card planes) */
                size_t nn_idx[10];
                float nn_sim[10];
                size_t got = 0;
                if (corpus->embeddings) {
                    got = td3_knn_search(
                        corpus->embeddings, corpus->node_count, corpus->embed_dim,
                        corpus->embeddings + (size_t)selected_node * (size_t)corpus->embed_dim,
                        10u, (size_t)selected_node, nn_idx, nn_sim
                    );
                }

                td3_vec3 sp = scn->pos3d;
                td3_vec3 back_off = td3_vec3_scale(fwd, 0.08f);
                for (size_t k = 0; k < got && lcount + 2 <= max_lines; ++k) {
                    float a = 0.22f + 0.58f * (nn_sim[k] > 0.0f ? nn_sim[k] : 0.0f);
                    td3_vec4 ecol = {0.95f, 0.85f, 0.35f, a};
                    line_verts[lcount++] = (td3_grid_vertex){td3_vec3_add(sp, back_off), ecol};
                    line_verts[lcount++] = (td3_grid_vertex){td3_vec3_add(corpus->nodes[nn_idx[k]].pos3d, back_off), ecol};
                }

                /* Always prioritize selected_node for full Markdown card when within range */
                float sel_dist = td3_vec3_len(td3_vec3_sub(cam_pos, sp));
                if (sel_dist < 18.5f) {
                    full_cands[full_count++] = (card_candidate){(size_t)selected_node, sel_doc_idx, sel_dist, true};
                }
                for (size_t m = 0; m < mid_count && full_count < TD3_MAX_CLOUD_CARDS; ++m) {
                    if (mid_cands[m].dist >= 18.0f) break;
                    bool dup = false;
                    for (size_t j = 0; j < full_count; ++j) {
                        if (full_cands[j].doc_idx == mid_cands[m].doc_idx) { dup = true; break; }
                    }
                    if (!dup) {
                        is_full_node[m] = true;
                        full_cands[full_count++] = mid_cands[m];
                    }
                }

                /* Sort back-to-front */
                for (size_t i = 0; i < full_count; ++i) {
                    for (size_t j = i + 1u; j < full_count; ++j) {
                        if (full_cands[j].dist > full_cands[i].dist) {
                            card_candidate tmp = full_cands[i];
                            full_cands[i] = full_cands[j];
                            full_cands[j] = tmp;
                        }
                    }
                }

                /* Visual Stack Fan-Out: nudge overlapping close-up cards apart laterally */
                td3_vec3 vis_pos[TD3_MAX_CLOUD_CARDS];
                float card_s[TD3_MAX_CLOUD_CARDS];
                for (size_t i = 0; i < full_count; ++i) {
                    vis_pos[i] = corpus->nodes[full_cands[i].node_idx].pos3d;
                    float t = (18.5f - full_cands[i].dist) / 10.5f;
                    if (t < 0.0f) t = 0.0f;
                    if (t > 1.0f) t = 1.0f;
                    card_s[i] = t * t * (3.0f - 2.0f * t);
                }
                for (int it = 0; it < 3; ++it) {
                    for (size_t i = 0; i < full_count; ++i) {
                        for (size_t j = i + 1u; j < full_count; ++j) {
                            float min_cd = full_cands[i].dist < full_cands[j].dist ? full_cands[i].dist : full_cands[j].dist;
                            if (min_cd >= 5.5f) continue;
                            float ft = (5.5f - min_cd) / 3.3f;
                            if (ft > 1.0f) ft = 1.0f;
                            float fan_t = ft * ft * (3.0f - 2.0f * ft);

                            td3_vec3 diff = td3_vec3_sub(vis_pos[j], vis_pos[i]);
                            float dz = td3_vec3_dot(diff, fwd);
                            if (fabsf(dz) > 1.8f) continue;

                            float dx = td3_vec3_dot(diff, right);
                            float dy = td3_vec3_dot(diff, up);
                            float min_w = (card_s[i] + card_s[j]) * 0.85f * fan_t;
                            float min_h = (card_s[i] + card_s[j]) * 1.05f * fan_t;
                            float ox = min_w - fabsf(dx);
                            float oy = min_h - fabsf(dy);
                            if (ox > 0.0f && oy > 0.0f) {
                                td3_vec3 push = (ox < oy)
                                    ? td3_vec3_scale(right, (dx >= 0.0f ? 1.0f : -1.0f) * ox * 0.55f)
                                    : td3_vec3_scale(up, (dy >= 0.0f ? 1.0f : -1.0f) * oy * 0.55f);
                                if (full_cands[i].is_selected) {
                                    vis_pos[j] = td3_vec3_add(vis_pos[j], td3_vec3_scale(push, 1.8f));
                                } else if (full_cands[j].is_selected) {
                                    vis_pos[i] = td3_vec3_sub(vis_pos[i], td3_vec3_scale(push, 1.8f));
                                } else {
                                    vis_pos[i] = td3_vec3_sub(vis_pos[i], push);
                                    vis_pos[j] = td3_vec3_add(vis_pos[j], push);
                                }
                            }
                        }
                    }
                }
                last_full_count = full_count;
                for (size_t i = 0; i < full_count; ++i) {
                    last_full_nodes[i] = full_cands[i].node_idx;
                    last_full_vis[i] = vis_pos[i];
                }

                /* Emit full rendered Markdown/LaTeX documents for all nearby cards */
                for (size_t i = 0; i < full_count; ++i) {
                    const card_candidate *cc = &full_cands[i];
                    bool did = false;
                    td3_box *clayout = cloud_doc_cache_get(
                        doc_cache, TD3_CLOUD_DOC_SLOTS, cc->doc_idx, frame_num,
                        &fonts, corpus, loads_this_frame < 6, &did
                    );
                    if (did) loads_this_frame++;
                    if (!clayout) continue;

                    is_card_node[cc->node_idx] = true;
                    float s = card_s[i];
                    if (s < 0.08f) continue;

                    float base_sc = cc->is_selected ? 0.0025f : 0.0019f;
                    float dscale = base_sc * s;
                    float clip_y = (cc->dist > 11.0f) ? 520.0f : 860.0f;
                    td3_vec3 np = vis_pos[i];
                    td3_vec3 origin = td3_vec3_add(
                        td3_vec3_sub(np, td3_vec3_scale(right, clayout->width * 0.5f * dscale)),
                        td3_vec3_scale(up, 0.72f * s)
                    );
                    size_t prev_r = r3_count;
                    size_t prev_t = t3_count;
                    td3_layout_emit_3d_clipped(clayout, origin, right, down, dscale, clip_y,
                                               tmp_rects, max_rects, &r3_count,
                                               tmp_text, max_text, &t3_count);
                    for (size_t k = prev_r; k < r3_count; ++k) {
                        r3_buf[k] = (td3_grid_vertex){tmp_rects[k].pos, tmp_rects[k].color};
                    }
                    for (size_t k = prev_t; k < t3_count; ++k) {
                        t3_buf[k] = (td3_text_vertex){tmp_text[k].pos, tmp_text[k].uv, tmp_text[k].color};
                    }

                    if (cc->is_selected) {
                        card_shown_sel = true;
                        /* Project 4 corners of selected card to occlude screen-space labels behind/over it */
                        float cw = (clayout->width + 48.0f) * dscale;
                        float ch = ((clayout->height < 860.0f ? clayout->height : 860.0f) + 44.0f) * dscale;
                        td3_vec3 corners[4] = {
                            td3_vec3_sub(td3_vec3_add(origin, td3_vec3_scale(up, 22.0f * dscale)), td3_vec3_scale(right, 24.0f * dscale)),
                            td3_vec3_add(td3_vec3_add(origin, td3_vec3_scale(up, 22.0f * dscale)), td3_vec3_scale(right, cw - 24.0f * dscale)),
                            td3_vec3_sub(td3_vec3_add(origin, td3_vec3_scale(down, ch - 22.0f * dscale)), td3_vec3_scale(right, 24.0f * dscale)),
                            td3_vec3_add(td3_vec3_add(origin, td3_vec3_scale(down, ch - 22.0f * dscale)), td3_vec3_scale(right, cw - 24.0f * dscale)),
                        };
                        occ_x0 = 1e9f; occ_y0 = 1e9f; occ_x1 = -1e9f; occ_y1 = -1e9f;
                        int vis = 0;
                        for (int ci = 0; ci < 4; ++ci) {
                            td3_vec4 clip = td3_mat4_mul_vec4(view_proj, (td3_vec4){corners[ci].x, corners[ci].y, corners[ci].z, 1.0f});
                            if (clip.w <= 0.1f) continue;
                            float sx = (float)split_x + ((clip.x / clip.w) * 0.5f + 0.5f) * (float)right_w;
                            float sy = ((clip.y / clip.w) * 0.5f + 0.5f) * (float)fb_h;
                            if (sx < occ_x0) occ_x0 = sx;
                            if (sx > occ_x1) occ_x1 = sx;
                            if (sy < occ_y0) occ_y0 = sy;
                            if (sy > occ_y1) occ_y1 = sy;
                            vis++;
                        }
                        if (vis == 4) has_sel_occ = true;

                        /* Subtle highlight border slightly behind the selected card face */
                        td3_vec3 boff = td3_vec3_scale(fwd, 0.01f);
                        float pad = 0.03f;
                        td3_vec3 b0 = td3_vec3_add(td3_vec3_sub(td3_vec3_add(corners[0], boff), td3_vec3_scale(right, pad)), td3_vec3_scale(up, pad));
                        td3_vec3 b1 = td3_vec3_add(td3_vec3_add(td3_vec3_add(corners[1], boff), td3_vec3_scale(right, pad)), td3_vec3_scale(up, pad));
                        td3_vec3 b2 = td3_vec3_add(td3_vec3_add(td3_vec3_add(corners[3], boff), td3_vec3_scale(right, pad)), td3_vec3_scale(down, pad));
                        td3_vec3 b3 = td3_vec3_add(td3_vec3_sub(td3_vec3_add(corners[2], boff), td3_vec3_scale(right, pad)), td3_vec3_scale(down, pad));
                        emit_solid_quad_3d(r3_buf, &r3_count, max_rects, b0, b1, b2, b3,
                                           (td3_vec4){0.42f, 0.72f, 0.98f, 1.0f});
                    }
                }

                /* Placeholders removed — all nearby cards render full Markdown/LaTeX above */
                (void)is_full_node;

                /* Screen-space labels (suppressed inside selected card & for nodes with Tier-3 cards) */
                if (!card_shown_sel) {
                    const td3_doc_entry *sdoc = &corpus->docs[sel_doc_idx];
                    ht_count = emit_label_2d_screen(fonts.faces[TD3_FONT_SCRIPT], &frame_arena,
                                                    sdoc->title, sp, view_proj, split_x, right_w, fb_h,
                                                    false, 0, 0, 0, 0,
                                                    (td3_vec4){1.0f, 1.0f, 1.0f, 1.0f},
                                                    hud_t_buf, ht_count, 16384u);
                }
                for (size_t k = 0; k < got && k < 8u; ++k) {
                    if (is_card_node[nn_idx[k]] && nearest_dist < 10.5f) continue;
                    const td3_doc_entry *nd = &corpus->docs[corpus->nodes[nn_idx[k]].doc_idx];
                    ht_count = emit_label_2d_screen(fonts.faces[TD3_FONT_SCRIPT], &frame_arena,
                                                    nd->title, corpus->nodes[nn_idx[k]].pos3d,
                                                    view_proj, split_x, right_w, fb_h,
                                                    has_sel_occ, occ_x0, occ_y0, occ_x1, occ_y1,
                                                    (td3_vec4){0.88f, 0.90f, 0.72f, 0.90f},
                                                    hud_t_buf, ht_count, 16384u);
                }
            }

            /* Tier-1 points (skip nodes already promoted to Tier 2/3 cards) */
            for (size_t i = 0; i < corpus->node_count && pcount < max_pts; ++i) {
                if (is_card_node[i]) continue;
                const td3_chunk_node *cn = &corpus->nodes[i];
                td3_vec4 col = g_cluster_colors[cn->cluster_id & 7u];
                if ((int64_t)i == selected_node) {
                    col = (td3_vec4){1.0f, 1.0f, 1.0f, 1.0f};
                } else if (search_len > 0 && search_mask[i]) {
                    col = (td3_vec4){1.0f, 0.88f, 0.22f, 1.0f};
                } else if (search_len > 0) {
                    col.w = 0.28f;
                }
                point_verts[pcount++] = (td3_grid_vertex){cn->pos3d, col};
            }

            if (search_len > 0) {
                for (size_t h = 0; h < hit_count && h < 12u; ++h) {
                    size_t ni = hit_indices[h];
                    if (is_card_node[ni] && nearest_dist < 10.5f) continue;
                    const td3_doc_entry *hd = &corpus->docs[corpus->nodes[ni].doc_idx];
                    ht_count = emit_label_2d_screen(fonts.faces[TD3_FONT_SCRIPT], &frame_arena,
                                                    hd->title, corpus->nodes[ni].pos3d,
                                                    view_proj, split_x, right_w, fb_h,
                                                    has_sel_occ, occ_x0, occ_y0, occ_x1, occ_y1,
                                                    (td3_vec4){1.0f, 0.88f, 0.22f, 1.0f},
                                                    hud_t_buf, ht_count, 16384u);
                }
            }

            char status[384];
            if (search_active) {
                snprintf(status, sizeof(status),
                         "Search: %s_   (Enter: Semantic Search | Esc: Cancel | %zu hits)",
                         search_buf, hit_count);
            } else {
                const char *sel_title = (selected_node >= 0 && (size_t)selected_node < corpus->node_count)
                    ? corpus->docs[corpus->nodes[selected_node].doc_idx].title
                    : "(none)";
                snprintf(status, sizeof(status),
                         "td3  |  %.0f FPS  |  %s  |  Drag: Look  Alt+Drag: Orbit  WASD: Move  Q/E: Roll  Space/Ctrl: Up/Dn  H: Level  Shift: Boost  Wheel: Zoom",
                         fps_val, sel_title);
            }
            ht_count += emit_hud_text(fonts.faces[TD3_FONT_MONO], &frame_arena, status,
                                      16.0f, 27.0f, (td3_vec4){0.86f, 0.91f, 0.98f, 0.96f},
                                      hud_t_buf + ht_count, 16384u - ht_count);

            frame.line_verts = line_verts;
            frame.line_vert_count = lcount;
            frame.point_verts = point_verts;
            frame.point_vert_count = pcount;
            frame.rect3d_verts = r3_count > 0 ? r3_buf : NULL;
            frame.rect3d_vert_count = r3_count;
            frame.text3d_verts = t3_count > 0 ? t3_buf : NULL;
            frame.text3d_vert_count = t3_count;
            frame.doc2d_rects = lr_count > 0 ? left_r_buf : NULL;
            frame.doc2d_rect_count = lr_count;
            frame.doc2d_text = lt_count > 0 ? left_t_buf : NULL;
            frame.doc2d_text_count = lt_count;
            frame.rect2d_verts = hr_count > 0 ? hud_r_buf : NULL;
            frame.rect2d_vert_count = hr_count;
            frame.text2d_verts = hud_t_buf;
            frame.text2d_vert_count = ht_count;
        } else if (single_layout) {
            size_t dr = 0, dt_c = 0;
            if (single_mode_2d) {
                float ox = ((float)fb_w - single_layout->width) * 0.5f;
                if (ox < 32.0f) ox = 32.0f;
                td3_layout_emit_2d(single_layout, ox, 70.0f - left_scroll_y,
                                   tmp_rects, max_rects, &dr, tmp_text, max_text, &dt_c);
            } else {
                float scale = 0.0075f;
                td3_vec3 origin = {-single_layout->width * 0.5f * scale, 4.8f, 0.0f};
                td3_layout_emit_3d(single_layout, origin,
                                   (td3_vec3){1.0f, 0.0f, 0.0f},
                                   (td3_vec3){0.0f, -1.0f, 0.0f},
                                   scale, tmp_rects, max_rects, &dr, tmp_text, max_text, &dt_c);
            }
            for (size_t i = 0; i < dr; ++i) r3_buf[i] = (td3_grid_vertex){tmp_rects[i].pos, tmp_rects[i].color};
            for (size_t i = 0; i < dt_c; ++i) t3_buf[i] = (td3_text_vertex){tmp_text[i].pos, tmp_text[i].uv, tmp_text[i].color};

            char status[256];
            snprintf(status, sizeof(status),
                     "td3 [%s]  |  %.0f FPS  |  %s  |  Tab: 2D/3D  Esc: Quit",
                     single_mode_2d ? "2D" : "3D", fps_val, single_label);
            size_t hc = emit_hud_text(fonts.faces[TD3_FONT_MONO], &frame_arena, status,
                                      16.0f, 28.0f, (td3_vec4){0.82f, 0.88f, 0.96f, 0.95f},
                                      hud_t_buf, 16384u);

            frame.line_verts = single_mode_2d ? NULL : line_verts;
            frame.line_vert_count = single_mode_2d ? 0 : base_grid_lines;
            frame.rect3d_verts = single_mode_2d ? NULL : r3_buf;
            frame.rect3d_vert_count = single_mode_2d ? 0 : dr;
            frame.text3d_verts = single_mode_2d ? NULL : t3_buf;
            frame.text3d_vert_count = single_mode_2d ? 0 : dt_c;
            frame.rect2d_verts = single_mode_2d ? r3_buf : NULL;
            frame.rect2d_vert_count = single_mode_2d ? dr : 0;
            frame.text2d_verts = hud_t_buf;
            frame.text2d_vert_count = hc;
            if (single_mode_2d) {
                size_t avail = max_text - dt_c;
                size_t cp = hc < avail ? hc : avail;
                if (cp > 0) memcpy(t3_buf + dt_c, hud_t_buf, cp * sizeof(td3_text_vertex));
                frame.text2d_verts = t3_buf;
                frame.text2d_vert_count = dt_c + cp;
            }
        }

        if (!td3_vk_render_frame(vk, wl, fonts.atlas, &frame)) {
            fprintf(stderr, "td3: render_frame failed\n");
            break;
        }
    }

    td3_free(search_mask);
    td3_free(hud_t_buf);
    td3_free(hud_r_buf);
    td3_free(left_t_buf);
    td3_free(left_r_buf);
    td3_free(t3_buf);
    td3_free(r3_buf);
    td3_free(tmp_text);
    td3_free(tmp_rects);
    td3_free(point_verts);
    td3_free(line_verts);
    td3_arena_destroy(&frame_arena);
    td3_vk_destroy(vk);
    td3_wl_destroy(wl);
    cloud_doc_cache_destroy(doc_cache, TD3_CLOUD_DOC_SLOTS);
    td3_arena_destroy(&single_arena);
    td3_font_set_destroy(&fonts);
    td3_font_system_destroy(font_sys);
    td3_free(single_buf);
    td3_embed_destroy(embedder);
    td3_corpus_destroy(corpus);

    if (td3_mem_live_allocs() != 0) {
        fprintf(stderr, "td3: memory leak detected: %zu allocs (%zu bytes)\n",
                td3_mem_live_allocs(), td3_mem_live_bytes());
        return 2;
    }
    return 0;
}
