#include "core/td3_config.h"

#include "core/td3_mem.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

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

static bool str_eq_ci(const char *a, const char *b) {
    if (!a || !b) return false;
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

uint32_t td3_config_clamp_font_size(uint32_t px) {
    if (px == 0) return 22u;
    if (px < TD3_CONFIG_FONT_SIZE_MIN) return TD3_CONFIG_FONT_SIZE_MIN;
    if (px > TD3_CONFIG_FONT_SIZE_MAX) return TD3_CONFIG_FONT_SIZE_MAX;
    return px;
}

bool td3_config_expand_tilde(const char *in, char *out, size_t out_cap) {
    if (!in || !out || out_cap == 0) return false;
    if (in[0] == '~' && (in[1] == '/' || in[1] == '\0')) {
        const char *home = getenv("HOME");
        if (home && home[0]) {
            int n = snprintf(out, out_cap, "%s%s", home, in + 1);
            return n > 0 && (size_t)n < out_cap;
        }
    }
    copy_str(out, out_cap, in);
    return strlen(in) < out_cap;
}

bool td3_config_default_path(char *out, size_t out_cap) {
    if (!out || out_cap == 0) return false;
    const char *xdg = getenv("XDG_CONFIG_HOME");
    if (xdg && xdg[0]) {
        int n = snprintf(out, out_cap, "%s/td3/config.toml", xdg);
        return n > 0 && (size_t)n < out_cap;
    }
    const char *home = getenv("HOME");
    if (home && home[0]) {
        int n = snprintf(out, out_cap, "%s/.config/td3/config.toml", home);
        return n > 0 && (size_t)n < out_cap;
    }
    out[0] = '\0';
    return false;
}

void td3_config_init_defaults(td3_config *cfg) {
    if (!cfg) return;
    memset(cfg, 0, sizeof(*cfg));
    td3_config_default_path(cfg->config_path, sizeof(cfg->config_path));
    cfg->corpus_dir[0] = '\0';
    cfg->max_chunk_chars = 1800u;

    copy_str(cfg->embed_host, sizeof(cfg->embed_host), "127.0.0.1");
    cfg->embed_port = 8180u;
    copy_str(cfg->embed_model, sizeof(cfg->embed_model), "EmbeddingGemma-2_Q8");
    cfg->embed_mock = false;

    const char *xdg = getenv("XDG_CONFIG_HOME");
    const char *home = getenv("HOME");
    if (xdg && xdg[0]) {
        snprintf(cfg->template_path, sizeof(cfg->template_path), "%s/td3/template.md", xdg);
    } else if (home && home[0]) {
        snprintf(cfg->template_path, sizeof(cfg->template_path), "%s/.config/td3/template.md", home);
    }
    cfg->filename_is_h1 = true;
    cfg->font_size = 22u;
    copy_str(cfg->font_serif, sizeof(cfg->font_serif), "serif");
    copy_str(cfg->font_mono, sizeof(cfg->font_mono), "monospace");

    cfg->open_external_links = true;
}

void td3_config_destroy(td3_config *cfg) {
    (void)cfg;
}

bool td3_config_parse_url(const char *url, char *out_host, size_t host_cap, uint16_t *out_port) {
    if (!url || !url[0] || !out_host || host_cap == 0) return false;
    const char *p = url;
    while (*p && isspace((unsigned char)*p)) p++;

    const char *scheme = strstr(p, "://");
    if (scheme) {
        p = scheme + 3;
    }

    const char *slash = strchr(p, '/');
    size_t auth_len = slash ? (size_t)(slash - p) : strlen(p);
    while (auth_len > 0 && isspace((unsigned char)p[auth_len - 1u])) auth_len--;
    if (auth_len == 0) return false;

    const char *colon = NULL;
    if (p[0] == '[') {
        const char *rb = (const char *)memchr(p, ']', auth_len);
        if (!rb) return false;
        size_t hlen = (size_t)(rb - p - 1);
        if (hlen == 0 || hlen >= host_cap) return false;
        memcpy(out_host, p + 1, hlen);
        out_host[hlen] = '\0';
        if ((size_t)(rb - p + 1) < auth_len && rb[1] == ':') {
            colon = rb + 1;
        }
    } else {
        for (size_t i = auth_len; i > 0; --i) {
            if (p[i - 1u] == ':') {
                colon = p + i - 1u;
                break;
            }
        }
        size_t hlen = colon ? (size_t)(colon - p) : auth_len;
        if (hlen == 0 || hlen >= host_cap) return false;
        memcpy(out_host, p, hlen);
        out_host[hlen] = '\0';
    }

    if (colon && out_port) {
        const char *port_str = colon + 1;
        size_t plen = (size_t)((p + auth_len) - port_str);
        if (plen > 0) {
            char pbuf[16];
            if (plen >= sizeof(pbuf)) return false;
            memcpy(pbuf, port_str, plen);
            pbuf[plen] = '\0';
            unsigned long val = strtoul(pbuf, NULL, 10);
            if (val > 0 && val <= 65535ul) {
                *out_port = (uint16_t)val;
            }
        }
    }
    return true;
}

static void trim_slice(const char **io_s, size_t *io_len) {
    const char *s = *io_s;
    size_t len = *io_len;
    while (len > 0 && (*s == ' ' || *s == '\t' || *s == '\r')) {
        s++;
        len--;
    }
    while (len > 0 && (s[len - 1u] == ' ' || s[len - 1u] == '\t' || s[len - 1u] == '\r')) {
        len--;
    }
    *io_s = s;
    *io_len = len;
}

static size_t parse_toml_string(const char *s, size_t len, char *out, size_t out_cap) {
    if (!out || out_cap == 0) return 0;
    out[0] = '\0';
    if (len < 2u || s[0] != '"') return 0;
    size_t o = 0;
    size_t i = 1u;
    while (i < len) {
        char c = s[i];
        if (c == '"') {
            out[o] = '\0';
            return i + 1u;
        }
        if (c == '\\' && i + 1u < len) {
            i++;
            char esc = s[i];
            if (esc == 'n') c = '\n';
            else if (esc == 't') c = '\t';
            else if (esc == 'r') c = '\r';
            else if (esc == '\\') c = '\\';
            else if (esc == '"') c = '"';
            else c = esc;
        }
        if (o + 1u < out_cap) {
            out[o++] = c;
        }
        i++;
    }
    out[o] = '\0';
    return 0;
}

static size_t parse_toml_single_string(const char *s, size_t len, char *out, size_t out_cap) {
    if (!out || out_cap == 0) return 0;
    out[0] = '\0';
    if (len < 2u || s[0] != '\'') return 0;
    size_t o = 0;
    size_t i = 1u;
    while (i < len) {
        if (s[i] == '\'') {
            out[o] = '\0';
            return i + 1u;
        }
        if (o + 1u < out_cap) out[o++] = s[i];
        i++;
    }
    out[o] = '\0';
    return 0;
}

static bool parse_any_string(const char *val, size_t vlen, char *out, size_t out_cap) {
    trim_slice(&val, &vlen);
    if (vlen >= 2u && val[0] == '"') {
        return parse_toml_string(val, vlen, out, out_cap) > 0;
    }
    if (vlen >= 2u && val[0] == '\'') {
        return parse_toml_single_string(val, vlen, out, out_cap) > 0;
    }
    return false;
}

static bool parse_toml_bool(const char *val, size_t vlen, bool *out) {
    trim_slice(&val, &vlen);
    if (vlen == 4u && memcmp(val, "true", 4u) == 0) {
        *out = true;
        return true;
    }
    if (vlen == 5u && memcmp(val, "false", 5u) == 0) {
        *out = false;
        return true;
    }
    return false;
}

static bool parse_toml_uint(const char *val, size_t vlen, uint64_t *out) {
    trim_slice(&val, &vlen);
    if (vlen == 0) return false;
    uint64_t acc = 0;
    for (size_t i = 0; i < vlen; ++i) {
        if (val[i] == '_') continue;
        if (!isdigit((unsigned char)val[i])) return false;
        acc = acc * 10u + (uint64_t)(val[i] - '0');
    }
    *out = acc;
    return true;
}

static size_t parse_string_array(
    const char *val,
    size_t vlen,
    char out_items[TD3_CONFIG_MAX_CMD_ARGS][256],
    size_t max_items
) {
    trim_slice(&val, &vlen);
    if (vlen < 2u || val[0] != '[') return 0;
    size_t pos = 1u;
    size_t count = 0;
    while (pos < vlen) {
        while (pos < vlen && (val[pos] == ' ' || val[pos] == '\t' || val[pos] == ',' || val[pos] == '\r')) {
            pos++;
        }
        if (pos >= vlen || val[pos] == ']') break;
        size_t consumed = 0;
        char tmp[256];
        if (val[pos] == '"') {
            consumed = parse_toml_string(val + pos, vlen - pos, tmp, sizeof(tmp));
        } else if (val[pos] == '\'') {
            consumed = parse_toml_single_string(val + pos, vlen - pos, tmp, sizeof(tmp));
        } else {
            break;
        }
        if (consumed == 0) break;
        if (count < max_items) {
            copy_str(out_items[count], 256u, tmp);
            count++;
        }
        pos += consumed;
    }
    return count;
}

static const char *strip_comment(const char *s, size_t len, size_t *out_len) {
    bool in_dq = false;
    bool in_sq = false;
    for (size_t i = 0; i < len; ++i) {
        char c = s[i];
        if (in_dq) {
            if (c == '\\' && i + 1u < len) {
                i++;
            } else if (c == '"') {
                in_dq = false;
            }
        } else if (in_sq) {
            if (c == '\'') in_sq = false;
        } else {
            if (c == '"') in_dq = true;
            else if (c == '\'') in_sq = true;
            else if (c == '#') {
                *out_len = i;
                return s;
            }
        }
    }
    *out_len = len;
    return s;
}

static void set_link_handler(td3_config *cfg, const char *scheme, const char *cmd) {
    if (!scheme || !scheme[0] || !cmd || !cmd[0]) return;
    for (size_t i = 0; i < cfg->link_handler_count; ++i) {
        if (str_eq_ci(cfg->link_handlers[i].scheme, scheme)) {
            copy_str(cfg->link_handlers[i].command, sizeof(cfg->link_handlers[i].command), cmd);
            return;
        }
    }
    if (cfg->link_handler_count < TD3_CONFIG_MAX_LINK_HANDLERS) {
        td3_link_handler *lh = &cfg->link_handlers[cfg->link_handler_count++];
        copy_str(lh->scheme, sizeof(lh->scheme), scheme);
        copy_str(lh->command, sizeof(lh->command), cmd);
    }
}

bool td3_config_load_str(td3_config *cfg, const char *toml, size_t len) {
    if (!cfg || !toml) return false;
    char section[64] = {0};
    bool in_commands = false;
    int cur_cmd = -1;

    size_t pos = 0;
    while (pos < len) {
        const char *nl = (const char *)memchr(toml + pos, '\n', len - pos);
        size_t line_len = nl ? (size_t)(nl - (toml + pos)) : (len - pos);
        const char *line = strip_comment(toml + pos, line_len, &line_len);
        pos = nl ? (size_t)((nl - toml) + 1) : len;

        trim_slice(&line, &line_len);
        if (line_len == 0) continue;

        /* Array of tables: [[commands]] */
        if (line_len >= 4u && line[0] == '[' && line[1] == '[' &&
            line[line_len - 1u] == ']' && line[line_len - 2u] == ']') {
            const char *name = line + 2;
            size_t nlen = line_len - 4u;
            trim_slice(&name, &nlen);
            if (nlen == 8u && memcmp(name, "commands", 8u) == 0) {
                in_commands = true;
                copy_str(section, sizeof(section), "commands");
                if (cfg->ext_command_count < TD3_CONFIG_MAX_EXT_COMMANDS) {
                    cur_cmd = (int)cfg->ext_command_count++;
                    memset(&cfg->ext_commands[cur_cmd], 0, sizeof(td3_ext_command));
                    copy_str(cfg->ext_commands[cur_cmd].output, sizeof(cfg->ext_commands[cur_cmd].output), "none");
                } else {
                    cur_cmd = -1;
                }
            } else {
                in_commands = false;
                cur_cmd = -1;
                section[0] = '\0';
            }
            continue;
        }

        /* Section header: [section] */
        if (line_len >= 2u && line[0] == '[' && line[line_len - 1u] == ']') {
            const char *name = line + 1;
            size_t nlen = line_len - 2u;
            trim_slice(&name, &nlen);
            if (nlen >= sizeof(section)) nlen = sizeof(section) - 1u;
            memcpy(section, name, nlen);
            section[nlen] = '\0';
            in_commands = false;
            cur_cmd = -1;
            continue;
        }

        /* Key = value */
        const char *eq = (const char *)memchr(line, '=', line_len);
        if (!eq) continue;
        const char *key = line;
        size_t klen = (size_t)(eq - line);
        trim_slice(&key, &klen);
        const char *val = eq + 1;
        size_t vlen = (size_t)((line + line_len) - val);
        trim_slice(&val, &vlen);
        if (klen == 0 || vlen == 0) continue;

        char kbuf[64];
        if (klen >= sizeof(kbuf)) klen = sizeof(kbuf) - 1u;
        memcpy(kbuf, key, klen);
        kbuf[klen] = '\0';

        char sbuf[1024];
        uint64_t uval = 0;
        bool bval = false;

        if (strcmp(section, "corpus") == 0) {
            if (strcmp(kbuf, "dir") == 0 && parse_any_string(val, vlen, sbuf, sizeof(sbuf))) {
                td3_config_expand_tilde(sbuf, cfg->corpus_dir, sizeof(cfg->corpus_dir));
            } else if (strcmp(kbuf, "max_chunk_chars") == 0 && parse_toml_uint(val, vlen, &uval)) {
                if (uval >= 256u && uval <= 32768u) cfg->max_chunk_chars = (size_t)uval;
            }
        } else if (strcmp(section, "embed") == 0) {
            if (strcmp(kbuf, "url") == 0 && parse_any_string(val, vlen, sbuf, sizeof(sbuf))) {
                td3_config_parse_url(sbuf, cfg->embed_host, sizeof(cfg->embed_host), &cfg->embed_port);
            } else if (strcmp(kbuf, "host") == 0 && parse_any_string(val, vlen, sbuf, sizeof(sbuf))) {
                copy_str(cfg->embed_host, sizeof(cfg->embed_host), sbuf);
            } else if (strcmp(kbuf, "port") == 0 && parse_toml_uint(val, vlen, &uval)) {
                if (uval > 0 && uval <= 65535u) cfg->embed_port = (uint16_t)uval;
            } else if (strcmp(kbuf, "model") == 0 && parse_any_string(val, vlen, sbuf, sizeof(sbuf))) {
                copy_str(cfg->embed_model, sizeof(cfg->embed_model), sbuf);
            } else if (strcmp(kbuf, "mock") == 0 && parse_toml_bool(val, vlen, &bval)) {
                cfg->embed_mock = bval;
            }
        } else if (strcmp(section, "document") == 0) {
            if (strcmp(kbuf, "template") == 0 && parse_any_string(val, vlen, sbuf, sizeof(sbuf))) {
                td3_config_expand_tilde(sbuf, cfg->template_path, sizeof(cfg->template_path));
            } else if (strcmp(kbuf, "filename_is_h1") == 0 && parse_toml_bool(val, vlen, &bval)) {
                cfg->filename_is_h1 = bval;
            } else if (strcmp(kbuf, "font_size") == 0 && parse_toml_uint(val, vlen, &uval)) {
                cfg->font_size = td3_config_clamp_font_size((uint32_t)uval);
            } else if (strcmp(kbuf, "font_serif") == 0 && parse_any_string(val, vlen, sbuf, sizeof(sbuf))) {
                copy_str(cfg->font_serif, sizeof(cfg->font_serif), sbuf);
            } else if (strcmp(kbuf, "font_mono") == 0 && parse_any_string(val, vlen, sbuf, sizeof(sbuf))) {
                copy_str(cfg->font_mono, sizeof(cfg->font_mono), sbuf);
            }
        } else if (strcmp(section, "links") == 0) {
            if (strcmp(kbuf, "open_external") == 0 && parse_toml_bool(val, vlen, &bval)) {
                cfg->open_external_links = bval;
            }
        } else if (strcmp(section, "links.handlers") == 0) {
            if (parse_any_string(val, vlen, sbuf, sizeof(sbuf))) {
                char expanded[256];
                td3_config_expand_tilde(sbuf, expanded, sizeof(expanded));
                set_link_handler(cfg, kbuf, expanded);
            }
        } else if (in_commands && cur_cmd >= 0) {
            td3_ext_command *ec = &cfg->ext_commands[cur_cmd];
            if (strcmp(kbuf, "id") == 0 && parse_any_string(val, vlen, sbuf, sizeof(sbuf))) {
                copy_str(ec->id, sizeof(ec->id), sbuf);
            } else if (strcmp(kbuf, "title") == 0 && parse_any_string(val, vlen, sbuf, sizeof(sbuf))) {
                copy_str(ec->title, sizeof(ec->title), sbuf);
            } else if (strcmp(kbuf, "output") == 0 && parse_any_string(val, vlen, sbuf, sizeof(sbuf))) {
                copy_str(ec->output, sizeof(ec->output), sbuf);
            } else if (strcmp(kbuf, "exec") == 0) {
                ec->argc = parse_string_array(val, vlen, ec->argv, TD3_CONFIG_MAX_CMD_ARGS);
            }
        }
    }
    return true;
}

bool td3_config_load_file(td3_config *cfg, const char *path) {
    if (!cfg || !path || !path[0]) return false;
    char expanded[1024];
    td3_config_expand_tilde(path, expanded, sizeof(expanded));
    FILE *f = fopen(expanded, "rb");
    if (!f) return false;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return false;
    }
    long sz = ftell(f);
    if (sz < 0 || sz > 1024L * 1024L) {
        fclose(f);
        return false;
    }
    rewind(f);
    char *buf = (char *)td3_alloc((size_t)sz + 1u);
    size_t got = (sz > 0) ? fread(buf, 1u, (size_t)sz, f) : 0u;
    fclose(f);
    buf[got] = '\0';
    copy_str(cfg->config_path, sizeof(cfg->config_path), expanded);
    bool ok = td3_config_load_str(cfg, buf, got);
    td3_free(buf);
    return ok;
}

const char *td3_config_find_link_handler(const td3_config *cfg, const char *scheme) {
    if (!cfg || !scheme || !scheme[0]) return NULL;
    for (size_t i = 0; i < cfg->link_handler_count; ++i) {
        if (str_eq_ci(cfg->link_handlers[i].scheme, scheme)) {
            return cfg->link_handlers[i].command;
        }
    }
    return NULL;
}

static void mkdir_p_local(const char *path) {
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

bool td3_config_ensure_default_template(const char *template_path, bool filename_is_h1) {
    if (!template_path || !template_path[0]) return false;
    char expanded[1024];
    td3_config_expand_tilde(template_path, expanded, sizeof(expanded));

    struct stat st;
    if (stat(expanded, &st) == 0) {
        return true; /* Already exists; never overwrite */
    }

    const char *sl = strrchr(expanded, '/');
    if (sl && sl > expanded) {
        char parent[1024];
        size_t plen = (size_t)(sl - expanded);
        if (plen < sizeof(parent)) {
            memcpy(parent, expanded, plen);
            parent[plen] = '\0';
            mkdir_p_local(parent);
        }
    }

    FILE *f = fopen(expanded, "wb");
    if (!f) return false;

    const char *body = filename_is_h1
        ? "---\ncontext: {{rel-path}}\ncreation_date: {{timestamp}}\nuuid: {{uuid}}\n---\n\n"
        : "---\ncontext: {{rel-path}}\ncreation_date: {{timestamp}}\nuuid: {{uuid}}\n---\n\n# {{title}}\n\n";
    size_t blen = strlen(body);
    bool ok = (fwrite(body, 1u, blen, f) == blen);
    if (fclose(f) != 0) ok = false;
    return ok;
}

static void write_toml_escaped_str(FILE *f, const char *s) {
    fputc('"', f);
    if (s) {
        for (const char *p = s; *p; ++p) {
            if (*p == '\\' || *p == '"') {
                fputc('\\', f);
                fputc(*p, f);
            } else if (*p == '\n') {
                fputs("\\n", f);
            } else if (*p == '\r') {
                fputs("\\r", f);
            } else if (*p == '\t') {
                fputs("\\t", f);
            } else {
                fputc(*p, f);
            }
        }
    }
    fputc('"', f);
}

bool td3_config_create_default_file(const td3_config *cfg) {
    if (!cfg || !cfg->config_path[0]) return false;
    char expanded[1024];
    td3_config_expand_tilde(cfg->config_path, expanded, sizeof(expanded));

    struct stat st;
    if (stat(expanded, &st) == 0) {
        return false; /* Already exists; never overwrite */
    }

    const char *sl = strrchr(expanded, '/');
    if (sl && sl > expanded) {
        char parent[1024];
        size_t plen = (size_t)(sl - expanded);
        if (plen < sizeof(parent)) {
            memcpy(parent, expanded, plen);
            parent[plen] = '\0';
            mkdir_p_local(parent);
        }
    }

    char tmp_path[1040];
    snprintf(tmp_path, sizeof(tmp_path), "%s.td3tmp", expanded);
    FILE *f = fopen(tmp_path, "wb");
    if (!f) return false;

    fputs("# td3 configuration\n", f);
    fputs("# CLI flags override values specified here.\n\n", f);

    fputs("[corpus]\n", f);
    if (cfg->corpus_dir[0]) {
        fputs("dir = ", f);
        write_toml_escaped_str(f, cfg->corpus_dir);
        fputc('\n', f);
    } else {
        fputs("# dir = \"~/Wiki\"\n", f);
    }
    fprintf(f, "max_chunk_chars = %zu\n\n", cfg->max_chunk_chars);

    fputs("[embed]\n", f);
    char url_buf[320];
    snprintf(url_buf, sizeof(url_buf), "http://%.250s:%u",
             cfg->embed_host[0] ? cfg->embed_host : "127.0.0.1",
             (unsigned)cfg->embed_port);
    fputs("url = ", f);
    write_toml_escaped_str(f, url_buf);
    fputc('\n', f);
    fputs("model = ", f);
    write_toml_escaped_str(f, cfg->embed_model[0] ? cfg->embed_model : "EmbeddingGemma-2_Q8");
    fputc('\n', f);
    fputs("# mock = false\n\n", f);

    fputs("[document]\n", f);
    if (cfg->template_path[0]) {
        fputs("template = ", f);
        write_toml_escaped_str(f, cfg->template_path);
        fputc('\n', f);
    } else {
        fputs("# template = \"~/.config/td3/template.md\"\n", f);
    }
    fprintf(f, "filename_is_h1 = %s\n", cfg->filename_is_h1 ? "true" : "false");
    fprintf(f, "font_size = %u\n", (unsigned)td3_config_clamp_font_size(cfg->font_size));
    fputs("font_serif = ", f);
    write_toml_escaped_str(f, cfg->font_serif[0] ? cfg->font_serif : "serif");
    fputc('\n', f);
    fputs("font_mono = ", f);
    write_toml_escaped_str(f, cfg->font_mono[0] ? cfg->font_mono : "monospace");
    fputs("\n\n", f);

    fputs("[links]\n", f);
    fprintf(f, "open_external = %s\n\n", cfg->open_external_links ? "true" : "false");

    fputs("[links.handlers]\n", f);
    fputs("calibre = \"calibre\"\n\n", f);

    fputs("# Optional external commands exposed in the Command Palette (F1 / Ctrl+Shift+P):\n", f);
    fputs("# [[commands]]\n", f);
    fputs("# id = \"knrs.check_file\"\n", f);
    fputs("# title = \"knrs: Check Current Note\"\n", f);
    fputs("# exec = [\"uv\", \"run\", \"--project\", \"~/Source/gith/domschl/knrs\", \"knrs\", \"check-wiki\", \"--file\", \"{{doc.path}}\"]\n", f);
    fputs("# output = \"panel\"   # \"none\" | \"toast\" | \"panel\" | \"reload_doc\"\n", f);

    bool ok = (ferror(f) == 0);
    if (fclose(f) != 0) ok = false;
    if (ok) {
        if (rename(tmp_path, expanded) != 0) {
            remove(tmp_path);
            ok = false;
        }
    } else {
        remove(tmp_path);
    }
    return ok;
}
