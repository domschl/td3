#include "core/td3_cmd.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

static void copy_str(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1u;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static bool is_word_boundary(const char *s, size_t pos) {
    if (pos == 0) return true;
    unsigned char prev = (unsigned char)s[pos - 1u];
    return prev == ' ' || prev == '\t' || prev == '-' || prev == '_' ||
           prev == '/' || prev == ':' || prev == '.';
}

static unsigned char lower_ascii(char c) {
    return (unsigned char)tolower((unsigned char)c);
}

int td3_fuzzy_match(const char *query, const char *candidate) {
    if (!candidate) return 0;
    if (!query || !query[0]) return 1;

    size_t qlen = strlen(query);
    size_t clen = strlen(candidate);
    if (clen == 0 || qlen > clen) return 0;

    /* Exact case-insensitive match */
    if (qlen == clen) {
        bool eq = true;
        for (size_t i = 0; i < qlen; ++i) {
            if (lower_ascii(query[i]) != lower_ascii(candidate[i])) {
                eq = false;
                break;
            }
        }
        if (eq) return 1000;
    }

    /* Prefix match */
    {
        bool pref = true;
        for (size_t i = 0; i < qlen; ++i) {
            if (lower_ascii(query[i]) != lower_ascii(candidate[i])) {
                pref = false;
                break;
            }
        }
        if (pref) {
            size_t diff = clen - qlen;
            if (diff > 100u) diff = 100u;
            return 700 + (int)(100u - diff);
        }
    }

    /* Contiguous substring match */
    for (size_t pos = 0; pos + qlen <= clen; ++pos) {
        bool sub = true;
        for (size_t i = 0; i < qlen; ++i) {
            if (lower_ascii(query[i]) != lower_ascii(candidate[pos + i])) {
                sub = false;
                break;
            }
        }
        if (sub) {
            int bonus = is_word_boundary(candidate, pos) ? 60 : 0;
            size_t ppen = pos < 100u ? pos : 100u;
            return 400 + bonus + (int)(100u - ppen);
        }
    }

    /* Ordered subsequence match */
    size_t qi = 0;
    size_t first_pos = 0;
    size_t last_pos = 0;
    int consec = 0;
    int bonus = 0;
    bool prev_matched = false;
    for (size_t ci = 0; ci < clen && qi < qlen; ++ci) {
        if (lower_ascii(query[qi]) == lower_ascii(candidate[ci])) {
            if (qi == 0) first_pos = ci;
            last_pos = ci;
            if (prev_matched) {
                consec++;
                bonus += 12;
            }
            if (is_word_boundary(candidate, ci)) {
                bonus += 18;
            }
            prev_matched = true;
            qi++;
        } else {
            prev_matched = false;
        }
    }
    if (qi < qlen) return 0;

    int span = (int)(last_pos - first_pos + 1u);
    int span_pen = span - (int)qlen;
    if (span_pen < 0) span_pen = 0;
    int score = 100 + bonus + consec * 4 - span_pen * 2;
    return score < 1 ? 1 : score;
}

void td3_cmd_registry_init(td3_cmd_registry *reg) {
    if (!reg) return;
    memset(reg, 0, sizeof(*reg));
}

bool td3_cmd_registry_add(td3_cmd_registry *reg, const td3_cmd_entry *entry) {
    if (!reg || !entry || reg->count >= TD3_CMD_MAX_ENTRIES) return false;
    reg->entries[reg->count++] = *entry;
    return true;
}

static void add_builtin(
    td3_cmd_registry *reg,
    const char *id,
    const char *category,
    const char *title,
    const char *shortcut,
    uint32_t when_mask,
    td3_cmd_action action
) {
    td3_cmd_entry e;
    memset(&e, 0, sizeof(e));
    copy_str(e.id, sizeof(e.id), id);
    copy_str(e.category, sizeof(e.category), category);
    copy_str(e.title, sizeof(e.title), title);
    copy_str(e.shortcut, sizeof(e.shortcut), shortcut);
    e.when_mask = when_mask;
    e.action = action;
    e.ext_index = -1;
    (void)td3_cmd_registry_add(reg, &e);
}

void td3_cmd_registry_register_builtins(td3_cmd_registry *reg) {
    if (!reg) return;
    add_builtin(reg, "note.new",      "Note",   "New Note",                "Ctrl+N",       TD3_WHEN_CLOUD_MODE,                              TD3_ACT_NEW_NOTE);
    add_builtin(reg, "folder.new",    "Note",   "New Folder",              "Ctrl+Shift+N", TD3_WHEN_CLOUD_MODE,                              TD3_ACT_NEW_FOLDER);
    add_builtin(reg, "note.rename",   "Note",   "Rename Current Note",     "F2",           TD3_WHEN_CLOUD_MODE | TD3_WHEN_HAS_FOCUSED_DOC,   TD3_ACT_RENAME_NOTE);
    add_builtin(reg, "note.move",     "Note",   "Move Current Note",       "M",            TD3_WHEN_CLOUD_MODE | TD3_WHEN_HAS_FOCUSED_DOC,   TD3_ACT_MOVE_NOTE);
    add_builtin(reg, "note.delete",   "Note",   "Delete Current Note",     "Del",          TD3_WHEN_CLOUD_MODE | TD3_WHEN_HAS_FOCUSED_DOC,   TD3_ACT_DELETE_NOTE);
    add_builtin(reg, "note.reload",   "Note",   "Reload Current Note",     "",             TD3_WHEN_CLOUD_MODE | TD3_WHEN_HAS_FOCUSED_DOC,   TD3_ACT_RELOAD_NOTE);
    add_builtin(reg, "view.font_inc", "View",   "Increase Font Size",      "Ctrl++",       TD3_WHEN_ALWAYS,                                  TD3_ACT_FONT_INC);
    add_builtin(reg, "view.font_dec", "View",   "Decrease Font Size",      "Ctrl+-",       TD3_WHEN_ALWAYS,                                  TD3_ACT_FONT_DEC);
    add_builtin(reg, "view.font_rst", "View",   "Reset Font Size",         "Ctrl+0",       TD3_WHEN_ALWAYS,                                  TD3_ACT_FONT_RESET);
    add_builtin(reg, "view.sidebar",  "View",   "Toggle File Sidebar",     "Tab",          TD3_WHEN_CLOUD_MODE,                              TD3_ACT_TOGGLE_SIDEBAR);
    add_builtin(reg, "view.captions", "View",   "Toggle Region Captions",  "L",            TD3_WHEN_CLOUD_MODE,                              TD3_ACT_TOGGLE_CAPTIONS);
    add_builtin(reg, "cloud.relayout","Cloud",  "Global UMAP Re-layout",   "",             TD3_WHEN_CLOUD_MODE,                              TD3_ACT_GLOBAL_RELAYOUT);
    add_builtin(reg, "sys.cfg_reload","System", "Reload Config",           "",             TD3_WHEN_ALWAYS,                                  TD3_ACT_RELOAD_CONFIG);
    add_builtin(reg, "sys.cfg_open",  "System", "Open Config File",        "",             TD3_WHEN_ALWAYS,                                  TD3_ACT_OPEN_CONFIG);
}

typedef struct cmd_match {
    size_t idx;
    int score;
} cmd_match;

size_t td3_cmd_registry_filter(
    const td3_cmd_registry *reg,
    const char *query,
    uint32_t active_when,
    size_t *out_indices,
    size_t max_out
) {
    if (!reg || !out_indices || max_out == 0) return 0;
    cmd_match matches[TD3_CMD_MAX_ENTRIES];
    size_t mc = 0;

    for (size_t i = 0; i < reg->count; ++i) {
        const td3_cmd_entry *e = &reg->entries[i];
        if ((e->when_mask & active_when) != e->when_mask) continue;
        int score = 1;
        if (query && query[0]) {
            char label[192];
            if (e->category[0]) {
                snprintf(label, sizeof(label), "%s: %s", e->category, e->title);
            } else {
                snprintf(label, sizeof(label), "%s", e->title);
            }
            int s1 = td3_fuzzy_match(query, label);
            int s2 = td3_fuzzy_match(query, e->title);
            int s3 = td3_fuzzy_match(query, e->id);
            score = s1 > s2 ? s1 : s2;
            if (s3 > score) score = s3;
            if (score <= 0) continue;
        }
        matches[mc].idx = i;
        matches[mc].score = score;
        mc++;
    }

    /* Stable insertion sort descending by score */
    for (size_t i = 1; i < mc; ++i) {
        cmd_match key = matches[i];
        size_t j = i;
        while (j > 0 && matches[j - 1u].score < key.score) {
            matches[j] = matches[j - 1u];
            j--;
        }
        matches[j] = key;
    }

    size_t n = mc < max_out ? mc : max_out;
    for (size_t i = 0; i < n; ++i) {
        out_indices[i] = matches[i].idx;
    }
    return n;
}

bool td3_wikilink_ac_extract(
    const char *text,
    size_t len,
    size_t cursor,
    size_t *out_open_pos,
    const char **out_prefix,
    size_t *out_prefix_len,
    bool *out_has_closing
) {
    if (!text || cursor > len || cursor < 2u) return false;

    /* Walk backwards on the current line looking for [[ before any ]] or | */
    size_t i = cursor;
    while (i > 0) {
        char c = text[i - 1u];
        if (c == '\n' || c == '\r' || c == '|') {
            return false;
        }
        if (c == ']' && i >= 2u && text[i - 2u] == ']') {
            return false;
        }
        if (c == '[' && i >= 2u && text[i - 2u] == '[') {
            size_t open_pos = i - 2u;
            bool has_close = (cursor + 1u < len && text[cursor] == ']' && text[cursor + 1u] == ']');
            if (out_open_pos) *out_open_pos = open_pos;
            if (out_prefix) *out_prefix = text + open_pos + 2u;
            if (out_prefix_len) *out_prefix_len = cursor - (open_pos + 2u);
            if (out_has_closing) *out_has_closing = has_close;
            return true;
        }
        i--;
    }
    return false;
}
