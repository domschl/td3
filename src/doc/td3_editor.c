#include "doc/td3_editor.h"

#include "core/td3_log.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static void edit_op_free(td3_edit_op *op) {
    if (op->removed) {
        td3_free(op->removed);
        op->removed = NULL;
    }
    if (op->inserted) {
        td3_free(op->inserted);
        op->inserted = NULL;
    }
    op->removed_len = 0;
    op->inserted_len = 0;
}

static void stack_clear(td3_edit_op *stack, size_t *count) {
    for (size_t i = 0; i < *count; ++i) {
        edit_op_free(&stack[i]);
    }
    *count = 0;
}

static char *dup_bytes(const char *src, size_t len) {
    if (!src || len == 0) return NULL;
    char *p = (char *)td3_alloc(len);
    memcpy(p, src, len);
    return p;
}

static bool is_utf8_cont(unsigned char c) {
    return (c & 0xC0u) == 0x80u;
}

static size_t prev_utf8(const char *s, size_t pos) {
    if (pos == 0) return 0;
    size_t p = pos - 1u;
    while (p > 0 && is_utf8_cont((unsigned char)s[p])) {
        p--;
    }
    return p;
}

static size_t next_utf8(const char *s, size_t len, size_t pos) {
    if (pos >= len) return len;
    size_t p = pos + 1u;
    while (p < len && is_utf8_cont((unsigned char)s[p])) {
        p++;
    }
    return p;
}

static void ensure_cap(td3_editor *ed, size_t need_len) {
    size_t need = need_len + 1u;
    if (need <= ed->cap) return;
    size_t ncap = ed->cap ? ed->cap : 256u;
    while (ncap < need) {
        ncap *= 2u;
    }
    ed->text = (char *)td3_realloc(ed->text, ncap);
    ed->cap = ncap;
}

static void raw_replace(
    td3_editor *ed,
    size_t pos,
    size_t del_len,
    const char *ins,
    size_t ins_len
) {
    if (pos > ed->len) pos = ed->len;
    if (pos + del_len > ed->len) del_len = ed->len - pos;
    size_t new_len = ed->len - del_len + ins_len;
    ensure_cap(ed, new_len);
    size_t tail = ed->len - (pos + del_len);
    if (tail > 0 && ins_len != del_len) {
        memmove(ed->text + pos + ins_len, ed->text + pos + del_len, tail);
    }
    if (ins && ins_len > 0) {
        memcpy(ed->text + pos, ins, ins_len);
    }
    ed->len = new_len;
    ed->text[ed->len] = '\0';
}

static void push_undo(td3_editor *ed, td3_edit_op op) {
    if (ed->undo_count == TD3_EDIT_MAX_UNDO) {
        edit_op_free(&ed->undo_stack[0]);
        memmove(&ed->undo_stack[0], &ed->undo_stack[1],
                (TD3_EDIT_MAX_UNDO - 1u) * sizeof(td3_edit_op));
        ed->undo_count--;
    }
    ed->undo_stack[ed->undo_count++] = op;
}

static void apply_edit(
    td3_editor *ed,
    size_t pos,
    size_t del_len,
    const char *ins,
    size_t ins_len,
    size_t next_cursor,
    size_t next_anchor
) {
    td3_edit_op op;
    memset(&op, 0, sizeof(op));
    op.pos = pos;
    op.removed_len = del_len;
    op.removed = (del_len > 0) ? dup_bytes(ed->text + pos, del_len) : NULL;
    op.inserted_len = ins_len;
    op.inserted = (ins_len > 0) ? dup_bytes(ins, ins_len) : NULL;
    op.prev_cursor = ed->cursor;
    op.prev_anchor = ed->anchor;
    op.next_cursor = next_cursor;
    op.next_anchor = next_anchor;

    raw_replace(ed, pos, del_len, ins, ins_len);
    ed->cursor = next_cursor;
    ed->anchor = next_anchor;
    ed->dirty = true;
    ed->revision++;
    stack_clear(ed->redo_stack, &ed->redo_count);
    push_undo(ed, op);
}

void td3_editor_init(td3_editor *ed) {
    memset(ed, 0, sizeof(*ed));
    ed->doc_idx = -1;
}

void td3_editor_destroy(td3_editor *ed) {
    if (!ed) return;
    stack_clear(ed->undo_stack, &ed->undo_count);
    stack_clear(ed->redo_stack, &ed->redo_count);
    if (ed->text) td3_free(ed->text);
    if (ed->clip) td3_free(ed->clip);
    memset(ed, 0, sizeof(*ed));
    ed->doc_idx = -1;
}

void td3_editor_load(
    td3_editor *ed,
    const char *path,
    int64_t doc_idx,
    const char *text,
    size_t len
) {
    if (!ed) return;
    stack_clear(ed->undo_stack, &ed->undo_count);
    stack_clear(ed->redo_stack, &ed->redo_count);

    ensure_cap(ed, len);
    if (text && len > 0) {
        memcpy(ed->text, text, len);
    }
    ed->len = len;
    ed->text[ed->len] = '\0';

    ed->cursor = 0;
    ed->anchor = 0;
    ed->doc_idx = doc_idx;
    ed->loaded = true;
    ed->dirty = false;
    ed->revision++;

    if (path != ed->path) {
        ed->path[0] = '\0';
        if (path && path[0]) {
            size_t plen = strlen(path);
            if (plen >= sizeof(ed->path)) plen = sizeof(ed->path) - 1u;
            memcpy(ed->path, path, plen);
            ed->path[plen] = '\0';
        }
    }
}

size_t td3_editor_clamp_utf8(const td3_editor *ed, size_t pos) {
    if (!ed || !ed->text || ed->len == 0) return 0;
    if (pos >= ed->len) return ed->len;
    while (pos > 0 && is_utf8_cont((unsigned char)ed->text[pos])) {
        pos--;
    }
    return pos;
}

void td3_editor_set_cursor(td3_editor *ed, size_t byte_pos, bool extend_sel) {
    if (!ed) return;
    size_t p = td3_editor_clamp_utf8(ed, byte_pos);
    ed->cursor = p;
    if (!extend_sel) {
        ed->anchor = p;
    }
}

bool td3_editor_has_selection(const td3_editor *ed) {
    return ed && ed->cursor != ed->anchor;
}

void td3_editor_selection_range(const td3_editor *ed, size_t *out_start, size_t *out_end) {
    if (!ed) {
        if (out_start) *out_start = 0;
        if (out_end) *out_end = 0;
        return;
    }
    size_t a = ed->anchor;
    size_t b = ed->cursor;
    if (a > b) {
        size_t tmp = a;
        a = b;
        b = tmp;
    }
    if (out_start) *out_start = a;
    if (out_end) *out_end = b;
}

void td3_editor_select_all(td3_editor *ed) {
    if (!ed) return;
    ed->anchor = 0;
    ed->cursor = ed->len;
}

bool td3_editor_insert(td3_editor *ed, const char *utf8, size_t len) {
    if (!ed || !ed->loaded) return false;
    if (!utf8 && len > 0) return false;
    size_t s = 0, e = 0;
    td3_editor_selection_range(ed, &s, &e);
    if (s == e && len == 0) return false;
    size_t nc = s + len;
    apply_edit(ed, s, e - s, utf8, len, nc, nc);
    return true;
}

size_t td3_wikilink_ac_apply(
    td3_editor *ed,
    size_t open_pos,
    bool has_closing,
    const char *target_title
) {
    if (!ed || !ed->loaded || !target_title || !target_title[0]) return 0;
    size_t start = open_pos + 2u;
    if (start > ed->cursor || ed->cursor > ed->len) return 0;
    size_t tlen = strlen(target_title);
    size_t ins_len = tlen + (has_closing ? 0u : 2u);
    char *buf = (char *)td3_alloc(ins_len + 1u);
    memcpy(buf, target_title, tlen);
    if (!has_closing) {
        buf[tlen] = ']';
        buf[tlen + 1u] = ']';
    }
    buf[ins_len] = '\0';
    size_t nc = start + tlen + 2u;
    if (nc > ed->len - (ed->cursor - start) + ins_len) {
        nc = start + ins_len;
    }
    apply_edit(ed, start, ed->cursor - start, buf, ins_len, nc, nc);
    td3_free(buf);
    return nc;
}

bool td3_editor_backspace(td3_editor *ed) {
    if (!ed || !ed->loaded) return false;
    if (td3_editor_has_selection(ed)) {
        size_t s = 0, e = 0;
        td3_editor_selection_range(ed, &s, &e);
        apply_edit(ed, s, e - s, NULL, 0, s, s);
        return true;
    }
    if (ed->cursor == 0) return false;
    size_t p = prev_utf8(ed->text, ed->cursor);
    apply_edit(ed, p, ed->cursor - p, NULL, 0, p, p);
    return true;
}

bool td3_editor_delete(td3_editor *ed) {
    if (!ed || !ed->loaded) return false;
    if (td3_editor_has_selection(ed)) {
        size_t s = 0, e = 0;
        td3_editor_selection_range(ed, &s, &e);
        apply_edit(ed, s, e - s, NULL, 0, s, s);
        return true;
    }
    if (ed->cursor >= ed->len) return false;
    size_t n = next_utf8(ed->text, ed->len, ed->cursor);
    apply_edit(ed, ed->cursor, n - ed->cursor, NULL, 0, ed->cursor, ed->cursor);
    return true;
}

void td3_editor_move_left(td3_editor *ed, bool extend_sel) {
    if (!ed || !ed->loaded) return;
    if (!extend_sel && td3_editor_has_selection(ed)) {
        size_t s = 0, e = 0;
        td3_editor_selection_range(ed, &s, &e);
        ed->cursor = ed->anchor = s;
        return;
    }
    ed->cursor = prev_utf8(ed->text, ed->cursor);
    if (!extend_sel) ed->anchor = ed->cursor;
}

void td3_editor_move_right(td3_editor *ed, bool extend_sel) {
    if (!ed || !ed->loaded) return;
    if (!extend_sel && td3_editor_has_selection(ed)) {
        size_t s = 0, e = 0;
        td3_editor_selection_range(ed, &s, &e);
        ed->cursor = ed->anchor = e;
        return;
    }
    ed->cursor = next_utf8(ed->text, ed->len, ed->cursor);
    if (!extend_sel) ed->anchor = ed->cursor;
}

static size_t line_start(const char *s, size_t pos) {
    while (pos > 0 && s[pos - 1u] != '\n') {
        pos--;
    }
    return pos;
}

static size_t line_end(const char *s, size_t len, size_t pos) {
    while (pos < len && s[pos] != '\n') {
        pos++;
    }
    if (pos > 0 && pos <= len && s[pos - 1u] == '\r') {
        pos--;
    }
    return pos;
}

static size_t count_codepoints(const char *s, size_t start, size_t end) {
    size_t cp = 0;
    for (size_t i = start; i < end; ++i) {
        if (!is_utf8_cont((unsigned char)s[i])) cp++;
    }
    return cp;
}

static size_t advance_codepoints(const char *s, size_t start, size_t end, size_t target_cp) {
    size_t p = start;
    size_t cp = 0;
    while (p < end && cp < target_cp) {
        p = next_utf8(s, end, p);
        cp++;
    }
    return p;
}

void td3_editor_move_up(td3_editor *ed, bool extend_sel) {
    if (!ed || !ed->loaded) return;
    size_t ls = line_start(ed->text, ed->cursor);
    if (ls == 0) {
        ed->cursor = 0;
    } else {
        size_t col = count_codepoints(ed->text, ls, ed->cursor);
        size_t prev_le = ls - 1u;
        size_t prev_ls = line_start(ed->text, prev_le);
        if (prev_le > prev_ls && ed->text[prev_le - 1u] == '\r') prev_le--;
        ed->cursor = advance_codepoints(ed->text, prev_ls, prev_le, col);
    }
    if (!extend_sel) ed->anchor = ed->cursor;
}

void td3_editor_move_down(td3_editor *ed, bool extend_sel) {
    if (!ed || !ed->loaded) return;
    size_t ls = line_start(ed->text, ed->cursor);
    size_t le = line_end(ed->text, ed->len, ed->cursor);
    size_t nl = le;
    if (nl < ed->len && ed->text[nl] == '\r') nl++;
    if (nl >= ed->len) {
        ed->cursor = ed->len;
    } else {
        size_t col = count_codepoints(ed->text, ls, ed->cursor);
        size_t next_ls = nl + 1u;
        size_t next_le = line_end(ed->text, ed->len, next_ls);
        ed->cursor = advance_codepoints(ed->text, next_ls, next_le, col);
    }
    if (!extend_sel) ed->anchor = ed->cursor;
}

void td3_editor_move_home(td3_editor *ed, bool extend_sel) {
    if (!ed || !ed->loaded) return;
    ed->cursor = line_start(ed->text, ed->cursor);
    if (!extend_sel) ed->anchor = ed->cursor;
}

void td3_editor_move_end(td3_editor *ed, bool extend_sel) {
    if (!ed || !ed->loaded) return;
    ed->cursor = line_end(ed->text, ed->len, ed->cursor);
    if (!extend_sel) ed->anchor = ed->cursor;
}

bool td3_editor_undo(td3_editor *ed) {
    if (!ed || !ed->loaded || ed->undo_count == 0) return false;
    td3_edit_op op = ed->undo_stack[--ed->undo_count];
    raw_replace(ed, op.pos, op.inserted_len, op.removed, op.removed_len);
    ed->cursor = op.prev_cursor;
    ed->anchor = op.prev_anchor;
    ed->dirty = true;
    ed->revision++;
    if (ed->redo_count < TD3_EDIT_MAX_UNDO) {
        ed->redo_stack[ed->redo_count++] = op;
    } else {
        edit_op_free(&op);
    }
    return true;
}

bool td3_editor_redo(td3_editor *ed) {
    if (!ed || !ed->loaded || ed->redo_count == 0) return false;
    td3_edit_op op = ed->redo_stack[--ed->redo_count];
    raw_replace(ed, op.pos, op.removed_len, op.inserted, op.inserted_len);
    ed->cursor = op.next_cursor;
    ed->anchor = op.next_anchor;
    ed->dirty = true;
    ed->revision++;
    push_undo(ed, op);
    return true;
}

static void set_internal_clip(td3_editor *ed, const char *s, size_t len) {
    if (ed->clip) {
        td3_free(ed->clip);
        ed->clip = NULL;
    }
    ed->clip_len = 0;
    if (s && len > 0) {
        ed->clip = dup_bytes(s, len);
        ed->clip_len = len;
    }
}

bool td3_editor_copy(td3_editor *ed) {
    if (!ed || !ed->loaded || !td3_editor_has_selection(ed)) return false;
    size_t s = 0, e = 0;
    td3_editor_selection_range(ed, &s, &e);
    size_t n = e - s;
    set_internal_clip(ed, ed->text + s, n);

    FILE *p = popen("wl-copy 2>/dev/null", "w");
    if (p) {
        if (n > 0 && fwrite(ed->text + s, 1u, n, p) != n) {
            td3_log_warn("editor", "short write to wl-copy");
        }
        int pc = pclose(p);
        if (pc != 0) {
            td3_log_warn("editor", "wl-copy exited with status %d", pc);
        }
    }
    return true;
}

bool td3_editor_cut(td3_editor *ed) {
    if (!td3_editor_copy(ed)) return false;
    size_t s = 0, e = 0;
    td3_editor_selection_range(ed, &s, &e);
    apply_edit(ed, s, e - s, NULL, 0, s, s);
    return true;
}

bool td3_editor_paste(td3_editor *ed) {
    if (!ed || !ed->loaded) return false;
    char *buf = NULL;
    size_t len = 0;
    size_t cap = 0;

    FILE *p = popen("wl-paste --no-newline 2>/dev/null", "r");
    if (p) {
        char tmp[1024];
        size_t nr;
        while ((nr = fread(tmp, 1u, sizeof(tmp), p)) > 0) {
            if (len + nr > cap) {
                size_t ncap = cap ? cap * 2u : 2048u;
                while (ncap < len + nr) ncap *= 2u;
                buf = (char *)td3_realloc(buf, ncap);
                cap = ncap;
            }
            memcpy(buf + len, tmp, nr);
            len += nr;
        }
        int rc = pclose(p);
        if (rc != 0) {
            td3_free(buf);
            buf = NULL;
            len = 0;
        }
    }

    bool ok = false;
    if (buf && len > 0) {
        ok = td3_editor_insert(ed, buf, len);
    } else if (ed->clip && ed->clip_len > 0) {
        ok = td3_editor_insert(ed, ed->clip, ed->clip_len);
    }
    td3_free(buf);
    return ok;
}

bool td3_editor_save_atomic(td3_editor *ed) {
    if (!ed || !ed->loaded || !ed->path[0]) {
        td3_log_err("editor", "cannot save: editor not loaded or empty path");
        return false;
    }
    char tmp_path[1100];
    int wn = snprintf(tmp_path, sizeof(tmp_path), "%s.td3tmp.%ld", ed->path, (long)getpid());
    if (wn <= 0 || (size_t)wn >= sizeof(tmp_path)) return false;

    FILE *f = fopen(tmp_path, "wb");
    if (!f) {
        td3_log_errno("editor", "open temp file", tmp_path);
        return false;
    }
    bool ok = true;
    if (ed->len > 0 && fwrite(ed->text, 1u, ed->len, f) != ed->len) {
        td3_log_errno("editor", "fwrite", tmp_path);
        ok = false;
    }
    if (ok && fflush(f) != 0) {
        td3_log_errno("editor", "fflush", tmp_path);
        ok = false;
    }
    if (ok && fsync(fileno(f)) != 0) {
        td3_log_errno("editor", "fsync", tmp_path);
        ok = false;
    }
    if (fclose(f) != 0) {
        td3_log_errno("editor", "fclose", tmp_path);
        ok = false;
    }
    if (!ok) {
        remove(tmp_path);
        return false;
    }
    if (rename(tmp_path, ed->path) != 0) {
        td3_log_errno("editor", "rename", ed->path);
        remove(tmp_path);
        return false;
    }
    ed->dirty = false;
    return true;
}

void td3_generate_uuid_v4(char out[37]) {
    unsigned char b[16];
    bool got = false;
    FILE *f = fopen("/dev/urandom", "rb");
    if (f) {
        if (fread(b, 1u, 16u, f) == 16u) got = true;
        fclose(f);
    }
    if (!got) {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        uint64_t s = (uint64_t)ts.tv_nsec ^ ((uint64_t)ts.tv_sec * 1000003ull) ^ ((uint64_t)getpid() << 17);
        for (size_t i = 0; i < 16u; ++i) {
            s ^= s >> 12;
            s ^= s << 25;
            s ^= s >> 27;
            b[i] = (unsigned char)((s * 2685821657736338717ull) >> 56);
        }
    }
    b[6] = (unsigned char)((b[6] & 0x0Fu) | 0x40u); /* version 4 */
    b[8] = (unsigned char)((b[8] & 0x3Fu) | 0x80u); /* variant 10xx */
    snprintf(out, 37u,
             "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
             b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7],
             b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
}

void td3_format_timestamp_iso8601(char out[40]) {
    time_t t = time(NULL);
    struct tm lt;
    localtime_r(&t, &lt);
    char base[32];
    char tz[16];
    strftime(base, sizeof(base), "%Y-%m-%dT%H:%M:%S", &lt);
    strftime(tz, sizeof(tz), "%z", &lt); /* e.g. +0100 */
    if (strlen(tz) == 5u) {
        snprintf(out, 40u, "%.19s%.3s:%.2s", base, tz, tz + 3u);
    } else {
        snprintf(out, 40u, "%.19sZ", base);
    }
}

static char *replace_all_tokens(
    const char *src,
    size_t src_len,
    const char *const *keys,
    const char *const *vals,
    size_t count,
    size_t *out_len
) {
    size_t cap = src_len + 128u;
    size_t len = 0;
    char *buf = (char *)td3_alloc(cap);

    size_t i = 0;
    while (i < src_len) {
        bool matched = false;
        for (size_t k = 0; k < count; ++k) {
            size_t kl = strlen(keys[k]);
            if (i + kl <= src_len && memcmp(src + i, keys[k], kl) == 0) {
                const char *v = vals[k] ? vals[k] : "";
                size_t vl = strlen(v);
                if (len + vl + 1u > cap) {
                    while (cap < len + vl + 1u) cap *= 2u;
                    buf = (char *)td3_realloc(buf, cap);
                }
                if (vl > 0) memcpy(buf + len, v, vl);
                len += vl;
                i += kl;
                matched = true;
                break;
            }
        }
        if (!matched) {
            if (len + 2u > cap) {
                cap *= 2u;
                buf = (char *)td3_realloc(buf, cap);
            }
            buf[len++] = src[i++];
        }
    }
    buf[len] = '\0';
    if (out_len) *out_len = len;
    return buf;
}

char *td3_render_doc_template_ex(
    const char *template_path,
    const char *rel_dir,
    const char *title,
    bool filename_is_h1,
    size_t *out_len
) {
    char *tmpl = NULL;
    size_t tlen = 0;
    if (template_path && template_path[0]) {
        FILE *f = fopen(template_path, "rb");
        if (f) {
            if (fseek(f, 0, SEEK_END) == 0) {
                long sz = ftell(f);
                if (sz > 0 && sz < 1024L * 1024L) {
                    rewind(f);
                    tmpl = (char *)td3_alloc((size_t)sz + 1u);
                    tlen = fread(tmpl, 1u, (size_t)sz, f);
                    tmpl[tlen] = '\0';
                }
            }
            fclose(f);
        }
    }

    if (!tmpl) {
        char *fb = NULL;
        if (filename_is_h1) {
            fb = (char *)td3_alloc(2u);
            fb[0] = '\n';
            fb[1] = '\0';
            if (out_len) *out_len = 1u;
            return fb;
        }
        const char *t = (title && title[0]) ? title : "Untitled";
        size_t need = strlen(t) + 8u;
        fb = (char *)td3_alloc(need);
        int wn = snprintf(fb, need, "# %s\n\n", t);
        if (out_len) *out_len = wn > 0 ? (size_t)wn : 0u;
        return fb;
    }

    char uuid[37];
    char ts[40];
    td3_generate_uuid_v4(uuid);
    td3_format_timestamp_iso8601(ts);
    const char *keys[4] = {"{{rel-path}}", "{{timestamp}}", "{{uuid}}", "{{title}}"};
    const char *vals[4] = {
        rel_dir ? rel_dir : "",
        ts,
        uuid,
        (title && title[0]) ? title : "Untitled"
    };
    char *res = replace_all_tokens(tmpl, tlen, keys, vals, 4u, out_len);
    td3_free(tmpl);
    return res;
}

char *td3_render_doc_template(
    const char *template_path,
    const char *rel_dir,
    const char *title,
    size_t *out_len
) {
    return td3_render_doc_template_ex(template_path, rel_dir, title, false, out_len);
}
