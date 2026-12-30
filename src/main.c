#include "core/td3_cmd.h"
#include "core/td3_config.h"
#include "core/td3_history.h"
#include "core/td3_log.h"
#include "core/td3_math.h"
#include "core/td3_mem.h"
#include "core/td3_version.h"
#include "doc/td3_editor.h"
#include "doc/td3_exec.h"
#include "doc/td3_highlight.h"
#include "doc/td3_layout.h"
#include "doc/td3_parse.h"
#include "gfx/td3_vulkan.h"
#include "platform/td3_wayland.h"
#include "sem/td3_cache.h"
#include "sem/td3_corpus.h"
#include "sem/td3_embed.h"
#include "sem/td3_fileops.h"
#include "sem/td3_umap.h"
#include "text/td3_font.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifndef TD3_SHADER_DIR
#define TD3_SHADER_DIR "shaders"
#endif

#define TD3_CLOUD_DOC_SLOTS      96u
#define TD3_MAX_CLOUD_CARDS      48u
#define TD3_MAX_MID_CARDS        160u
#define TD3_MAX_SPHERE_NEIGHBORS 20u
#define TD3_KNN_SEARCH_POOL      80u
#define TD3_MAX_FREEFLY_CARDS    14u

typedef struct card_vis_state {
    size_t node_idx;
    td3_vec3 pos;
    td3_vec3 right;
    td3_vec3 down;
    float scale;
} card_vis_state;

typedef struct dome_slot_entry {
    size_t node_idx;
    float az;
    float el;
} dome_slot_entry;

static const card_vis_state *find_vis_state(const card_vis_state *arr, size_t count, size_t node_idx) {
    for (size_t i = 0; i < count; ++i) {
        if (arr[i].node_idx == node_idx) return &arr[i];
    }
    return NULL;
}

static td3_vec3 vec3_lerp(td3_vec3 a, td3_vec3 b, float t) {
    return td3_vec3_add(a, td3_vec3_scale(td3_vec3_sub(b, a), t));
}

typedef struct card_screen_box {
    float x0, y0, x1, y1;
    size_t node_idx;
    float depth;
} card_screen_box;

static bool project_card_box(
    const td3_vec3 corners[4],
    td3_mat4 view_proj,
    uint32_t split_x,
    uint32_t right_w,
    uint32_t fb_h,
    float *out_x0,
    float *out_y0,
    float *out_x1,
    float *out_y1,
    float *out_depth
) {
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    float avg_w = 0.0f;
    int vis = 0;
    for (int ci = 0; ci < 4; ++ci) {
        td3_vec4 clip = td3_mat4_mul_vec4(view_proj, (td3_vec4){corners[ci].x, corners[ci].y, corners[ci].z, 1.0f});
        if (clip.w <= 0.1f) continue;
        float sx = (float)split_x + ((clip.x / clip.w) * 0.5f + 0.5f) * (float)right_w;
        float sy = ((clip.y / clip.w) * 0.5f + 0.5f) * (float)fb_h;
        if (sx < x0) x0 = sx;
        if (sx > x1) x1 = sx;
        if (sy < y0) y0 = sy;
        if (sy > y1) y1 = sy;
        avg_w += clip.w;
        vis++;
    }
    if (vis != 4) return false;
    *out_x0 = x0;
    *out_y0 = y0;
    *out_x1 = x1;
    *out_y1 = y1;
    *out_depth = avg_w * 0.25f;
    return true;
}

static void capture_focus_frame(
    const td3_fly_camera *fly_cam,
    td3_vec3 target_pos,
    td3_vec3 *out_fwd,
    td3_vec3 *out_right,
    td3_vec3 *out_up
) {
    td3_vec3 cam_fwd, cam_up;
    td3_fly_camera_basis(fly_cam, &cam_fwd, NULL, &cam_up);
    td3_vec3 to_t = td3_vec3_sub(target_pos, fly_cam->pos);
    float d = td3_vec3_len(to_t);
    td3_vec3 f = (d > 0.5f) ? td3_vec3_scale(to_t, 1.0f / d) : cam_fwd;
    td3_vec3 world_up = {0.0f, 1.0f, 0.0f};
    td3_vec3 ref_up = (fabsf(td3_vec3_dot(f, world_up)) > 0.96f) ? cam_up : world_up;
    td3_vec3 r = td3_vec3_cross(f, ref_up);
    if (td3_vec3_len(r) < 1e-4f) {
        r = td3_vec3_cross(f, (td3_vec3){1.0f, 0.0f, 0.0f});
    }
    r = td3_vec3_normalize(r);
    td3_vec3 u = td3_vec3_normalize(td3_vec3_cross(r, f));
    *out_fwd = f;
    *out_right = r;
    *out_up = u;
}

static td3_vec3 vec3_lerp_norm(td3_vec3 a, td3_vec3 b, float t) {
    td3_vec3 m = td3_vec3_add(td3_vec3_scale(a, 1.0f - t), td3_vec3_scale(b, t));
    float l = td3_vec3_len(m);
    return (l > 1e-5f) ? td3_vec3_scale(m, 1.0f / l) : b;
}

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
    float ui_scale,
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

    float sx = (float)vp_x + (ndc_x * 0.5f + 0.5f) * (float)vp_w + 6.0f * ui_scale;
    float sy = (ndc_y * 0.5f + 0.5f) * (float)fb_h + 4.0f * ui_scale;
    float pad = 16.0f * ui_scale;
    if (has_occluder && sx >= occ_x0 - pad && sx <= occ_x1 + pad &&
        sy >= occ_y0 - pad && sy <= occ_y1 + pad) {
        return cur_v;
    }
    size_t added = emit_hud_text(face, arena, text, sx, sy, color, out + cur_v, max_verts - cur_v);
    return cur_v + added;
}

static void tree_scroll_to_node(
    const int32_t *tree_rows,
    size_t tree_row_count,
    int32_t node_idx,
    float row_h,
    float view_h,
    float *io_scroll_y
) {
    if (!tree_rows || node_idx < 0 || !io_scroll_y) return;
    for (size_t r = 0; r < tree_row_count; ++r) {
        if (tree_rows[r] == node_idx) {
            float ry = (float)r * row_h;
            if (ry < *io_scroll_y) *io_scroll_y = ry;
            else if (ry + row_h > *io_scroll_y + view_h) *io_scroll_y = ry + row_h - view_h;
            if (*io_scroll_y < 0.0f) *io_scroll_y = 0.0f;
            break;
        }
    }
}

static size_t tree_collect_rows(
    const td3_file_tree *tree,
    const bool *doc_mask,
    int32_t *out,
    size_t max_out
) {
    if (doc_mask) return td3_file_tree_visible_filtered(tree, doc_mask, out, max_out);
    return td3_file_tree_visible(tree, out, max_out);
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

static void path_dirname(const char *path, char *out, size_t out_cap) {
    if (!path || !out || out_cap == 0) return;
    const char *slash = strrchr(path, '/');
    if (!slash) {
        snprintf(out, out_cap, ".");
        return;
    }
    size_t len = (size_t)(slash - path);
    if (len == 0) {
        snprintf(out, out_cap, "/");
        return;
    }
    if (len >= out_cap) len = out_cap - 1u;
    memcpy(out, path, len);
    out[len] = '\0';
}

static void cloud_doc_cache_invalidate(cloud_doc_slot *slots, size_t count, int64_t doc_idx) {
    if (!slots || doc_idx < 0) return;
    for (size_t i = 0; i < count; ++i) {
        if (slots[i].doc_idx == doc_idx) {
            slots[i].doc_idx = -1;
            slots[i].layout = NULL;
            slots[i].doc = NULL;
            break;
        }
    }
}

static size_t utf8_safe_trim(const char *s, size_t max_len);

typedef struct reembed_job {
    pthread_t thread;
    pthread_mutex_t mu;
    bool thread_active;
    bool done;
    bool ok;
    int64_t doc_idx;
    size_t node_idx;
    td3_embed_provider *embedder;
    char *text;
    size_t text_len;
    float *vec;
    uint32_t dim;
} reembed_job;

/* UX Step 3 M3: Volatile (in-memory only) code-block result cache */
#define TD3_VOLATILE_MAX 64u

typedef struct volatile_res_entry {
    bool used;
    int64_t doc_idx;
    uint32_t fence_idx;
    td3_exec_format fmt;
    char *output;
    size_t output_len;
} volatile_res_entry;

static void volatile_res_upsert(
    volatile_res_entry *tbl,
    int64_t doc_idx,
    uint32_t fence_idx,
    td3_exec_format fmt,
    const char *out,
    size_t out_len
) {
    int slot = -1;
    for (size_t i = 0; i < TD3_VOLATILE_MAX; ++i) {
        if (tbl[i].used && tbl[i].doc_idx == doc_idx && tbl[i].fence_idx == fence_idx) {
            slot = (int)i;
            break;
        }
        if (!tbl[i].used && slot < 0) slot = (int)i;
    }
    if (slot < 0) slot = 0;
    td3_free(tbl[slot].output);
    tbl[slot].used = true;
    tbl[slot].doc_idx = doc_idx;
    tbl[slot].fence_idx = fence_idx;
    tbl[slot].fmt = fmt;
    tbl[slot].output = (char *)td3_alloc(out_len + 1u);
    if (out_len > 0 && out) memcpy(tbl[slot].output, out, out_len);
    tbl[slot].output[out_len] = '\0';
    tbl[slot].output_len = out_len;
}

static void volatile_res_destroy(volatile_res_entry *tbl) {
    for (size_t i = 0; i < TD3_VOLATILE_MAX; ++i) {
        td3_free(tbl[i].output);
        tbl[i].output = NULL;
        tbl[i].used = false;
    }
}

static td3_code_vis parse_code_vis(const char *s) {
    if (s && strcmp(s, "hide_autorun") == 0) return TD3_CODE_VIS_HIDE_AUTORUN;
    if (s && strcmp(s, "results_only") == 0) return TD3_CODE_VIS_RESULTS_ONLY;
    return TD3_CODE_VIS_ALL;
}

static const char *code_vis_name(td3_code_vis v) {
    if (v == TD3_CODE_VIS_HIDE_AUTORUN) return "hide_autorun";
    if (v == TD3_CODE_VIS_RESULTS_ONLY) return "results_only";
    return "all";
}

/* UX Step 3 M3: Asynchronous executable code-block runner */
typedef struct code_exec_job {
    pthread_t th;
    pthread_mutex_t mu;
    bool active;
    bool done;
    int64_t doc_idx;
    uint32_t fence_idx;
    bool is_volatile;
    size_t fence_byte_end;
    td3_exec_format fmt;
    td3_exec_runner runner;
    char *code;
    size_t code_len;
    char doc_path[1024];
    char doc_dir[1024];
    uint32_t timeout_sec;
    size_t max_output;
    td3_exec_result res;
} code_exec_job;

static void code_exec_job_init(code_exec_job *j) {
    memset(j, 0, sizeof(*j));
    pthread_mutex_init(&j->mu, NULL);
    j->doc_idx = -1;
}

static void code_exec_job_finish(code_exec_job *j) {
    if (j->active) {
        pthread_join(j->th, NULL);
        j->active = false;
    }
    td3_free(j->code);
    j->code = NULL;
    j->code_len = 0;
    td3_exec_result_destroy(&j->res);
    j->done = false;
}

static void code_exec_job_destroy(code_exec_job *j) {
    code_exec_job_finish(j);
    pthread_mutex_destroy(&j->mu);
}

static void *code_exec_worker_fn(void *arg) {
    code_exec_job *j = (code_exec_job *)arg;
    td3_exec_result r;
    (void)td3_exec_run_block(&j->runner, j->code, j->code_len,
                             j->doc_path, j->doc_dir,
                             j->timeout_sec, j->max_output, &r);
    pthread_mutex_lock(&j->mu);
    j->res = r;
    j->done = true;
    pthread_mutex_unlock(&j->mu);
    return NULL;
}

static bool code_exec_job_start(
    code_exec_job *j,
    const td3_exec_runner *runner,
    int64_t doc_idx,
    uint32_t fence_idx,
    bool is_volatile,
    size_t fence_byte_end,
    td3_exec_format fmt,
    const char *code,
    size_t code_len,
    const char *doc_path,
    const char *doc_dir,
    uint32_t timeout_sec,
    size_t max_output
) {
    if (!runner || j->active) return false;
    code_exec_job_finish(j);
    j->runner = *runner;
    j->doc_idx = doc_idx;
    j->fence_idx = fence_idx;
    j->is_volatile = is_volatile;
    j->fence_byte_end = fence_byte_end;
    j->fmt = fmt;
    j->code = (char *)td3_alloc(code_len + 1u);
    if (code_len > 0 && code) memcpy(j->code, code, code_len);
    j->code[code_len] = '\0';
    j->code_len = code_len;
    snprintf(j->doc_path, sizeof(j->doc_path), "%s", doc_path ? doc_path : "");
    snprintf(j->doc_dir, sizeof(j->doc_dir), "%s", doc_dir ? doc_dir : "");
    j->timeout_sec = timeout_sec;
    j->max_output = max_output;
    j->done = false;
    if (pthread_create(&j->th, NULL, code_exec_worker_fn, j) != 0) {
        td3_free(j->code);
        j->code = NULL;
        return false;
    }
    j->active = true;
    return true;
}

/* M7: Asynchronous external command runner */
#define TD3_EXT_OUT_CAP (256u * 1024u)

typedef struct ext_cmd_job {
    pthread_t th;
    pthread_mutex_t mu;
    bool active;
    bool done;
    int exit_code;
    char output_mode[24];
    int64_t target_doc_idx;
    char title[128];
    char argv[TD3_CONFIG_MAX_CMD_ARGS][512];
    size_t argc;
    char *stdout_buf;
    size_t stdout_len;
} ext_cmd_job;

static void ext_cmd_job_init(ext_cmd_job *j) {
    memset(j, 0, sizeof(*j));
    pthread_mutex_init(&j->mu, NULL);
}

static void ext_cmd_job_finish(ext_cmd_job *j) {
    if (j->active) {
        pthread_join(j->th, NULL);
        j->active = false;
    }
    td3_free(j->stdout_buf);
    j->stdout_buf = NULL;
    j->stdout_len = 0;
    j->done = false;
}

static void ext_cmd_job_destroy(ext_cmd_job *j) {
    ext_cmd_job_finish(j);
    pthread_mutex_destroy(&j->mu);
}

static void *ext_cmd_worker_fn(void *arg) {
    ext_cmd_job *j = (ext_cmd_job *)arg;
    int pipefd[2];
    if (pipe(pipefd) != 0) {
        td3_log_errno("ext_cmd", "pipe", NULL);
        pthread_mutex_lock(&j->mu);
        j->exit_code = -1;
        j->done = true;
        pthread_mutex_unlock(&j->mu);
        return NULL;
    }
    (void)fcntl(pipefd[0], F_SETFD, FD_CLOEXEC);
    (void)fcntl(pipefd[1], F_SETFD, FD_CLOEXEC);
    pid_t pid = fork();
    if (pid < 0) {
        td3_log_errno("ext_cmd", "fork", NULL);
        close(pipefd[0]);
        close(pipefd[1]);
        pthread_mutex_lock(&j->mu);
        j->exit_code = -1;
        j->done = true;
        pthread_mutex_unlock(&j->mu);
        return NULL;
    }
    if (pid == 0) {
        close(pipefd[0]);
        (void)dup2(pipefd[1], STDOUT_FILENO);
        (void)dup2(pipefd[1], STDERR_FILENO);
        close(pipefd[1]);
        int dn = open("/dev/null", O_RDONLY);
        if (dn >= 0) {
            (void)dup2(dn, STDIN_FILENO);
            if (dn > STDERR_FILENO) close(dn);
        }
        char *args[TD3_CONFIG_MAX_CMD_ARGS + 1u];
        for (size_t i = 0; i < j->argc; ++i) args[i] = j->argv[i];
        args[j->argc] = NULL;
        execvp(args[0], args);
        const char *msg = "td3: failed to exec external command\n";
        ssize_t wr = write(STDERR_FILENO, msg, strlen(msg));
        (void)wr;
        _exit(127);
    }
    close(pipefd[1]);
    char *buf = (char *)td3_alloc(TD3_EXT_OUT_CAP + 1u);
    size_t got = 0;
    while (got < TD3_EXT_OUT_CAP) {
        ssize_t n = read(pipefd[0], buf + got, TD3_EXT_OUT_CAP - got);
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (n == 0) break;
        got += (size_t)n;
    }
    buf[got] = '\0';
    close(pipefd[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;

    pthread_mutex_lock(&j->mu);
    j->stdout_buf = buf;
    j->stdout_len = got;
    j->exit_code = code;
    j->done = true;
    pthread_mutex_unlock(&j->mu);
    return NULL;
}

static void expand_cmd_arg(
    const char *src,
    const td3_corpus *corpus,
    int64_t doc_idx,
    char *out,
    size_t out_cap
) {
    char tmp[512];
    const char *d_path = (corpus && doc_idx >= 0 && (size_t)doc_idx < corpus->doc_count && corpus->docs[doc_idx].path) ? corpus->docs[doc_idx].path : "";
    const char *d_rel = (corpus && doc_idx >= 0 && (size_t)doc_idx < corpus->doc_count && corpus->docs[doc_idx].rel_path) ? corpus->docs[doc_idx].rel_path : "";
    const char *d_title = (corpus && doc_idx >= 0 && (size_t)doc_idx < corpus->doc_count && corpus->docs[doc_idx].title) ? corpus->docs[doc_idx].title : "";
    const char *d_uuid = (corpus && doc_idx >= 0 && (size_t)doc_idx < corpus->doc_count && corpus->docs[doc_idx].uuid) ? corpus->docs[doc_idx].uuid : "";
    const char *c_root = (corpus && corpus->root_dir) ? corpus->root_dir : "";

    size_t w = 0;
    const char *p = src;
    while (*p && w + 1u < sizeof(tmp)) {
        const char *rep = NULL;
        size_t plen = 0;
        if (strncmp(p, "{{doc.path}}", 12u) == 0) { rep = d_path; plen = 12u; }
        else if (strncmp(p, "{{doc.rel_path}}", 16u) == 0) { rep = d_rel; plen = 16u; }
        else if (strncmp(p, "{{doc.title}}", 13u) == 0) { rep = d_title; plen = 13u; }
        else if (strncmp(p, "{{doc.uuid}}", 12u) == 0) { rep = d_uuid; plen = 12u; }
        else if (strncmp(p, "{{corpus.root}}", 15u) == 0) { rep = c_root; plen = 15u; }
        if (rep) {
            size_t rl = strlen(rep);
            size_t avail = sizeof(tmp) - 1u - w;
            if (rl > avail) rl = avail;
            memcpy(tmp + w, rep, rl);
            w += rl;
            p += plen;
        } else {
            tmp[w++] = *p++;
        }
    }
    tmp[w] = '\0';
    td3_config_expand_tilde(tmp, out, out_cap);
}

static bool ext_cmd_job_start(
    ext_cmd_job *j,
    const td3_ext_command *ec,
    const td3_corpus *corpus,
    int64_t doc_idx
) {
    if (!ec || ec->argc == 0 || j->active) return false;
    ext_cmd_job_finish(j);
    j->argc = ec->argc;
    j->target_doc_idx = doc_idx;
    snprintf(j->output_mode, sizeof(j->output_mode), "%s", ec->output[0] ? ec->output : "none");
    snprintf(j->title, sizeof(j->title), "%s", ec->title[0] ? ec->title : ec->id);
    for (size_t i = 0; i < ec->argc; ++i) {
        expand_cmd_arg(ec->argv[i], corpus, doc_idx, j->argv[i], sizeof(j->argv[i]));
    }
    j->done = false;
    j->exit_code = 0;
    if (pthread_create(&j->th, NULL, ext_cmd_worker_fn, j) != 0) {
        return false;
    }
    j->active = true;
    return true;
}

static void rebuild_cmd_registry(td3_cmd_registry *reg, td3_config *cfg, const td3_corpus *corpus) {
    td3_cmd_registry_init(reg);
    td3_cmd_registry_register_builtins(reg);
    if (corpus && corpus->root_dir && corpus->root_dir[0]) {
        char local_cmd[1200];
        snprintf(local_cmd, sizeof(local_cmd), "%s/.td3/commands.toml", corpus->root_dir);
        (void)td3_config_load_file(cfg, local_cmd);
    }
    for (size_t i = 0; i < cfg->ext_command_count; ++i) {
        const td3_ext_command *ec = &cfg->ext_commands[i];
        if (!ec->title[0] || ec->argc == 0) continue;
        td3_cmd_entry e;
        memset(&e, 0, sizeof(e));
        snprintf(e.id, sizeof(e.id), "%s", ec->id[0] ? ec->id : "ext.cmd");
        snprintf(e.category, sizeof(e.category), "Ext");
        snprintf(e.title, sizeof(e.title), "%s", ec->title);
        e.when_mask = TD3_WHEN_ALWAYS;
        e.action = TD3_ACT_EXTERNAL;
        e.ext_index = (int)i;
        (void)td3_cmd_registry_add(reg, &e);
    }
}

static void reembed_job_init(reembed_job *j) {
    memset(j, 0, sizeof(*j));
    pthread_mutex_init(&j->mu, NULL);
    j->doc_idx = -1;
}

static void reembed_job_finish(reembed_job *j) {
    if (j->thread_active) {
        pthread_join(j->thread, NULL);
        j->thread_active = false;
    }
    td3_free(j->text);
    td3_free(j->vec);
    j->text = NULL;
    j->vec = NULL;
    j->text_len = 0;
    j->done = false;
    j->ok = false;
}

static void reembed_job_destroy(reembed_job *j) {
    reembed_job_finish(j);
    pthread_mutex_destroy(&j->mu);
}

static void *reembed_worker_fn(void *arg) {
    reembed_job *j = (reembed_job *)arg;
    const char *texts[1] = {j->text};
    size_t lens[1] = {j->text_len};
    uint32_t dim = j->dim;
    bool ok = td3_embed_batch(j->embedder, texts, lens, 1u, j->vec, &dim);
    pthread_mutex_lock(&j->mu);
    j->ok = ok && (dim == j->dim);
    j->done = true;
    pthread_mutex_unlock(&j->mu);
    return NULL;
}

static void reembed_job_start(
    reembed_job *j,
    td3_embed_provider *embedder,
    int64_t doc_idx,
    size_t node_idx,
    uint32_t dim,
    const char *text,
    size_t text_len
) {
    if (!j || !embedder || dim == 0 || !text) return;
    reembed_job_finish(j);
    size_t clen = text_len > 2400u ? utf8_safe_trim(text, 2400u) : text_len;
    j->text = (char *)td3_alloc(clen + 1u);
    if (clen > 0) memcpy(j->text, text, clen);
    j->text[clen] = '\0';
    j->text_len = clen;
    j->vec = (float *)td3_calloc(dim, sizeof(float));
    j->dim = dim;
    j->doc_idx = doc_idx;
    j->node_idx = node_idx;
    j->embedder = embedder;
    j->done = false;
    j->ok = false;
    if (pthread_create(&j->thread, NULL, reembed_worker_fn, j) == 0) {
        j->thread_active = true;
    } else {
        td3_free(j->text);
        td3_free(j->vec);
        j->text = NULL;
        j->vec = NULL;
    }
}

static void editor_post_save_live_update(
    td3_editor *ed,
    td3_corpus *corpus,
    td3_embed_provider *embedder,
    reembed_job *reembed,
    td3_file_tree **io_file_tree,
    int32_t **io_tree_rows,
    int32_t *io_tree_cursor
) {
    if (!ed || !corpus || ed->doc_idx < 0 || (size_t)ed->doc_idx >= corpus->doc_count) return;
    bool title_changed = td3_corpus_refresh_doc(corpus, ed->doc_idx, ed->text, ed->len);
    if (title_changed && io_file_tree && io_tree_rows) {
        td3_file_tree_destroy(*io_file_tree);
        *io_file_tree = td3_file_tree_build(corpus);
        td3_free(*io_tree_rows);
        *io_tree_rows = (*io_file_tree && (*io_file_tree)->node_count > 0)
            ? (int32_t *)td3_alloc((*io_file_tree)->node_count * sizeof(int32_t)) : NULL;
        if (*io_file_tree && io_tree_cursor) {
            int32_t rev = td3_file_tree_reveal_doc(*io_file_tree, ed->doc_idx);
            if (rev >= 0) *io_tree_cursor = rev;
        }
    }
    if (embedder && corpus->embeddings && corpus->embed_dim > 0) {
        reembed_job_start(reembed, embedder, ed->doc_idx,
                          corpus->docs[ed->doc_idx].first_chunk,
                          corpus->embed_dim, ed->text, ed->len);
    }
}

typedef enum hud_toast_level {
    HUD_TOAST_INFO = 0,
    HUD_TOAST_OK   = 1,
    HUD_TOAST_ERR  = 2
} hud_toast_level;

static const char *path_basename_const(const char *path) {
    if (!path || !path[0]) return "(unnamed)";
    const char *sl = strrchr(path, '/');
    return (sl && sl[1]) ? (sl + 1) : path;
}

static int64_t corpus_find_doc_by_path(const td3_corpus *corpus, const char *abs_path) {
    if (!corpus || !abs_path || !abs_path[0]) return -1;
    for (size_t i = 0; i < corpus->doc_count; ++i) {
        if (corpus->docs[i].deleted || !corpus->docs[i].path) continue;
        if (strcmp(corpus->docs[i].path, abs_path) == 0) return (int64_t)i;
    }
    return -1;
}

static size_t history_filter_matches(
    const td3_history *h,
    const td3_corpus *corpus,
    const char *query,
    int64_t *out_docs,
    int64_t *out_ts,
    size_t max_out
) {
    if (!h || !corpus || !out_docs || max_out == 0) return 0;
    size_t count = 0;
    for (size_t i = 0; i < h->mru_count && count < max_out; ++i) {
        int64_t di = corpus_find_doc_by_path(corpus, h->mru[i].path);
        if (di < 0) continue;
        if (query && query[0]) {
            const char *t = corpus->docs[di].title ? corpus->docs[di].title : "";
            const char *r = corpus->docs[di].rel_path ? corpus->docs[di].rel_path : "";
            if (td3_fuzzy_match(query, t) == 0 && td3_fuzzy_match(query, r) == 0) continue;
        }
        out_docs[count] = di;
        if (out_ts) out_ts[count] = h->mru[i].timestamp;
        count++;
    }
    return count;
}

static hud_toast_level hud_toast_infer_level(const char *msg) {
    if (!msg || !msg[0]) return HUD_TOAST_INFO;
    if (strstr(msg, "Failed") || strstr(msg, "failed") ||
        strstr(msg, "timed out") || strstr(msg, "No runner") ||
        strstr(msg, "Error") || strstr(msg, "error") ||
        strstr(msg, "unsaved")) {
        return HUD_TOAST_ERR;
    }
    if (strncmp(msg, "Saved ", 6) == 0 ||
        strstr(msg, "saved") || strstr(msg, "Created ") ||
        strstr(msg, "Renamed") || strstr(msg, "Moved") ||
        strstr(msg, "Deleted") || strstr(msg, "Reloaded") ||
        strstr(msg, "complete") || strstr(msg, "Re-embedded")) {
        return HUD_TOAST_OK;
    }
    return HUD_TOAST_INFO;
}

static bool editor_save_and_invalidate_toast(
    td3_editor *ed,
    cloud_doc_slot *doc_cache,
    size_t cache_slots,
    double now,
    double *out_flash_until,
    char *toast_buf,
    size_t toast_cap,
    hud_toast_level *toast_lvl,
    double *toast_until
) {
    if (!ed || !ed->loaded || !ed->dirty) return false;
    const char *base = path_basename_const(ed->path);
    if (!td3_editor_save_atomic(ed)) {
        fprintf(stderr, "td3: failed to save %s\n", ed->path);
        if (toast_buf && toast_cap > 0 && toast_until) {
            snprintf(toast_buf, toast_cap, "Failed to save %.96s", base);
            if (toast_lvl) *toast_lvl = HUD_TOAST_ERR;
            *toast_until = now + 4.5;
        }
        return false;
    }
    if (doc_cache && ed->doc_idx >= 0) {
        cloud_doc_cache_invalidate(doc_cache, cache_slots, ed->doc_idx);
    }
    if (out_flash_until) *out_flash_until = now + 1.5;
    if (toast_buf && toast_cap > 0 && toast_until) {
        snprintf(toast_buf, toast_cap, "Saved %.96s", base);
        if (toast_lvl) *toast_lvl = HUD_TOAST_OK;
        *toast_until = now + 1.5;
    }
    return true;
}

static bool editor_save_and_invalidate(
    td3_editor *ed,
    cloud_doc_slot *doc_cache,
    size_t cache_slots,
    double now,
    double *out_flash_until
) {
    return editor_save_and_invalidate_toast(ed, doc_cache, cache_slots, now, out_flash_until, NULL, 0, NULL, NULL);
}

static void editor_ensure_doc_loaded(
    td3_editor *ed,
    const td3_corpus *corpus,
    int64_t doc_idx,
    const char *single_path,
    const char *single_buf,
    cloud_doc_slot *doc_cache,
    size_t cache_slots,
    double now,
    double *out_flash_until
) {
    if (!ed) return;
    if (corpus) {
        if (doc_idx < 0 || (size_t)doc_idx >= corpus->doc_count) return;
        if (ed->loaded && ed->doc_idx == doc_idx) return;
        if (ed->loaded && ed->dirty) {
            editor_save_and_invalidate(ed, doc_cache, cache_slots, now, out_flash_until);
        }
        size_t flen = 0;
        char *buf = read_file_readonly(corpus->docs[doc_idx].path, &flen);
        if (buf) {
            td3_editor_load(ed, corpus->docs[doc_idx].path, doc_idx, buf, flen);
            td3_free(buf);
        }
    } else if (single_path && single_path[0]) {
        if (ed->loaded && ed->doc_idx == 0) return;
        if (single_buf) {
            td3_editor_load(ed, single_path, 0, single_buf, strlen(single_buf));
        } else {
            size_t flen = 0;
            char *buf = read_file_readonly(single_path, &flen);
            if (buf) {
                td3_editor_load(ed, single_path, 0, buf, flen);
                td3_free(buf);
            }
        }
    }
}

static void path_stem(const char *path, char *out, size_t out_cap) {
    if (!out || out_cap == 0) return;
    out[0] = '\0';
    if (!path || !path[0]) return;
    const char *base = strrchr(path, '/');
    base = base ? (base + 1) : path;
    size_t len = strlen(base);
    if (len >= 3u && strcmp(base + len - 3u, ".md") == 0) {
        len -= 3u;
    }
    if (len >= out_cap) len = out_cap - 1u;
    memcpy(out, base, len);
    out[len] = '\0';
}

static bool extract_uri_scheme(const char *url, char *out_scheme, size_t out_cap) {
    if (!url || !out_scheme || out_cap < 2u) return false;
    const char *colon = strchr(url, ':');
    if (!colon || colon == url) return false;
    size_t len = (size_t)(colon - url);
    if (len >= out_cap) return false;
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)url[i];
        bool ok = isalnum(c) || c == '+' || c == '-' || c == '.';
        if (!ok) return false;
        out_scheme[i] = (char)tolower(c);
    }
    out_scheme[len] = '\0';
    return true;
}

static bool open_external_url(const td3_config *cfg, const char *url) {
    if (!cfg || !cfg->open_external_links || !url || !url[0]) return false;
    for (const unsigned char *p = (const unsigned char *)url; *p; ++p) {
        if (*p < 0x20u || *p == 0x7fu) return false;
    }
    char scheme[32];
    if (!extract_uri_scheme(url, scheme, sizeof(scheme))) return false;
    const char *cmd = td3_config_find_link_handler(cfg, scheme);
    if (!cmd || !cmd[0]) cmd = "xdg-open";

    while (waitpid(-1, NULL, WNOHANG) > 0) {}

    pid_t pid = fork();
    if (pid < 0) return false;
    if (pid == 0) {
        (void)setsid();
        int dn = open("/dev/null", O_RDWR);
        if (dn >= 0) {
            (void)dup2(dn, STDIN_FILENO);
            (void)dup2(dn, STDOUT_FILENO);
            (void)dup2(dn, STDERR_FILENO);
            if (dn > STDERR_FILENO) close(dn);
        }
        char *argv_exec[3] = {(char *)cmd, (char *)url, NULL};
        execvp(cmd, argv_exec);
        _exit(127);
    }
    return true;
}

static bool reload_font_set(
    td3_font_set *fonts,
    td3_font_system *font_sys,
    td3_font_face **io_ui_sans,
    td3_font_face **io_ui_mono,
    float *io_ui_scale,
    uint32_t font_px,
    const td3_config *cfg,
    cloud_doc_slot *doc_cache,
    size_t cache_slots,
    uint64_t *io_edit_rev
) {
    /* Destroy UI faces BEFORE destroying the shared atlas they reference */
    if (*io_ui_sans) {
        td3_font_face_destroy(*io_ui_sans);
        *io_ui_sans = NULL;
    }
    if (*io_ui_mono) {
        td3_font_face_destroy(*io_ui_mono);
        *io_ui_mono = NULL;
    }
    *io_ui_scale = 0.0f;

    td3_font_set next_fonts;
    if (!td3_font_set_init_ex(&next_fonts, font_sys, 4096u, font_px, cfg->font_serif, cfg->font_mono)) {
        return false;
    }
    td3_font_set_destroy(fonts);
    *fonts = next_fonts;

    for (size_t i = 0; i < cache_slots; ++i) {
        doc_cache[i].doc_idx = -1;
        doc_cache[i].layout = NULL;
    }
    if (io_edit_rev) *io_edit_rev = UINT64_MAX;
    return true;
}

static td3_box *cloud_doc_cache_get(
    cloud_doc_slot *slots,
    size_t count,
    int64_t doc_idx,
    uint64_t frame_num,
    const td3_font_set *fonts,
    const td3_corpus *corpus,
    bool filename_is_h1,
    bool code_header,
    td3_code_vis code_visibility,
    const volatile_res_entry *vol_tbl,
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

    /* Splice any in-memory volatile results (descending fence_idx so byte offsets stay valid) */
    if (vol_tbl) {
        size_t match_i[TD3_VOLATILE_MAX];
        size_t mc = 0;
        for (size_t i = 0; i < TD3_VOLATILE_MAX; ++i) {
            if (vol_tbl[i].used && vol_tbl[i].doc_idx == doc_idx) match_i[mc++] = i;
        }
        for (size_t a = 1; a < mc; ++a) {
            size_t key = match_i[a];
            size_t b = a;
            while (b > 0 && vol_tbl[match_i[b - 1u]].fence_idx < vol_tbl[key].fence_idx) {
                match_i[b] = match_i[b - 1u];
                b--;
            }
            match_i[b] = key;
        }
        for (size_t k = 0; k < mc; ++k) {
            const volatile_res_entry *ve = &vol_tbl[match_i[k]];
            td3_arena tmp_ar;
            td3_arena_init(&tmp_ar, 32u * 1024u);
            td3_doc *td = td3_parse_document(buf, flen, &tmp_ar);
            uint32_t fi = 0;
            size_t target_end = 0;
            bool found = false;
            for (const td3_block *bk = td ? td->first_block : NULL; bk; bk = bk->next) {
                if (bk->kind == TD3_BLK_CODE_FENCE) {
                    if (fi == ve->fence_idx) {
                        target_end = bk->byte_end;
                        found = true;
                        break;
                    }
                    fi++;
                }
            }
            td3_arena_destroy(&tmp_ar);
            if (found) {
                size_t nlen = 0;
                char *sp = td3_exec_splice_result(buf, flen, target_end, ve->fmt, ve->output, ve->output_len, &nlen);
                if (sp) {
                    td3_free(buf);
                    buf = sp;
                    flen = nlen;
                }
            }
        }
    }

    td3_free(s->src);
    s->src = buf;
    td3_arena_reset(&s->arena);
    s->doc = td3_parse_document(s->src, flen, &s->arena);
    td3_corpus_apply_autolinks(corpus, doc_idx, s->doc, &s->arena);
    char doc_dir[1024];
    path_dirname(corpus->docs[doc_idx].path, doc_dir, sizeof(doc_dir));
    char stem[256];
    path_stem(corpus->docs[doc_idx].rel_path, stem, sizeof(stem));
    const char *h1_title = stem[0] ? stem : corpus->docs[doc_idx].title;
    td3_layout_opts lopts = {
        .base_dir = doc_dir,
        .root_dir = corpus->root_dir,
        .doc_title = h1_title,
        .filename_is_h1 = filename_is_h1,
        .code_header = code_header,
        .code_visibility = code_visibility,
    };
    s->layout = td3_layout_document_with_opts(s->doc, fonts, 660.0f, &lopts, NULL, &s->arena);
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
    bool show_version;
    const char *config_path;
    const char *dir_path;
    bool has_dir_override;
    const char *file_path;
    const char *template_path;
    size_t max_docs;
    bool mock_embed;
    bool has_mock;
    bool relayout;
    const char *host;
    bool has_host;
    uint16_t port;
    bool has_port;
    const char *model;
    bool has_model;
} app_opts;

static bool parse_args(int argc, char **argv, app_opts *opts) {
    memset(opts, 0, sizeof(*opts));
    opts->host = "127.0.0.1";
    opts->port = 8180u;
    opts->model = "EmbeddingGemma-2_Q8";

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--version") == 0 || strcmp(argv[i], "-V") == 0) {
            opts->show_version = true;
        } else if (strcmp(argv[i], "--config") == 0 && i + 1 < argc) {
            opts->config_path = argv[++i];
        } else if (strcmp(argv[i], "--dir") == 0 && i + 1 < argc) {
            opts->dir_path = argv[++i];
            opts->has_dir_override = true;
        } else if (strcmp(argv[i], "--template") == 0 && i + 1 < argc) {
            opts->template_path = argv[++i];
        } else if (strcmp(argv[i], "--max-docs") == 0 && i + 1 < argc) {
            opts->max_docs = (size_t)strtoul(argv[++i], NULL, 10);
        } else if (strcmp(argv[i], "--mock-embed") == 0) {
            opts->mock_embed = true;
            opts->has_mock = true;
        } else if (strcmp(argv[i], "--relayout") == 0) {
            opts->relayout = true;
        } else if (strcmp(argv[i], "--host") == 0 && i + 1 < argc) {
            opts->host = argv[++i];
            opts->has_host = true;
        } else if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            opts->port = (uint16_t)strtoul(argv[++i], NULL, 10);
            opts->has_port = true;
        } else if (strcmp(argv[i], "--model") == 0 && i + 1 < argc) {
            opts->model = argv[++i];
            opts->has_model = true;
        } else if (argv[i][0] == '-') {
            fprintf(stderr, "Usage: %s [--version] [--config <path>] [--dir <path>] [--template <path>] [--max-docs N] [--mock-embed] [--relayout] [--host H] [--port P] [--model M] [file.md]\n", argv[0]);
            return false;
        } else {
            opts->file_path = argv[i];
        }
    }
    return true;
}

static void mkdir_p(const char *path) {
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

static bool has_parent_traversal(const char *rel) {
    if (!rel || !rel[0]) return true;
    if (rel[0] == '/') return true;
    const char *p = rel;
    while (*p) {
        const char *sl = strchr(p, '/');
        size_t seg = sl ? (size_t)(sl - p) : strlen(p);
        if (seg == 2u && p[0] == '.' && p[1] == '.') return true;
        if (!sl) break;
        p = sl + 1u;
    }
    return false;
}

static bool ends_with_md(const char *s) {
    size_t n = strlen(s);
    return n >= 3u && strcmp(s + n - 3u, ".md") == 0;
}

static void resolve_target_folder(
    const td3_corpus *corpus,
    const td3_file_tree *file_tree,
    int32_t tree_cursor_node,
    int64_t selected_node,
    const char *last_created_dir,
    char *out_dir,
    size_t out_cap
) {
    out_dir[0] = '\0';
    if (file_tree && tree_cursor_node >= 0 && (size_t)tree_cursor_node < file_tree->node_count) {
        const td3_tree_node *tn = &file_tree->nodes[tree_cursor_node];
        if (tn->is_dir && tn->rel_path) {
            snprintf(out_dir, out_cap, "%s", tn->rel_path);
            return;
        }
        if (!tn->is_dir && tn->parent >= 0 && (size_t)tn->parent < file_tree->node_count) {
            const td3_tree_node *pn = &file_tree->nodes[tn->parent];
            if (pn->rel_path) {
                snprintf(out_dir, out_cap, "%s", pn->rel_path);
                return;
            }
        }
    }
    if (last_created_dir && last_created_dir[0]) {
        snprintf(out_dir, out_cap, "%s", last_created_dir);
        return;
    }
    if (corpus && selected_node >= 0 && (size_t)selected_node < corpus->node_count) {
        const char *rp = corpus->docs[corpus->nodes[selected_node].doc_idx].rel_path;
        if (rp) {
            const char *sl = strrchr(rp, '/');
            if (sl) {
                size_t len = (size_t)(sl - rp);
                if (len >= out_cap) len = out_cap - 1u;
                memcpy(out_dir, rp, len);
                out_dir[len] = '\0';
            }
        }
    }
}

static volatile sig_atomic_t g_quit_requested = 0;

static void handle_term_sig(int sig) {
    (void)sig;
    g_quit_requested = 1;
}

int main(int argc, char **argv) {
    (void)signal(SIGPIPE, SIG_IGN);
    (void)signal(SIGINT, handle_term_sig);
    (void)signal(SIGTERM, handle_term_sig);
    app_opts opts;
    if (!parse_args(argc, argv, &opts)) {
        return 1;
    }
    if (opts.show_version) {
        printf("td3 %s\n", td3_version_full());
        return 0;
    }
    fprintf(stderr, "td3 %s\n", td3_version_full());

    td3_config cfg;
    td3_config_init_defaults(&cfg);
    bool loaded_cfg = false;
    bool created_default_cfg = false;
    const char *cfg_to_load = (opts.config_path && opts.config_path[0]) ? opts.config_path : cfg.config_path;
    if (cfg_to_load && cfg_to_load[0]) {
        if (td3_config_load_file(&cfg, cfg_to_load)) {
            loaded_cfg = true;
            fprintf(stderr, "td3: loaded config from %s\n", cfg.config_path);
        } else if (opts.config_path && opts.config_path[0]) {
            fprintf(stderr, "td3: warning: could not read config '%s'\n", opts.config_path);
        }
    }
    /* Apply CLI overrides on top of config */
    if (opts.dir_path && opts.dir_path[0]) {
        td3_config_expand_tilde(opts.dir_path, cfg.corpus_dir, sizeof(cfg.corpus_dir));
    } else if (!opts.file_path && cfg.corpus_dir[0]) {
        opts.dir_path = cfg.corpus_dir;
    }
    if (opts.template_path && opts.template_path[0]) {
        td3_config_expand_tilde(opts.template_path, cfg.template_path, sizeof(cfg.template_path));
    }
    if (opts.has_mock) cfg.embed_mock = opts.mock_embed;
    if (opts.has_host) snprintf(cfg.embed_host, sizeof(cfg.embed_host), "%s", opts.host);
    if (opts.has_port) cfg.embed_port = opts.port;
    if (opts.has_model) snprintf(cfg.embed_model, sizeof(cfg.embed_model), "%s", opts.model);

    if (!loaded_cfg && (!opts.config_path || !opts.config_path[0])) {
        created_default_cfg = td3_config_create_default_file(&cfg);
        if (created_default_cfg) {
            fprintf(stderr, "td3: created default config at %s\n", cfg.config_path);
        }
    }

    if (cfg.template_path[0]) {
        td3_config_ensure_default_template(cfg.template_path, cfg.filename_is_h1);
    }
    uint32_t cur_font_size = td3_config_clamp_font_size(cfg.font_size);

    td3_corpus *corpus = NULL;
    td3_embed_provider *embedder = NULL;
    char cache_path[512] = {0};

    if (opts.dir_path || (!opts.file_path && cfg.corpus_count > 0)) {
        if (!opts.has_dir_override && cfg.corpus_count > 0) {
            td3_corpus_root roots[TD3_MAX_CORPUS_ROOTS];
            size_t rn = cfg.corpus_count < TD3_MAX_CORPUS_ROOTS ? cfg.corpus_count : TD3_MAX_CORPUS_ROOTS;
            for (size_t i = 0; i < rn; ++i) {
                memset(&roots[i], 0, sizeof(roots[i]));
                snprintf(roots[i].name, sizeof(roots[i].name), "%.63s", cfg.corpora[i].name);
                snprintf(roots[i].root_dir, sizeof(roots[i].root_dir), "%s", cfg.corpora[i].dir);
                roots[i].max_chunk_chars = cfg.corpora[i].max_chunk_chars;
                roots[i].chunk_overlap = cfg.corpora[i].chunk_overlap;
                roots[i].enabled = cfg.corpora[i].enabled;
                roots[i].allow_auto_run = cfg.corpora[i].allow_auto_run;
            }
            fprintf(stderr, "td3: scanning %zu configured corpora...\n", rn);
            corpus = td3_corpus_scan_multi(roots, rn, opts.max_docs);
        } else {
            fprintf(stderr, "td3: scanning '%s' (read-only)...\n", opts.dir_path);
            corpus = td3_corpus_scan(opts.dir_path, opts.max_docs, cfg.max_chunk_chars);
        }
        if (!corpus || corpus->node_count == 0) {
            fprintf(stderr, "td3: no markdown documents found\n");
            td3_corpus_destroy(corpus);
            return 1;
        }
        fprintf(stderr, "td3: found %zu docs (%zu chunk nodes)\n", corpus->doc_count, corpus->node_count);

        embedder = cfg.embed_mock
            ? td3_embed_mock_create(64u)
            : td3_embed_http_create(cfg.embed_host, cfg.embed_port, cfg.embed_model);

        td3_cache_path_for_corpus(corpus, cache_path, sizeof(cache_path));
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

        size_t anchor_layout_count = 0;
        for (size_t i = 0; i < corpus->node_count; ++i) {
            if (matched && matched[i]) {
                td3_vec3 p = corpus->nodes[i].pos3d;
                if (fabsf(p.x) + fabsf(p.y) + fabsf(p.z) > 1e-4f) {
                    anchor_layout_count++;
                }
            }
        }
        size_t miss_count = corpus->node_count - hit_count;
        if (!opts.relayout && !has_layout && matched &&
            anchor_layout_count >= 16u && miss_count > 0 &&
            miss_count * 100u <= corpus->node_count * 15u) {
            td3_vec3 *pos = (td3_vec3 *)td3_alloc(corpus->node_count * sizeof(td3_vec3));
            uint32_t *cls = (uint32_t *)td3_alloc(corpus->node_count * sizeof(uint32_t));
            for (size_t i = 0; i < corpus->node_count; ++i) {
                pos[i] = corpus->nodes[i].pos3d;
                cls[i] = corpus->nodes[i].cluster_id;
            }
            size_t placed = td3_umap_place_incremental(
                corpus->embeddings, corpus->node_count, corpus->embed_dim,
                matched, 15u, pos, cls
            );
            for (size_t i = 0; i < corpus->node_count; ++i) {
                corpus->nodes[i].pos3d = pos[i];
                corpus->nodes[i].cluster_id = cls[i];
            }
            td3_free(cls);
            td3_free(pos);
            fprintf(stderr, "td3: differentially placed %zu/%zu updated chunks (anchors preserved)\n",
                    placed, miss_count);
            if (td3_cache_save(cache_path, corpus)) {
                fprintf(stderr, "td3: saved cache to %s\n", cache_path);
            }
            has_layout = true;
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

    td3_region_label regions[TD3_MAX_REGIONS];
    td3_region_label subregions[TD3_MAX_SUB_REGIONS];
    size_t region_count = 0;
    size_t subregion_count = 0;
    td3_file_tree *file_tree = NULL;
    int32_t *tree_rows = NULL;
    if (corpus) {
        region_count = td3_corpus_compute_regions(corpus, regions, TD3_MAX_REGIONS);
        subregion_count = td3_corpus_compute_subregions(corpus, subregions, TD3_MAX_SUB_REGIONS);
        file_tree = td3_file_tree_build(corpus);
        if (file_tree && file_tree->node_count > 0) {
            tree_rows = (int32_t *)td3_alloc(file_tree->node_count * sizeof(int32_t));
        }
    }

    td3_font_system *font_sys = td3_font_system_create();
    if (!font_sys) {
        fprintf(stderr, "td3: failed to initialize font system\n");
        td3_free(tree_rows);
    td3_file_tree_destroy(file_tree);
    td3_embed_destroy(embedder);
        td3_corpus_destroy(corpus);
        return 1;
    }

    td3_font_set fonts;
    if (!td3_font_set_init_ex(&fonts, font_sys, 4096u, cur_font_size, cfg.font_serif, cfg.font_mono)) {
        fprintf(stderr, "td3: failed to initialize system font set\n");
        td3_font_system_destroy(font_sys);
        td3_free(tree_rows);
    td3_file_tree_destroy(file_tree);
    td3_embed_destroy(embedder);
        td3_corpus_destroy(corpus);
        return 1;
    }

    char ui_sans_path[512] = {0};
    char ui_mono_path[512] = {0};
    if (!td3_font_find_path(font_sys, "sans-serif", ui_sans_path, sizeof(ui_sans_path))) {
        td3_font_find_path(font_sys, "serif", ui_sans_path, sizeof(ui_sans_path));
    }
    if (!td3_font_find_path(font_sys, "monospace", ui_mono_path, sizeof(ui_mono_path))) {
        if (!td3_font_find_path(font_sys, "sans-serif", ui_mono_path, sizeof(ui_mono_path))) {
            td3_font_find_path(font_sys, "serif", ui_mono_path, sizeof(ui_mono_path));
        }
    }
    td3_font_face *ui_sans_face = NULL;
    td3_font_face *ui_mono_face = NULL;
    float cur_ui_scale = 0.0f;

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
        char single_dir[1024];
        path_dirname(opts.file_path ? opts.file_path : ".", single_dir, sizeof(single_dir));
        char single_stem[256] = {0};
        if (opts.file_path) path_stem(opts.file_path, single_stem, sizeof(single_stem));
        td3_layout_opts sl_opts = {
            .base_dir = single_dir,
            .root_dir = NULL,
            .doc_title = single_stem[0] ? single_stem : NULL,
            .filename_is_h1 = cfg.filename_is_h1 && single_stem[0] != '\0',
        };
        single_layout = td3_layout_document_with_opts(single_doc, &fonts, 780.0f, &sl_opts, NULL, &single_arena);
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
        td3_free(tree_rows);
    td3_file_tree_destroy(file_tree);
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
        td3_free(tree_rows);
    td3_file_tree_destroy(file_tree);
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
    bool focus_mode = false;
    bool locked_mode = false;
    float focus_blend = 0.0f;
    float move_blend = 0.0f;
    int64_t focus_center_node = -1;
    float card_scroll_y = 0.0f;
    td3_history nav_hist;
    td3_history_init(&nav_hist);
    int64_t last_hist_doc = -1;
    bool skip_hist_record = false;
    char hist_path[TD3_HISTORY_PATH_CAP] = {0};
    if (td3_history_default_path(hist_path, sizeof(hist_path))) {
        (void)td3_history_load(&nav_hist, hist_path);
    }
    td3_vec3 focus_fwd = {0.0f, 0.0f, -1.0f};
    td3_vec3 focus_right = {1.0f, 0.0f, 0.0f};
    td3_vec3 focus_up = {0.0f, 1.0f, 0.0f};
    td3_vec3 auto_goal_pos = fly_cam.pos;
    td3_vec3 auto_look_at = {0.0f, 0.0f, 0.0f};
    float nearest_dist = 15.0f;
    card_screen_box last_card_boxes[TD3_MAX_CLOUD_CARDS];
    size_t last_card_box_count = 0;
    card_vis_state prev_vis_cards[TD3_MAX_CLOUD_CARDS];
    size_t prev_vis_count = 0;
    card_vis_state swap_from_cards[TD3_MAX_CLOUD_CARDS];
    size_t swap_from_count = 0;
    float swap_t = 1.0f;
    dome_slot_entry last_dome_slots[TD3_MAX_SPHERE_NEIGHBORS + 1u];
    size_t last_dome_count = 0;
    bool active_card_valid = false;
    const td3_box *active_card_layout = NULL;
    td3_vec3 active_card_origin = {0.0f, 0.0f, 0.0f};
    td3_vec3 active_card_right = {1.0f, 0.0f, 0.0f};
    td3_vec3 active_card_down = {0.0f, -1.0f, 0.0f};
    float active_card_scale = 0.0f;
    float active_card_scroll_y = 0.0f;
    float active_card_view_h = 0.0f;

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
    td3_grid_vertex *hud_r_buf = (td3_grid_vertex *)td3_alloc(2048u * sizeof(*hud_r_buf));
    td3_text_vertex *hud_t_buf = (td3_text_vertex *)td3_alloc(16384u * sizeof(*hud_t_buf));
    const size_t max_imgs = 256u;
    td3_image_quad *img3d_buf = (td3_image_quad *)td3_alloc(max_imgs * sizeof(*img3d_buf));
    td3_image_quad *img2d_buf = (td3_image_quad *)td3_alloc(max_imgs * sizeof(*img2d_buf));

    size_t base_grid_lines = build_grid_lines(line_verts, max_lines);

    int64_t selected_node = -1;
    int64_t last_selected_doc = -1;
    float left_scroll_y = 0.0f;
    bool show_region_labels = true;
    bool tree_open = false;
    float tree_scroll_y = 0.0f;
    int32_t active_folder_node = -1;
    int32_t tree_cursor_node = -1;
    size_t tree_row_count = 0;

    bool search_active = false;
    char search_buf[128] = {0};
    size_t search_len = 0;
    size_t hit_indices[32];
    float hit_sims[32];
    size_t hit_count = 0;
    bool *search_mask = corpus ? (bool *)td3_calloc(corpus->node_count, sizeof(bool)) : NULL;
    bool *search_doc_mask = corpus ? (bool *)td3_calloc(corpus->doc_count, sizeof(bool)) : NULL;

    td3_editor editor;
    td3_editor_init(&editor);
    bool edit_mode = false;
    td3_arena edit_arena;
    td3_arena_init(&edit_arena, 128u * 1024u);
    td3_doc *edit_doc = NULL;
    td3_box *edit_layout = NULL;
    uint64_t edit_layout_rev = UINT64_MAX;
    size_t edit_layout_cursor = SIZE_MAX;
    size_t edit_layout_anchor = SIZE_MAX;
    bool edit_layout_active = false;
    char edit_layout_preedit[128] = {0};
    td3_live_edit_state edit_live_state = {0};
    double save_flash_until = 0.0;
    bool edit_scroll_to_cursor = false;
    int32_t ime_cx_log = 16;
    int32_t ime_cy_log = 10;

    const char *resolved_template = cfg.template_path;
    char hovered_link[512] = {0};
    td3_link_kind hovered_link_kind = TD3_LINK_NONE;

    enum {
        PROMPT_NONE = 0,
        PROMPT_NEW_NOTE = 1,
        PROMPT_NEW_FOLDER = 2,
        PROMPT_RENAME_NOTE = 3,
        PROMPT_MOVE_NOTE = 4,
        PROMPT_DELETE_CONFIRM = 5,
        PROMPT_ADD_CORPUS = 6,
        PROMPT_TOGGLE_CORPUS = 7,
        PROMPT_REMOVE_CORPUS = 8,
        PROMPT_UNSAVED_CONFIRM = 9
    };
    enum {
        UNSAVED_ACT_NONE = 0,
        UNSAVED_ACT_QUIT = 1,
        UNSAVED_ACT_SWITCH_DOC = 2,
        UNSAVED_ACT_NEW_NOTE = 3
    };
    int unsaved_pending_act = UNSAVED_ACT_NONE;
    int64_t unsaved_target_doc = -1;
    int prompt_mode = PROMPT_NONE;
    int64_t prompt_doc_idx = -1;
    char prompt_buf[256] = {0};
    size_t prompt_len = 0;
    char prompt_dir[512] = {0};
    char last_created_dir[512] = {0};
    char hud_notice[128] = {0};
    hud_toast_level hud_notice_lvl = HUD_TOAST_INFO;
    double hud_notice_until = 0.0;
    if (created_default_cfg) {
        snprintf(hud_notice, sizeof(hud_notice), "Created config.toml (F1 -> Open Config)");
        hud_notice_lvl = HUD_TOAST_OK;
        hud_notice_until = now_sec() + 7.0;
    }

    /* M4: Command Palette */
    td3_cmd_registry cmd_reg;
    rebuild_cmd_registry(&cmd_reg, &cfg, corpus);
    bool palette_open = false;
    char palette_buf[128] = {0};
    size_t palette_len = 0;
    size_t palette_sel = 0;
    size_t palette_matches[32] = {0};
    size_t palette_match_count = 0;

    /* Persistent History Picker overlay */
    bool history_open = false;
    char history_buf[128] = {0};
    size_t history_len = 0;
    size_t history_sel = 0;
    int64_t history_docs[64] = {0};
    int64_t history_ts[64] = {0};
    size_t history_match_count = 0;

    /* M7: External command output panel */
    ext_cmd_job ext_job;
    ext_cmd_job_init(&ext_job);
    td3_arena panel_arena;
    td3_arena_init(&panel_arena, 64u * 1024u);
    td3_box *panel_layout = NULL;
    bool panel_open = false;
    float panel_scroll_y = 0.0f;
    char panel_title[128] = {0};

    /* UX Step 3 M2: In-app config.toml editor */
    td3_editor cfg_editor;
    td3_editor_init(&cfg_editor);
    bool cfg_edit_open = false;
    float cfg_edit_scroll_y = 0.0f;

    /* UX Step 3 M3: Executable code-block runner */
    code_exec_job exec_job;
    code_exec_job_init(&exec_job);
    volatile_res_entry vol_results[TD3_VOLATILE_MAX];
    memset(vol_results, 0, sizeof(vol_results));
    td3_code_vis cur_code_vis = parse_code_vis(cfg.code_visibility);
    int64_t last_autorun_doc = -1;

    /* M5: [[Wikilink]] Auto-Complete */
    bool wl_ac_active = false;
    bool wl_ac_dismissed = false;
    size_t wl_ac_open_pos = 0;
    size_t wl_ac_last_open = SIZE_MAX;
    uint64_t wl_ac_cached_rev = UINT64_MAX;
    size_t wl_ac_cached_cursor = SIZE_MAX;
    size_t wl_ac_sel = 0;
    int64_t wl_ac_docs[8] = {0};
    size_t wl_ac_count = 0;
    bool wl_ac_has_closing = false;

    reembed_job reembed;
    reembed_job_init(&reembed);
    bool glide_active = false;
    size_t glide_node = 0;
    td3_vec3 glide_from = {0.0f, 0.0f, 0.0f};
    td3_vec3 glide_to = {0.0f, 0.0f, 0.0f};
    float glide_t = 0.0f;

    uint64_t frame_num = 0;
    double last_t = now_sec();
    double fps_t = last_t;
    int fps_frames = 0;
    double fps_val = 0.0;

    while (!g_quit_requested && td3_wl_poll_events(wl)) {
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
        float ui_scale = td3_wl_scale(wl);
        if (ui_scale < 1.0f) ui_scale = 1.0f;
        if (ui_scale > 4.0f) ui_scale = 4.0f;

        if (ui_sans_face == NULL || fabsf(ui_scale - cur_ui_scale) > 0.05f) {
            if (cur_ui_scale > 0.0f) {
                tree_scroll_y *= (ui_scale / cur_ui_scale);
            }
            uint32_t sans_px = (uint32_t)lroundf(15.0f * ui_scale);
            uint32_t mono_px = (uint32_t)lroundf(16.0f * ui_scale);
            if (sans_px < 12u) sans_px = 12u;
            if (sans_px > 64u) sans_px = 64u;
            if (mono_px < 12u) mono_px = 12u;
            if (mono_px > 64u) mono_px = 64u;
            if (ui_sans_face) {
                td3_font_face_destroy(ui_sans_face);
                ui_sans_face = NULL;
            }
            if (ui_mono_face) {
                td3_font_face_destroy(ui_mono_face);
                ui_mono_face = NULL;
            }
            if (ui_sans_path[0]) {
                ui_sans_face = td3_font_face_load_into_atlas(font_sys, ui_sans_path, sans_px, fonts.atlas, UINT32_MAX);
            }
            if (ui_mono_path[0]) {
                ui_mono_face = td3_font_face_load_into_atlas(font_sys, ui_mono_path, mono_px, fonts.atlas, UINT32_MAX);
            }
            cur_ui_scale = ui_scale;
        }
        td3_font_face *hud_sans = ui_sans_face ? ui_sans_face : fonts.faces[TD3_FONT_SCRIPT];
        td3_font_face *hud_mono = ui_mono_face ? ui_mono_face : fonts.faces[TD3_FONT_MONO];

        float log_w = (float)fb_w / ui_scale;
        float hud_h = roundf(42.0f * ui_scale);
        float tree_top = hud_h + roundf(4.0f * ui_scale);
        float tree_row_h = roundf(24.0f * ui_scale);
        float tree_view_h = (float)fb_h - tree_top - roundf(10.0f * ui_scale);
        if (tree_view_h < tree_row_h) tree_view_h = tree_row_h;

        uint32_t split_x = 0;
        if (corpus && tree_open && log_w > 640.0f) {
            float sb_w = ((log_w >= 1600.0f) ? 300.0f : 270.0f) * ui_scale;
            split_x = (uint32_t)lroundf(sb_w);
            if (split_x > fb_w / 2u) split_x = fb_w / 2u;
        }
        uint32_t right_w = fb_w > split_x ? (fb_w - split_x) : 1u;
        float right_aspect = (float)right_w / (float)fb_h;

        /* Poll background re-embedding job & advance smooth 3D cloud glide */
        if (corpus && reembed.thread_active) {
            bool finished = false;
            pthread_mutex_lock(&reembed.mu);
            finished = reembed.done;
            pthread_mutex_unlock(&reembed.mu);
            if (finished) {
                bool ok = reembed.ok;
                size_t ni = reembed.node_idx;
                if (ok && ni < corpus->node_count && corpus->embeddings && reembed.dim == corpus->embed_dim) {
                    memcpy(corpus->embeddings + ni * (size_t)reembed.dim,
                           reembed.vec, (size_t)reembed.dim * sizeof(float));
                    td3_vec3 old_pos = corpus->nodes[ni].pos3d;
                    bool *amask = (bool *)td3_calloc(corpus->node_count, sizeof(bool));
                    td3_vec3 *pos = (td3_vec3 *)td3_alloc(corpus->node_count * sizeof(td3_vec3));
                    uint32_t *cls = (uint32_t *)td3_alloc(corpus->node_count * sizeof(uint32_t));
                    for (size_t i = 0; i < corpus->node_count; ++i) {
                        amask[i] = (i != ni);
                        pos[i] = corpus->nodes[i].pos3d;
                        cls[i] = corpus->nodes[i].cluster_id;
                    }
                    td3_umap_place_incremental(corpus->embeddings, corpus->node_count,
                                               corpus->embed_dim, amask, 15u, pos, cls);
                    td3_vec3 target_pos = pos[ni];
                    uint32_t target_cls = cls[ni];
                    td3_free(cls);
                    td3_free(pos);
                    td3_free(amask);

                    /* Persist final target position to cache immediately, then glide visually */
                    corpus->nodes[ni].pos3d = target_pos;
                    corpus->nodes[ni].cluster_id = target_cls;
                    (void)td3_cache_save(cache_path, corpus);
                    float move_d = td3_vec3_len(td3_vec3_sub(target_pos, old_pos));
                    bool moved = (move_d > 0.05f);
                    if (moved) {
                        corpus->nodes[ni].pos3d = old_pos;
                        glide_active = true;
                        glide_node = ni;
                        glide_from = old_pos;
                        glide_to = target_pos;
                        glide_t = 0.0f;
                    }
                    bool err_active = (now < hud_notice_until && hud_notice_lvl == HUD_TOAST_ERR);
                    if (!err_active) {
                        if (now < hud_notice_until &&
                            strncmp(hud_notice, "Saved ", 6) == 0 &&
                            !strstr(hud_notice, "re-embedded")) {
                            char prev_msg[sizeof(hud_notice)];
                            snprintf(prev_msg, sizeof(prev_msg), "%s", hud_notice);
                            snprintf(hud_notice, sizeof(hud_notice), "%.96s · re-embedded", prev_msg);
                        } else {
                            snprintf(hud_notice, sizeof(hud_notice), "Re-embedded");
                        }
                        hud_notice_lvl = HUD_TOAST_OK;
                        hud_notice_until = now + 2.0;
                    }
                }
                reembed_job_finish(&reembed);
            }
        }
        if (corpus && glide_active && glide_node < corpus->node_count) {
            glide_t += dt / 0.8f;
            if (glide_t >= 1.0f) {
                glide_t = 1.0f;
                glide_active = false;
            }
            float et = glide_t * glide_t * (3.0f - 2.0f * glide_t);
            td3_vec3 prev_p = corpus->nodes[glide_node].pos3d;
            td3_vec3 next_p = vec3_lerp(glide_from, glide_to, et);
            td3_vec3 delta = td3_vec3_sub(next_p, prev_p);
            corpus->nodes[glide_node].pos3d = next_p;
            if (focus_mode && focus_center_node == (int64_t)glide_node) {
                fly_cam.pos = td3_vec3_add(fly_cam.pos, delta);
                auto_look_at = td3_vec3_add(auto_look_at, delta);
                auto_goal_pos = td3_vec3_add(auto_goal_pos, delta);
            }
        }

        td3_wl_input in;
        td3_wl_consume_input(wl, &in);
        bool over_left = (split_x > 0 && in.pointer_fb_x < (float)split_x);

        if (in.key_ctrl_plus || in.key_ctrl_minus || in.key_ctrl_zero) {
            uint32_t next_px = cur_font_size;
            if (in.key_ctrl_zero) {
                next_px = td3_config_clamp_font_size(cfg.font_size);
            } else if (in.key_ctrl_plus) {
                next_px = td3_config_clamp_font_size(cur_font_size + 2u);
            } else if (in.key_ctrl_minus) {
                next_px = td3_config_clamp_font_size(cur_font_size > 2u ? (cur_font_size - 2u) : 12u);
            }
            if (next_px != cur_font_size &&
                reload_font_set(&fonts, font_sys, &ui_sans_face, &ui_mono_face, &cur_ui_scale,
                                next_px, &cfg, doc_cache, TD3_CLOUD_DOC_SLOTS, &edit_layout_rev)) {
                cur_font_size = next_px;
                if (!corpus && single_doc) {
                    char single_dir[1024];
                    path_dirname(opts.file_path ? opts.file_path : ".", single_dir, sizeof(single_dir));
                    char single_stem[256] = {0};
                    if (opts.file_path) path_stem(opts.file_path, single_stem, sizeof(single_stem));
                    td3_layout_opts sl_opts = {
                        .base_dir = single_dir,
                        .root_dir = NULL,
                        .doc_title = single_stem[0] ? single_stem : NULL,
                        .filename_is_h1 = cfg.filename_is_h1 && single_stem[0] != '\0',
                    };
                    single_layout = td3_layout_document_with_opts(single_doc, &fonts, 780.0f, &sl_opts, NULL, &single_arena);
                }
                snprintf(hud_notice, sizeof(hud_notice), "Font size: %upx", cur_font_size);
                hud_notice_until = now + 2.0;
            }
        }

        /* Poll UX Step 3 M3 code-block execution worker */
        if (exec_job.active) {
            bool ex_done = false;
            pthread_mutex_lock(&exec_job.mu);
            ex_done = exec_job.done;
            pthread_mutex_unlock(&exec_job.mu);
            if (ex_done) {
                int64_t edi = exec_job.doc_idx;
                uint32_t efi = exec_job.fence_idx;
                bool evolv = exec_job.is_volatile;
                size_t fend = exec_job.fence_byte_end;
                td3_exec_format efmt = exec_job.fmt;
                bool timed_out = exec_job.res.timed_out;
                int ecode = exec_job.res.exit_code;
                size_t olen = exec_job.res.output_len;
                char *obuf = exec_job.res.output;
                exec_job.res.output = NULL;
                exec_job.res.output_len = 0;
                code_exec_job_finish(&exec_job);

                const char *use_out = timed_out ? "[td3: execution timed out]\n" : (obuf ? obuf : "");
                size_t use_len = timed_out ? strlen(use_out) : olen;

                if (evolv) {
                    volatile_res_upsert(vol_results, edi, efi, efmt, use_out, use_len);
                    cloud_doc_cache_invalidate(doc_cache, TD3_CLOUD_DOC_SLOTS, edi);
                } else if (editor.loaded && editor.doc_idx == edi) {
                    size_t slen = 0;
                    char *spliced = td3_exec_splice_result(editor.text, editor.len, fend, efmt, use_out, use_len, &slen);
                    if (spliced) {
                        size_t prev_c = editor.cursor;
                        char saved_path[sizeof(editor.path)];
                        snprintf(saved_path, sizeof(saved_path), "%s", editor.path);
                        td3_editor_load(&editor, saved_path, edi, spliced, slen);
                        td3_editor_set_cursor(&editor, prev_c <= editor.len ? prev_c : editor.len, false);
                        editor.dirty = true;
                        td3_free(spliced);
                        edit_layout_rev = UINT64_MAX;
                    }
                    cloud_doc_cache_invalidate(doc_cache, TD3_CLOUD_DOC_SLOTS, edi);
                } else if (corpus && edi >= 0 && (size_t)edi < corpus->doc_count && !corpus->docs[edi].deleted) {
                    size_t flen = 0;
                    char *rb = read_file_readonly(corpus->docs[edi].path, &flen);
                    if (rb) {
                        size_t slen = 0;
                        char *spliced = td3_exec_splice_result(rb, flen, fend, efmt, use_out, use_len, &slen);
                        td3_free(rb);
                        if (spliced) {
                            (void)td3_write_file_atomic(corpus->docs[edi].path, spliced, slen);
                            (void)td3_corpus_refresh_doc(corpus, edi, spliced, slen);
                            td3_free(spliced);
                        }
                    }
                    cloud_doc_cache_invalidate(doc_cache, TD3_CLOUD_DOC_SLOTS, edi);
                }
                td3_free(obuf);
                if (timed_out) {
                    snprintf(hud_notice, sizeof(hud_notice), "Code block timed out");
                } else if (evolv) {
                    snprintf(hud_notice, sizeof(hud_notice), "Live output updated (exit %d)", ecode);
                } else {
                    snprintf(hud_notice, sizeof(hud_notice), "Code block finished (exit %d)", ecode);
                }
                hud_notice_until = now + 2.5;
            }
        }

        /* Opt-in :autorun on document open/focus */
        if (corpus && cfg.exec_enabled && strcmp(cfg.exec_auto_run, "on_open") == 0 &&
            focus_mode && focus_center_node >= 0 && (size_t)focus_center_node < corpus->node_count &&
            !exec_job.active) {
            int64_t fdi = (int64_t)corpus->nodes[focus_center_node].doc_idx;
            if (fdi != last_autorun_doc && !corpus->docs[fdi].deleted && td3_corpus_doc_allow_autorun(corpus, fdi)) {
                last_autorun_doc = fdi;
                size_t flen = 0;
                char *rb = read_file_readonly(corpus->docs[fdi].path, &flen);
                if (rb) {
                    td3_arena ar_sc;
                    td3_arena_init(&ar_sc, 32u * 1024u);
                    td3_doc *adoc = td3_parse_document(rb, flen, &ar_sc);
                    uint32_t afi = 0;
                    for (const td3_block *b = adoc ? adoc->first_block : NULL; b; b = b->next) {
                        if (b->kind != TD3_BLK_CODE_FENCE) continue;
                        uint32_t cur_afi = afi++;
                        td3_fence_exec_opts fo;
                        if (td3_exec_parse_fence_info(b->info, b->info_len, &fo) &&
                            td3_exec_should_autorun(&cfg, true, &fo)) {
                            const td3_exec_runner *rn = td3_config_find_exec_runner(&cfg, fo.lang);
                            if (rn) {
                                char ddir[1024];
                                path_dirname(corpus->docs[fdi].path, ddir, sizeof(ddir));
                                bool is_vol = td3_exec_is_volatile(&cfg, &fo);
                                (void)code_exec_job_start(&exec_job, rn, fdi, cur_afi, is_vol, b->byte_end, fo.format,
                                                          b->text, b->text_len, corpus->docs[fdi].path, ddir,
                                                          cfg.exec_timeout_sec, cfg.exec_max_output);
                                snprintf(hud_notice, sizeof(hud_notice), "Auto-running %s block...", fo.lang);
                                hud_notice_until = now + 2.0;
                                break;
                            }
                        }
                    }
                    td3_arena_destroy(&ar_sc);
                    td3_free(rb);
                }
            }
        }

        /* Poll M7 external command worker */
        if (ext_job.active) {
            bool ext_done = false;
            pthread_mutex_lock(&ext_job.mu);
            ext_done = ext_job.done;
            pthread_mutex_unlock(&ext_job.mu);
            if (ext_done) {
                char out_mode[24];
                int ecode = ext_job.exit_code;
                int64_t edi = ext_job.target_doc_idx;
                char etitle[128];
                snprintf(out_mode, sizeof(out_mode), "%s", ext_job.output_mode);
                snprintf(etitle, sizeof(etitle), "%s", ext_job.title);
                char *ebuf = ext_job.stdout_buf;
                size_t elen = ext_job.stdout_len;
                ext_job.stdout_buf = NULL;
                ext_job.stdout_len = 0;
                ext_cmd_job_finish(&ext_job);

                if (strcmp(out_mode, "panel") == 0) {
                    td3_arena_reset(&panel_arena);
                    const char *md_src = (ebuf && elen > 0) ? ebuf : "(no output)\n";
                    size_t md_len = (ebuf && elen > 0) ? elen : strlen(md_src);
                    char *pcopy = (char *)td3_arena_alloc(&panel_arena, md_len + 1u, 1u);
                    memcpy(pcopy, md_src, md_len + 1u);
                    td3_doc *pdoc = td3_parse_document(pcopy, md_len, &panel_arena);
                    panel_layout = td3_layout_document_ex(pdoc, &fonts, 700.0f, NULL, corpus ? corpus->root_dir : NULL, &panel_arena);
                    snprintf(panel_title, sizeof(panel_title), "%.96s (exit %d)", etitle, ecode);
                    panel_scroll_y = 0.0f;
                    panel_open = true;
                } else if (strcmp(out_mode, "reload_doc") == 0 && corpus && edi >= 0 && (size_t)edi < corpus->doc_count) {
                    cloud_doc_cache_invalidate(doc_cache, TD3_CLOUD_DOC_SLOTS, edi);
                    size_t flen = 0;
                    char *rb = read_file_readonly(corpus->docs[edi].path, &flen);
                    if (rb) {
                        uint64_t old_h = corpus->docs[edi].content_hash;
                        uint64_t new_h = td3_fnv1a_64(rb, flen);
                        if (new_h != old_h) {
                            (void)td3_corpus_refresh_doc(corpus, edi, rb, flen);
                            if (editor.loaded && editor.doc_idx == edi && !editor.dirty) {
                                td3_editor_load(&editor, corpus->docs[edi].path, edi, rb, flen);
                                edit_layout_rev = UINT64_MAX;
                            }
                            if (embedder && corpus->embed_dim > 0 && corpus->docs[edi].first_chunk < corpus->node_count) {
                                reembed_job_start(&reembed, embedder, edi, corpus->docs[edi].first_chunk,
                                                  corpus->embed_dim, rb, flen);
                            }
                        }
                        td3_free(rb);
                    }
                    snprintf(hud_notice, sizeof(hud_notice), "%.96s done (exit %d)", etitle, ecode);
                    hud_notice_until = now + 2.5;
                } else {
                    if (ebuf && elen > 0) {
                        char first[96];
                        size_t fl = 0;
                        while (fl < elen && fl + 1u < sizeof(first) && ebuf[fl] != '\n' && ebuf[fl] != '\r') {
                            first[fl] = ebuf[fl];
                            fl++;
                        }
                        first[fl] = '\0';
                        snprintf(hud_notice, sizeof(hud_notice), "%s", first[0] ? first : etitle);
                    } else {
                        snprintf(hud_notice, sizeof(hud_notice), "%.96s (exit %d)", etitle, ecode);
                    }
                    hud_notice_until = now + 3.0;
                }
                td3_free(ebuf);
            }
        }

        if (cfg_edit_open) {
            if (in.key_escape) {
                cfg_edit_open = false;
            } else {
                if (in.key_ctrl_s && cfg_editor.loaded) {
                    td3_config tmp_cfg;
                    td3_config_init_defaults(&tmp_cfg);
                    snprintf(tmp_cfg.config_path, sizeof(tmp_cfg.config_path), "%s", cfg.config_path);
                    if (td3_config_load_str(&tmp_cfg, cfg_editor.text, cfg_editor.len) &&
                        td3_editor_save_atomic(&cfg_editor)) {
                        uint32_t old_px = cur_font_size;
                        bool font_changed = (strcmp(cfg.font_serif, tmp_cfg.font_serif) != 0 ||
                                             strcmp(cfg.font_mono, tmp_cfg.font_mono) != 0);
                        cfg = tmp_cfg;
                        uint32_t new_px = td3_config_clamp_font_size(cfg.font_size);
                        if (new_px != old_px || font_changed) {
                            if (reload_font_set(&fonts, font_sys, &ui_sans_face, &ui_mono_face, &cur_ui_scale,
                                                new_px, &cfg, doc_cache, TD3_CLOUD_DOC_SLOTS, &edit_layout_rev)) {
                                cur_font_size = new_px;
                            }
                        }
                        rebuild_cmd_registry(&cmd_reg, &cfg, corpus);
                        snprintf(hud_notice, sizeof(hud_notice), "config.toml saved & reloaded");
                    } else {
                        snprintf(hud_notice, sizeof(hud_notice), "Failed to save config.toml");
                    }
                    hud_notice_until = now + 2.8;
                }
                if (in.key_ctrl_z) td3_editor_undo(&cfg_editor);
                if (in.key_ctrl_y) td3_editor_redo(&cfg_editor);
                if (in.key_ctrl_a) td3_editor_select_all(&cfg_editor);
                if (in.key_ctrl_c) td3_editor_copy(&cfg_editor);
                if (in.key_ctrl_x) td3_editor_cut(&cfg_editor);
                if (in.key_ctrl_v) td3_editor_paste(&cfg_editor);
                if (in.arrow_left_press) td3_editor_move_left(&cfg_editor, in.key_shift);
                if (in.arrow_right_press) td3_editor_move_right(&cfg_editor, in.key_shift);
                if (in.arrow_up_press) td3_editor_move_up(&cfg_editor, in.key_shift);
                if (in.arrow_down_press) td3_editor_move_down(&cfg_editor, in.key_shift);
                if (in.key_home) td3_editor_move_home(&cfg_editor, in.key_shift);
                if (in.key_end) td3_editor_move_end(&cfg_editor, in.key_shift);
                if (in.key_backspace) td3_editor_backspace(&cfg_editor);
                if (in.key_delete) td3_editor_delete(&cfg_editor);
                if (in.key_enter) td3_editor_insert(&cfg_editor, "\n", 1u);
                if (in.toggle_mode) td3_editor_insert(&cfg_editor, "  ", 2u);
                if (in.text_len > 0) td3_editor_insert(&cfg_editor, in.text_buf, in.text_len);
                if (in.scroll_dy != 0.0f) cfg_edit_scroll_y += in.scroll_dy * 36.0f;
                if (cfg_edit_scroll_y < 0.0f) cfg_edit_scroll_y = 0.0f;
            }
        } else if (panel_open) {
            if (in.key_escape) {
                panel_open = false;
            } else {
                if (in.scroll_dy != 0.0f) panel_scroll_y += in.scroll_dy * 42.0f;
                if (in.arrow_down_press) panel_scroll_y += 48.0f;
                if (in.arrow_up_press) panel_scroll_y -= 48.0f;
                if (in.key_page_down) panel_scroll_y += 620.0f * dt;
                if (in.key_page_up) panel_scroll_y -= 620.0f * dt;
                if (panel_scroll_y < 0.0f) panel_scroll_y = 0.0f;
            }
        } else if (history_open) {
            bool h_refilter = false;
            if (in.key_escape) {
                history_open = false;
            } else if (in.key_backspace) {
                while (history_len > 0 && ((unsigned char)history_buf[history_len - 1u] & 0xC0u) == 0x80u) {
                    history_len--;
                }
                if (history_len > 0) history_len--;
                history_buf[history_len] = '\0';
                h_refilter = true;
            } else if (in.arrow_down_press && history_match_count > 0) {
                history_sel = (history_sel + 1u) % history_match_count;
            } else if (in.arrow_up_press && history_match_count > 0) {
                history_sel = (history_sel + history_match_count - 1u) % history_match_count;
            } else if (in.key_enter) {
                history_open = false;
                if (corpus && history_match_count > 0 && history_sel < history_match_count) {
                    int64_t tdoc = history_docs[history_sel];
                    if (tdoc >= 0 && (size_t)tdoc < corpus->doc_count && !corpus->docs[tdoc].deleted) {
                        if (editor.loaded && editor.dirty && editor.doc_idx != tdoc) {
                            if (!cfg.auto_save) {
                                prompt_mode = PROMPT_UNSAVED_CONFIRM;
                                unsaved_pending_act = UNSAVED_ACT_SWITCH_DOC;
                                unsaved_target_doc = tdoc;
                            } else {
                                (void)editor_save_and_invalidate_toast(&editor, doc_cache, TD3_CLOUD_DOC_SLOTS, now, &save_flash_until,
                                                                       hud_notice, sizeof(hud_notice), &hud_notice_lvl, &hud_notice_until);
                            }
                        }
                        if (prompt_mode != PROMPT_UNSAVED_CONFIRM) {
                            edit_mode = false;
                            size_t tnode = corpus->docs[tdoc].first_chunk;
                            bool was_focus = focus_mode;
                            selected_node = (int64_t)tnode;
                            focus_center_node = (int64_t)tnode;
                            card_scroll_y = 0.0f;
                            focus_mode = true;
                            td3_vec3 tp = corpus->nodes[tnode].pos3d;
                            if (!was_focus) capture_focus_frame(&fly_cam, tp, &focus_fwd, &focus_right, &focus_up);
                            auto_look_at = tp;
                            float vdist = locked_mode ? 2.65f : 3.5f;
                            auto_goal_pos = td3_vec3_sub(tp, td3_vec3_scale(focus_fwd, vdist));
                            autopilot = true;
                        }
                    }
                }
            } else if (in.text_len > 0) {
                size_t avail = sizeof(history_buf) - 1u - history_len;
                size_t copy = in.text_len < avail ? in.text_len : avail;
                memcpy(history_buf + history_len, in.text_buf, copy);
                history_len += copy;
                history_buf[history_len] = '\0';
                h_refilter = true;
            }
            if (h_refilter && corpus) {
                history_match_count = history_filter_matches(&nav_hist, corpus, history_buf, history_docs, history_ts, 64u);
                history_sel = 0;
            }
        } else if (in.key_ctrl_h && corpus && !edit_mode && !cfg_edit_open && prompt_mode == PROMPT_NONE) {
            palette_open = false;
            history_open = true;
            history_len = 0;
            history_buf[0] = '\0';
            history_match_count = history_filter_matches(&nav_hist, corpus, "", history_docs, history_ts, 64u);
            history_sel = 0;
        } else if (in.key_ctrl_shift_p || in.key_f1) {
            palette_open = !palette_open;
            if (palette_open) {
                palette_len = 0;
                palette_buf[0] = '\0';
                palette_sel = 0;
                search_active = false;
                prompt_mode = PROMPT_NONE;
                uint32_t aw = (corpus ? TD3_WHEN_CLOUD_MODE : 0u) |
                              (selected_node >= 0 ? TD3_WHEN_HAS_FOCUSED_DOC : 0u) |
                              (edit_mode ? TD3_WHEN_EDIT_MODE : 0u) |
                              (tree_open ? TD3_WHEN_SIDEBAR_OPEN : 0u);
                palette_match_count = td3_cmd_registry_filter(&cmd_reg, palette_buf, aw, palette_matches, 32u);
            }
        } else if (palette_open) {
            uint32_t aw = (corpus ? TD3_WHEN_CLOUD_MODE : 0u) |
                          (selected_node >= 0 ? TD3_WHEN_HAS_FOCUSED_DOC : 0u) |
                          (edit_mode ? TD3_WHEN_EDIT_MODE : 0u) |
                          (tree_open ? TD3_WHEN_SIDEBAR_OPEN : 0u);
            bool refilter = false;
            if (in.key_escape) {
                palette_open = false;
            } else if (in.key_backspace) {
                while (palette_len > 0 && ((unsigned char)palette_buf[palette_len - 1u] & 0xC0u) == 0x80u) {
                    palette_len--;
                }
                if (palette_len > 0) palette_len--;
                palette_buf[palette_len] = '\0';
                refilter = true;
            } else if (in.arrow_down_press && palette_match_count > 0) {
                palette_sel = (palette_sel + 1u) % palette_match_count;
            } else if (in.arrow_up_press && palette_match_count > 0) {
                palette_sel = (palette_sel + palette_match_count - 1u) % palette_match_count;
            } else if (in.key_enter) {
                palette_open = false;
                if (palette_match_count > 0 && palette_sel < palette_match_count) {
                    const td3_cmd_entry *ce = &cmd_reg.entries[palette_matches[palette_sel]];
                    switch (ce->action) {
                        case TD3_ACT_NEW_NOTE:
                            if (corpus) {
                                resolve_target_folder(corpus, file_tree, tree_cursor_node, selected_node,
                                                      last_created_dir, prompt_dir, sizeof(prompt_dir));
                                prompt_mode = PROMPT_NEW_NOTE;
                                prompt_len = 0;
                                prompt_buf[0] = '\0';
                            }
                            break;
                        case TD3_ACT_NEW_FOLDER:
                            if (corpus) {
                                resolve_target_folder(corpus, file_tree, tree_cursor_node, selected_node,
                                                      last_created_dir, prompt_dir, sizeof(prompt_dir));
                                prompt_mode = PROMPT_NEW_FOLDER;
                                prompt_len = 0;
                                prompt_buf[0] = '\0';
                            }
                            break;
                        case TD3_ACT_SHOW_HISTORY:
                            if (corpus) {
                                history_open = true;
                                history_len = 0;
                                history_buf[0] = '\0';
                                history_match_count = history_filter_matches(&nav_hist, corpus, "", history_docs, history_ts, 64u);
                                history_sel = 0;
                            }
                            break;
                        case TD3_ACT_HIST_BACK:
                            in.key_hist_back = true;
                            break;
                        case TD3_ACT_HIST_FORWARD:
                            in.key_hist_fwd = true;
                            break;
                        case TD3_ACT_HIST_CLEAR:
                            td3_history_clear(&nav_hist);
                            if (hist_path[0]) (void)td3_history_save(&nav_hist, hist_path);
                            snprintf(hud_notice, sizeof(hud_notice), "History cleared");
                            hud_notice_lvl = HUD_TOAST_INFO;
                            hud_notice_until = now + 2.0;
                            break;
                        case TD3_ACT_FONT_INC: {
                            uint32_t next_px = td3_config_clamp_font_size(cur_font_size + 2u);
                            if (next_px != cur_font_size &&
                                reload_font_set(&fonts, font_sys, &ui_sans_face, &ui_mono_face, &cur_ui_scale,
                                                next_px, &cfg, doc_cache, TD3_CLOUD_DOC_SLOTS, &edit_layout_rev)) {
                                cur_font_size = next_px;
                                snprintf(hud_notice, sizeof(hud_notice), "Font size: %upx", cur_font_size);
                                hud_notice_until = now + 2.0;
                            }
                            break;
                        }
                        case TD3_ACT_FONT_DEC: {
                            uint32_t next_px = td3_config_clamp_font_size(cur_font_size > 2u ? (cur_font_size - 2u) : 12u);
                            if (next_px != cur_font_size &&
                                reload_font_set(&fonts, font_sys, &ui_sans_face, &ui_mono_face, &cur_ui_scale,
                                                next_px, &cfg, doc_cache, TD3_CLOUD_DOC_SLOTS, &edit_layout_rev)) {
                                cur_font_size = next_px;
                                snprintf(hud_notice, sizeof(hud_notice), "Font size: %upx", cur_font_size);
                                hud_notice_until = now + 2.0;
                            }
                            break;
                        }
                        case TD3_ACT_FONT_RESET: {
                            uint32_t next_px = td3_config_clamp_font_size(cfg.font_size);
                            if (next_px != cur_font_size &&
                                reload_font_set(&fonts, font_sys, &ui_sans_face, &ui_mono_face, &cur_ui_scale,
                                                next_px, &cfg, doc_cache, TD3_CLOUD_DOC_SLOTS, &edit_layout_rev)) {
                                cur_font_size = next_px;
                                snprintf(hud_notice, sizeof(hud_notice), "Font size: %upx", cur_font_size);
                                hud_notice_until = now + 2.0;
                            }
                            break;
                        }
                        case TD3_ACT_TOGGLE_SIDEBAR:
                            if (corpus) tree_open = !tree_open;
                            break;
                        case TD3_ACT_TOGGLE_CAPTIONS:
                            if (corpus) show_region_labels = !show_region_labels;
                            break;
                        case TD3_ACT_RELOAD_NOTE:
                            if (corpus && selected_node >= 0 && (size_t)selected_node < corpus->node_count) {
                                int64_t rdi = (int64_t)corpus->nodes[selected_node].doc_idx;
                                if (editor.loaded && editor.doc_idx == rdi && editor.dirty) {
                                    snprintf(hud_notice, sizeof(hud_notice), "Note has unsaved edits (Ctrl+S first)");
                                } else {
                                    cloud_doc_cache_invalidate(doc_cache, TD3_CLOUD_DOC_SLOTS, rdi);
                                    if (editor.loaded && editor.doc_idx == rdi) {
                                        size_t flen = 0;
                                        char *rb = read_file_readonly(corpus->docs[rdi].path, &flen);
                                        if (rb) {
                                            td3_editor_load(&editor, corpus->docs[rdi].path, rdi, rb, flen);
                                            td3_free(rb);
                                            edit_layout_rev = UINT64_MAX;
                                        }
                                    }
                                    snprintf(hud_notice, sizeof(hud_notice), "Reloaded note");
                                }
                                hud_notice_until = now + 2.0;
                            }
                            break;
                        case TD3_ACT_RELOAD_CONFIG: {
                            uint32_t old_px = cur_font_size;
                            char prev_path[1024];
                            snprintf(prev_path, sizeof(prev_path), "%s", cfg.config_path);
                            td3_config_init_defaults(&cfg);
                            if (td3_config_load_file(&cfg, prev_path)) {
                                uint32_t new_px = td3_config_clamp_font_size(cfg.font_size);
                                if (new_px != old_px) {
                                    if (reload_font_set(&fonts, font_sys, &ui_sans_face, &ui_mono_face, &cur_ui_scale,
                                                        new_px, &cfg, doc_cache, TD3_CLOUD_DOC_SLOTS, &edit_layout_rev)) {
                                        cur_font_size = new_px;
                                    }
                                }
                                rebuild_cmd_registry(&cmd_reg, &cfg, corpus);
                                snprintf(hud_notice, sizeof(hud_notice), "Config reloaded");
                            } else {
                                snprintf(hud_notice, sizeof(hud_notice), "No config file found; defaults active");
                            }
                            hud_notice_until = now + 2.5;
                            break;
                        }
                        case TD3_ACT_OPEN_CONFIG: {
                            if (cfg.config_path[0]) {
                                char url[1100];
                                snprintf(url, sizeof(url), "file://%s", cfg.config_path);
                                (void)open_external_url(&cfg, url);
                                snprintf(hud_notice, sizeof(hud_notice), "Opened config");
                                hud_notice_until = now + 2.0;
                            }
                            break;
                        }
                        case TD3_ACT_EDIT_CONFIG: {
                            if (cfg.config_path[0]) {
                                (void)td3_config_create_default_file(&cfg);
                                size_t clen = 0;
                                char *cbuf = read_file_readonly(cfg.config_path, &clen);
                                if (cbuf) {
                                    td3_editor_load(&cfg_editor, cfg.config_path, -1, cbuf, clen);
                                    td3_free(cbuf);
                                } else {
                                    td3_editor_load(&cfg_editor, cfg.config_path, -1, "", 0u);
                                }
                                cfg_edit_scroll_y = 0.0f;
                                cfg_edit_open = true;
                                panel_open = false;
                            }
                            break;
                        }
                        case TD3_ACT_SHOW_HELP: {
                            size_t hlen = 0;
                            char *hmd = td3_generate_help_markdown(&cmd_reg, &cfg, &hlen);
                            if (hmd) {
                                td3_arena_reset(&panel_arena);
                                char *pcopy = (char *)td3_arena_alloc(&panel_arena, hlen + 1u, 1u);
                                memcpy(pcopy, hmd, hlen + 1u);
                                td3_doc *pdoc = td3_parse_document(pcopy, hlen, &panel_arena);
                                panel_layout = td3_layout_document_ex(pdoc, &fonts, 700.0f, NULL, corpus ? corpus->root_dir : NULL, &panel_arena);
                                snprintf(panel_title, sizeof(panel_title), "Help & Keyboard Shortcuts");
                                panel_scroll_y = 0.0f;
                                panel_open = true;
                                td3_free(hmd);
                            }
                            break;
                        }
                        case TD3_ACT_SHOW_SETTINGS: {
                            size_t slen = 0;
                            char *smd = td3_generate_settings_markdown(&cfg, &slen);
                            if (smd) {
                                td3_arena_reset(&panel_arena);
                                char *pcopy = (char *)td3_arena_alloc(&panel_arena, slen + 1u, 1u);
                                memcpy(pcopy, smd, slen + 1u);
                                td3_doc *pdoc = td3_parse_document(pcopy, slen, &panel_arena);
                                panel_layout = td3_layout_document_ex(pdoc, &fonts, 700.0f, NULL, corpus ? corpus->root_dir : NULL, &panel_arena);
                                snprintf(panel_title, sizeof(panel_title), "Effective Configuration");
                                panel_scroll_y = 0.0f;
                                panel_open = true;
                                td3_free(smd);
                            }
                            break;
                        }
                        case TD3_ACT_GLOBAL_RELAYOUT:
                            if (corpus && corpus->embeddings && corpus->embed_dim > 0) {
                                td3_vec3 *pos = (td3_vec3 *)td3_alloc(corpus->node_count * sizeof(td3_vec3));
                                uint32_t *cls = (uint32_t *)td3_alloc(corpus->node_count * sizeof(uint32_t));
                                td3_umap_fit_3d(corpus->embeddings, corpus->node_count, corpus->embed_dim, 15u, 0u, pos, cls);
                                for (size_t i = 0; i < corpus->node_count; ++i) {
                                    corpus->nodes[i].pos3d = pos[i];
                                    corpus->nodes[i].cluster_id = cls[i];
                                }
                                td3_free(cls);
                                td3_free(pos);
                                if (cache_path[0]) td3_cache_save(cache_path, corpus);
                                region_count = td3_corpus_compute_regions(corpus, regions, TD3_MAX_REGIONS);
                                subregion_count = td3_corpus_compute_subregions(corpus, subregions, TD3_MAX_SUB_REGIONS);
                                snprintf(hud_notice, sizeof(hud_notice), "UMAP re-layout complete");
                                hud_notice_until = now + 2.5;
                            }
                            break;
                        case TD3_ACT_RENAME_NOTE:
                            if (corpus && selected_node >= 0 && (size_t)selected_node < corpus->node_count) {
                                int64_t rdi = (int64_t)corpus->nodes[selected_node].doc_idx;
                                if (!corpus->docs[rdi].deleted) {
                                    prompt_doc_idx = rdi;
                                    path_stem(corpus->docs[rdi].rel_path, prompt_buf, sizeof(prompt_buf));
                                    prompt_len = strlen(prompt_buf);
                                    prompt_mode = PROMPT_RENAME_NOTE;
                                }
                            }
                            break;
                        case TD3_ACT_MOVE_NOTE:
                            if (corpus && selected_node >= 0 && (size_t)selected_node < corpus->node_count) {
                                int64_t mdi = (int64_t)corpus->nodes[selected_node].doc_idx;
                                if (!corpus->docs[mdi].deleted) {
                                    prompt_doc_idx = mdi;
                                    prompt_dir[0] = '\0';
                                    const char *sl = strrchr(corpus->docs[mdi].rel_path, '/');
                                    if (sl) {
                                        size_t dl = (size_t)(sl - corpus->docs[mdi].rel_path);
                                        if (dl >= sizeof(prompt_dir)) dl = sizeof(prompt_dir) - 1u;
                                        memcpy(prompt_dir, corpus->docs[mdi].rel_path, dl);
                                        prompt_dir[dl] = '\0';
                                    }
                                    snprintf(prompt_buf, sizeof(prompt_buf), "%.255s", prompt_dir);
                                    prompt_len = strlen(prompt_buf);
                                    prompt_mode = PROMPT_MOVE_NOTE;
                                }
                            }
                            break;
                        case TD3_ACT_DELETE_NOTE:
                            if (corpus && selected_node >= 0 && (size_t)selected_node < corpus->node_count) {
                                int64_t ddi = (int64_t)corpus->nodes[selected_node].doc_idx;
                                if (!corpus->docs[ddi].deleted) {
                                    prompt_doc_idx = ddi;
                                    prompt_buf[0] = '\0';
                                    prompt_len = 0;
                                    prompt_mode = PROMPT_DELETE_CONFIRM;
                                }
                            }
                            break;
                        case TD3_ACT_CYCLE_CODE_VIS: {
                            if (cur_code_vis == TD3_CODE_VIS_ALL) cur_code_vis = TD3_CODE_VIS_HIDE_AUTORUN;
                            else if (cur_code_vis == TD3_CODE_VIS_HIDE_AUTORUN) cur_code_vis = TD3_CODE_VIS_RESULTS_ONLY;
                            else cur_code_vis = TD3_CODE_VIS_ALL;
                            snprintf(cfg.code_visibility, sizeof(cfg.code_visibility), "%s", code_vis_name(cur_code_vis));
                            for (size_t i = 0; i < TD3_CLOUD_DOC_SLOTS; ++i) {
                                doc_cache[i].doc_idx = -1;
                                doc_cache[i].layout = NULL;
                            }
                            snprintf(hud_notice, sizeof(hud_notice), "Code visibility: %s", code_vis_name(cur_code_vis));
                            hud_notice_until = now + 2.5;
                            break;
                        }
                        case TD3_ACT_RUN_CODE_BLOCK:
                            if (edit_mode && edit_doc && editor.loaded && cfg.exec_enabled) {
                                uint32_t fi = 0;
                                for (const td3_block *b = edit_doc->first_block; b; b = b->next) {
                                    if (b->kind != TD3_BLK_CODE_FENCE) continue;
                                    uint32_t cur_fi = fi++;
                                    if (editor.cursor < b->byte_start || editor.cursor > b->byte_end) continue;
                                    td3_fence_exec_opts fo;
                                    td3_exec_parse_fence_info(b->info, b->info_len, &fo);
                                    const td3_exec_runner *rn = td3_config_find_exec_runner(&cfg, fo.lang);
                                    if (rn) {
                                        char ddir[1024];
                                        path_dirname(editor.path, ddir, sizeof(ddir));
                                        bool is_vol = td3_exec_is_volatile(&cfg, &fo);
                                        if (code_exec_job_start(&exec_job, rn, editor.doc_idx, cur_fi, is_vol, b->byte_end, fo.format,
                                                                b->text, b->text_len, editor.path, ddir,
                                                                cfg.exec_timeout_sec, cfg.exec_max_output)) {
                                            snprintf(hud_notice, sizeof(hud_notice), "Running %s block...", fo.lang);
                                        }
                                    } else {
                                        snprintf(hud_notice, sizeof(hud_notice), "No runner for '%.32s'", fo.lang);
                                    }
                                    hud_notice_until = now + 2.5;
                                    break;
                                }
                            }
                            break;
                        case TD3_ACT_CORPUS_ADD:
                            prompt_buf[0] = '\0';
                            prompt_len = 0;
                            prompt_mode = PROMPT_ADD_CORPUS;
                            break;
                        case TD3_ACT_CORPUS_TOGGLE:
                            prompt_buf[0] = '\0';
                            prompt_len = 0;
                            prompt_mode = PROMPT_TOGGLE_CORPUS;
                            break;
                        case TD3_ACT_CORPUS_REMOVE:
                            prompt_buf[0] = '\0';
                            prompt_len = 0;
                            prompt_mode = PROMPT_REMOVE_CORPUS;
                            break;
                        case TD3_ACT_EXTERNAL:
                            if (ce->ext_index >= 0 && (size_t)ce->ext_index < cfg.ext_command_count) {
                                int64_t edi = (corpus && selected_node >= 0 && (size_t)selected_node < corpus->node_count)
                                    ? (int64_t)corpus->nodes[selected_node].doc_idx : -1;
                                if (ext_cmd_job_start(&ext_job, &cfg.ext_commands[ce->ext_index], corpus, edi)) {
                                    snprintf(hud_notice, sizeof(hud_notice), "Running: %.90s...", ce->title);
                                } else {
                                    snprintf(hud_notice, sizeof(hud_notice), "External command busy");
                                }
                                hud_notice_until = now + 2.5;
                            }
                            break;
                        default:
                            break;
                    }
                }
            } else if (in.text_len > 0) {
                size_t avail = sizeof(palette_buf) - 1u - palette_len;
                size_t copy = in.text_len < avail ? in.text_len : avail;
                memcpy(palette_buf + palette_len, in.text_buf, copy);
                palette_len += copy;
                palette_buf[palette_len] = '\0';
                refilter = true;
            }
            if (refilter) {
                palette_match_count = td3_cmd_registry_filter(&cmd_reg, palette_buf, aw, palette_matches, 32u);
                palette_sel = 0;
            }
        } else if (prompt_mode == PROMPT_UNSAVED_CONFIRM) {
            int decision = 0; /* 0 = wait, 1 = save, 2 = discard, 3 = cancel */
            if (in.key_escape) {
                decision = 3;
            } else {
                for (size_t k = 0; k < in.text_len; ++k) {
                    char ch = in.text_buf[k];
                    if (ch == 's' || ch == 'S') { decision = 1; break; }
                    if (ch == 'd' || ch == 'D') { decision = 2; break; }
                }
            }
            if (decision == 3) {
                prompt_mode = PROMPT_NONE;
                unsaved_pending_act = UNSAVED_ACT_NONE;
                unsaved_target_doc = -1;
            } else if (decision == 1 || decision == 2) {
                bool proceed = true;
                if (decision == 1) {
                    if (editor_save_and_invalidate_toast(&editor, doc_cache, TD3_CLOUD_DOC_SLOTS, now, &save_flash_until,
                                                         hud_notice, sizeof(hud_notice), &hud_notice_lvl, &hud_notice_until)) {
                        editor_post_save_live_update(&editor, corpus, embedder, &reembed,
                                                     &file_tree, &tree_rows, &tree_cursor_node);
                    } else {
                        proceed = false;
                    }
                } else {
                    int64_t old_di = editor.doc_idx;
                    editor.dirty = false;
                    editor.loaded = false;
                    edit_mode = false;
                    if (old_di >= 0) cloud_doc_cache_invalidate(doc_cache, TD3_CLOUD_DOC_SLOTS, old_di);
                    snprintf(hud_notice, sizeof(hud_notice), "Discarded unsaved edits");
                    hud_notice_lvl = HUD_TOAST_INFO;
                    hud_notice_until = now + 2.0;
                }
                int act = unsaved_pending_act;
                int64_t tdoc = unsaved_target_doc;
                prompt_mode = PROMPT_NONE;
                unsaved_pending_act = UNSAVED_ACT_NONE;
                unsaved_target_doc = -1;
                if (proceed) {
                    if (act == UNSAVED_ACT_QUIT) {
                        g_quit_requested = 1;
                    } else if (act == UNSAVED_ACT_NEW_NOTE && corpus) {
                        resolve_target_folder(corpus, file_tree, tree_cursor_node, selected_node,
                                              last_created_dir, prompt_dir, sizeof(prompt_dir));
                        prompt_buf[0] = '\0';
                        prompt_len = 0;
                        prompt_mode = PROMPT_NEW_NOTE;
                    } else if (act == UNSAVED_ACT_SWITCH_DOC && corpus && tdoc >= 0 && (size_t)tdoc < corpus->doc_count) {
                        edit_mode = false;
                        size_t tnode = corpus->docs[tdoc].first_chunk;
                        bool was_focus = focus_mode;
                        selected_node = (int64_t)tnode;
                        focus_center_node = (int64_t)tnode;
                        card_scroll_y = 0.0f;
                        focus_mode = true;
                        td3_vec3 tp = corpus->nodes[tnode].pos3d;
                        if (!was_focus) {
                            capture_focus_frame(&fly_cam, tp, &focus_fwd, &focus_right, &focus_up);
                        }
                        auto_look_at = tp;
                        float vdist = locked_mode ? 2.65f : 3.5f;
                        auto_goal_pos = td3_vec3_sub(tp, td3_vec3_scale(focus_fwd, vdist));
                        autopilot = true;
                    }
                }
            }
        } else if (prompt_mode != PROMPT_NONE) {
            if (in.key_escape) {
                prompt_mode = PROMPT_NONE;
            } else if (in.key_backspace) {
                while (prompt_len > 0 && ((unsigned char)prompt_buf[prompt_len - 1u] & 0xC0u) == 0x80u) {
                    prompt_len--;
                }
                if (prompt_len > 0) prompt_len--;
                prompt_buf[prompt_len] = '\0';
            } else if (in.text_len > 0) {
                size_t avail = sizeof(prompt_buf) - 1u - prompt_len;
                size_t copy = in.text_len < avail ? in.text_len : avail;
                memcpy(prompt_buf + prompt_len, in.text_buf, copy);
                prompt_len += copy;
                prompt_buf[prompt_len] = '\0';
            } else if (in.key_enter) {
                while (prompt_len > 0 && isspace((unsigned char)prompt_buf[prompt_len - 1u])) {
                    prompt_buf[--prompt_len] = '\0';
                }
                char *name = prompt_buf;
                while (*name && isspace((unsigned char)*name)) name++;
                if (!name[0] || has_parent_traversal(name)) {
                    snprintf(hud_notice, sizeof(hud_notice), "Invalid name");
                    hud_notice_until = now + 2.5;
                    prompt_mode = PROMPT_NONE;
                } else if (prompt_mode == PROMPT_RENAME_NOTE && corpus && prompt_doc_idx >= 0) {
                    td3_rename_result rr;
                    char old_abs_path[TD3_HISTORY_PATH_CAP] = {0};
                    snprintf(old_abs_path, sizeof(old_abs_path), "%s", corpus->docs[prompt_doc_idx].path ? corpus->docs[prompt_doc_idx].path : "");
                    if (td3_fileops_rename(corpus, prompt_doc_idx, name, cfg.filename_is_h1, &rr)) {
                        if (old_abs_path[0] && corpus->docs[prompt_doc_idx].path) {
                            td3_history_rename(&nav_hist, old_abs_path, corpus->docs[prompt_doc_idx].path);
                            if (hist_path[0]) (void)td3_history_save(&nav_hist, hist_path);
                        }
                        cloud_doc_cache_invalidate(doc_cache, TD3_CLOUD_DOC_SLOTS, prompt_doc_idx);
                        for (size_t ui = 0; ui < rr.updated_doc_count; ++ui) {
                            int64_t udi = rr.updated_docs[ui];
                            cloud_doc_cache_invalidate(doc_cache, TD3_CLOUD_DOC_SLOTS, udi);
                            if (editor.loaded && editor.doc_idx == udi && !editor.dirty) {
                                size_t flen = 0;
                                char *rb = read_file_readonly(corpus->docs[udi].path, &flen);
                                if (rb) {
                                    td3_editor_load(&editor, corpus->docs[udi].path, udi, rb, flen);
                                    td3_free(rb);
                                    edit_layout_rev = UINT64_MAX;
                                }
                            }
                        }
                        if (editor.loaded && editor.doc_idx == prompt_doc_idx) {
                            snprintf(editor.path, sizeof(editor.path), "%s", corpus->docs[prompt_doc_idx].path);
                            edit_layout_rev = UINT64_MAX;
                        }
                        td3_file_tree_destroy(file_tree);
                        file_tree = td3_file_tree_build(corpus);
                        td3_free(tree_rows);
                        tree_rows = (file_tree && file_tree->node_count > 0)
                            ? (int32_t *)td3_alloc(file_tree->node_count * sizeof(int32_t)) : NULL;
                        if (cache_path[0]) td3_cache_save(cache_path, corpus);
                        if (rr.links_updated > 0) {
                            snprintf(hud_notice, sizeof(hud_notice), "Renamed; updated %zu links in %zu notes",
                                     rr.links_updated, rr.docs_updated);
                        } else {
                            snprintf(hud_notice, sizeof(hud_notice), "Renamed note");
                        }
                    } else {
                        snprintf(hud_notice, sizeof(hud_notice), "Rename failed: %.100s", rr.error);
                    }
                    hud_notice_until = now + 3.0;
                    prompt_mode = PROMPT_NONE;
                } else if (prompt_mode == PROMPT_MOVE_NOTE && corpus && prompt_doc_idx >= 0) {
                    char merr[128] = {0};
                    char old_mv_path[TD3_HISTORY_PATH_CAP] = {0};
                    snprintf(old_mv_path, sizeof(old_mv_path), "%s", corpus->docs[prompt_doc_idx].path ? corpus->docs[prompt_doc_idx].path : "");
                    if (td3_fileops_move(corpus, prompt_doc_idx, name, merr, sizeof(merr))) {
                        if (old_mv_path[0] && corpus->docs[prompt_doc_idx].path) {
                            td3_history_rename(&nav_hist, old_mv_path, corpus->docs[prompt_doc_idx].path);
                            if (hist_path[0]) (void)td3_history_save(&nav_hist, hist_path);
                        }
                        cloud_doc_cache_invalidate(doc_cache, TD3_CLOUD_DOC_SLOTS, prompt_doc_idx);
                        if (editor.loaded && editor.doc_idx == prompt_doc_idx) {
                            snprintf(editor.path, sizeof(editor.path), "%s", corpus->docs[prompt_doc_idx].path);
                            if (!editor.dirty) {
                                size_t flen = 0;
                                char *rb = read_file_readonly(corpus->docs[prompt_doc_idx].path, &flen);
                                if (rb) {
                                    td3_editor_load(&editor, corpus->docs[prompt_doc_idx].path, prompt_doc_idx, rb, flen);
                                    td3_free(rb);
                                }
                            }
                            edit_layout_rev = UINT64_MAX;
                        }
                        td3_file_tree_destroy(file_tree);
                        file_tree = td3_file_tree_build(corpus);
                        td3_free(tree_rows);
                        tree_rows = (file_tree && file_tree->node_count > 0)
                            ? (int32_t *)td3_alloc(file_tree->node_count * sizeof(int32_t)) : NULL;
                        if (cache_path[0]) td3_cache_save(cache_path, corpus);
                        snprintf(hud_notice, sizeof(hud_notice), "Moved note");
                    } else {
                        snprintf(hud_notice, sizeof(hud_notice), "Move failed: %.100s", merr);
                    }
                    hud_notice_until = now + 3.0;
                    prompt_mode = PROMPT_NONE;
                } else if (prompt_mode == PROMPT_DELETE_CONFIRM && corpus && prompt_doc_idx >= 0) {
                    if (name[0] == 'y' || name[0] == 'Y') {
                        char derr[128] = {0};
                        char del_path[TD3_HISTORY_PATH_CAP] = {0};
                        snprintf(del_path, sizeof(del_path), "%s", corpus->docs[prompt_doc_idx].path ? corpus->docs[prompt_doc_idx].path : "");
                        if (td3_fileops_delete(corpus, prompt_doc_idx, NULL, derr, sizeof(derr))) {
                            if (del_path[0]) {
                                td3_history_remove(&nav_hist, del_path);
                                if (hist_path[0]) (void)td3_history_save(&nav_hist, hist_path);
                            }
                            cloud_doc_cache_invalidate(doc_cache, TD3_CLOUD_DOC_SLOTS, prompt_doc_idx);
                            if (editor.loaded && editor.doc_idx == prompt_doc_idx) {
                                editor.loaded = false;
                                editor.dirty = false;
                                edit_mode = false;
                            }
                            if (selected_node >= 0 && (size_t)selected_node < corpus->node_count &&
                                (int64_t)corpus->nodes[selected_node].doc_idx == prompt_doc_idx) {
                                selected_node = -1;
                                focus_center_node = -1;
                                focus_mode = false;
                                locked_mode = false;
                            }
                            td3_file_tree_destroy(file_tree);
                            file_tree = td3_file_tree_build(corpus);
                            td3_free(tree_rows);
                            tree_rows = (file_tree && file_tree->node_count > 0)
                                ? (int32_t *)td3_alloc(file_tree->node_count * sizeof(int32_t)) : NULL;
                            if (cache_path[0]) td3_cache_save(cache_path, corpus);
                            snprintf(hud_notice, sizeof(hud_notice), "Moved to Trash");
                        } else {
                            snprintf(hud_notice, sizeof(hud_notice), "Delete failed: %.100s", derr);
                        }
                    } else {
                        snprintf(hud_notice, sizeof(hud_notice), "Delete cancelled");
                    }
                    hud_notice_until = now + 2.5;
                    prompt_mode = PROMPT_NONE;
                } else if (prompt_mode == PROMPT_ADD_CORPUS) {
                    char exp_dir[1024];
                    td3_config_expand_tilde(name, exp_dir, sizeof(exp_dir));
                    struct stat cst;
                    if (stat(exp_dir, &cst) != 0 || !S_ISDIR(cst.st_mode)) {
                        snprintf(hud_notice, sizeof(hud_notice), "Directory not found");
                    } else if (cfg.corpus_count >= TD3_CONFIG_MAX_CORPORA) {
                        snprintf(hud_notice, sizeof(hud_notice), "Max corpora limit reached");
                    } else {
                        td3_corpus_cfg *cc = &cfg.corpora[cfg.corpus_count++];
                        memset(cc, 0, sizeof(*cc));
                        const char *base = strrchr(exp_dir, '/');
                        base = base ? (base + 1) : exp_dir;
                        snprintf(cc->name, sizeof(cc->name), "%.63s", base);
                        snprintf(cc->dir, sizeof(cc->dir), "%s", exp_dir);
                        cc->enabled = true;
                        cc->max_chunk_chars = 1800u;
                        cc->chunk_overlap = 0u;
                        cc->allow_auto_run = false;
                        (void)td3_config_save_file(&cfg);
                        snprintf(hud_notice, sizeof(hud_notice), "Added corpus '%.48s' (restart to index)", cc->name);
                    }
                    hud_notice_until = now + 3.0;
                    prompt_mode = PROMPT_NONE;
                } else if (prompt_mode == PROMPT_TOGGLE_CORPUS) {
                    bool found = false;
                    for (size_t i = 0; i < cfg.corpus_count; ++i) {
                        if (strcmp(cfg.corpora[i].name, name) == 0) {
                            cfg.corpora[i].enabled = !cfg.corpora[i].enabled;
                            (void)td3_config_save_file(&cfg);
                            snprintf(hud_notice, sizeof(hud_notice), "Corpus '%.48s' %s (restart to apply)",
                                     cfg.corpora[i].name, cfg.corpora[i].enabled ? "enabled" : "disabled");
                            found = true;
                            break;
                        }
                    }
                    if (!found) snprintf(hud_notice, sizeof(hud_notice), "Corpus not found");
                    hud_notice_until = now + 3.0;
                    prompt_mode = PROMPT_NONE;
                } else if (prompt_mode == PROMPT_REMOVE_CORPUS) {
                    bool found = false;
                    for (size_t i = 0; i < cfg.corpus_count; ++i) {
                        if (strcmp(cfg.corpora[i].name, name) == 0) {
                            for (size_t j = i + 1u; j < cfg.corpus_count; ++j) {
                                cfg.corpora[j - 1u] = cfg.corpora[j];
                            }
                            cfg.corpus_count--;
                            (void)td3_config_save_file(&cfg);
                            snprintf(hud_notice, sizeof(hud_notice), "Removed corpus '%.48s' (restart to apply)", name);
                            found = true;
                            break;
                        }
                    }
                    if (!found) snprintf(hud_notice, sizeof(hud_notice), "Corpus not found");
                    hud_notice_until = now + 3.0;
                    prompt_mode = PROMPT_NONE;
                } else if (prompt_mode == PROMPT_NEW_FOLDER && corpus) {
                    char rel_dir[768];
                    if (prompt_dir[0]) snprintf(rel_dir, sizeof(rel_dir), "%s/%s", prompt_dir, name);
                    else snprintf(rel_dir, sizeof(rel_dir), "%s", name);
                    char abs_dir[1280];
                    snprintf(abs_dir, sizeof(abs_dir), "%s/%s", corpus->root_dir, rel_dir);
                    mkdir_p(abs_dir);
                    if (file_tree) {
                        int32_t dir_ni = td3_file_tree_add_dir(file_tree, rel_dir);
                        if (file_tree->node_count > 0) {
                            tree_rows = (int32_t *)td3_realloc(tree_rows, file_tree->node_count * sizeof(int32_t));
                        }
                        if (dir_ni >= 0) {
                            tree_cursor_node = dir_ni;
                            active_folder_node = dir_ni;
                            tree_open = true;
                            if (tree_rows) {
                                tree_row_count = tree_collect_rows(file_tree, search_len > 0 ? search_doc_mask : NULL,
                                                                   tree_rows, file_tree->node_count);
                                tree_scroll_to_node(tree_rows, tree_row_count, dir_ni,
                                                    tree_row_h, tree_view_h, &tree_scroll_y);
                            }
                        }
                    }
                    snprintf(last_created_dir, sizeof(last_created_dir), "%.511s", rel_dir);
                    snprintf(hud_notice, sizeof(hud_notice), "Folder created: %.100s", rel_dir);
                    hud_notice_until = now + 2.5;
                    prompt_mode = PROMPT_NONE;
                } else if (prompt_mode == PROMPT_NEW_NOTE && corpus) {
                    char fname[300];
                    if (ends_with_md(name)) snprintf(fname, sizeof(fname), "%s", name);
                    else snprintf(fname, sizeof(fname), "%s.md", name);
                    char rel_path[840];
                    if (prompt_dir[0]) snprintf(rel_path, sizeof(rel_path), "%s/%s", prompt_dir, fname);
                    else snprintf(rel_path, sizeof(rel_path), "%s", fname);

                    char abs_path[1400];
                    snprintf(abs_path, sizeof(abs_path), "%s/%s", corpus->root_dir, rel_path);
                    if (access(abs_path, F_OK) == 0) {
                        snprintf(hud_notice, sizeof(hud_notice), "File already exists!");
                        hud_notice_until = now + 2.5;
                    } else {
                        char parent_dir[1400];
                        path_dirname(abs_path, parent_dir, sizeof(parent_dir));
                        mkdir_p(parent_dir);

                        char rel_dir[840] = {0};
                        const char *sl = strrchr(rel_path, '/');
                        if (sl) {
                            size_t rdl = (size_t)(sl - rel_path);
                            if (rdl >= sizeof(rel_dir)) rdl = sizeof(rel_dir) - 1u;
                            memcpy(rel_dir, rel_path, rdl);
                            rel_dir[rdl] = '\0';
                        }
                        const char *base = sl ? (sl + 1u) : rel_path;
                        char title[256];
                        snprintf(title, sizeof(title), "%.255s", base);
                        size_t tl = strlen(title);
                        if (tl >= 3u && strcmp(title + tl - 3u, ".md") == 0) {
                            title[tl - 3u] = '\0';
                        }

                        size_t content_len = 0;
                        char *content = td3_render_doc_template_ex(resolved_template, rel_dir, title, cfg.filename_is_h1, &content_len);

                        char tmp_path[1440];
                        snprintf(tmp_path, sizeof(tmp_path), "%s.td3tmp.%ld", abs_path, (long)getpid());
                        bool wrote = false;
                        FILE *nf = fopen(tmp_path, "wb");
                        if (nf) {
                            wrote = (content_len == 0 || fwrite(content, 1u, content_len, nf) == content_len) &&
                                    (fflush(nf) == 0) &&
                                    (fclose(nf) == 0) &&
                                    (rename(tmp_path, abs_path) == 0);
                            if (!wrote) remove(tmp_path);
                        }

                        if (wrote) {
                            if (editor.loaded && editor.dirty) {
                                editor_save_and_invalidate(&editor, doc_cache, TD3_CLOUD_DOC_SLOTS, now, &save_flash_until);
                            }
                            td3_vec3 init_pos = (selected_node >= 0 && (size_t)selected_node < corpus->node_count)
                                ? td3_vec3_add(corpus->nodes[selected_node].pos3d, (td3_vec3){0.35f, 0.1f, 0.0f})
                                : fly_cam.pos;
                            uint32_t init_cls = (selected_node >= 0 && (size_t)selected_node < corpus->node_count)
                                ? corpus->nodes[selected_node].cluster_id : 0u;
                            int64_t new_doc = td3_corpus_add_doc(corpus, abs_path, rel_path,
                                                                 content, content_len, init_pos, init_cls);
                            if (new_doc >= 0) {
                                size_t new_node = corpus->docs[new_doc].first_chunk;
                                search_mask = (bool *)td3_realloc(search_mask, corpus->node_count * sizeof(bool));
                                search_doc_mask = (bool *)td3_realloc(search_doc_mask, corpus->doc_count * sizeof(bool));
                                memset(search_mask, 0, corpus->node_count * sizeof(bool));
                                memset(search_doc_mask, 0, corpus->doc_count * sizeof(bool));

                                if (embedder && corpus->embeddings && corpus->embed_dim > 0) {
                                    uint32_t qdim = corpus->embed_dim;
                                    const char *qt[1] = {content};
                                    size_t ql[1] = {content_len};
                                    if (td3_embed_batch(embedder, qt, ql, 1u,
                                                        corpus->embeddings + new_node * (size_t)qdim, &qdim)) {
                                        bool *amask = (bool *)td3_calloc(corpus->node_count, sizeof(bool));
                                        td3_vec3 *pos = (td3_vec3 *)td3_alloc(corpus->node_count * sizeof(td3_vec3));
                                        uint32_t *cls = (uint32_t *)td3_alloc(corpus->node_count * sizeof(uint32_t));
                                        for (size_t i = 0; i < corpus->node_count; ++i) {
                                            amask[i] = (i != new_node);
                                            pos[i] = corpus->nodes[i].pos3d;
                                            cls[i] = corpus->nodes[i].cluster_id;
                                        }
                                        td3_umap_place_incremental(corpus->embeddings, corpus->node_count,
                                                                   corpus->embed_dim, amask, 15u, pos, cls);
                                        corpus->nodes[new_node].pos3d = pos[new_node];
                                        corpus->nodes[new_node].cluster_id = cls[new_node];
                                        td3_free(cls);
                                        td3_free(pos);
                                        td3_free(amask);
                                        (void)td3_cache_save(cache_path, corpus);
                                    }
                                }

                                td3_file_tree_destroy(file_tree);
                                file_tree = td3_file_tree_build(corpus);
                                td3_free(tree_rows);
                                tree_rows = (file_tree && file_tree->node_count > 0)
                                    ? (int32_t *)td3_alloc(file_tree->node_count * sizeof(int32_t)) : NULL;
                                if (file_tree) {
                                    int32_t rev = td3_file_tree_reveal_doc(file_tree, new_doc);
                                    if (rev >= 0) tree_cursor_node = rev;
                                }

                                selected_node = (int64_t)new_node;
                                focus_center_node = (int64_t)new_node;
                                last_selected_doc = -1;
                                card_scroll_y = 0.0f;
                                focus_mode = true;
                                locked_mode = true;
                                td3_vec3 tp = corpus->nodes[new_node].pos3d;
                                capture_focus_frame(&fly_cam, tp, &focus_fwd, &focus_right, &focus_up);
                                auto_look_at = tp;
                                auto_goal_pos = td3_vec3_sub(tp, td3_vec3_scale(focus_fwd, 2.65f));
                                autopilot = true;

                                td3_editor_load(&editor, abs_path, new_doc, content, content_len);
                                td3_editor_set_cursor(&editor, editor.len, false);
                                edit_mode = true;
                                edit_scroll_to_cursor = true;
                                edit_layout = NULL;
                            }
                            snprintf(hud_notice, sizeof(hud_notice), "Created: %.110s", rel_path);
                            hud_notice_until = now + 2.5;
                        } else {
                            snprintf(hud_notice, sizeof(hud_notice), "Failed to create file");
                            hud_notice_until = now + 2.5;
                        }
                        td3_free(content);
                    }
                    prompt_mode = PROMPT_NONE;
                }
            }
        } else if (edit_mode) {
            bool ac_handled = false;
            if (wl_ac_active && wl_ac_count > 0 && !wl_ac_dismissed) {
                if (in.key_escape) {
                    wl_ac_dismissed = true;
                    ac_handled = true;
                } else if (in.arrow_down_press) {
                    wl_ac_sel = (wl_ac_sel + 1u) % wl_ac_count;
                    ac_handled = true;
                } else if (in.arrow_up_press) {
                    wl_ac_sel = (wl_ac_sel + wl_ac_count - 1u) % wl_ac_count;
                    ac_handled = true;
                } else if (in.toggle_mode || in.key_enter) {
                    if (wl_ac_sel < wl_ac_count) {
                        int64_t tdi = wl_ac_docs[wl_ac_sel];
                        if (corpus && tdi >= 0 && (size_t)tdi < corpus->doc_count) {
                            td3_wikilink_ac_apply(&editor, wl_ac_open_pos, wl_ac_has_closing,
                                                  corpus->docs[tdi].title);
                            edit_scroll_to_cursor = true;
                        }
                    }
                    wl_ac_active = false;
                    wl_ac_count = 0;
                    wl_ac_dismissed = false;
                    wl_ac_cached_rev = UINT64_MAX;
                    wl_ac_cached_cursor = SIZE_MAX;
                    ac_handled = true;
                }
            }
            if (!ac_handled && in.key_escape) {
                edit_mode = false;
                wl_ac_active = false;
                wl_ac_dismissed = false;
                wl_ac_cached_rev = UINT64_MAX;
                wl_ac_cached_cursor = SIZE_MAX;
            } else if (!ac_handled) {
                size_t prev_cur = editor.cursor;
                uint64_t prev_rev = editor.revision;
                if (in.key_ctrl_s) {
                    if (editor_save_and_invalidate_toast(&editor, doc_cache, TD3_CLOUD_DOC_SLOTS, now, &save_flash_until,
                                                         hud_notice, sizeof(hud_notice), &hud_notice_lvl, &hud_notice_until)) {
                        editor_post_save_live_update(&editor, corpus, embedder, &reembed,
                                                     &file_tree, &tree_rows, &tree_cursor_node);
                    }
                }
                if (in.key_ctrl_z) td3_editor_undo(&editor);
                if (in.key_ctrl_y) td3_editor_redo(&editor);
                if (in.key_ctrl_a) td3_editor_select_all(&editor);
                if (in.key_ctrl_c) td3_editor_copy(&editor);
                if (in.key_ctrl_x) td3_editor_cut(&editor);
                if (in.key_ctrl_v) td3_editor_paste(&editor);
                if (in.arrow_left_press) td3_editor_move_left(&editor, in.key_shift);
                if (in.arrow_right_press) td3_editor_move_right(&editor, in.key_shift);
                if (in.arrow_up_press) td3_editor_move_up(&editor, in.key_shift);
                if (in.arrow_down_press) td3_editor_move_down(&editor, in.key_shift);
                if (in.key_home) td3_editor_move_home(&editor, in.key_shift);
                if (in.key_end) td3_editor_move_end(&editor, in.key_shift);
                if (in.key_backspace) td3_editor_backspace(&editor);
                if (in.key_delete) td3_editor_delete(&editor);
                if (in.key_ctrl_enter && edit_doc && editor.loaded && cfg.exec_enabled) {
                    uint32_t fi = 0;
                    for (const td3_block *b = edit_doc->first_block; b; b = b->next) {
                        if (b->kind != TD3_BLK_CODE_FENCE) continue;
                        uint32_t cur_fi = fi++;
                        if (editor.cursor < b->byte_start || editor.cursor > b->byte_end) continue;
                        td3_fence_exec_opts fo;
                        td3_exec_parse_fence_info(b->info, b->info_len, &fo);
                        const td3_exec_runner *rn = td3_config_find_exec_runner(&cfg, fo.lang);
                        if (rn) {
                            char ddir[1024];
                            path_dirname(editor.path, ddir, sizeof(ddir));
                            bool is_vol = td3_exec_is_volatile(&cfg, &fo);
                            if (code_exec_job_start(&exec_job, rn, editor.doc_idx, cur_fi, is_vol, b->byte_end, fo.format,
                                                    b->text, b->text_len, editor.path, ddir,
                                                    cfg.exec_timeout_sec, cfg.exec_max_output)) {
                                snprintf(hud_notice, sizeof(hud_notice), "Running %s block...", fo.lang);
                            }
                        } else {
                            snprintf(hud_notice, sizeof(hud_notice), "No runner for '%.32s'", fo.lang);
                        }
                        hud_notice_until = now + 2.5;
                        break;
                    }
                } else if (in.key_enter) td3_editor_insert(&editor, "\n", 1u);
                if (in.toggle_mode) td3_editor_insert(&editor, "  ", 2u);
                if (in.text_len > 0) td3_editor_insert(&editor, in.text_buf, in.text_len);
                if (editor.cursor != prev_cur || editor.revision != prev_rev) {
                    edit_scroll_to_cursor = true;
                }
            }
            /* Refresh [[wikilink]] autocomplete candidates only when editor rev/cursor changes */
            if (edit_mode && corpus && editor.loaded) {
                if (editor.revision != wl_ac_cached_rev || editor.cursor != wl_ac_cached_cursor) {
                    wl_ac_cached_rev = editor.revision;
                    wl_ac_cached_cursor = editor.cursor;
                    const char *ac_pref = NULL;
                    size_t ac_plen = 0;
                    size_t open_p = 0;
                    bool has_cl = false;
                    if (td3_wikilink_ac_extract(editor.text, editor.len, editor.cursor,
                                                &open_p, &ac_pref, &ac_plen, &has_cl)) {
                        if (open_p != wl_ac_last_open || in.text_len > 0) {
                            wl_ac_dismissed = false;
                            wl_ac_sel = 0;
                        }
                        wl_ac_last_open = open_p;
                        wl_ac_open_pos = open_p;
                        wl_ac_has_closing = has_cl;
                        wl_ac_active = !wl_ac_dismissed;
                        if (wl_ac_active) {
                            char qbuf[128];
                            size_t qn = ac_plen < sizeof(qbuf) - 1u ? ac_plen : sizeof(qbuf) - 1u;
                            memcpy(qbuf, ac_pref, qn);
                            qbuf[qn] = '\0';
                            int best_scores[8];
                            size_t bc = 0;
                            for (size_t di = 0; di < corpus->doc_count; ++di) {
                                if (corpus->docs[di].deleted) continue;
                                const char *tt = corpus->docs[di].title;
                                if (!tt || !tt[0]) continue;
                                int sc = td3_fuzzy_match(qbuf, tt);
                                if (sc <= 0) continue;
                                if ((int64_t)di == editor.doc_idx && sc > 1) sc -= 1;
                                if (bc < 8u || sc > best_scores[bc - 1u]) {
                                    size_t pos = bc < 8u ? bc++ : 7u;
                                    while (pos > 0 && best_scores[pos - 1u] < sc) {
                                        best_scores[pos] = best_scores[pos - 1u];
                                        wl_ac_docs[pos] = wl_ac_docs[pos - 1u];
                                        pos--;
                                    }
                                    best_scores[pos] = sc;
                                    wl_ac_docs[pos] = (int64_t)di;
                                }
                            }
                            wl_ac_count = bc;
                            if (wl_ac_sel >= wl_ac_count) wl_ac_sel = 0;
                        } else {
                            wl_ac_count = 0;
                        }
                    } else {
                        wl_ac_active = false;
                        wl_ac_dismissed = false;
                        wl_ac_last_open = SIZE_MAX;
                        wl_ac_count = 0;
                    }
                }
            } else {
                wl_ac_active = false;
                wl_ac_count = 0;
                wl_ac_cached_rev = UINT64_MAX;
                wl_ac_cached_cursor = SIZE_MAX;
            }
            if (corpus) {
                if (!over_left && in.scroll_dy != 0.0f) card_scroll_y += in.scroll_dy * 48.0f;
                if (in.key_page_down) card_scroll_y += 620.0f * dt;
                if (in.key_page_up) card_scroll_y -= 620.0f * dt;
                if (card_scroll_y < 0.0f) card_scroll_y = 0.0f;
            } else {
                left_scroll_y += in.scroll_dy * 32.0f;
                if (left_scroll_y < 0.0f) left_scroll_y = 0.0f;
            }
        } else if (search_active) {
            if (in.key_escape) {
                search_active = false;
            } else if (in.key_backspace) {
                while (search_len > 0 && ((unsigned char)search_buf[search_len - 1u] & 0xC0u) == 0x80u) {
                    search_len--;
                }
                if (search_len > 0) search_len--;
                search_buf[search_len] = '\0';
                if (corpus) {
                    memset(search_mask, 0, corpus->node_count * sizeof(bool));
                    memset(search_doc_mask, 0, corpus->doc_count * sizeof(bool));
                    if (search_len > 0) {
                        hit_count = td3_corpus_hybrid_search(corpus, search_buf, NULL, 32u, hit_indices, hit_sims);
                        for (size_t h = 0; h < hit_count; ++h) {
                            search_mask[hit_indices[h]] = true;
                            search_doc_mask[corpus->nodes[hit_indices[h]].doc_idx] = true;
                        }
                    } else {
                        hit_count = 0;
                    }
                }
            } else if (in.key_enter) {
                search_active = false;
                if (corpus && search_len > 0) {
                    float qvec[4096];
                    bool has_qvec = false;
                    if (embedder && corpus->embed_dim > 0) {
                        uint32_t qdim = corpus->embed_dim;
                        const char *qtexts[1] = {search_buf};
                        size_t qlens[1] = {search_len};
                        has_qvec = td3_embed_batch(embedder, qtexts, qlens, 1u, qvec, &qdim);
                    }
                    hit_count = td3_corpus_hybrid_search(corpus, search_buf, has_qvec ? qvec : NULL,
                                                         32u, hit_indices, hit_sims);
                    memset(search_mask, 0, corpus->node_count * sizeof(bool));
                    memset(search_doc_mask, 0, corpus->doc_count * sizeof(bool));
                    for (size_t h = 0; h < hit_count; ++h) {
                        search_mask[hit_indices[h]] = true;
                        search_doc_mask[corpus->nodes[hit_indices[h]].doc_idx] = true;
                    }
                    if (hit_count > 0) {
                        int64_t nc = (int64_t)hit_indices[0];
                        if (focus_mode && focus_center_node != nc && prev_vis_count > 0) {
                            memcpy(swap_from_cards, prev_vis_cards, prev_vis_count * sizeof(card_vis_state));
                            swap_from_count = prev_vis_count;
                            swap_t = 0.0f;
                        }
                        selected_node = nc;
                        focus_center_node = nc;
                        card_scroll_y = 0.0f;
                        locked_mode = false;
                        td3_vec3 tp = corpus->nodes[hit_indices[0]].pos3d;
                        focus_mode = true;
                        capture_focus_frame(&fly_cam, tp, &focus_fwd, &focus_right, &focus_up);
                        auto_look_at = tp;
                        auto_goal_pos = td3_vec3_sub(tp, td3_vec3_scale(focus_fwd, 3.5f));
                        autopilot = true;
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
                    memset(search_doc_mask, 0, corpus->doc_count * sizeof(bool));
                    hit_count = td3_corpus_hybrid_search(corpus, search_buf, NULL, 32u, hit_indices, hit_sims);
                    for (size_t h = 0; h < hit_count; ++h) {
                        search_mask[hit_indices[h]] = true;
                        search_doc_mask[corpus->nodes[hit_indices[h]].doc_idx] = true;
                    }
                }
            }
        } else {
            if ((in.key_backspace || in.key_hist_back || in.key_hist_fwd) && corpus) {
                bool go_fwd = in.key_hist_fwd;
                const char *hpath = NULL;
                int64_t hdoc = -1;
                for (int tries = 0; tries < 64; ++tries) {
                    hpath = go_fwd ? td3_history_forward(&nav_hist) : td3_history_back(&nav_hist);
                    if (!hpath) break;
                    hdoc = corpus_find_doc_by_path(corpus, hpath);
                    if (hdoc >= 0) {
                        size_t cand_node = corpus->docs[hdoc].first_chunk;
                        if (focus_mode && (int64_t)cand_node == focus_center_node) continue;
                        break;
                    }
                }
                if (hdoc >= 0 && (size_t)hdoc < corpus->doc_count) {
                    size_t prev_node = corpus->docs[hdoc].first_chunk;
                    if (prev_node < corpus->node_count) {
                        if (focus_mode && focus_center_node != (int64_t)prev_node && prev_vis_count > 0) {
                            memcpy(swap_from_cards, prev_vis_cards, prev_vis_count * sizeof(card_vis_state));
                            swap_from_count = prev_vis_count;
                            swap_t = 0.0f;
                        }
                        bool was_focus = focus_mode;
                        selected_node = (int64_t)prev_node;
                        focus_center_node = (int64_t)prev_node;
                        card_scroll_y = 0.0f;
                        focus_mode = true;
                        td3_vec3 tp = corpus->nodes[prev_node].pos3d;
                        if (!was_focus) {
                            capture_focus_frame(&fly_cam, tp, &focus_fwd, &focus_right, &focus_up);
                        }
                        auto_look_at = tp;
                        float vdist = locked_mode ? 2.65f : 3.5f;
                        auto_goal_pos = td3_vec3_sub(tp, td3_vec3_scale(focus_fwd, vdist));
                        autopilot = true;
                        skip_hist_record = true;
                    }
                }
            }
            if (in.key_escape) {
                if (corpus && locked_mode) {
                    locked_mode = false;
                    if (focus_center_node >= 0 && (size_t)focus_center_node < corpus->node_count) {
                        td3_vec3 tp = corpus->nodes[focus_center_node].pos3d;
                        auto_look_at = tp;
                        auto_goal_pos = td3_vec3_sub(tp, td3_vec3_scale(focus_fwd, 3.5f));
                        autopilot = true;
                    }
                } else if (corpus && search_len > 0) {
                    search_len = 0;
                    search_buf[0] = '\0';
                    hit_count = 0;
                    memset(search_mask, 0, corpus->node_count * sizeof(bool));
                    memset(search_doc_mask, 0, corpus->doc_count * sizeof(bool));
                } else if (corpus && focus_mode) {
                    focus_mode = false;
                    td3_vec3 fwd_cur;
                    td3_fly_camera_basis(&fly_cam, &fwd_cur, NULL, NULL);
                    auto_look_at = td3_vec3_add(fly_cam.pos, td3_vec3_scale(fwd_cur, 4.0f));
                    auto_goal_pos = td3_vec3_sub(fly_cam.pos, td3_vec3_scale(fwd_cur, 5.0f));
                    autopilot = true;
                } else if (corpus && nearest_dist < 4.5f) {
                    td3_vec3 fwd_cur;
                    td3_fly_camera_basis(&fly_cam, &fwd_cur, NULL, NULL);
                    auto_look_at = td3_vec3_add(fly_cam.pos, td3_vec3_scale(fwd_cur, 4.0f));
                    auto_goal_pos = td3_vec3_sub(fly_cam.pos, td3_vec3_scale(fwd_cur, 10.0f));
                    autopilot = true;
                } else {
                    if (!cfg.auto_save && editor.loaded && editor.dirty) {
                        prompt_mode = PROMPT_UNSAVED_CONFIRM;
                        unsaved_pending_act = UNSAVED_ACT_QUIT;
                        unsaved_target_doc = -1;
                    } else {
                        break;
                    }
                }
            }
            if (in.key_space && corpus) {
                if (locked_mode) {
                    locked_mode = false;
                    if (focus_center_node >= 0 && (size_t)focus_center_node < corpus->node_count) {
                        td3_vec3 tp = corpus->nodes[focus_center_node].pos3d;
                        auto_look_at = tp;
                        auto_goal_pos = td3_vec3_sub(tp, td3_vec3_scale(focus_fwd, 3.5f));
                        autopilot = true;
                    }
                } else if (focus_mode) {
                    focus_mode = false;
                } else {
                    td3_vec3 fwd_cur;
                    td3_fly_camera_basis(&fly_cam, &fwd_cur, NULL, NULL);
                    int64_t pick = selected_node;
                    float best_score = 1e9f;
                    for (size_t i = 0; i < corpus->node_count; ++i) {
                        td3_vec3 to_n = td3_vec3_sub(corpus->nodes[i].pos3d, fly_cam.pos);
                        float d = td3_vec3_len(to_n);
                        if (d > 16.0f || d < 0.05f) continue;
                        float dot_f = td3_vec3_dot(td3_vec3_scale(to_n, 1.0f / d), fwd_cur);
                        if (dot_f < 0.25f) continue;
                        float score = d * (1.0f + 2.5f * (1.0f - dot_f));
                        if (score < best_score) {
                            best_score = score;
                            pick = (int64_t)i;
                        }
                    }
                    if (pick >= 0 && (size_t)pick < corpus->node_count) {
                        selected_node = pick;
                        focus_center_node = pick;
                        card_scroll_y = 0.0f;
                        td3_vec3 tp = corpus->nodes[pick].pos3d;
                        focus_mode = true;
                        capture_focus_frame(&fly_cam, tp, &focus_fwd, &focus_right, &focus_up);
                        auto_look_at = tp;
                        auto_goal_pos = td3_vec3_sub(tp, td3_vec3_scale(focus_fwd, 3.5f));
                        autopilot = true;
                    }
                }
            }
            if (corpus && focus_mode && !locked_mode && (in.nav_left || in.nav_right || in.nav_up || in.nav_down) && last_dome_count > 1) {
                float cur_az = 0.0f, cur_el = 0.0f;
                for (size_t s = 0; s < last_dome_count; ++s) {
                    if ((int64_t)last_dome_slots[s].node_idx == selected_node) {
                        cur_az = last_dome_slots[s].az;
                        cur_el = last_dome_slots[s].el;
                        break;
                    }
                }
                float dx = (in.nav_right ? 1.0f : 0.0f) - (in.nav_left ? 1.0f : 0.0f);
                float dy = (in.nav_up ? 1.0f : 0.0f) - (in.nav_down ? 1.0f : 0.0f);
                float best_score = 1e9f;
                int64_t best_node = -1;
                for (size_t s = 0; s < last_dome_count; ++s) {
                    if ((int64_t)last_dome_slots[s].node_idx == selected_node) continue;
                    float daz = last_dome_slots[s].az - cur_az;
                    float del = last_dome_slots[s].el - cur_el;
                    float fwd_p = daz * dx + del * dy;
                    if (fwd_p <= 0.04f) continue;
                    float perp_p = -daz * dy + del * dx;
                    float score = fwd_p + 2.2f * fabsf(perp_p);
                    if (score < best_score) {
                        best_score = score;
                        best_node = (int64_t)last_dome_slots[s].node_idx;
                    }
                }
                if (best_node >= 0) {
                    selected_node = best_node;
                }
            }
            if (in.key_i && ((corpus && locked_mode && focus_center_node >= 0 && (size_t)focus_center_node < corpus->node_count) ||
                             (!corpus && opts.file_path))) {
                int64_t di = corpus ? (int64_t)corpus->nodes[focus_center_node].doc_idx : 0;
                if (corpus && !cfg.auto_save && editor.loaded && editor.dirty && editor.doc_idx != di) {
                    prompt_mode = PROMPT_UNSAVED_CONFIRM;
                    unsaved_pending_act = UNSAVED_ACT_SWITCH_DOC;
                    unsaved_target_doc = di;
                } else {
                    if (corpus && cfg.auto_save && editor.loaded && editor.dirty && editor.doc_idx != di) {
                        (void)editor_save_and_invalidate_toast(&editor, doc_cache, TD3_CLOUD_DOC_SLOTS, now, &save_flash_until,
                                                               hud_notice, sizeof(hud_notice), &hud_notice_lvl, &hud_notice_until);
                    }
                    editor_ensure_doc_loaded(&editor, corpus, di, opts.file_path, single_buf,
                                             doc_cache, TD3_CLOUD_DOC_SLOTS, now, &save_flash_until);
                    if (editor.loaded) {
                        edit_mode = true;
                        edit_scroll_to_cursor = true;
                    }
                }
            }
            if (in.key_ctrl_s && editor.loaded && editor.dirty) {
                if (editor_save_and_invalidate_toast(&editor, doc_cache, TD3_CLOUD_DOC_SLOTS, now, &save_flash_until,
                                                     hud_notice, sizeof(hud_notice), &hud_notice_lvl, &hud_notice_until)) {
                    editor_post_save_live_update(&editor, corpus, embedder, &reembed,
                                                 &file_tree, &tree_rows, &tree_cursor_node);
                }
            }
            if (in.key_ctrl_n && corpus) {
                if (!cfg.auto_save && editor.loaded && editor.dirty) {
                    prompt_mode = PROMPT_UNSAVED_CONFIRM;
                    unsaved_pending_act = UNSAVED_ACT_NEW_NOTE;
                    unsaved_target_doc = -1;
                } else {
                    resolve_target_folder(corpus, file_tree, tree_cursor_node, selected_node,
                                          last_created_dir, prompt_dir, sizeof(prompt_dir));
                    prompt_buf[0] = '\0';
                    prompt_len = 0;
                    prompt_mode = PROMPT_NEW_NOTE;
                }
            } else if (in.key_ctrl_shift_n && corpus) {
                resolve_target_folder(corpus, file_tree, tree_cursor_node, selected_node,
                                      last_created_dir, prompt_dir, sizeof(prompt_dir));
                prompt_buf[0] = '\0';
                prompt_len = 0;
                prompt_mode = PROMPT_NEW_FOLDER;
            } else if (in.key_f2 && corpus && selected_node >= 0 && (size_t)selected_node < corpus->node_count) {
                int64_t rdi = (int64_t)corpus->nodes[selected_node].doc_idx;
                if (!corpus->docs[rdi].deleted) {
                    prompt_doc_idx = rdi;
                    path_stem(corpus->docs[rdi].rel_path, prompt_buf, sizeof(prompt_buf));
                    prompt_len = strlen(prompt_buf);
                    prompt_mode = PROMPT_RENAME_NOTE;
                }
            } else if (in.key_delete && corpus && selected_node >= 0 && (size_t)selected_node < corpus->node_count) {
                int64_t ddi = (int64_t)corpus->nodes[selected_node].doc_idx;
                if (!corpus->docs[ddi].deleted) {
                    prompt_doc_idx = ddi;
                    prompt_buf[0] = '\0';
                    prompt_len = 0;
                    prompt_mode = PROMPT_DELETE_CONFIRM;
                }
            }
            if (in.key_slash && corpus) {
                search_active = true;
            }
            if (in.key_l && corpus) {
                show_region_labels = !show_region_labels;
            }
            if (in.key_question) {
                size_t hlen = 0;
                char *hmd = td3_generate_help_markdown(&cmd_reg, &cfg, &hlen);
                if (hmd) {
                    td3_arena_reset(&panel_arena);
                    char *pcopy = (char *)td3_arena_alloc(&panel_arena, hlen + 1u, 1u);
                    memcpy(pcopy, hmd, hlen + 1u);
                    td3_doc *pdoc = td3_parse_document(pcopy, hlen, &panel_arena);
                    panel_layout = td3_layout_document_ex(pdoc, &fonts, 700.0f, NULL, corpus ? corpus->root_dir : NULL, &panel_arena);
                    snprintf(panel_title, sizeof(panel_title), "Help & Keyboard Shortcuts");
                    panel_scroll_y = 0.0f;
                    panel_open = true;
                    td3_free(hmd);
                }
            }
            if (in.toggle_mode) {
                if (corpus) {
                    tree_open = !tree_open;
                    if (tree_open && file_tree && tree_rows) {
                        int32_t revealed = -1;
                        if (selected_node >= 0 && (size_t)selected_node < corpus->node_count) {
                            revealed = td3_file_tree_reveal_doc(file_tree, (int64_t)corpus->nodes[selected_node].doc_idx);
                        }
                        tree_row_count = tree_collect_rows(file_tree, search_len > 0 ? search_doc_mask : NULL, tree_rows, file_tree->node_count);
                        if (revealed >= 0) {
                            tree_cursor_node = revealed;
                        } else if (tree_cursor_node < 0 && tree_row_count > 0) {
                            tree_cursor_node = tree_rows[0];
                        }
                        tree_scroll_to_node(tree_rows, tree_row_count, tree_cursor_node,
                                            tree_row_h, tree_view_h, &tree_scroll_y);
                    }
                } else {
                    single_mode_2d = !single_mode_2d;
                }
            }

            bool enter_consumed = false;
            if (corpus && tree_open && file_tree && tree_rows) {
                tree_row_count = tree_collect_rows(file_tree, search_len > 0 ? search_doc_mask : NULL, tree_rows, file_tree->node_count);
                if (tree_row_count > 0 && (in.arrow_up_press || in.arrow_down_press ||
                                           in.arrow_left_press || in.arrow_right_press)) {
                    size_t cur_row = 0;
                    bool found_cur = false;
                    for (size_t r = 0; r < tree_row_count; ++r) {
                        if (tree_rows[r] == tree_cursor_node) {
                            cur_row = r;
                            found_cur = true;
                            break;
                        }
                    }
                    if (!found_cur) {
                        int64_t sel_doc_k = (selected_node >= 0 && (size_t)selected_node < corpus->node_count)
                            ? (int64_t)corpus->nodes[selected_node].doc_idx : -1;
                        for (size_t r = 0; r < tree_row_count; ++r) {
                            const td3_tree_node *rn = &file_tree->nodes[tree_rows[r]];
                            if (!rn->is_dir && rn->doc_idx == sel_doc_k) {
                                cur_row = r;
                                found_cur = true;
                                break;
                            }
                        }
                        tree_cursor_node = tree_rows[cur_row];
                    }

                    if (in.arrow_down_press) {
                        if (found_cur && cur_row + 1u < tree_row_count) cur_row++;
                        tree_cursor_node = tree_rows[cur_row];
                        active_folder_node = file_tree->nodes[tree_cursor_node].is_dir ? tree_cursor_node : -1;
                        tree_scroll_to_node(tree_rows, tree_row_count, tree_cursor_node,
                                            tree_row_h, tree_view_h, &tree_scroll_y);
                    } else if (in.arrow_up_press) {
                        if (found_cur && cur_row > 0u) cur_row--;
                        tree_cursor_node = tree_rows[cur_row];
                        active_folder_node = file_tree->nodes[tree_cursor_node].is_dir ? tree_cursor_node : -1;
                        tree_scroll_to_node(tree_rows, tree_row_count, tree_cursor_node,
                                            tree_row_h, tree_view_h, &tree_scroll_y);
                    } else if (in.arrow_right_press) {
                        td3_tree_node *tn = &file_tree->nodes[tree_cursor_node];
                        if (tn->is_dir) {
                            if (!tn->expanded) {
                                tn->expanded = true;
                                active_folder_node = tree_cursor_node;
                            } else if (tn->first_child >= 0) {
                                tree_cursor_node = tn->first_child;
                                active_folder_node = file_tree->nodes[tree_cursor_node].is_dir ? tree_cursor_node : -1;
                            }
                            tree_row_count = tree_collect_rows(file_tree, search_len > 0 ? search_doc_mask : NULL, tree_rows, file_tree->node_count);
                            tree_scroll_to_node(tree_rows, tree_row_count, tree_cursor_node,
                                                tree_row_h, tree_view_h, &tree_scroll_y);
                        } else if (tn->doc_idx >= 0 && (size_t)tn->doc_idx < corpus->doc_count) {
                            active_folder_node = -1;
                            size_t tnode = corpus->docs[tn->doc_idx].first_chunk;
                            if (focus_mode && focus_center_node != (int64_t)tnode && prev_vis_count > 0) {
                                memcpy(swap_from_cards, prev_vis_cards, prev_vis_count * sizeof(card_vis_state));
                                swap_from_count = prev_vis_count;
                                swap_t = 0.0f;
                            }
                            bool was_focus = focus_mode;
                            selected_node = (int64_t)tnode;
                            focus_center_node = (int64_t)tnode;
                            card_scroll_y = 0.0f;
                            locked_mode = false;
                            focus_mode = true;
                            td3_vec3 tp = corpus->nodes[tnode].pos3d;
                            if (!was_focus) {
                                capture_focus_frame(&fly_cam, tp, &focus_fwd, &focus_right, &focus_up);
                            }
                            auto_look_at = tp;
                            auto_goal_pos = td3_vec3_sub(tp, td3_vec3_scale(focus_fwd, 3.5f));
                            autopilot = true;
                        }
                    } else if (in.arrow_left_press) {
                        td3_tree_node *tn = &file_tree->nodes[tree_cursor_node];
                        if (tn->is_dir && tn->expanded) {
                            tn->expanded = false;
                            active_folder_node = tree_cursor_node;
                        } else if (tn->parent >= 0) {
                            tree_cursor_node = tn->parent;
                            active_folder_node = tree_cursor_node;
                        }
                        tree_row_count = tree_collect_rows(file_tree, search_len > 0 ? search_doc_mask : NULL, tree_rows, file_tree->node_count);
                        tree_scroll_to_node(tree_rows, tree_row_count, tree_cursor_node,
                                            tree_row_h, tree_view_h, &tree_scroll_y);
                    }
                }

                if (in.key_enter && tree_cursor_node >= 0 && (size_t)tree_cursor_node < file_tree->node_count) {
                    td3_tree_node *tn = &file_tree->nodes[tree_cursor_node];
                    if (tn->is_dir) {
                        tn->expanded = !tn->expanded;
                        active_folder_node = tn->expanded ? tree_cursor_node : -1;
                        tree_row_count = tree_collect_rows(file_tree, search_len > 0 ? search_doc_mask : NULL, tree_rows, file_tree->node_count);
                        tree_scroll_to_node(tree_rows, tree_row_count, tree_cursor_node,
                                            tree_row_h, tree_view_h, &tree_scroll_y);
                        enter_consumed = true;
                    } else if (tn->doc_idx >= 0 && (size_t)tn->doc_idx < corpus->doc_count) {
                        int64_t sel_doc_k = (selected_node >= 0 && (size_t)selected_node < corpus->node_count)
                            ? (int64_t)corpus->nodes[selected_node].doc_idx : -1;
                        if (tn->doc_idx != sel_doc_k) {
                            active_folder_node = -1;
                            size_t tnode = corpus->docs[tn->doc_idx].first_chunk;
                            if (focus_mode && focus_center_node != (int64_t)tnode && prev_vis_count > 0) {
                                memcpy(swap_from_cards, prev_vis_cards, prev_vis_count * sizeof(card_vis_state));
                                swap_from_count = prev_vis_count;
                                swap_t = 0.0f;
                            }
                            bool was_focus = focus_mode;
                            selected_node = (int64_t)tnode;
                            focus_center_node = (int64_t)tnode;
                            card_scroll_y = 0.0f;
                            locked_mode = false;
                            focus_mode = true;
                            td3_vec3 tp = corpus->nodes[tnode].pos3d;
                            if (!was_focus) {
                                capture_focus_frame(&fly_cam, tp, &focus_fwd, &focus_right, &focus_up);
                            }
                            auto_look_at = tp;
                            auto_goal_pos = td3_vec3_sub(tp, td3_vec3_scale(focus_fwd, 3.5f));
                            autopilot = true;
                            enter_consumed = true;
                        }
                    }
                }
            }

            if (!enter_consumed && in.key_enter && corpus && selected_node >= 0 && (size_t)selected_node < corpus->node_count) {
                if (focus_mode && selected_node == focus_center_node) {
                    locked_mode = true;
                    td3_vec3 tp = corpus->nodes[focus_center_node].pos3d;
                    auto_look_at = tp;
                    auto_goal_pos = td3_vec3_sub(tp, td3_vec3_scale(focus_fwd, 2.65f));
                    autopilot = true;
                } else {
                    bool was_focus = focus_mode;
                    if (focus_mode && focus_center_node != selected_node && prev_vis_count > 0) {
                        memcpy(swap_from_cards, prev_vis_cards, prev_vis_count * sizeof(card_vis_state));
                        swap_from_count = prev_vis_count;
                        swap_t = 0.0f;
                    }
                    focus_center_node = selected_node;
                    card_scroll_y = 0.0f;
                    td3_vec3 tp = corpus->nodes[selected_node].pos3d;
                    focus_mode = true;
                    if (!was_focus) {
                        capture_focus_frame(&fly_cam, tp, &focus_fwd, &focus_right, &focus_up);
                    }
                    auto_look_at = tp;
                    auto_goal_pos = td3_vec3_sub(tp, td3_vec3_scale(focus_fwd, 3.5f));
                    autopilot = true;
                }
            }

            if (corpus) {
                if (locked_mode) {
                    if (!over_left) card_scroll_y += in.scroll_dy * 48.0f;
                    if (in.key_page_down) card_scroll_y += 620.0f * dt;
                    if (in.key_page_up) card_scroll_y -= 620.0f * dt;
                    if (!in.key_alt && (in.key_s || (!tree_open && in.arrow_down))) card_scroll_y += 520.0f * dt;
                    if (!in.key_alt && (in.key_w || (!tree_open && in.arrow_up))) card_scroll_y -= 520.0f * dt;
                    if (card_scroll_y < 0.0f) card_scroll_y = 0.0f;
                } else {
                    float prox_speed = nearest_dist * 0.70f;
                    if (prox_speed < 0.75f) prox_speed = 0.75f;
                    if (prox_speed > 22.0f) prox_speed = 22.0f;

                    if (!over_left && (in.orbit_dx != 0.0f || in.orbit_dy != 0.0f)) {
                        autopilot = false;
                        if (in.key_alt && selected_node >= 0 && (size_t)selected_node < corpus->node_count) {
                            td3_fly_camera_orbit_pivot(&fly_cam, corpus->nodes[selected_node].pos3d,
                                                       in.orbit_dx * 0.005f, in.orbit_dy * 0.005f);
                        } else {
                            td3_fly_camera_look(&fly_cam, in.orbit_dx * 0.0038f, -in.orbit_dy * 0.0038f);
                        }
                    }
                    if (!over_left && (in.pan_dx != 0.0f || in.pan_dy != 0.0f)) {
                        autopilot = false;
                        td3_vec3 r_ax, u_ax;
                        td3_fly_camera_basis(&fly_cam, NULL, &r_ax, &u_ax);
                        float ps = prox_speed * 0.0022f;
                        fly_cam.pos = td3_vec3_add(fly_cam.pos, td3_vec3_scale(r_ax, -in.pan_dx * ps));
                        fly_cam.pos = td3_vec3_add(fly_cam.pos, td3_vec3_scale(u_ax, in.pan_dy * ps));
                    }
                    if (!over_left && in.scroll_dy != 0.0f) {
                        autopilot = false;
                        float local_x = in.pointer_fb_x - (float)split_x;
                        float ndc_x = (local_x / (float)right_w) * 2.0f - 1.0f;
                        float ndc_y = (in.pointer_fb_y / (float)fb_h) * 2.0f - 1.0f;
                        td3_vec3 ray = td3_fly_camera_ray(&fly_cam, ndc_x, ndc_y, right_aspect);
                        fly_cam.vel = td3_vec3_add(fly_cam.vel, td3_vec3_scale(ray, -in.scroll_dy * prox_speed * 1.9f));
                    }

                    float boost = in.key_shift ? 3.0f : 1.0f;
                    float accel = prox_speed * boost * 6.5f;
                    bool move_fwd = in.key_w || (!tree_open && in.arrow_up);
                    bool move_bck = in.key_s || (!tree_open && in.arrow_down);
                    bool move_rgt = in.key_d || (!tree_open && in.arrow_right);
                    bool move_lft = in.key_a || (!tree_open && in.arrow_left);
                    float fwd_in = in.key_alt ? 0.0f : ((move_fwd ? 1.0f : 0.0f) - (move_bck ? 1.0f : 0.0f));
                    float rgt_in = in.key_alt ? 0.0f : ((move_rgt ? 1.0f : 0.0f) - (move_lft ? 1.0f : 0.0f));
                    float up_in = (in.key_r ? 1.0f : 0.0f) - (in.key_f ? 1.0f : 0.0f);
                    float yaw_in = (in.key_e ? 1.0f : 0.0f) - (in.key_q ? 1.0f : 0.0f);
                    float roll_in = (in.key_c ? 1.0f : 0.0f) - (in.key_z ? 1.0f : 0.0f);
                    if (yaw_in != 0.0f || roll_in != 0.0f) {
                        autopilot = false;
                        td3_fly_camera_rotate_local(&fly_cam, yaw_in * 1.5f * dt, 0.0f, roll_in * 1.8f * dt);
                    }
                    if (in.key_x) {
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

        if (corpus && over_left && file_tree && tree_rows) {
            tree_row_count = tree_collect_rows(file_tree, search_len > 0 ? search_doc_mask : NULL,
                                               tree_rows, file_tree->node_count);
            if (in.scroll_dy != 0.0f) {
                tree_scroll_y += in.scroll_dy * 38.0f * ui_scale;
                if (tree_scroll_y < 0.0f) tree_scroll_y = 0.0f;
            }
            if (in.click_event && in.click_y >= tree_top) {
                int64_t row_i = (int64_t)((in.click_y - tree_top + tree_scroll_y) / tree_row_h);
                if (row_i >= 0 && (size_t)row_i < tree_row_count) {
                    int32_t tn_idx = tree_rows[row_i];
                    tree_cursor_node = tn_idx;
                    td3_tree_node *tn = &file_tree->nodes[tn_idx];
                    if (tn->is_dir) {
                        tn->expanded = !tn->expanded;
                        active_folder_node = tn->expanded ? tn_idx : -1;
                    } else if (tn->doc_idx >= 0 && (size_t)tn->doc_idx < corpus->doc_count) {
                        search_active = false;
                        active_folder_node = -1;
                        size_t tnode = corpus->docs[tn->doc_idx].first_chunk;
                        if (focus_mode && focus_center_node != (int64_t)tnode && prev_vis_count > 0) {
                            memcpy(swap_from_cards, prev_vis_cards, prev_vis_count * sizeof(card_vis_state));
                            swap_from_count = prev_vis_count;
                            swap_t = 0.0f;
                        }
                        bool was_focus = focus_mode;
                        selected_node = (int64_t)tnode;
                        focus_center_node = (int64_t)tnode;
                        card_scroll_y = 0.0f;
                        locked_mode = false;
                        focus_mode = true;
                        td3_vec3 tp = corpus->nodes[tnode].pos3d;
                        if (!was_focus) {
                            capture_focus_frame(&fly_cam, tp, &focus_fwd, &focus_right, &focus_up);
                        }
                        auto_look_at = tp;
                        auto_goal_pos = td3_vec3_sub(tp, td3_vec3_scale(focus_fwd, 3.5f));
                        autopilot = true;
                    }
                }
            }
        }

        if (corpus) {
            if (autopilot) {
                float alerp = 1.0f - expf(-5.5f * dt);
                fly_cam.pos = td3_vec3_add(fly_cam.pos, td3_vec3_scale(td3_vec3_sub(auto_goal_pos, fly_cam.pos), alerp));
                td3_quat target_ori;
                if (focus_mode) {
                    target_ori = td3_quat_look_rotation(focus_fwd, focus_up);
                } else {
                    td3_vec3 cur_up;
                    td3_fly_camera_basis(&fly_cam, NULL, NULL, &cur_up);
                    td3_vec3 look = td3_vec3_normalize(td3_vec3_sub(auto_look_at, fly_cam.pos));
                    target_ori = td3_quat_look_rotation(look, cur_up);
                }
                fly_cam.ori = td3_quat_slerp(fly_cam.ori, target_ori, alerp);
                fly_cam.vel = (td3_vec3){0.0f, 0.0f, 0.0f};
                float pos_err = td3_vec3_len(td3_vec3_sub(auto_goal_pos, fly_cam.pos));
                float qdot = fabsf(fly_cam.ori.x * target_ori.x + fly_cam.ori.y * target_ori.y +
                                   fly_cam.ori.z * target_ori.z + fly_cam.ori.w * target_ori.w);
                if (pos_err < 0.03f && qdot > 0.9998f) {
                    fly_cam.pos = auto_goal_pos;
                    fly_cam.ori = target_ori;
                    autopilot = false;
                }
            } else {
                fly_cam.pos = td3_vec3_add(fly_cam.pos, td3_vec3_scale(fly_cam.vel, dt));
                float damp = expf(-7.0f * dt);
                fly_cam.vel = td3_vec3_scale(fly_cam.vel, damp);
                if (focus_mode && selected_node >= 0 && (size_t)selected_node < corpus->node_count) {
                    float fd = td3_vec3_len(td3_vec3_sub(fly_cam.pos, corpus->nodes[selected_node].pos3d));
                    if (fd > 14.0f) {
                        focus_mode = false;
                    }
                }
            }
            float ftarget = focus_mode ? 1.0f : 0.0f;
            focus_blend += (ftarget - focus_blend) * (1.0f - expf(-7.0f * dt));
            if (!focus_mode && focus_blend < 0.005f) {
                focus_blend = 0.0f;
            }
            if (swap_t < 1.0f) {
                swap_t += dt / 0.36f;
                if (swap_t > 1.0f) swap_t = 1.0f;
            }
            float cam_speed = td3_vec3_len(fly_cam.vel);
            float target_move = (!focus_mode && cam_speed > 0.35f) ? ((cam_speed - 0.35f) / 2.2f) : 0.0f;
            if (target_move > 1.0f) target_move = 1.0f;
            float mrate = (target_move > move_blend) ? 10.0f : 4.5f;
            move_blend += (target_move - move_blend) * (1.0f - expf(-mrate * dt));
            if (target_move <= 0.0f && move_blend < 0.005f) move_blend = 0.0f;
        }

        if (palette_open) {
            int32_t ti_cx_log = 16 + (int32_t)(4u + palette_len) * 9;
            td3_wl_set_text_input(wl, true, ti_cx_log, 64, 2, 22);
        } else if (history_open) {
            int32_t ti_cx_log = 16 + (int32_t)(10u + history_len) * 9;
            td3_wl_set_text_input(wl, true, ti_cx_log, 64, 2, 22);
        } else if (prompt_mode != PROMPT_NONE) {
            int32_t ti_cx_log = 16 + (int32_t)(18u + prompt_len) * 9;
            td3_wl_set_text_input(wl, true, ti_cx_log, 10, 2, 22);
        } else if (search_active) {
            int32_t ti_cx_log = 16 + (int32_t)(8u + search_len) * 9;
            td3_wl_set_text_input(wl, true, ti_cx_log, 10, 2, 22);
        } else if (edit_mode) {
            td3_wl_set_text_input(wl, true, ime_cx_log, ime_cy_log, 2, 22);
        } else {
            td3_wl_set_text_input(wl, false, 16, 10, 2, 22);
        }

        td3_mat4 view_proj = corpus
            ? td3_mat4_mul(td3_fly_camera_proj(&fly_cam, right_aspect), td3_fly_camera_view(&fly_cam))
            : td3_mat4_mul(td3_camera_proj(&cam, right_aspect), td3_camera_view(&cam));
        td3_mat4 hud_proj = td3_mat4_ortho_vk(0.0f, (float)fb_w, 0.0f, (float)fb_h, -1.0f, 1.0f);

        /* Spatial picking: check [[wikilink]] on active 3D card first, then front-most card box, then points */
        if (corpus && !over_left && (in.click_event || in.double_click)) {
            bool consumed_link = false;
            hovered_link[0] = '\0';
            hovered_link_kind = TD3_LINK_NONE;
            if (active_card_valid && active_card_layout && !in.click_event) {
                float hlocal_x = in.pointer_fb_x - (float)split_x;
                if (hlocal_x >= 0.0f && hlocal_x < (float)right_w) {
                    float hndc_x = (hlocal_x / (float)right_w) * 2.0f - 1.0f;
                    float hndc_y = (in.pointer_fb_y / (float)fb_h) * 2.0f - 1.0f;
                    td3_vec3 hray = td3_fly_camera_ray(&fly_cam, hndc_x, hndc_y, right_aspect);
                    td3_vec3 hc_norm = td3_vec3_normalize(td3_vec3_cross(active_card_right, td3_vec3_scale(active_card_down, -1.0f)));
                    float hdenom = td3_vec3_dot(hray, hc_norm);
                    if (fabsf(hdenom) > 1e-4f) {
                        float ht = td3_vec3_dot(td3_vec3_sub(active_card_origin, fly_cam.pos), hc_norm) / hdenom;
                        if (ht > 0.05f) {
                            td3_vec3 hhp = td3_vec3_add(fly_cam.pos, td3_vec3_scale(hray, ht));
                            td3_vec3 hrel = td3_vec3_sub(hhp, active_card_origin);
                            float hlx = td3_vec3_dot(hrel, active_card_right) / active_card_scale;
                            float hly = td3_vec3_dot(hrel, active_card_down) / active_card_scale;
                            if (hlx >= 0.0f && hlx <= active_card_layout->width && hly >= 0.0f && hly <= active_card_view_h) {
                                td3_link_kind hlk = TD3_LINK_NONE;
                                const char *htgt = td3_layout_hit_test_link_ex(active_card_layout, hlx, hly + active_card_scroll_y, &hlk);
                                if (htgt && htgt[0]) {
                                    snprintf(hovered_link, sizeof(hovered_link), "%s", htgt);
                                    hovered_link_kind = hlk;
                                }
                            }
                        }
                    }
                }
            }
            if (in.click_event && !in.double_click && active_card_valid && active_card_layout) {
                float local_x = in.click_x - (float)split_x;
                float ndc_x = (local_x / (float)right_w) * 2.0f - 1.0f;
                float ndc_y = (in.click_y / (float)fb_h) * 2.0f - 1.0f;
                td3_vec3 ray = td3_fly_camera_ray(&fly_cam, ndc_x, ndc_y, right_aspect);
                td3_vec3 c_norm = td3_vec3_normalize(td3_vec3_cross(active_card_right, td3_vec3_scale(active_card_down, -1.0f)));
                float denom = td3_vec3_dot(ray, c_norm);
                if (fabsf(denom) > 1e-4f) {
                    float t_hit = td3_vec3_dot(td3_vec3_sub(active_card_origin, fly_cam.pos), c_norm) / denom;
                    if (t_hit > 0.05f) {
                        td3_vec3 hp = td3_vec3_add(fly_cam.pos, td3_vec3_scale(ray, t_hit));
                        td3_vec3 rel = td3_vec3_sub(hp, active_card_origin);
                        float lx = td3_vec3_dot(rel, active_card_right) / active_card_scale;
                        float ly = td3_vec3_dot(rel, active_card_down) / active_card_scale;
                        if (lx >= 0.0f && lx <= active_card_layout->width && ly >= 0.0f && ly <= active_card_view_h) {
                            td3_link_kind lkind = TD3_LINK_NONE;
                            const char *target = td3_layout_hit_test_link_ex(active_card_layout, lx, ly + active_card_scroll_y, &lkind);
                            bool is_ext = target && (lkind == TD3_LINK_EXTERNAL ||
                                                     strncmp(target, "http://", 7) == 0 ||
                                                     strncmp(target, "https://", 8) == 0 ||
                                                     strncmp(target, "calibre://", 10) == 0 ||
                                                     strncmp(target, "mailto:", 7) == 0);
                            if (lkind == TD3_LINK_RUN_BLOCK && target && corpus &&
                                focus_center_node >= 0 && (size_t)focus_center_node < corpus->node_count &&
                                cfg.exec_enabled) {
                                uint32_t want_fi = (uint32_t)strtoul(target, NULL, 10);
                                int64_t rdi = (int64_t)corpus->nodes[focus_center_node].doc_idx;
                                size_t flen = 0;
                                char *rb = read_file_readonly(corpus->docs[rdi].path, &flen);
                                if (rb) {
                                    td3_arena r_ar;
                                    td3_arena_init(&r_ar, 32u * 1024u);
                                    td3_doc *rdoc = td3_parse_document(rb, flen, &r_ar);
                                    uint32_t fi = 0;
                                    for (const td3_block *bk = rdoc ? rdoc->first_block : NULL; bk; bk = bk->next) {
                                        if (bk->kind != TD3_BLK_CODE_FENCE) continue;
                                        if (fi == want_fi) {
                                            td3_fence_exec_opts fo;
                                            td3_exec_parse_fence_info(bk->info, bk->info_len, &fo);
                                            const td3_exec_runner *rn = td3_config_find_exec_runner(&cfg, fo.lang);
                                            if (rn) {
                                                char ddir[1024];
                                                path_dirname(corpus->docs[rdi].path, ddir, sizeof(ddir));
                                                bool is_vol = td3_exec_is_volatile(&cfg, &fo);
                                                if (code_exec_job_start(&exec_job, rn, rdi, want_fi, is_vol, bk->byte_end,
                                                                        fo.format, bk->text, bk->text_len,
                                                                        corpus->docs[rdi].path, ddir,
                                                                        cfg.exec_timeout_sec, cfg.exec_max_output)) {
                                                    snprintf(hud_notice, sizeof(hud_notice), "Running %s block...", fo.lang);
                                                }
                                            } else {
                                                snprintf(hud_notice, sizeof(hud_notice), "No runner for '%.32s'", fo.lang);
                                            }
                                            hud_notice_until = now + 2.5;
                                            break;
                                        }
                                        fi++;
                                    }
                                    td3_arena_destroy(&r_ar);
                                    td3_free(rb);
                                }
                                consumed_link = true;
                            } else if (is_ext) {
                                if (open_external_url(&cfg, target)) {
                                    snprintf(hud_notice, sizeof(hud_notice), "Opened: %.110s", target);
                                    hud_notice_until = now + 2.5;
                                } else {
                                    snprintf(hud_notice, sizeof(hud_notice), "Link blocked: %.100s", target);
                                    hud_notice_until = now + 2.5;
                                }
                                consumed_link = true;
                            } else if (target) {
                                int64_t tdoc = td3_corpus_resolve_wikilink(corpus, target);
                                if (tdoc >= 0 && (size_t)tdoc < corpus->doc_count) {
                                    if (editor.loaded && editor.dirty && editor.doc_idx != tdoc) {
                                        if (!cfg.auto_save) {
                                            prompt_mode = PROMPT_UNSAVED_CONFIRM;
                                            unsaved_pending_act = UNSAVED_ACT_SWITCH_DOC;
                                            unsaved_target_doc = tdoc;
                                            consumed_link = true;
                                            break;
                                        }
                                        (void)editor_save_and_invalidate_toast(&editor, doc_cache, TD3_CLOUD_DOC_SLOTS, now, &save_flash_until,
                                                                               hud_notice, sizeof(hud_notice), &hud_notice_lvl, &hud_notice_until);
                                    }
                                    edit_mode = false;
                                    size_t tnode = corpus->docs[tdoc].first_chunk;
                                    if (focus_mode && focus_center_node != (int64_t)tnode && prev_vis_count > 0) {
                                        memcpy(swap_from_cards, prev_vis_cards, prev_vis_count * sizeof(card_vis_state));
                                        swap_from_count = prev_vis_count;
                                        swap_t = 0.0f;
                                    }
                                    bool was_focus = focus_mode;
                                    if (search_active || search_len > 0) {
                                        search_active = false;
                                        search_len = 0;
                                        search_buf[0] = '\0';
                                        hit_count = 0;
                                        memset(search_mask, 0, corpus->node_count * sizeof(bool));
                                        memset(search_doc_mask, 0, corpus->doc_count * sizeof(bool));
                                        last_selected_doc = -1;
                                    }
                                    selected_node = (int64_t)tnode;
                                    focus_center_node = (int64_t)tnode;
                                    card_scroll_y = 0.0f;
                                    focus_mode = true;
                                    td3_vec3 tp = corpus->nodes[tnode].pos3d;
                                    if (!was_focus) {
                                        capture_focus_frame(&fly_cam, tp, &focus_fwd, &focus_right, &focus_up);
                                    }
                                    auto_look_at = tp;
                                    float vdist = locked_mode ? 2.65f : 3.5f;
                                    auto_goal_pos = td3_vec3_sub(tp, td3_vec3_scale(focus_fwd, vdist));
                                    autopilot = true;
                                    consumed_link = true;
                                }
                            } else if (locked_mode && focus_center_node >= 0 && (size_t)focus_center_node < corpus->node_count) {
                                int64_t di = (int64_t)corpus->nodes[focus_center_node].doc_idx;
                                editor_ensure_doc_loaded(&editor, corpus, di, opts.file_path, single_buf,
                                                         doc_cache, TD3_CLOUD_DOC_SLOTS, now, &save_flash_until);
                                if (editor.loaded) {
                                    size_t hit_byte = td3_layout_hit_test_byte(
                                        active_card_layout, editor.text, editor.len,
                                        lx, ly + active_card_scroll_y);
                                    td3_editor_set_cursor(&editor, hit_byte, edit_mode && in.key_shift);
                                    edit_mode = true;
                                    edit_scroll_to_cursor = true;
                                    consumed_link = true;
                                }
                            }
                        }
                    }
                }
            }

            if (!consumed_link) {
                int64_t best_i = -1;
                float best_depth = 1e9f;
                for (size_t b = 0; b < last_card_box_count; ++b) {
                    const card_screen_box *cb = &last_card_boxes[b];
                    if (in.click_x >= cb->x0 && in.click_x <= cb->x1 &&
                        in.click_y >= cb->y0 && in.click_y <= cb->y1) {
                        if (cb->depth < best_depth) {
                            best_depth = cb->depth;
                            best_i = (int64_t)cb->node_idx;
                        }
                    }
                }
                if (best_i < 0) {
                    float pick_r = 22.0f * ui_scale;
                    float best_d2 = pick_r * pick_r;
                    for (size_t i = 0; i < corpus->node_count; ++i) {
                        td3_vec3 wp = corpus->nodes[i].pos3d;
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
                }
                if (best_i >= 0) {
                    bool was_focus = focus_mode;
                    if (search_active || search_len > 0) {
                        search_active = false;
                        search_len = 0;
                        search_buf[0] = '\0';
                        hit_count = 0;
                        memset(search_mask, 0, corpus->node_count * sizeof(bool));
                        memset(search_doc_mask, 0, corpus->doc_count * sizeof(bool));
                        last_selected_doc = -1;
                    }
                    if (focus_mode && focus_center_node != best_i && prev_vis_count > 0) {
                        memcpy(swap_from_cards, prev_vis_cards, prev_vis_count * sizeof(card_vis_state));
                        swap_from_count = prev_vis_count;
                        swap_t = 0.0f;
                    }
                    selected_node = best_i;
                    focus_center_node = best_i;
                    card_scroll_y = 0.0f;
                    td3_vec3 tp = corpus->nodes[best_i].pos3d;
                    focus_mode = true;
                    if (in.double_click) {
                        locked_mode = true;
                    }
                    if (!was_focus) {
                        capture_focus_frame(&fly_cam, tp, &focus_fwd, &focus_right, &focus_up);
                    }
                    auto_look_at = tp;
                    float vdist = locked_mode ? 2.65f : 3.5f;
                    auto_goal_pos = td3_vec3_sub(tp, td3_vec3_scale(focus_fwd, vdist));
                    autopilot = true;
                }
            }
        }

        /* Record persistent visit history on any active document transition */
        if (corpus && focus_mode && focus_center_node >= 0 && (size_t)focus_center_node < corpus->node_count) {
            int64_t cur_hd = (int64_t)corpus->nodes[focus_center_node].doc_idx;
            if (cur_hd >= 0 && (size_t)cur_hd < corpus->doc_count && !corpus->docs[cur_hd].deleted) {
                if (cur_hd != last_hist_doc) {
                    if (!skip_hist_record && corpus->docs[cur_hd].path) {
                        td3_history_visit(&nav_hist, corpus->docs[cur_hd].path, (int64_t)time(NULL));
                        if (hist_path[0]) (void)td3_history_save(&nav_hist, hist_path);
                    }
                    last_hist_doc = cur_hd;
                }
            }
        }
        skip_hist_record = false;

        td3_arena_reset(&frame_arena);
        td3_frame_data frame = {
            .view_proj = view_proj,
            .hud_proj = hud_proj,
            .split_x = split_x,
        };

        if (corpus) {
            size_t lcount = base_grid_lines;
            size_t pcount = 0;
            size_t r3_count = 0, t3_count = 0, i3_count = 0;
            size_t lr_count = 0, lt_count = 0;
            size_t hr_count = 0, ht_count = 0;
            int loads_this_frame = 0;

            /* Top HUD bar */
            emit_solid_quad_2d(hud_r_buf, &hr_count, 2048u, 0.0f, 0.0f, (float)fb_w, hud_h,
                               (td3_vec4){0.04f, 0.05f, 0.07f, 0.96f});
            active_card_valid = false;
            active_card_layout = NULL;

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

            /* Promote Tier-3 close-up candidates (Focus Dome or gaze-weighted Free-Fly) */
            bool has_sel_occ = false;
            float occ_x0 = 0.0f, occ_y0 = 0.0f, occ_x1 = 0.0f, occ_y1 = 0.0f;
            bool card_shown_sel = false;
            bool has_dome_cull = false;
            td3_vec3 dome_center = {0.0f, 0.0f, 0.0f};
            float dome_r = 3.65f;
            last_card_box_count = 0;
            card_vis_state cur_vis_cards[TD3_MAX_CLOUD_CARDS];
            size_t cur_vis_count = 0;
            last_dome_count = 0;
            float swap_et = swap_t * swap_t * (3.0f - 2.0f * swap_t);

            card_candidate full_cands[TD3_MAX_CLOUD_CARDS];
            size_t full_count = 0;
            bool is_full_node[TD3_MAX_MID_CARDS] = {0};

            if (selected_node >= 0 && (size_t)selected_node < corpus->node_count) {
                const td3_chunk_node *scn = &corpus->nodes[selected_node];
                int64_t sel_doc_idx = (int64_t)scn->doc_idx;
                if (sel_doc_idx != last_selected_doc) {
                    last_selected_doc = sel_doc_idx;
                    active_folder_node = -1;
                    left_scroll_y = 0.0f;
                    if (file_tree && tree_rows) {
                        int32_t revealed = td3_file_tree_reveal_doc(file_tree, sel_doc_idx);
                        if (revealed >= 0) {
                            tree_cursor_node = revealed;
                        }
                        if (tree_open && revealed >= 0) {
                            size_t vc = tree_collect_rows(file_tree, search_len > 0 ? search_doc_mask : NULL, tree_rows, file_tree->node_count);
                            tree_scroll_to_node(tree_rows, vc, revealed, tree_row_h, tree_view_h, &tree_scroll_y);
                        }
                    }
                }
            }

            {
                /* k-NN semantic neighbors (for Focus mode use focus_center_node) */
                int64_t center_idx = (focus_blend > 0.01f && focus_center_node >= 0 && (size_t)focus_center_node < corpus->node_count)
                    ? focus_center_node : selected_node;
                int64_t center_doc_idx = (center_idx >= 0 && (size_t)center_idx < corpus->node_count)
                    ? (int64_t)corpus->nodes[center_idx].doc_idx : -1;
                size_t nn_idx[TD3_KNN_SEARCH_POOL];
                float nn_sim[TD3_KNN_SEARCH_POOL];
                size_t got = 0;
                if (corpus->embeddings && center_idx >= 0 && (size_t)center_idx < corpus->node_count) {
                    got = td3_knn_search(
                        corpus->embeddings, corpus->node_count, corpus->embed_dim,
                        corpus->embeddings + (size_t)center_idx * (size_t)corpus->embed_dim,
                        TD3_KNN_SEARCH_POOL, (size_t)center_idx, nn_idx, nn_sim
                    );
                }

                td3_vec3 sp = (center_idx >= 0 && (size_t)center_idx < corpus->node_count)
                    ? corpus->nodes[center_idx].pos3d : (td3_vec3){0.0f, 0.0f, 0.0f};
                td3_vec3 back_off = td3_vec3_scale(fwd, 0.08f);

                if (focus_blend > 0.01f && center_idx >= 0 && center_doc_idx >= 0) {
                    /* Concave Sphere Focus Mode: 1 main document centered + up to 20 neighbors packed tighter on inner hemisphere */
                    static const float slot_az[TD3_MAX_SPHERE_NEIGHBORS] = {
                        /* Inner ring (8) */
                        -0.40f,  0.40f, -0.40f,  0.40f, -0.40f,  0.40f,  0.00f,  0.00f,
                        /* Middle ring (8) */
                        -0.65f,  0.65f, -0.65f,  0.65f, -0.65f,  0.65f, -0.65f,  0.65f,
                        /* Outer periphery wings (4) */
                        -0.89f,  0.89f, -0.89f,  0.89f
                    };
                    static const float slot_el[TD3_MAX_SPHERE_NEIGHBORS] = {
                        /* Inner ring (8) */
                         0.21f,  0.21f,  0.00f,  0.00f, -0.21f, -0.21f,  0.41f, -0.41f,
                        /* Middle ring (8) */
                         0.34f,  0.34f,  0.11f,  0.11f, -0.11f, -0.11f, -0.34f, -0.34f,
                        /* Outer periphery wings (4) */
                         0.19f,  0.19f, -0.19f, -0.19f
                    };

                    card_candidate sph_nb[TD3_MAX_SPHERE_NEIGHBORS];
                    size_t sph_count = 0;
                    for (size_t k = 0; k < got && sph_count < TD3_MAX_SPHERE_NEIGHBORS; ++k) {
                        int64_t di = (int64_t)corpus->nodes[nn_idx[k]].doc_idx;
                        if (di == center_doc_idx) continue;
                        bool dup = false;
                        for (size_t j = 0; j < sph_count; ++j) {
                            if (sph_nb[j].doc_idx == di) { dup = true; break; }
                        }
                        if (!dup) {
                            float d = td3_vec3_len(td3_vec3_sub(cam_pos, corpus->nodes[nn_idx[k]].pos3d));
                            sph_nb[sph_count++] = (card_candidate){nn_idx[k], di, d, false};
                        }
                    }
                    if (!corpus->embeddings) {
                        /* Fallback when embeddings are unavailable: sort by distance to focal doc (never camera!) */
                        for (size_t i = 0; i < corpus->node_count; ++i) {
                            int64_t di = (int64_t)corpus->nodes[i].doc_idx;
                            if (di == center_doc_idx) continue;
                            bool dup = false;
                            for (size_t j = 0; j < sph_count; ++j) {
                                if (sph_nb[j].doc_idx == di) { dup = true; break; }
                            }
                            if (dup) continue;
                            float d = td3_vec3_len(td3_vec3_sub(sp, corpus->nodes[i].pos3d));
                            if (sph_count < TD3_MAX_SPHERE_NEIGHBORS) {
                                size_t p = sph_count++;
                                while (p > 0 && sph_nb[p - 1u].dist > d) {
                                    sph_nb[p] = sph_nb[p - 1u];
                                    p--;
                                }
                                sph_nb[p] = (card_candidate){i, di, d, false};
                            } else if (d < sph_nb[TD3_MAX_SPHERE_NEIGHBORS - 1u].dist) {
                                size_t p = TD3_MAX_SPHERE_NEIGHBORS - 1u;
                                while (p > 0 && sph_nb[p - 1u].dist > d) {
                                    sph_nb[p] = sph_nb[p - 1u];
                                    p--;
                                }
                                sph_nb[p] = (card_candidate){i, di, d, false};
                            }
                        }
                    }

                    td3_vec3 sphere_center = td3_vec3_sub(sp, td3_vec3_scale(focus_fwd, 3.5f));
                    const float sphere_r = 3.65f;
                    dome_center = sphere_center;
                    dome_r = sphere_r;
                    has_dome_cull = true;
                    td3_vec3 foc_down = td3_vec3_scale(focus_up, -1.0f);

                    last_dome_slots[last_dome_count++] = (dome_slot_entry){(size_t)center_idx, 0.0f, 0.0f};

                    /* Emit neighbor cards on inner surface of the concave sphere (no yellow connection lines) */
                    for (size_t k = 0; k < sph_count; ++k) {
                        const card_candidate *nc = &sph_nb[k];
                        float az = slot_az[k];
                        float el = slot_el[k];
                        last_dome_slots[last_dome_count++] = (dome_slot_entry){nc->node_idx, az, el};

                        td3_vec3 dir = td3_vec3_normalize(td3_vec3_add(
                            td3_vec3_scale(focus_fwd, cosf(el) * cosf(az)),
                            td3_vec3_add(td3_vec3_scale(focus_right, cosf(el) * sinf(az)),
                                         td3_vec3_scale(focus_up, sinf(el)))
                        ));
                        td3_vec3 sph_pos = td3_vec3_add(sphere_center, td3_vec3_scale(dir, sphere_r));
                        td3_vec3 true_pos = corpus->nodes[nc->node_idx].pos3d;
                        td3_vec3 target_pos = vec3_lerp(true_pos, sph_pos, focus_blend);

                        bool did = false;
                        td3_box *clayout = cloud_doc_cache_get(
                            doc_cache, TD3_CLOUD_DOC_SLOTS, nc->doc_idx, frame_num,
                            &fonts, corpus, cfg.filename_is_h1, cfg.code_header, cur_code_vis, vol_results,
                            loads_this_frame < 6, &did
                        );
                        if (did) loads_this_frame++;
                        if (!clayout) continue;

                        is_card_node[nc->node_idx] = true;
                        td3_vec3 sph_right = td3_vec3_normalize(td3_vec3_cross(dir, focus_up));
                        td3_vec3 sph_up = td3_vec3_normalize(td3_vec3_cross(sph_right, dir));
                        td3_vec3 sph_down = td3_vec3_scale(sph_up, -1.0f);
                        td3_vec3 target_right = vec3_lerp_norm(right, sph_right, focus_blend);
                        td3_vec3 target_down = vec3_lerp_norm(down, sph_down, focus_blend);
                        float target_scale = 0.00095f;

                        td3_vec3 vis_pos = target_pos;
                        td3_vec3 c_right = target_right;
                        td3_vec3 c_down = target_down;
                        float dscale = target_scale;
                        if (swap_t < 1.0f) {
                            const card_vis_state *prev_s = find_vis_state(swap_from_cards, swap_from_count, nc->node_idx);
                            if (prev_s) {
                                vis_pos = vec3_lerp(prev_s->pos, target_pos, swap_et);
                                c_right = vec3_lerp_norm(prev_s->right, target_right, swap_et);
                                c_down = vec3_lerp_norm(prev_s->down, target_down, swap_et);
                                dscale = prev_s->scale + (target_scale - prev_s->scale) * swap_et;
                            } else {
                                td3_vec3 far_pos = td3_vec3_add(sphere_center, td3_vec3_scale(dir, sphere_r + 1.2f));
                                vis_pos = vec3_lerp(far_pos, target_pos, swap_et);
                                dscale = target_scale * (0.45f + 0.55f * swap_et);
                            }
                        }
                        td3_vec3 c_up = td3_vec3_scale(c_down, -1.0f);
                        if (cur_vis_count < TD3_MAX_CLOUD_CARDS) {
                            cur_vis_cards[cur_vis_count++] = (card_vis_state){nc->node_idx, vis_pos, c_right, c_down, dscale};
                        }

                        float clip_y = 390.0f;
                        float ch_px = clayout->height < clip_y ? clayout->height : clip_y;
                        td3_vec3 origin = td3_vec3_add(
                            td3_vec3_sub(vis_pos, td3_vec3_scale(c_right, clayout->width * 0.5f * dscale)),
                            td3_vec3_scale(c_up, ch_px * 0.5f * dscale)
                        );
                        size_t prev_r = r3_count;
                        size_t prev_t = t3_count;
                        td3_layout_emit_3d_window_ex(clayout, origin, c_right, c_down, dscale, 0.0f, clip_y,
                                                     tmp_rects, max_rects, &r3_count,
                                                     tmp_text, max_text, &t3_count,
                                                     img3d_buf, max_imgs, &i3_count);
                        for (size_t i = prev_r; i < r3_count; ++i) {
                            r3_buf[i] = (td3_grid_vertex){tmp_rects[i].pos, tmp_rects[i].color};
                        }
                        for (size_t i = prev_t; i < t3_count; ++i) {
                            t3_buf[i] = (td3_text_vertex){tmp_text[i].pos, tmp_text[i].uv, tmp_text[i].color};
                        }

                        float cw = (clayout->width + 48.0f) * dscale;
                        float ch = (ch_px + 44.0f) * dscale;
                        td3_vec3 corners[4] = {
                            td3_vec3_sub(td3_vec3_add(origin, td3_vec3_scale(c_up, 22.0f * dscale)), td3_vec3_scale(c_right, 24.0f * dscale)),
                            td3_vec3_add(td3_vec3_add(origin, td3_vec3_scale(c_up, 22.0f * dscale)), td3_vec3_scale(c_right, cw - 24.0f * dscale)),
                            td3_vec3_sub(td3_vec3_add(origin, td3_vec3_scale(c_down, ch - 22.0f * dscale)), td3_vec3_scale(c_right, 24.0f * dscale)),
                            td3_vec3_add(td3_vec3_add(origin, td3_vec3_scale(c_down, ch - 22.0f * dscale)), td3_vec3_scale(c_right, cw - 24.0f * dscale)),
                        };
                        float bx0, by0, bx1, by1, bdepth;
                        if (last_card_box_count < TD3_MAX_CLOUD_CARDS &&
                            project_card_box(corners, view_proj, split_x, right_w, fb_h, &bx0, &by0, &bx1, &by1, &bdepth)) {
                            last_card_boxes[last_card_box_count++] = (card_screen_box){bx0, by0, bx1, by1, nc->node_idx, bdepth};
                        }
                        if ((int64_t)nc->node_idx == selected_node) {
                            td3_vec3 c_norm = td3_vec3_normalize(td3_vec3_cross(c_right, c_up));
                            td3_vec3 boff = td3_vec3_scale(c_norm, -0.008f);
                            float pad = 0.024f;
                            td3_vec3 b0 = td3_vec3_add(td3_vec3_sub(td3_vec3_add(corners[0], boff), td3_vec3_scale(c_right, pad)), td3_vec3_scale(c_up, pad));
                            td3_vec3 b1 = td3_vec3_add(td3_vec3_add(td3_vec3_add(corners[1], boff), td3_vec3_scale(c_right, pad)), td3_vec3_scale(c_up, pad));
                            td3_vec3 b2 = td3_vec3_add(td3_vec3_add(td3_vec3_add(corners[3], boff), td3_vec3_scale(c_right, pad)), td3_vec3_scale(c_down, pad));
                            td3_vec3 b3 = td3_vec3_add(td3_vec3_sub(td3_vec3_add(corners[2], boff), td3_vec3_scale(c_right, pad)), td3_vec3_scale(c_down, pad));
                            emit_solid_quad_3d(r3_buf, &r3_count, max_rects, b0, b1, b2, b3,
                                               (td3_vec4){1.0f, 0.82f, 0.25f, 1.0f});
                        }
                    }

                    /* Emit the 1 centered focal document (with smooth swap transition) */
                    bool did_sel = false;
                    td3_box *slayout = cloud_doc_cache_get(
                        doc_cache, TD3_CLOUD_DOC_SLOTS, center_doc_idx, frame_num,
                        &fonts, corpus, cfg.filename_is_h1, cfg.code_header, cur_code_vis, vol_results,
                        true, &did_sel
                    );
                    if (did_sel) loads_this_frame++;
                    bool center_is_editing = (editor.loaded && editor.doc_idx == center_doc_idx && (edit_mode || editor.dirty));
                    if (center_is_editing) {
                        bool pre_changed = (strlen(edit_layout_preedit) != in.preedit_len ||
                                            (in.preedit_len > 0 && memcmp(edit_layout_preedit, in.preedit_buf, in.preedit_len) != 0));
                        if (!edit_layout || edit_layout_rev != editor.revision ||
                            edit_layout_cursor != editor.cursor || edit_layout_anchor != editor.anchor ||
                            edit_layout_active != edit_mode || pre_changed) {
                            td3_arena_reset(&edit_arena);
                            edit_doc = td3_parse_document(editor.text, editor.len, &edit_arena);
                            td3_corpus_apply_autolinks(corpus, center_doc_idx, edit_doc, &edit_arena);
                            char ed_dir[1024];
                            path_dirname(corpus->docs[center_doc_idx].path, ed_dir, sizeof(ed_dir));
                            size_t sel_s = 0, sel_e = 0;
                            td3_editor_selection_range(&editor, &sel_s, &sel_e);
                            edit_live_state = (td3_live_edit_state){
                                .active = edit_mode,
                                .cursor = editor.cursor,
                                .sel_start = sel_s,
                                .sel_end = sel_e,
                                .preedit = in.preedit_buf,
                                .preedit_len = in.preedit_len,
                            };
                            char ed_stem[256];
                            path_stem(corpus->docs[center_doc_idx].rel_path, ed_stem, sizeof(ed_stem));
                            td3_layout_opts ed_lopts = {
                                .base_dir = ed_dir,
                                .root_dir = corpus->root_dir,
                                .doc_title = ed_stem[0] ? ed_stem : corpus->docs[center_doc_idx].title,
                                .filename_is_h1 = cfg.filename_is_h1,
                            };
                            edit_layout = td3_layout_document_with_opts(edit_doc, &fonts, 660.0f,
                                                                        &ed_lopts, &edit_live_state, &edit_arena);
                            edit_layout_rev = editor.revision;
                            edit_layout_cursor = editor.cursor;
                            edit_layout_anchor = editor.anchor;
                            edit_layout_active = edit_mode;
                            memcpy(edit_layout_preedit, in.preedit_buf, in.preedit_len);
                            edit_layout_preedit[in.preedit_len] = '\0';
                        }
                        if (edit_layout) {
                            slayout = edit_layout;
                        }
                    }
                    if (slayout) {
                        if (center_is_editing && edit_mode && edit_live_state.out_has_cursor && edit_scroll_to_cursor) {
                            float clip_y_tmp = 920.0f;
                            float cy0 = edit_live_state.out_cursor_y;
                            float cy1 = cy0 + edit_live_state.out_cursor_h;
                            if (cy0 < card_scroll_y + 40.0f) card_scroll_y = cy0 - 40.0f;
                            else if (cy1 > card_scroll_y + clip_y_tmp - 60.0f) card_scroll_y = cy1 - (clip_y_tmp - 60.0f);
                            if (card_scroll_y < 0.0f) card_scroll_y = 0.0f;
                            edit_scroll_to_cursor = false;
                        }
                        is_card_node[center_idx] = true;
                        card_shown_sel = true;
                        td3_vec3 target_pos = sp;
                        td3_vec3 target_right = vec3_lerp_norm(right, focus_right, focus_blend);
                        td3_vec3 target_down = vec3_lerp_norm(down, foc_down, focus_blend);
                        float target_scale = 0.0024f;

                        td3_vec3 vis_pos = target_pos;
                        td3_vec3 f_right = target_right;
                        td3_vec3 f_down = target_down;
                        float dscale = target_scale;
                        if (swap_t < 1.0f) {
                            const card_vis_state *prev_s = find_vis_state(swap_from_cards, swap_from_count, (size_t)center_idx);
                            if (prev_s) {
                                vis_pos = vec3_lerp(prev_s->pos, target_pos, swap_et);
                                f_right = vec3_lerp_norm(prev_s->right, target_right, swap_et);
                                f_down = vec3_lerp_norm(prev_s->down, target_down, swap_et);
                                dscale = prev_s->scale + (target_scale - prev_s->scale) * swap_et;
                            }
                        }
                        td3_vec3 f_up = td3_vec3_scale(f_down, -1.0f);
                        if (cur_vis_count < TD3_MAX_CLOUD_CARDS) {
                            cur_vis_cards[cur_vis_count++] = (card_vis_state){(size_t)center_idx, vis_pos, f_right, f_down, dscale};
                        }

                        float clip_y = 920.0f;
                        float max_scroll = slayout->height > clip_y ? (slayout->height - clip_y) : 0.0f;
                        if (card_scroll_y > max_scroll) card_scroll_y = max_scroll;
                        if (card_scroll_y < 0.0f) card_scroll_y = 0.0f;
                        float ch_px = slayout->height < clip_y ? slayout->height : clip_y;
                        td3_vec3 origin = td3_vec3_add(
                            td3_vec3_sub(vis_pos, td3_vec3_scale(f_right, slayout->width * 0.5f * dscale)),
                            td3_vec3_scale(f_up, ch_px * 0.5f * dscale)
                        );
                        active_card_valid = true;
                        active_card_layout = slayout;
                        active_card_origin = origin;
                        active_card_right = f_right;
                        active_card_down = f_down;
                        active_card_scale = dscale;
                        active_card_scroll_y = card_scroll_y;
                        active_card_view_h = ch_px;

                        size_t prev_r = r3_count;
                        size_t prev_t = t3_count;
                        td3_layout_emit_3d_window_ex(slayout, origin, f_right, f_down, dscale, card_scroll_y, clip_y,
                                                     tmp_rects, max_rects, &r3_count,
                                                     tmp_text, max_text, &t3_count,
                                                     img3d_buf, max_imgs, &i3_count);
                        for (size_t i = prev_r; i < r3_count; ++i) {
                            r3_buf[i] = (td3_grid_vertex){tmp_rects[i].pos, tmp_rects[i].color};
                        }
                        for (size_t i = prev_t; i < t3_count; ++i) {
                            t3_buf[i] = (td3_text_vertex){tmp_text[i].pos, tmp_text[i].uv, tmp_text[i].color};
                        }

                        float cw = (slayout->width + 48.0f) * dscale;
                        float ch = (ch_px + 44.0f) * dscale;
                        td3_vec3 corners[4] = {
                            td3_vec3_sub(td3_vec3_add(origin, td3_vec3_scale(f_up, 22.0f * dscale)), td3_vec3_scale(f_right, 24.0f * dscale)),
                            td3_vec3_add(td3_vec3_add(origin, td3_vec3_scale(f_up, 22.0f * dscale)), td3_vec3_scale(f_right, cw - 24.0f * dscale)),
                            td3_vec3_sub(td3_vec3_add(origin, td3_vec3_scale(f_down, ch - 22.0f * dscale)), td3_vec3_scale(f_right, 24.0f * dscale)),
                            td3_vec3_add(td3_vec3_add(origin, td3_vec3_scale(f_down, ch - 22.0f * dscale)), td3_vec3_scale(f_right, cw - 24.0f * dscale)),
                        };
                        float bdepth = 0.0f;
                        if (project_card_box(corners, view_proj, split_x, right_w, fb_h, &occ_x0, &occ_y0, &occ_x1, &occ_y1, &bdepth)) {
                            has_sel_occ = true;
                            if (last_card_box_count < TD3_MAX_CLOUD_CARDS) {
                                last_card_boxes[last_card_box_count++] = (card_screen_box){occ_x0, occ_y0, occ_x1, occ_y1, (size_t)center_idx, bdepth};
                            }
                        }
                        td3_vec3 boff = td3_vec3_scale(focus_fwd, 0.01f);
                        float pad = 0.03f;
                        td3_vec3 b0 = td3_vec3_add(td3_vec3_sub(td3_vec3_add(corners[0], boff), td3_vec3_scale(f_right, pad)), td3_vec3_scale(f_up, pad));
                        td3_vec3 b1 = td3_vec3_add(td3_vec3_add(td3_vec3_add(corners[1], boff), td3_vec3_scale(f_right, pad)), td3_vec3_scale(f_up, pad));
                        td3_vec3 b2 = td3_vec3_add(td3_vec3_add(td3_vec3_add(corners[3], boff), td3_vec3_scale(f_right, pad)), td3_vec3_scale(f_down, pad));
                        td3_vec3 b3 = td3_vec3_add(td3_vec3_sub(td3_vec3_add(corners[2], boff), td3_vec3_scale(f_right, pad)), td3_vec3_scale(f_down, pad));
                        if (center_is_editing && edit_mode && edit_live_state.out_has_cursor) {
                            float ly_cur = edit_live_state.out_cursor_y - card_scroll_y + edit_live_state.out_cursor_h;
                            td3_vec3 cw_pos = td3_vec3_add(
                                origin,
                                td3_vec3_add(
                                    td3_vec3_scale(f_right, edit_live_state.out_cursor_x * dscale),
                                    td3_vec3_scale(f_down, ly_cur * dscale)
                                )
                            );
                            td3_vec4 cclip = td3_mat4_mul_vec4(view_proj, (td3_vec4){cw_pos.x, cw_pos.y, cw_pos.z, 1.0f});
                            if (cclip.w > 0.1f) {
                                float sx = (float)split_x + ((cclip.x / cclip.w) * 0.5f + 0.5f) * (float)right_w;
                                float sy = ((cclip.y / cclip.w) * 0.5f + 0.5f) * (float)fb_h;
                                ime_cx_log = (int32_t)lroundf(sx / ui_scale);
                                ime_cy_log = (int32_t)lroundf(sy / ui_scale);
                            }
                        }
                        td3_vec4 bcol = edit_mode && center_is_editing
                            ? (td3_vec4){0.42f, 0.74f, 1.0f, 1.0f}
                            : (locked_mode
                                ? (td3_vec4){0.35f, 0.90f, 0.72f, 1.0f}
                                : ((selected_node == center_idx)
                                    ? (td3_vec4){1.0f, 0.82f, 0.25f, 1.0f}
                                    : (td3_vec4){0.42f, 0.72f, 0.98f, 1.0f}));
                        emit_solid_quad_3d(r3_buf, &r3_count, max_rects, b0, b1, b2, b3, bcol);
                    }
                    memcpy(prev_vis_cards, cur_vis_cards, cur_vis_count * sizeof(card_vis_state));
                    prev_vis_count = cur_vis_count;
                } else {
                    /* Free-Fly Mode: smooth cone/distance-faded cards radially aligned to the flight corridor */
                    float cand_score[TD3_MAX_FREEFLY_CARDS];
                    float cand_dot[TD3_MAX_FREEFLY_CARDS];
                    for (size_t m = 0; m < mid_count; ++m) {
                        if (mid_cands[m].dist > 11.5f) break;
                        td3_vec3 to_n = td3_vec3_sub(corpus->nodes[mid_cands[m].node_idx].pos3d, cam_pos);
                        float d = mid_cands[m].dist;
                        float dot_f = (d > 1e-4f) ? td3_vec3_dot(td3_vec3_scale(to_n, 1.0f / d), fwd) : 1.0f;
                        if (!(mid_cands[m].is_selected && d < 8.0f) && dot_f <= 0.12f) continue;
                        float score = d * (1.0f + 1.8f * (1.0f - dot_f));

                        bool dup = false;
                        for (size_t j = 0; j < full_count; ++j) {
                            if (full_cands[j].doc_idx == mid_cands[m].doc_idx) { dup = true; break; }
                        }
                        if (dup) continue;

                        if (full_count < TD3_MAX_FREEFLY_CARDS) {
                            size_t p = full_count++;
                            while (p > 0 && cand_score[p - 1u] > score) {
                                full_cands[p] = full_cands[p - 1u];
                                cand_score[p] = cand_score[p - 1u];
                                cand_dot[p] = cand_dot[p - 1u];
                                p--;
                            }
                            full_cands[p] = mid_cands[m];
                            cand_score[p] = score;
                            cand_dot[p] = dot_f;
                        } else if (score < cand_score[TD3_MAX_FREEFLY_CARDS - 1u]) {
                            size_t p = TD3_MAX_FREEFLY_CARDS - 1u;
                            while (p > 0 && cand_score[p - 1u] > score) {
                                full_cands[p] = full_cands[p - 1u];
                                cand_score[p] = cand_score[p - 1u];
                                cand_dot[p] = cand_dot[p - 1u];
                                p--;
                            }
                            full_cands[p] = mid_cands[m];
                            cand_score[p] = score;
                            cand_dot[p] = dot_f;
                        }
                    }

                    /* Smooth far, near, and view-cone fades (prevents popping) */
                    td3_vec3 vis_pos[TD3_MAX_FREEFLY_CARDS];
                    float card_s[TD3_MAX_FREEFLY_CARDS];
                    bool is_primary[TD3_MAX_FREEFLY_CARDS];
                    for (size_t i = 0; i < full_count; ++i) {
                        vis_pos[i] = corpus->nodes[full_cands[i].node_idx].pos3d;
                        is_primary[i] = (i == 0);
                        float t = (11.5f - full_cands[i].dist) / 4.5f;
                        if (t < 0.0f) t = 0.0f;
                        if (t > 1.0f) t = 1.0f;
                        float nt = (full_cands[i].dist - 0.6f) / 1.6f;
                        if (nt < 0.0f) nt = 0.0f;
                        if (nt > 1.0f) nt = 1.0f;
                        float ct = (cand_dot[i] - 0.12f) / 0.38f;
                        if (ct < 0.0f) ct = 0.0f;
                        if (ct > 1.0f) ct = 1.0f;
                        if (full_cands[i].is_selected && full_cands[i].dist < 8.0f) ct = 1.0f;
                        float far_s = t * t * (3.0f - 2.0f * t);
                        float near_s = nt * nt * (3.0f - 2.0f * nt);
                        float cone_s = ct * ct * (3.0f - 2.0f * ct);
                        card_s[i] = far_s * near_s * cone_s;
                    }
                    /* Lateral fan-out only when stationary/slow so cards stay locked to 3D trajectories in flight */
                    float fan_w = 1.0f - move_blend;
                    if (fan_w > 0.05f) {
                        for (int it = 0; it < 3; ++it) {
                            for (size_t i = 0; i < full_count; ++i) {
                                for (size_t j = i + 1u; j < full_count; ++j) {
                                    td3_vec3 diff = td3_vec3_sub(vis_pos[j], vis_pos[i]);
                                    float dz = td3_vec3_dot(diff, fwd);
                                    if (fabsf(dz) > 1.8f) continue;
                                    float dx = td3_vec3_dot(diff, right);
                                    float dy = td3_vec3_dot(diff, up);
                                    float min_w = (card_s[i] + card_s[j]) * 0.70f;
                                    float min_h = (card_s[i] + card_s[j]) * 0.85f;
                                    float ox = min_w - fabsf(dx);
                                    float oy = min_h - fabsf(dy);
                                    if (ox > 0.0f && oy > 0.0f) {
                                        td3_vec3 push = (ox < oy)
                                            ? td3_vec3_scale(right, (dx >= 0.0f ? 1.0f : -1.0f) * ox * 0.55f * fan_w)
                                            : td3_vec3_scale(up, (dy >= 0.0f ? 1.0f : -1.0f) * oy * 0.55f * fan_w);
                                        if (is_primary[i]) {
                                            vis_pos[j] = td3_vec3_add(vis_pos[j], td3_vec3_scale(push, 1.8f));
                                        } else if (is_primary[j]) {
                                            vis_pos[i] = td3_vec3_sub(vis_pos[i], td3_vec3_scale(push, 1.8f));
                                        } else {
                                            vis_pos[i] = td3_vec3_sub(vis_pos[i], push);
                                            vis_pos[j] = td3_vec3_add(vis_pos[j], push);
                                        }
                                    }
                                }
                            }
                        }
                    }

                    float v_len = td3_vec3_len(fly_cam.vel);
                    td3_vec3 v_dir = (v_len > 0.15f) ? td3_vec3_scale(fly_cam.vel, 1.0f / v_len) : fwd;

                    /* Emit back-to-front (draw index 0 last so primary card stays crisp on top) */
                    for (size_t ri = full_count; ri > 0; --ri) {
                        size_t i = ri - 1u;
                        const card_candidate *cc = &full_cands[i];
                        bool did = false;
                        td3_box *clayout = cloud_doc_cache_get(
                            doc_cache, TD3_CLOUD_DOC_SLOTS, cc->doc_idx, frame_num,
                            &fonts, corpus, cfg.filename_is_h1, cfg.code_header, cur_code_vis, vol_results,
                            loads_this_frame < 6, &did
                        );
                        if (did) loads_this_frame++;
                        if (!clayout) continue;

                        is_card_node[cc->node_idx] = true;
                        float s = card_s[i];
                        if (s < 0.04f) continue;

                        float base_sc = is_primary[i]
                            ? (0.00145f + (0.00068f - 0.00145f) * move_blend)
                            : (0.00090f + (0.00055f - 0.00090f) * move_blend);
                        float dscale = base_sc * s;
                        float clip_y = is_primary[i]
                            ? (520.0f + (260.0f - 520.0f) * move_blend)
                            : (320.0f + (220.0f - 320.0f) * move_blend);
                        float ch_px = clayout->height < clip_y ? clayout->height : clip_y;
                        td3_vec3 np = vis_pos[i];
                        td3_vec3 c_right = right;
                        td3_vec3 c_up = up;
                        td3_vec3 c_down = down;
                        if (move_blend > 0.01f) {
                            td3_vec3 rel = td3_vec3_sub(np, cam_pos);
                            float along = td3_vec3_dot(rel, v_dir);
                            td3_vec3 r_perp = td3_vec3_sub(rel, td3_vec3_scale(v_dir, along));
                            float r_rad = td3_vec3_len(r_perp);
                            td3_vec3 out_dir = (r_rad > 1e-3f)
                                ? td3_vec3_scale(r_perp, 1.0f / r_rad)
                                : ((i & 1u) ? right : td3_vec3_scale(right, -1.0f));
                            if (r_rad < 0.85f) {
                                np = td3_vec3_add(np, td3_vec3_scale(out_dir, (0.85f - r_rad) * 0.70f * move_blend));
                            }
                            td3_vec3 n_inward = td3_vec3_scale(out_dir, -1.0f);
                            td3_vec3 n_target = td3_vec3_normalize(td3_vec3_add(
                                td3_vec3_scale(n_inward, 0.82f),
                                td3_vec3_scale(fwd, -0.57f)
                            ));
                            td3_vec3 card_n = vec3_lerp_norm(td3_vec3_scale(fwd, -1.0f), n_target, move_blend);
                            td3_vec3 cr = td3_vec3_cross(up, card_n);
                            if (td3_vec3_len(cr) < 1e-3f) {
                                cr = right;
                            }
                            c_right = td3_vec3_normalize(cr);
                            c_up = td3_vec3_normalize(td3_vec3_cross(card_n, c_right));
                            c_down = td3_vec3_scale(c_up, -1.0f);
                        }
                        td3_vec3 origin = td3_vec3_add(
                            td3_vec3_sub(np, td3_vec3_scale(c_right, clayout->width * 0.5f * dscale)),
                            td3_vec3_scale(c_up, ch_px * 0.5f * dscale)
                        );
                        size_t prev_r = r3_count;
                        size_t prev_t = t3_count;
                        td3_layout_emit_3d_window_ex(clayout, origin, c_right, c_down, dscale, 0.0f, clip_y,
                                                     tmp_rects, max_rects, &r3_count,
                                                     tmp_text, max_text, &t3_count,
                                                     img3d_buf, max_imgs, &i3_count);
                        for (size_t k = prev_r; k < r3_count; ++k) {
                            r3_buf[k] = (td3_grid_vertex){tmp_rects[k].pos, tmp_rects[k].color};
                        }
                        for (size_t k = prev_t; k < t3_count; ++k) {
                            t3_buf[k] = (td3_text_vertex){tmp_text[k].pos, tmp_text[k].uv, tmp_text[k].color};
                        }

                        float cw = (clayout->width + 48.0f) * dscale;
                        float ch = (ch_px + 44.0f) * dscale;
                        td3_vec3 corners[4] = {
                            td3_vec3_sub(td3_vec3_add(origin, td3_vec3_scale(c_up, 22.0f * dscale)), td3_vec3_scale(c_right, 24.0f * dscale)),
                            td3_vec3_add(td3_vec3_add(origin, td3_vec3_scale(c_up, 22.0f * dscale)), td3_vec3_scale(c_right, cw - 24.0f * dscale)),
                            td3_vec3_sub(td3_vec3_add(origin, td3_vec3_scale(c_down, ch - 22.0f * dscale)), td3_vec3_scale(c_right, 24.0f * dscale)),
                            td3_vec3_add(td3_vec3_add(origin, td3_vec3_scale(c_down, ch - 22.0f * dscale)), td3_vec3_scale(c_right, cw - 24.0f * dscale)),
                        };
                        float bx0, by0, bx1, by1, bdepth;
                        if (project_card_box(corners, view_proj, split_x, right_w, fb_h, &bx0, &by0, &bx1, &by1, &bdepth)) {
                            if (last_card_box_count < TD3_MAX_CLOUD_CARDS) {
                                last_card_boxes[last_card_box_count++] = (card_screen_box){bx0, by0, bx1, by1, cc->node_idx, bdepth};
                            }
                            if (is_primary[i]) {
                                has_sel_occ = true;
                                occ_x0 = bx0; occ_y0 = by0; occ_x1 = bx1; occ_y1 = by1;
                            }
                        }

                        if (cc->is_selected) {
                            card_shown_sel = true;
                            td3_vec3 c_norm = td3_vec3_normalize(td3_vec3_cross(c_right, c_up));
                            td3_vec3 boff = td3_vec3_scale(c_norm, -0.01f);
                            float pad = 0.03f;
                            td3_vec3 b0 = td3_vec3_add(td3_vec3_sub(td3_vec3_add(corners[0], boff), td3_vec3_scale(c_right, pad)), td3_vec3_scale(c_up, pad));
                            td3_vec3 b1 = td3_vec3_add(td3_vec3_add(td3_vec3_add(corners[1], boff), td3_vec3_scale(c_right, pad)), td3_vec3_scale(c_up, pad));
                            td3_vec3 b2 = td3_vec3_add(td3_vec3_add(td3_vec3_add(corners[3], boff), td3_vec3_scale(c_right, pad)), td3_vec3_scale(c_down, pad));
                            td3_vec3 b3 = td3_vec3_add(td3_vec3_sub(td3_vec3_add(corners[2], boff), td3_vec3_scale(c_right, pad)), td3_vec3_scale(c_down, pad));
                            emit_solid_quad_3d(r3_buf, &r3_count, max_rects, b0, b1, b2, b3,
                                               (td3_vec4){0.42f, 0.72f, 0.98f, 1.0f});
                        }
                    }
                }

                (void)is_full_node;
                (void)back_off;
                (void)nn_sim;
                (void)card_shown_sel;
            }

            /* Left-pane folder/file tree sidebar */
            if (split_x > 0 && file_tree && tree_rows) {
                float div_w = fmaxf(1.0f, roundf(ui_scale));
                float pad_row = roundf(4.0f * ui_scale);
                float accent_w = fmaxf(2.0f, roundf(3.0f * ui_scale));
                float dot_sz = roundf(6.0f * ui_scale);
                float dot_y_off = roundf((tree_row_h - dot_sz) * 0.5f);
                float text_y_off = roundf(17.0f * ui_scale);

                emit_solid_quad_2d(left_r_buf, &lr_count, max_rects,
                                   0.0f, hud_h, (float)split_x, (float)fb_h,
                                   (td3_vec4){0.052f, 0.062f, 0.084f, 0.98f});
                emit_solid_quad_2d(left_r_buf, &lr_count, max_rects,
                                   (float)split_x - div_w, hud_h, (float)split_x, (float)fb_h,
                                   (td3_vec4){0.24f, 0.30f, 0.40f, 1.0f});

                tree_row_count = tree_collect_rows(file_tree, search_len > 0 ? search_doc_mask : NULL, tree_rows, file_tree->node_count);
                float content_h = (float)tree_row_count * tree_row_h;
                float max_ts = content_h > tree_view_h ? (content_h - tree_view_h) : 0.0f;
                if (tree_scroll_y > max_ts) tree_scroll_y = max_ts;
                if (tree_scroll_y < 0.0f) tree_scroll_y = 0.0f;

                int64_t sel_doc = (selected_node >= 0 && (size_t)selected_node < corpus->node_count)
                    ? (int64_t)corpus->nodes[selected_node].doc_idx : -1;

                for (size_t r = 0; r < tree_row_count; ++r) {
                    float y0 = tree_top + (float)r * tree_row_h - tree_scroll_y;
                    float y1 = y0 + tree_row_h - fmaxf(1.0f, roundf(ui_scale * 0.5f));
                    if (y1 < hud_h) continue;
                    if (y0 > (float)fb_h) break;

                    int32_t tn_idx = tree_rows[r];
                    const td3_tree_node *tn = &file_tree->nodes[tn_idx];
                    float indent = 10.0f * ui_scale + (float)tn->depth * 14.0f * ui_scale;
                    bool is_sel_doc = (!tn->is_dir && tn->doc_idx == sel_doc);
                    bool is_cursor = (tn_idx == tree_cursor_node);

                    if (is_sel_doc) {
                        emit_solid_quad_2d(left_r_buf, &lr_count, max_rects,
                                           pad_row, y0, (float)split_x - pad_row - div_w, y1,
                                           (td3_vec4){0.18f, 0.28f, 0.42f, 0.90f});
                    } else if (is_cursor) {
                        emit_solid_quad_2d(left_r_buf, &lr_count, max_rects,
                                           pad_row, y0, (float)split_x - pad_row - div_w, y1,
                                           (td3_vec4){0.20f, 0.28f, 0.38f, 0.65f});
                    } else if (tn->is_dir && tn_idx == active_folder_node) {
                        emit_solid_quad_2d(left_r_buf, &lr_count, max_rects,
                                           pad_row, y0, (float)split_x - pad_row - div_w, y1,
                                           (td3_vec4){0.16f, 0.20f, 0.28f, 0.85f});
                    }
                    if (is_cursor) {
                        emit_solid_quad_2d(left_r_buf, &lr_count, max_rects,
                                           pad_row, y0, pad_row + accent_w, y1,
                                           (td3_vec4){0.45f, 0.74f, 1.0f, 0.95f});
                    }

                    char line[160];
                    td3_vec4 tcol;
                    float tx = indent;
                    if (tn->is_dir) {
                        bool show_open = (search_len > 0) || tn->expanded;
                        snprintf(line, sizeof(line), "%s %s", show_open ? "v" : ">", tn->name);
                        tcol = is_cursor
                            ? (td3_vec4){0.94f, 0.97f, 1.0f, 1.0f}
                            : (td3_vec4){0.82f, 0.88f, 0.96f, 0.95f};
                    } else {
                        if (tn->doc_idx >= 0 && (size_t)tn->doc_idx < corpus->doc_count) {
                            size_t fc = corpus->docs[tn->doc_idx].first_chunk;
                            if (fc < corpus->node_count) {
                                td3_vec4 dc = g_cluster_colors[corpus->nodes[fc].cluster_id & 7u];
                                emit_solid_quad_2d(left_r_buf, &lr_count, max_rects,
                                                   indent, y0 + dot_y_off, indent + dot_sz, y0 + dot_y_off + dot_sz, dc);
                            }
                        }
                        tx = indent + dot_sz + roundf(5.0f * ui_scale);
                        snprintf(line, sizeof(line), "%s", tn->name);
                        tcol = is_sel_doc
                            ? (td3_vec4){1.0f, 0.95f, 0.80f, 1.0f}
                            : ((search_len > 0)
                                ? (td3_vec4){1.0f, 0.90f, 0.42f, 1.0f}
                                : (is_cursor
                                    ? (td3_vec4){0.92f, 0.96f, 1.0f, 1.0f}
                                    : (td3_vec4){0.74f, 0.78f, 0.85f, 0.92f}));
                    }
                    lt_count += emit_hud_text(hud_sans, &frame_arena, line,
                                              tx, y0 + text_y_off, tcol,
                                              left_t_buf + lt_count, max_text - lt_count);
                }
            }

            /* Tier-1 points (skip nodes already promoted to Tier 2/3 cards or bleeding over Focus dome) */
            const char *folder_prefix = NULL;
            size_t folder_plen = 0;
            if (search_len == 0 && file_tree && active_folder_node >= 0 && (size_t)active_folder_node < file_tree->node_count) {
                folder_prefix = file_tree->nodes[active_folder_node].rel_path;
                folder_plen = strlen(folder_prefix);
            }
            for (size_t i = 0; i < corpus->node_count && pcount < max_pts; ++i) {
                if (is_card_node[i]) continue;
                const td3_chunk_node *cn = &corpus->nodes[i];
                if (has_dome_cull) {
                    if (td3_vec3_len(td3_vec3_sub(cn->pos3d, dome_center)) < dome_r + 0.45f) continue;
                    if (has_sel_occ) {
                        td3_vec4 clip = td3_mat4_mul_vec4(view_proj, (td3_vec4){cn->pos3d.x, cn->pos3d.y, cn->pos3d.z, 1.0f});
                        if (clip.w > 0.1f) {
                            float sx = (float)split_x + ((clip.x / clip.w) * 0.5f + 0.5f) * (float)right_w;
                            float sy = ((clip.y / clip.w) * 0.5f + 0.5f) * (float)fb_h;
                            if (sx >= occ_x0 && sx <= occ_x1 && sy >= occ_y0 && sy <= occ_y1) continue;
                        }
                    }
                }
                td3_vec4 col = g_cluster_colors[cn->cluster_id & 7u];
                if ((int64_t)i == selected_node) {
                    col = (td3_vec4){1.0f, 1.0f, 1.0f, 1.0f};
                } else if (search_len > 0 && search_mask[i]) {
                    col = (td3_vec4){1.0f, 0.88f, 0.22f, 1.0f};
                } else if (search_len > 0) {
                    col.w = 0.28f;
                } else if (folder_prefix && folder_plen > 0) {
                    const char *rp = corpus->docs[cn->doc_idx].rel_path;
                    bool in_dir = (rp && strncmp(rp, folder_prefix, folder_plen) == 0 && rp[folder_plen] == '/');
                    if (in_dir) col.w = 1.0f;
                    else col.w = 0.20f;
                }
                point_verts[pcount++] = (td3_grid_vertex){cn->pos3d, col};
            }

            /* Floating c-TF-IDF captions: cross-fade macro cluster -> 3 spatial sub-clusters on zoom */
            if (show_region_labels && focus_blend < 0.90f && region_count > 0) {
                for (size_t r = 0; r < region_count; ++r) {
                    const td3_region_label *rg = &regions[r];
                    if (rg->node_count == 0 || !rg->label[0]) continue;
                    float dist = td3_vec3_len(td3_vec3_sub(rg->centroid, cam_pos));
                    float macro_fade = (dist - 11.0f) / 5.0f;
                    if (macro_fade < 0.0f) macro_fade = 0.0f;
                    if (macro_fade > 1.0f) macro_fade = 1.0f;
                    float alpha = macro_fade * (1.0f - focus_blend);
                    if (alpha < 0.04f) continue;

                    td3_vec4 clip = td3_mat4_mul_vec4(view_proj, (td3_vec4){rg->centroid.x, rg->centroid.y, rg->centroid.z, 1.0f});
                    if (clip.w <= 0.1f) continue;
                    float sx = (float)split_x + ((clip.x / clip.w) * 0.5f + 0.5f) * (float)right_w;
                    float sy = ((clip.y / clip.w) * 0.5f + 0.5f) * (float)fb_h;
                    float margin_x = 20.0f * ui_scale;
                    float min_y = hud_h + 16.0f * ui_scale;
                    float max_y = (float)fb_h - 16.0f * ui_scale;
                    if (sx < (float)split_x + margin_x || sx > (float)fb_w - margin_x || sy < min_y || sy > max_y) continue;
                    if (has_sel_occ && sx >= occ_x0 - margin_x && sx <= occ_x1 + margin_x &&
                        sy >= occ_y0 - 12.0f * ui_scale && sy <= occ_y1 + 12.0f * ui_scale) continue;

                    td3_shaped_glyph *glyphs = NULL;
                    size_t gcount = 0;
                    float adv = 0.0f;
                    if (!td3_font_shape_utf8(hud_sans, rg->label, strlen(rg->label),
                                             &frame_arena, &glyphs, &gcount, &adv) || gcount == 0) {
                        continue;
                    }
                    float pad_x = 10.0f * ui_scale;
                    float pad_y = 6.0f * ui_scale;
                    float tx = sx - adv * 0.5f;
                    float ty = sy + 4.0f * ui_scale;
                    td3_vec4 base_col = g_cluster_colors[rg->cluster_id & 7u];
                    emit_solid_quad_2d(hud_r_buf, &hr_count, 2048u,
                                       tx - pad_x, ty - 14.0f * ui_scale - pad_y * 0.5f,
                                       tx + adv + pad_x, ty + 4.0f * ui_scale + pad_y * 0.5f,
                                       (td3_vec4){0.05f, 0.06f, 0.09f, 0.72f * alpha});
                    emit_solid_quad_2d(hud_r_buf, &hr_count, 2048u,
                                       tx - pad_x, ty - 14.0f * ui_scale - pad_y * 0.5f,
                                       tx - pad_x + 3.0f * ui_scale, ty + 4.0f * ui_scale + pad_y * 0.5f,
                                       (td3_vec4){base_col.x, base_col.y, base_col.z, 0.95f * alpha});
                    td3_vec4 text_col = {
                        base_col.x + (1.0f - base_col.x) * 0.35f,
                        base_col.y + (1.0f - base_col.y) * 0.35f,
                        base_col.z + (1.0f - base_col.z) * 0.35f,
                        alpha
                    };
                    ht_count += emit_hud_text(hud_sans, &frame_arena, rg->label,
                                              tx, ty, text_col,
                                              hud_t_buf + ht_count, 16384u - ht_count);
                }

                for (size_t s = 0; s < subregion_count; ++s) {
                    const td3_region_label *sg = &subregions[s];
                    if (sg->node_count == 0 || !sg->label[0]) continue;
                    uint32_t pc = sg->cluster_id & 7u;
                    float macro_d = td3_vec3_len(td3_vec3_sub(regions[pc].centroid, cam_pos));
                    float macro_fade = (macro_d - 11.0f) / 5.0f;
                    if (macro_fade < 0.0f) macro_fade = 0.0f;
                    if (macro_fade > 1.0f) macro_fade = 1.0f;
                    float sub_in = 1.0f - macro_fade;
                    float sub_d = td3_vec3_len(td3_vec3_sub(sg->centroid, cam_pos));
                    float sub_close = (sub_d - 3.2f) / 2.3f;
                    if (sub_close < 0.0f) sub_close = 0.0f;
                    if (sub_close > 1.0f) sub_close = 1.0f;
                    float alpha = sub_in * sub_close * (1.0f - focus_blend);
                    if (alpha < 0.04f) continue;

                    td3_vec4 clip = td3_mat4_mul_vec4(view_proj, (td3_vec4){sg->centroid.x, sg->centroid.y, sg->centroid.z, 1.0f});
                    if (clip.w <= 0.1f) continue;
                    float sx = (float)split_x + ((clip.x / clip.w) * 0.5f + 0.5f) * (float)right_w;
                    float sy = ((clip.y / clip.w) * 0.5f + 0.5f) * (float)fb_h;
                    float margin_x = 20.0f * ui_scale;
                    float min_y = hud_h + 16.0f * ui_scale;
                    float max_y = (float)fb_h - 16.0f * ui_scale;
                    if (sx < (float)split_x + margin_x || sx > (float)fb_w - margin_x || sy < min_y || sy > max_y) continue;
                    if (has_sel_occ && sx >= occ_x0 - margin_x && sx <= occ_x1 + margin_x &&
                        sy >= occ_y0 - 12.0f * ui_scale && sy <= occ_y1 + 12.0f * ui_scale) continue;

                    td3_shaped_glyph *glyphs = NULL;
                    size_t gcount = 0;
                    float adv = 0.0f;
                    if (!td3_font_shape_utf8(hud_sans, sg->label, strlen(sg->label),
                                             &frame_arena, &glyphs, &gcount, &adv) || gcount == 0) {
                        continue;
                    }
                    float pad_x = 8.0f * ui_scale;
                    float pad_y = 5.0f * ui_scale;
                    float tx = sx - adv * 0.5f;
                    float ty = sy + 4.0f * ui_scale;
                    td3_vec4 base_col = g_cluster_colors[pc];
                    emit_solid_quad_2d(hud_r_buf, &hr_count, 2048u,
                                       tx - pad_x, ty - 14.0f * ui_scale - pad_y * 0.5f,
                                       tx + adv + pad_x, ty + 4.0f * ui_scale + pad_y * 0.5f,
                                       (td3_vec4){0.05f, 0.06f, 0.09f, 0.72f * alpha});
                    emit_solid_quad_2d(hud_r_buf, &hr_count, 2048u,
                                       tx - pad_x, ty - 14.0f * ui_scale - pad_y * 0.5f,
                                       tx - pad_x + 3.0f * ui_scale, ty + 4.0f * ui_scale + pad_y * 0.5f,
                                       (td3_vec4){base_col.x, base_col.y, base_col.z, 0.95f * alpha});
                    td3_vec4 text_col = {
                        base_col.x + (1.0f - base_col.x) * 0.35f,
                        base_col.y + (1.0f - base_col.y) * 0.35f,
                        base_col.z + (1.0f - base_col.z) * 0.35f,
                        alpha
                    };
                    ht_count += emit_hud_text(hud_sans, &frame_arena, sg->label,
                                              tx, ty, text_col,
                                              hud_t_buf + ht_count, 16384u - ht_count);
                }
            }

            if (search_len > 0) {
                for (size_t h = 0; h < hit_count && h < 12u; ++h) {
                    size_t ni = hit_indices[h];
                    if (is_card_node[ni] && nearest_dist < 10.5f) continue;
                    const td3_doc_entry *hd = &corpus->docs[corpus->nodes[ni].doc_idx];
                    ht_count = emit_label_2d_screen(hud_sans, &frame_arena,
                                                    hd->title, corpus->nodes[ni].pos3d,
                                                    view_proj, split_x, right_w, fb_h, ui_scale,
                                                    has_sel_occ, occ_x0, occ_y0, occ_x1, occ_y1,
                                                    (td3_vec4){1.0f, 0.88f, 0.22f, 1.0f},
                                                    hud_t_buf, ht_count, 16384u);
                }
            }

            char status[384];
            if (hovered_link[0] && !search_active && prompt_mode == PROMPT_NONE) {
                if (hovered_link_kind == TD3_LINK_RUN_BLOCK) {
                    snprintf(status, sizeof(status), "Click to run code block #%.32s", hovered_link);
                } else if (hovered_link_kind == TD3_LINK_EXTERNAL) {
                    snprintf(status, sizeof(status), "External link: %.340s", hovered_link);
                } else {
                    snprintf(status, sizeof(status), "Wikilink: [[%.340s]]", hovered_link);
                }
            } else if (prompt_mode == PROMPT_NEW_NOTE) {
                const char *dir_lbl = prompt_dir[0] ? prompt_dir : "/";
                if (in.preedit_len > 0) {
                    snprintf(status, sizeof(status),
                             "New Note [%.120s]: %.120s[%.64s]_   (Enter: Create & Edit | Esc: Cancel)",
                             dir_lbl, prompt_buf, in.preedit_buf);
                } else {
                    snprintf(status, sizeof(status),
                             "New Note [%.120s]: %.120s_   (Enter: Create & Edit | Esc: Cancel)",
                             dir_lbl, prompt_buf);
                }
            } else if (prompt_mode == PROMPT_RENAME_NOTE) {
                size_t bl = corpus ? td3_corpus_backlink_count(corpus, prompt_doc_idx) : 0u;
                snprintf(status, sizeof(status),
                         "Rename (%zu backlinks): %.200s_   (Enter: Rename & Update Links | Esc: Cancel)",
                         bl, prompt_buf);
            } else if (prompt_mode == PROMPT_MOVE_NOTE) {
                snprintf(status, sizeof(status),
                         "Move to folder: %.200s_   (Enter: Move & Update YAML | Esc: Cancel)",
                         prompt_buf);
            } else if (prompt_mode == PROMPT_DELETE_CONFIRM) {
                const char *dt_title = (corpus && prompt_doc_idx >= 0 && (size_t)prompt_doc_idx < corpus->doc_count && corpus->docs[prompt_doc_idx].title)
                    ? corpus->docs[prompt_doc_idx].title : "note";
                size_t bl = corpus ? td3_corpus_backlink_count(corpus, prompt_doc_idx) : 0u;
                snprintf(status, sizeof(status),
                         "Delete '%.80s' (%zu backlinks)? [y+Enter: Trash | Esc: Cancel]: %.16s_",
                         dt_title, bl, prompt_buf);
            } else if (prompt_mode == PROMPT_ADD_CORPUS) {
                snprintf(status, sizeof(status),
                         "Add corpus directory: %.200s_   (Enter: Save | Esc: Cancel)", prompt_buf);
            } else if (prompt_mode == PROMPT_TOGGLE_CORPUS) {
                snprintf(status, sizeof(status),
                         "Toggle corpus name: %.200s_   (Enter: Toggle | Esc: Cancel)", prompt_buf);
            } else if (prompt_mode == PROMPT_UNSAVED_CONFIRM) {
                snprintf(status, sizeof(status),
                         "Unsaved changes in '%.96s'  |  S: Save  |  D: Discard  |  Esc: Cancel",
                         path_basename_const(editor.path));
            } else if (prompt_mode == PROMPT_REMOVE_CORPUS) {
                snprintf(status, sizeof(status),
                         "Remove corpus name: %.200s_   (Enter: Remove | Esc: Cancel)", prompt_buf);
            } else if (prompt_mode == PROMPT_NEW_FOLDER) {
                const char *dir_lbl = prompt_dir[0] ? prompt_dir : "/";
                if (in.preedit_len > 0) {
                    snprintf(status, sizeof(status),
                             "New Folder [%.120s]: %.120s[%.64s]_   (Enter: Create | Esc: Cancel)",
                             dir_lbl, prompt_buf, in.preedit_buf);
                } else {
                    snprintf(status, sizeof(status),
                             "New Folder [%.120s]: %.120s_   (Enter: Create | Esc: Cancel)",
                             dir_lbl, prompt_buf);
                }
            } else if (search_active) {
                if (in.preedit_len > 0) {
                    snprintf(status, sizeof(status),
                             "Search: %s[%s]_   (Enter: Semantic Search | Esc: Cancel | %zu hits)",
                             search_buf, in.preedit_buf, hit_count);
                } else {
                    snprintf(status, sizeof(status),
                             "Search: %s_   (Enter: Semantic Search | Esc: Cancel | %zu hits)",
                             search_buf, hit_count);
                }
            } else {
                const char *sel_title = (selected_node >= 0 && (size_t)selected_node < corpus->node_count)
                    ? corpus->docs[corpus->nodes[selected_node].doc_idx].title
                    : "(none)";
                if (edit_mode) {
                    const char *dirty_mark = editor.dirty ? " *" : "";
                    snprintf(status, sizeof(status),
                             "td3  |  %.0f FPS  |  %s%s [Edit]  |  Ctrl+S: Save  Ctrl+Z/Y: Undo/Redo  Ctrl+C/X/V: Clip  Esc: Done",
                             fps_val, sel_title, dirty_mark);
                } else if (locked_mode) {
                    const char *dirty_mark = (editor.loaded && editor.dirty &&
                                              focus_center_node >= 0 &&
                                              (int64_t)corpus->nodes[focus_center_node].doc_idx == editor.doc_idx)
                        ? " * [Modified - Ctrl+S]" : "";
                    snprintf(status, sizeof(status),
                             "td3  |  %.0f FPS  |  %s [Locked]%s  |  i/Click: Edit  Wheel/W/S: Scroll  Backspace: Back  Esc: Unlock",
                             fps_val, sel_title, dirty_mark);
                } else if (focus_mode) {
                    snprintf(status, sizeof(status),
                             "td3  |  %.0f FPS  |  %s [Focus]  |  Alt+WASD/Arrows: Select  Enter: Center/Lock  Click [[link]]: Jump  Space/Esc: Exit",
                             fps_val, sel_title);
                } else if (tree_open) {
                    snprintf(status, sizeof(status),
                             "td3  |  %.0f FPS  |  %s  |  Arrows: Files  Ctrl+N: New  Ctrl+Shift+N: Dir  Tab: Hide",
                             fps_val, sel_title);
                } else {
                    snprintf(status, sizeof(status),
                             "td3  |  %.0f FPS  |  %s  |  Tab: Files  Ctrl+N: New  Space: Focus  WASD/RF: Move  Drag: Look",
                             fps_val, sel_title);
                }
            }
            ht_count += emit_hud_text(hud_mono, &frame_arena, status,
                                      16.0f * ui_scale, roundf(27.0f * ui_scale),
                                      (td3_vec4){0.86f, 0.91f, 0.98f, 0.96f},
                                      hud_t_buf + ht_count, 16384u - ht_count);

            /* UX Step 3 M2: In-app TOML config editor overlay */
            if (cfg_edit_open && cfg_editor.loaded) {
                float ow = 820.0f * ui_scale;
                if (ow > (float)fb_w - 60.0f) ow = (float)fb_w - 60.0f;
                float oh = (float)fb_h - hud_h - 60.0f * ui_scale;
                if (oh < 220.0f) oh = 220.0f;
                float ox = ((float)fb_w - ow) * 0.5f;
                float oy = hud_h + 24.0f * ui_scale;
                float hdr_h = 34.0f * ui_scale;
                float line_h = roundf(21.0f * ui_scale);
                float body_y = oy + hdr_h + 10.0f * ui_scale;
                float body_h = oh - hdr_h - 20.0f * ui_scale;

                emit_solid_quad_2d(hud_r_buf, &hr_count, 2048u, ox - 2.0f, oy - 2.0f, ox + ow + 2.0f, oy + oh + 2.0f,
                                   (td3_vec4){0.35f, 0.58f, 0.90f, 0.95f});
                emit_solid_quad_2d(hud_r_buf, &hr_count, 2048u, ox, oy, ox + ow, oy + oh,
                                   (td3_vec4){0.07f, 0.09f, 0.14f, 0.98f});
                emit_solid_quad_2d(hud_r_buf, &hr_count, 2048u, ox, oy, ox + ow, oy + hdr_h,
                                   (td3_vec4){0.12f, 0.17f, 0.25f, 1.0f});
                char chdr[192];
                snprintf(chdr, sizeof(chdr), "config.toml%s   (Ctrl+S: Save & Reload | Esc: Close)",
                         cfg_editor.dirty ? " *" : "");
                ht_count += emit_hud_text(hud_sans, &frame_arena, chdr,
                                          ox + 12.0f * ui_scale, oy + 22.0f * ui_scale,
                                          (td3_vec4){0.94f, 0.97f, 1.0f, 1.0f},
                                          hud_t_buf + ht_count, 16384u - ht_count);

                td3_hl_state tst = {0, 0};
                td3_hl_span tsp[64];
                const char *src = cfg_editor.text ? cfg_editor.text : "";
                size_t slen = cfg_editor.len;
                size_t pos = 0;
                size_t line_idx = 0;
                /* Compute cursor line for simple auto-scroll */
                size_t cur_line = 0;
                for (size_t i = 0; i < cfg_editor.cursor && i < slen; ++i) {
                    if (src[i] == '\n') cur_line++;
                }
                float cur_top = (float)cur_line * line_h;
                if (cur_top < cfg_edit_scroll_y) cfg_edit_scroll_y = cur_top;
                if (cur_top + line_h > cfg_edit_scroll_y + body_h) cfg_edit_scroll_y = cur_top + line_h - body_h;
                if (cfg_edit_scroll_y < 0.0f) cfg_edit_scroll_y = 0.0f;

                while (pos <= slen) {
                    size_t le = pos;
                    while (le < slen && src[le] != '\n') le++;
                    size_t llen = le - pos;
                    if (llen > 0 && src[pos + llen - 1u] == '\r') llen--;
                    float ly = body_y + (float)line_idx * line_h - cfg_edit_scroll_y;
                    size_t sc = (llen > 0) ? td3_hl_scan_line(TD3_HL_TOML, src + pos, llen, &tst, tsp, 64u) : 0u;
                    if (ly + line_h >= body_y && ly <= body_y + body_h) {
                        if (line_idx == cur_line) {
                            emit_solid_quad_2d(hud_r_buf, &hr_count, 2048u,
                                               ox + 6.0f * ui_scale, ly - 2.0f * ui_scale,
                                               ox + ow - 6.0f * ui_scale, ly + line_h - 2.0f * ui_scale,
                                               (td3_vec4){0.14f, 0.20f, 0.30f, 0.70f});
                        }
                        float lx = ox + 14.0f * ui_scale;
                        float base_y = ly + 15.0f * ui_scale;
                        for (size_t si = 0; si < sc; ++si) {
                            uint32_t a = tsp[si].start, b = tsp[si].end;
                            if (b <= a || b > llen) continue;
                            char seg[512];
                            size_t sn = (b - a) < sizeof(seg) - 1u ? (b - a) : sizeof(seg) - 1u;
                            memcpy(seg, src + pos + a, sn);
                            seg[sn] = '\0';
                            td3_vec4 tc = (td3_vec4){0.86f, 0.90f, 0.96f, 1.0f};
                            switch (tsp[si].kind) {
                                case TD3_TOK_COMMENT: tc = (td3_vec4){0.50f, 0.57f, 0.65f, 1.0f}; break;
                                case TD3_TOK_STRING:  tc = (td3_vec4){0.62f, 0.84f, 0.56f, 1.0f}; break;
                                case TD3_TOK_NUMBER:  tc = (td3_vec4){0.94f, 0.72f, 0.44f, 1.0f}; break;
                                case TD3_TOK_KEYWORD: tc = (td3_vec4){0.78f, 0.58f, 0.96f, 1.0f}; break;
                                case TD3_TOK_TYPE:    tc = (td3_vec4){0.46f, 0.78f, 0.95f, 1.0f}; break;
                                case TD3_TOK_PUNCT:   tc = (td3_vec4){0.70f, 0.76f, 0.84f, 1.0f}; break;
                                default: break;
                            }
                            td3_shaped_glyph *sg = NULL;
                            size_t sgc = 0;
                            float sadv = 0.0f;
                            if (td3_font_shape_utf8(hud_mono, seg, sn, &frame_arena, &sg, &sgc, &sadv)) {
                                ht_count += emit_hud_text(hud_mono, &frame_arena, seg, lx, base_y, tc,
                                                          hud_t_buf + ht_count, 16384u - ht_count);
                                lx += sadv;
                            }
                        }
                        if (cfg_editor.cursor >= pos && cfg_editor.cursor <= pos + llen) {
                            size_t coff = cfg_editor.cursor - pos;
                            float cadv = 0.0f;
                            if (coff > 0) {
                                td3_shaped_glyph *cg = NULL;
                                size_t cgc = 0;
                                (void)td3_font_shape_utf8(hud_mono, src + pos, coff, &frame_arena, &cg, &cgc, &cadv);
                            }
                            float cx = ox + 14.0f * ui_scale + cadv;
                            emit_solid_quad_2d(hud_r_buf, &hr_count, 2048u,
                                               cx, ly, cx + 2.0f * ui_scale, ly + line_h - 3.0f * ui_scale,
                                               (td3_vec4){0.96f, 0.85f, 0.35f, 1.0f});
                        }
                    }
                    if (le >= slen) break;
                    pos = le + 1u;
                    line_idx++;
                }
            }

            /* M7: External command Markdown output overlay panel */
            if (panel_open && panel_layout) {
                float ow = 760.0f * ui_scale;
                if (ow > (float)fb_w - 60.0f) ow = (float)fb_w - 60.0f;
                float oh = (float)fb_h - hud_h - 60.0f * ui_scale;
                if (oh < 200.0f) oh = 200.0f;
                float ox = ((float)fb_w - ow) * 0.5f;
                float oy = hud_h + 24.0f * ui_scale;
                float hdr_h = 34.0f * ui_scale;
                emit_solid_quad_2d(hud_r_buf, &hr_count, 2048u, ox - 2.0f, oy - 2.0f, ox + ow + 2.0f, oy + oh + 2.0f,
                                   (td3_vec4){0.35f, 0.56f, 0.88f, 0.92f});
                emit_solid_quad_2d(hud_r_buf, &hr_count, 2048u, ox, oy, ox + ow, oy + oh,
                                   (td3_vec4){0.08f, 0.11f, 0.16f, 0.97f});
                emit_solid_quad_2d(hud_r_buf, &hr_count, 2048u, ox, oy, ox + ow, oy + hdr_h,
                                   (td3_vec4){0.12f, 0.17f, 0.25f, 1.0f});
                char phdr[192];
                snprintf(phdr, sizeof(phdr), "%.120s   (Scroll: Wheel/Arrows | Esc: Close)", panel_title);
                ht_count += emit_hud_text(hud_sans, &frame_arena, phdr,
                                          ox + 12.0f * ui_scale, oy + 22.0f * ui_scale,
                                          (td3_vec4){0.94f, 0.97f, 1.0f, 1.0f},
                                          hud_t_buf + ht_count, 16384u - ht_count);
                size_t pr = 0, pt = 0, pi = 0;
                td3_layout_emit_2d_ex(panel_layout, ox + 20.0f * ui_scale, oy + hdr_h + 12.0f * ui_scale - panel_scroll_y,
                                      tmp_rects, max_rects, &pr, tmp_text, max_text, &pt,
                                      img2d_buf, max_imgs, &pi);
                for (size_t i = 0; i < pr && hr_count < 2048u; ++i) {
                    hud_r_buf[hr_count++] = (td3_grid_vertex){tmp_rects[i].pos, tmp_rects[i].color};
                }
                for (size_t i = 0; i < pt && ht_count < 16384u; ++i) {
                    hud_t_buf[ht_count++] = (td3_text_vertex){tmp_text[i].pos, tmp_text[i].uv, tmp_text[i].color};
                }
            }

            /* Persistent History Picker overlay */
            if (history_open && corpus) {
                float hw = 680.0f * ui_scale;
                if (hw > (float)fb_w - 40.0f) hw = (float)fb_w - 40.0f;
                float hx = ((float)fb_w - hw) * 0.5f;
                float hy = hud_h + 12.0f * ui_scale;
                float row_h = roundf(28.0f * ui_scale);
                float inp_h = roundf(36.0f * ui_scale);
                size_t show_n = history_match_count < 12u ? history_match_count : 12u;
                size_t start_i = 0;
                if (history_sel >= 12u) start_i = history_sel - 11u;
                float hh = inp_h + (float)(show_n > 0 ? show_n : 1u) * row_h + 8.0f * ui_scale;

                emit_solid_quad_2d(hud_r_buf, &hr_count, 2048u, hx - 2.0f, hy - 2.0f, hx + hw + 2.0f, hy + hh + 2.0f,
                                   (td3_vec4){0.35f, 0.56f, 0.88f, 0.92f});
                emit_solid_quad_2d(hud_r_buf, &hr_count, 2048u, hx, hy, hx + hw, hy + hh,
                                   (td3_vec4){0.08f, 0.11f, 0.16f, 0.97f});
                emit_solid_quad_2d(hud_r_buf, &hr_count, 2048u, hx + 4.0f * ui_scale, hy + 4.0f * ui_scale,
                                   hx + hw - 4.0f * ui_scale, hy + inp_h - 2.0f * ui_scale,
                                   (td3_vec4){0.13f, 0.18f, 0.26f, 1.0f});
                char hline[280];
                snprintf(hline, sizeof(hline), "History > %.120s_", history_buf);
                ht_count += emit_hud_text(hud_mono, &frame_arena, hline,
                                          hx + 12.0f * ui_scale, hy + 23.0f * ui_scale,
                                          (td3_vec4){0.96f, 0.98f, 1.0f, 1.0f},
                                          hud_t_buf + ht_count, 16384u - ht_count);

                int64_t now_ts = (int64_t)time(NULL);
                if (history_match_count == 0) {
                    ht_count += emit_hud_text(hud_sans, &frame_arena, "No matching history",
                                              hx + 14.0f * ui_scale, hy + inp_h + 20.0f * ui_scale,
                                              (td3_vec4){0.62f, 0.68f, 0.78f, 0.9f},
                                              hud_t_buf + ht_count, 16384u - ht_count);
                } else {
                    for (size_t k = 0; k < show_n && (start_i + k) < history_match_count; ++k) {
                        size_t mi = start_i + k;
                        int64_t di = history_docs[mi];
                        if (di < 0 || (size_t)di >= corpus->doc_count) continue;
                        const td3_doc_entry *hd = &corpus->docs[di];
                        float ry = hy + inp_h + (float)k * row_h;
                        if (mi == history_sel) {
                            emit_solid_quad_2d(hud_r_buf, &hr_count, 2048u,
                                               hx + 4.0f * ui_scale, ry, hx + hw - 4.0f * ui_scale, ry + row_h,
                                               (td3_vec4){0.20f, 0.36f, 0.62f, 0.95f});
                        }
                        const char *htitle = hd->title ? hd->title : "(untitled)";
                        const char *hctx = (hd->context && hd->context[0]) ? hd->context : "";
                        char rlbl[224];
                        if (hctx[0]) {
                            snprintf(rlbl, sizeof(rlbl), "%.120s   (%.80s)", htitle, hctx);
                        } else {
                            snprintf(rlbl, sizeof(rlbl), "%.160s", htitle);
                        }
                        ht_count += emit_hud_text(hud_sans, &frame_arena, rlbl,
                                                  hx + 14.0f * ui_scale, ry + 19.0f * ui_scale,
                                                  (td3_vec4){0.92f, 0.95f, 1.0f, 1.0f},
                                                  hud_t_buf + ht_count, 16384u - ht_count);
                        char age_buf[32];
                        td3_history_format_age(history_ts[mi], now_ts, age_buf, sizeof(age_buf));
                        float aw_px = (float)strlen(age_buf) * 8.0f * ui_scale;
                        ht_count += emit_hud_text(hud_mono, &frame_arena, age_buf,
                                                  hx + hw - aw_px - 16.0f * ui_scale, ry + 19.0f * ui_scale,
                                                  (td3_vec4){0.66f, 0.75f, 0.88f, 0.9f},
                                                  hud_t_buf + ht_count, 16384u - ht_count);
                    }
                }
            }

            /* M4: Command Palette overlay */
            if (palette_open) {
                float pw = 620.0f * ui_scale;
                if (pw > (float)fb_w - 40.0f) pw = (float)fb_w - 40.0f;
                float px = ((float)fb_w - pw) * 0.5f;
                float py = hud_h + 12.0f * ui_scale;
                float row_h = roundf(28.0f * ui_scale);
                float inp_h = roundf(36.0f * ui_scale);
                size_t show_n = palette_match_count < 10u ? palette_match_count : 10u;
                size_t start_i = 0;
                if (palette_sel >= 10u) start_i = palette_sel - 9u;
                float ph = inp_h + (float)(show_n > 0 ? show_n : 1u) * row_h + 8.0f * ui_scale;

                emit_solid_quad_2d(hud_r_buf, &hr_count, 2048u, px - 2.0f, py - 2.0f, px + pw + 2.0f, py + ph + 2.0f,
                                   (td3_vec4){0.35f, 0.56f, 0.88f, 0.92f});
                emit_solid_quad_2d(hud_r_buf, &hr_count, 2048u, px, py, px + pw, py + ph,
                                   (td3_vec4){0.08f, 0.11f, 0.16f, 0.97f});
                emit_solid_quad_2d(hud_r_buf, &hr_count, 2048u, px + 4.0f * ui_scale, py + 4.0f * ui_scale,
                                   px + pw - 4.0f * ui_scale, py + inp_h - 2.0f * ui_scale,
                                   (td3_vec4){0.13f, 0.18f, 0.26f, 1.0f});
                char pline[280];
                if (in.preedit_len > 0) {
                    snprintf(pline, sizeof(pline), "> %.120s[%.80s]_", palette_buf, in.preedit_buf);
                } else {
                    snprintf(pline, sizeof(pline), "> %.120s_", palette_buf);
                }
                ht_count += emit_hud_text(hud_mono, &frame_arena, pline,
                                          px + 12.0f * ui_scale, py + 23.0f * ui_scale,
                                          (td3_vec4){0.96f, 0.98f, 1.0f, 1.0f},
                                          hud_t_buf + ht_count, 16384u - ht_count);

                if (palette_match_count == 0) {
                    ht_count += emit_hud_text(hud_sans, &frame_arena, "No matching commands",
                                              px + 14.0f * ui_scale, py + inp_h + 20.0f * ui_scale,
                                              (td3_vec4){0.62f, 0.68f, 0.78f, 0.9f},
                                              hud_t_buf + ht_count, 16384u - ht_count);
                } else {
                    for (size_t k = 0; k < show_n && (start_i + k) < palette_match_count; ++k) {
                        size_t mi = start_i + k;
                        const td3_cmd_entry *ce = &cmd_reg.entries[palette_matches[mi]];
                        float ry = py + inp_h + (float)k * row_h;
                        if (mi == palette_sel) {
                            emit_solid_quad_2d(hud_r_buf, &hr_count, 2048u,
                                               px + 4.0f * ui_scale, ry, px + pw - 4.0f * ui_scale, ry + row_h,
                                               (td3_vec4){0.20f, 0.36f, 0.62f, 0.95f});
                        }
                        char rlbl[192];
                        snprintf(rlbl, sizeof(rlbl), "%s: %s", ce->category, ce->title);
                        ht_count += emit_hud_text(hud_sans, &frame_arena, rlbl,
                                                  px + 14.0f * ui_scale, ry + 19.0f * ui_scale,
                                                  (td3_vec4){0.92f, 0.95f, 1.0f, 1.0f},
                                                  hud_t_buf + ht_count, 16384u - ht_count);
                        if (ce->shortcut[0]) {
                            float sw = (float)strlen(ce->shortcut) * 8.5f * ui_scale;
                            ht_count += emit_hud_text(hud_mono, &frame_arena, ce->shortcut,
                                                      px + pw - sw - 16.0f * ui_scale, ry + 19.0f * ui_scale,
                                                      (td3_vec4){0.68f, 0.76f, 0.88f, 0.9f},
                                                      hud_t_buf + ht_count, 16384u - ht_count);
                        }
                    }
                }
            }

            /* M5: [[Wikilink]] Auto-Complete popup */
            if (edit_mode && wl_ac_active && wl_ac_count > 0 && !palette_open) {
                float acw = 420.0f * ui_scale;
                if (acw > (float)fb_w - 16.0f) acw = (float)fb_w - 16.0f;
                float rh = roundf(24.0f * ui_scale);
                float ach = (float)wl_ac_count * rh + 8.0f * ui_scale;
                float ax = (float)split_x + 24.0f * ui_scale;
                float ay = hud_h + 60.0f * ui_scale;
                if (active_card_valid && edit_live_state.out_has_cursor) {
                    td3_vec3 cw = td3_vec3_add(
                        active_card_origin,
                        td3_vec3_add(
                            td3_vec3_scale(active_card_right, edit_live_state.out_cursor_x * active_card_scale),
                            td3_vec3_scale(active_card_down,
                                           (edit_live_state.out_cursor_y + edit_live_state.out_cursor_h - active_card_scroll_y) * active_card_scale)
                        )
                    );
                    td3_vec4 clip = td3_mat4_mul_vec4(view_proj, (td3_vec4){cw.x, cw.y, cw.z, 1.0f});
                    if (clip.w > 1e-4f) {
                        float nx = clip.x / clip.w;
                        float ny = clip.y / clip.w;
                        ax = (float)split_x + (nx * 0.5f + 0.5f) * (float)right_w;
                        ay = (ny * 0.5f + 0.5f) * (float)fb_h + 6.0f * ui_scale;
                    }
                }
                if (ax + acw > (float)fb_w - 8.0f) ax = (float)fb_w - acw - 8.0f;
                if (ax < (float)split_x + 8.0f) ax = (float)split_x + 8.0f;
                if (ay + ach > (float)fb_h - 8.0f) ay = (float)fb_h - ach - 8.0f;
                if (ay < hud_h + 8.0f) ay = hud_h + 8.0f;

                emit_solid_quad_2d(hud_r_buf, &hr_count, 2048u, ax - 1.0f, ay - 1.0f, ax + acw + 1.0f, ay + ach + 1.0f,
                                   (td3_vec4){0.35f, 0.58f, 0.90f, 0.9f});
                emit_solid_quad_2d(hud_r_buf, &hr_count, 2048u, ax, ay, ax + acw, ay + ach,
                                   (td3_vec4){0.08f, 0.11f, 0.17f, 0.97f});
                size_t max_chars = (size_t)((acw - 20.0f * ui_scale) / (7.5f * ui_scale));
                if (max_chars < 8u) max_chars = 8u;
                for (size_t k = 0; k < wl_ac_count; ++k) {
                    int64_t adi = wl_ac_docs[k];
                    if (adi < 0 || (size_t)adi >= corpus->doc_count) continue;
                    const td3_doc_entry *ad = &corpus->docs[adi];
                    float ry = ay + 4.0f * ui_scale + (float)k * rh;
                    if (k == wl_ac_sel) {
                        emit_solid_quad_2d(hud_r_buf, &hr_count, 2048u,
                                           ax + 3.0f * ui_scale, ry, ax + acw - 3.0f * ui_scale, ry + rh,
                                           (td3_vec4){0.18f, 0.36f, 0.64f, 0.95f});
                    }
                    const char *raw_t = ad->title ? ad->title : "";
                    size_t tl = strlen(raw_t);
                    char tbuf[192];
                    if (tl > max_chars || tl >= sizeof(tbuf)) {
                        size_t lim = max_chars < sizeof(tbuf) - 1u ? max_chars : sizeof(tbuf) - 1u;
                        size_t cut = utf8_safe_trim(raw_t, lim);
                        memcpy(tbuf, raw_t, cut);
                        tbuf[cut] = '\0';
                        raw_t = tbuf;
                    }
                    ht_count += emit_hud_text(hud_sans, &frame_arena, raw_t,
                                              ax + 10.0f * ui_scale, ry + 17.0f * ui_scale,
                                              (td3_vec4){0.94f, 0.97f, 1.0f, 1.0f},
                                              hud_t_buf + ht_count, 16384u - ht_count);
                }
            }

            /* Floating severity-styled toast pill */
            if (prompt_mode == PROMPT_UNSAVED_CONFIRM) {
                float mw = 520.0f * ui_scale;
                if (mw > (float)fb_w - 40.0f) mw = (float)fb_w - 40.0f;
                float mh = 128.0f * ui_scale;
                float mx = roundf(((float)fb_w - mw) * 0.5f);
                float my = roundf(((float)fb_h - mh) * 0.5f);
                td3_vec4 amber = {0.92f, 0.72f, 0.28f, 0.96f};
                emit_solid_quad_2d(hud_r_buf, &hr_count, 2048u, mx - 2.0f, my - 2.0f, mx + mw + 2.0f, my + mh + 2.0f, amber);
                emit_solid_quad_2d(hud_r_buf, &hr_count, 2048u, mx, my, mx + mw, my + mh, (td3_vec4){0.08f, 0.10f, 0.14f, 0.97f});
                emit_solid_quad_2d(hud_r_buf, &hr_count, 2048u, mx, my, mx + mw, my + 34.0f * ui_scale, (td3_vec4){0.18f, 0.15f, 0.08f, 1.0f});
                ht_count += emit_hud_text(hud_sans, &frame_arena, "Unsaved Changes",
                                          mx + 16.0f * ui_scale, my + 23.0f * ui_scale,
                                          (td3_vec4){1.0f, 0.91f, 0.65f, 1.0f},
                                          hud_t_buf + ht_count, 16384u - ht_count);
                char mline[160];
                snprintf(mline, sizeof(mline), "Save edits to '%.96s' before continuing?", path_basename_const(editor.path));
                ht_count += emit_hud_text(hud_sans, &frame_arena, mline,
                                          mx + 16.0f * ui_scale, my + 66.0f * ui_scale,
                                          (td3_vec4){0.93f, 0.96f, 1.0f, 1.0f},
                                          hud_t_buf + ht_count, 16384u - ht_count);
                ht_count += emit_hud_text(hud_mono, &frame_arena, "[S] Save    |    [D] Discard    |    [Esc] Cancel",
                                          mx + 16.0f * ui_scale, my + 104.0f * ui_scale,
                                          (td3_vec4){0.78f, 0.86f, 0.96f, 0.95f},
                                          hud_t_buf + ht_count, 16384u - ht_count);
            }
            if (now < hud_notice_until && hud_notice[0]) {
                double rem = hud_notice_until - now;
                float alpha = (rem < 0.25) ? (float)(rem / 0.25) : 1.0f;
                if (alpha < 0.0f) alpha = 0.0f;
                if (alpha > 1.0f) alpha = 1.0f;

                hud_toast_level lvl = hud_toast_infer_level(hud_notice);
                if (hud_notice_lvl == HUD_TOAST_ERR) lvl = HUD_TOAST_ERR;
                else if (hud_notice_lvl == HUD_TOAST_OK && lvl == HUD_TOAST_INFO) lvl = HUD_TOAST_OK;

                td3_vec4 bg, accent, fg;
                if (lvl == HUD_TOAST_OK) {
                    bg = (td3_vec4){0.07f, 0.14f, 0.11f, 0.92f * alpha};
                    accent = (td3_vec4){0.30f, 0.80f, 0.52f, 0.95f * alpha};
                    fg = (td3_vec4){0.89f, 0.98f, 0.93f, alpha};
                } else if (lvl == HUD_TOAST_ERR) {
                    bg = (td3_vec4){0.18f, 0.08f, 0.08f, 0.94f * alpha};
                    accent = (td3_vec4){0.92f, 0.36f, 0.32f, 0.98f * alpha};
                    fg = (td3_vec4){1.0f, 0.91f, 0.90f, alpha};
                } else {
                    bg = (td3_vec4){0.08f, 0.11f, 0.16f, 0.92f * alpha};
                    accent = (td3_vec4){0.38f, 0.62f, 0.92f, 0.92f * alpha};
                    fg = (td3_vec4){0.92f, 0.96f, 1.0f, alpha};
                }

                td3_shaped_glyph *tg = NULL;
                size_t tgc = 0;
                float text_w = 0.0f;
                (void)td3_font_shape_utf8(hud_sans, hud_notice, strlen(hud_notice), &frame_arena, &tg, &tgc, &text_w);
                float pad_x = 14.0f * ui_scale;
                float acc_w = 4.0f * ui_scale;
                float pill_w = acc_w + pad_x * 2.0f + text_w;
                float max_pw = (float)fb_w - 40.0f * ui_scale;
                if (pill_w > max_pw && max_pw > 100.0f) pill_w = max_pw;
                float pill_h = roundf(32.0f * ui_scale);
                float px = roundf(((float)fb_w - pill_w) * 0.5f);
                float py = roundf((float)fb_h - pill_h - 22.0f * ui_scale);

                emit_solid_quad_2d(hud_r_buf, &hr_count, 2048u, px - 1.0f, py - 1.0f, px + pill_w + 1.0f, py + pill_h + 1.0f, accent);
                emit_solid_quad_2d(hud_r_buf, &hr_count, 2048u, px, py, px + pill_w, py + pill_h, bg);
                emit_solid_quad_2d(hud_r_buf, &hr_count, 2048u, px, py, px + acc_w, py + pill_h, accent);
                ht_count += emit_hud_text(hud_sans, &frame_arena, hud_notice,
                                          px + acc_w + pad_x, py + roundf(21.0f * ui_scale),
                                          fg, hud_t_buf + ht_count, 16384u - ht_count);
            } else {
                hud_notice_lvl = HUD_TOAST_INFO;
            }

            frame.line_verts = line_verts;
            frame.line_vert_count = lcount;
            frame.point_verts = point_verts;
            frame.point_vert_count = pcount;
            frame.rect3d_verts = r3_count > 0 ? r3_buf : NULL;
            frame.rect3d_vert_count = r3_count;
            frame.text3d_verts = t3_count > 0 ? t3_buf : NULL;
            frame.text3d_vert_count = t3_count;
            frame.image3d_quads = i3_count > 0 ? img3d_buf : NULL;
            frame.image3d_quad_count = i3_count;
            frame.doc2d_rects = lr_count > 0 ? left_r_buf : NULL;
            frame.doc2d_rect_count = lr_count;
            frame.doc2d_text = lt_count > 0 ? left_t_buf : NULL;
            frame.doc2d_text_count = lt_count;
            frame.rect2d_verts = hr_count > 0 ? hud_r_buf : NULL;
            frame.rect2d_vert_count = hr_count;
            frame.text2d_verts = hud_t_buf;
            frame.text2d_vert_count = ht_count;
        } else if (single_layout) {
            size_t dr = 0, dt_c = 0, di_c = 0;
            if (single_mode_2d) {
                float ox = ((float)fb_w - single_layout->width) * 0.5f;
                if (ox < 32.0f) ox = 32.0f;
                td3_layout_emit_2d_ex(single_layout, ox, 70.0f - left_scroll_y,
                                      tmp_rects, max_rects, &dr, tmp_text, max_text, &dt_c,
                                      img2d_buf, max_imgs, &di_c);
            } else {
                float scale = 0.0075f;
                td3_vec3 origin = {-single_layout->width * 0.5f * scale, 4.8f, 0.0f};
                td3_layout_emit_3d_window_ex(single_layout, origin,
                                             (td3_vec3){1.0f, 0.0f, 0.0f},
                                             (td3_vec3){0.0f, -1.0f, 0.0f},
                                             scale, 0.0f, 0.0f,
                                             tmp_rects, max_rects, &dr, tmp_text, max_text, &dt_c,
                                             img3d_buf, max_imgs, &di_c);
            }
            for (size_t i = 0; i < dr; ++i) r3_buf[i] = (td3_grid_vertex){tmp_rects[i].pos, tmp_rects[i].color};
            for (size_t i = 0; i < dt_c; ++i) t3_buf[i] = (td3_text_vertex){tmp_text[i].pos, tmp_text[i].uv, tmp_text[i].color};

            char status[256];
            snprintf(status, sizeof(status),
                     "td3 [%s]  |  %.0f FPS  |  %s  |  Tab: 2D/3D  Esc: Quit",
                     single_mode_2d ? "2D" : "3D", fps_val, single_label);
            size_t hc = emit_hud_text(hud_mono, &frame_arena, status,
                                      16.0f * ui_scale, roundf(27.0f * ui_scale),
                                      (td3_vec4){0.82f, 0.88f, 0.96f, 0.95f},
                                      hud_t_buf, 16384u);

            frame.line_verts = single_mode_2d ? NULL : line_verts;
            frame.line_vert_count = single_mode_2d ? 0 : base_grid_lines;
            frame.rect3d_verts = single_mode_2d ? NULL : r3_buf;
            frame.rect3d_vert_count = single_mode_2d ? 0 : dr;
            frame.text3d_verts = single_mode_2d ? NULL : t3_buf;
            frame.text3d_vert_count = single_mode_2d ? 0 : dt_c;
            frame.image3d_quads = (!single_mode_2d && di_c > 0) ? img3d_buf : NULL;
            frame.image3d_quad_count = single_mode_2d ? 0 : di_c;
            frame.rect2d_verts = single_mode_2d ? r3_buf : NULL;
            frame.rect2d_vert_count = single_mode_2d ? dr : 0;
            frame.image2d_quads = (single_mode_2d && di_c > 0) ? img2d_buf : NULL;
            frame.image2d_quad_count = single_mode_2d ? di_c : 0;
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

    if (editor.loaded && editor.dirty) {
        if (cfg.auto_save) {
            editor_save_and_invalidate(&editor, doc_cache, TD3_CLOUD_DOC_SLOTS, now_sec(), NULL);
        } else {
            td3_log_warn("editor", "exiting with unsaved changes in '%s' (auto_save=false)", editor.path);
        }
    }
    if (nav_hist.dirty && hist_path[0]) {
        (void)td3_history_save(&nav_hist, hist_path);
    }
    volatile_res_destroy(vol_results);
    code_exec_job_destroy(&exec_job);
    td3_editor_destroy(&cfg_editor);
    ext_cmd_job_destroy(&ext_job);
    td3_arena_destroy(&panel_arena);
    reembed_job_destroy(&reembed);
    td3_arena_destroy(&edit_arena);
    td3_editor_destroy(&editor);
    td3_free(search_doc_mask);
    td3_free(search_mask);
    td3_free(img2d_buf);
    td3_free(img3d_buf);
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
    if (ui_sans_face) td3_font_face_destroy(ui_sans_face);
    if (ui_mono_face) td3_font_face_destroy(ui_mono_face);
    td3_font_set_destroy(&fonts);
    td3_font_system_destroy(font_sys);
    td3_free(single_buf);
    td3_free(tree_rows);
    td3_file_tree_destroy(file_tree);
    td3_embed_destroy(embedder);
    td3_config_destroy(&cfg);
    td3_corpus_destroy(corpus);

    if (td3_mem_live_allocs() != 0) {
        fprintf(stderr, "td3: memory leak detected: %zu allocs (%zu bytes)\n",
                td3_mem_live_allocs(), td3_mem_live_bytes());
        return 2;
    }
    return 0;
}
