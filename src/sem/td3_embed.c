#include "sem/td3_embed.h"

#include "core/td3_mem.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <math.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

void td3_vec_l2_normalize(float *vec, uint32_t dim) {
    double sum = 0.0;
    for (uint32_t i = 0; i < dim; ++i) {
        sum += (double)vec[i] * (double)vec[i];
    }
    if (sum < 1e-18) return;
    float inv = (float)(1.0 / sqrt(sum));
    for (uint32_t i = 0; i < dim; ++i) {
        vec[i] *= inv;
    }
}

bool td3_embed_batch(
    td3_embed_provider *provider,
    const char *const *texts,
    const size_t *lens,
    size_t count,
    float *out_vecs,
    uint32_t *io_dim
) {
    if (!provider || !provider->embed_batch || !io_dim) return false;
    if (count == 0) return true;
    return provider->embed_batch(provider->ctx, texts, lens, count, out_vecs, io_dim);
}

void td3_embed_destroy(td3_embed_provider *provider) {
    if (!provider) return;
    if (provider->destroy) provider->destroy(provider->ctx);
    td3_free(provider);
}

/* ---------- Dynamic byte buffer helper ---------- */
typedef struct byte_buf {
    char *data;
    size_t len;
    size_t cap;
} byte_buf;

static void bb_reserve(byte_buf *b, size_t extra) {
    if (b->len + extra + 1u <= b->cap) return;
    size_t ncap = b->cap ? b->cap * 2u : 1024u;
    while (ncap < b->len + extra + 1u) ncap *= 2u;
    b->data = (char *)td3_realloc(b->data, ncap);
    b->cap = ncap;
}

static void bb_append(byte_buf *b, const char *s, size_t n) {
    bb_reserve(b, n);
    if (n > 0) memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = '\0';
}

static void bb_append_cstr(byte_buf *b, const char *s) {
    bb_append(b, s, strlen(s));
}

static void bb_append_json_str(byte_buf *b, const char *s, size_t len) {
    bb_append(b, "\"", 1u);
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)s[i];
        switch (c) {
            case '"':  bb_append(b, "\\\"", 2u); break;
            case '\\': bb_append(b, "\\\\", 2u); break;
            case '\b': bb_append(b, "\\b", 2u); break;
            case '\f': bb_append(b, "\\f", 2u); break;
            case '\n': bb_append(b, "\\n", 2u); break;
            case '\r': bb_append(b, "\\r", 2u); break;
            case '\t': bb_append(b, "\\t", 2u); break;
            default:
                if (c < 0x20u) {
                    char esc[8];
                    snprintf(esc, sizeof(esc), "\\u%04x", (unsigned int)c);
                    bb_append(b, esc, 6u);
                } else {
                    char ch = (char)c;
                    bb_append(b, &ch, 1u);
                }
                break;
        }
    }
    bb_append(b, "\"", 1u);
}

/* ---------- HTTP llama-server client ---------- */
typedef struct http_ctx {
    char *host;
    uint16_t port;
    char *model;
} http_ctx;

static char *dup_cstr(const char *s) {
    size_t len = strlen(s);
    char *out = (char *)td3_alloc(len + 1u);
    memcpy(out, s, len + 1u);
    return out;
}

static int connect_tcp(const char *host, uint16_t port) {
    char port_str[16];
    snprintf(port_str, sizeof(port_str), "%u", (unsigned int)port);
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    struct addrinfo *res = NULL;
    if (getaddrinfo(host, port_str, &hints, &res) != 0) {
        return -1;
    }
    int fd = -1;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0) continue;
        if (connect(fd, ai->ai_addr, ai->ai_addrlen) == 0) {
            break;
        }
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    return fd;
}

static bool send_all(int fd, const char *data, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, data + sent, len - sent, 0);
        if (n <= 0) return false;
        sent += (size_t)n;
    }
    return true;
}

static bool str_contains_ci(const char *hay, size_t hay_len, const char *needle) {
    size_t nlen = strlen(needle);
    if (nlen == 0 || hay_len < nlen) return false;
    for (size_t i = 0; i + nlen <= hay_len; ++i) {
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

static char *decode_chunked(const char *body, size_t body_len, size_t *out_len) {
    byte_buf out = {0};
    size_t pos = 0;
    while (pos < body_len) {
        char *endptr = NULL;
        unsigned long chunk_sz = strtoul(body + pos, &endptr, 16);
        if (!endptr || endptr == body + pos) break;
        const char *crlf = strstr(endptr, "\r\n");
        if (!crlf) break;
        pos = (size_t)(crlf - body) + 2u;
        if (chunk_sz == 0) break;
        if (pos + chunk_sz > body_len) chunk_sz = body_len - pos;
        bb_append(&out, body + pos, chunk_sz);
        pos += chunk_sz;
        if (pos + 2u <= body_len && body[pos] == '\r' && body[pos + 1u] == '\n') {
            pos += 2u;
        }
    }
    if (out_len) *out_len = out.len;
    return out.data;
}

static bool parse_embeddings_json(
    const char *json,
    size_t count,
    float *out_vecs,
    uint32_t *io_dim
) {
    const char *p = json;
    uint32_t expected_dim = *io_dim;
    size_t parsed_items = 0;

    for (size_t item = 0; item < count; ++item) {
        const char *key = strstr(p, "\"embedding\"");
        if (!key) break;
        const char *arr = strchr(key, '[');
        if (!arr) return false;
        p = arr + 1u;

        /* Temporary buffer if dim not known yet */
        uint32_t cap = expected_dim > 0 ? expected_dim : 1024u;
        uint32_t dim = 0;
        float *tmp = NULL;
        float *dst = NULL;
        if (expected_dim > 0 && out_vecs) {
            dst = out_vecs + item * (size_t)expected_dim;
        } else {
            tmp = (float *)td3_alloc(cap * sizeof(float));
        }

        while (*p) {
            while (*p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ',')) p++;
            if (*p == ']') {
                p++;
                break;
            }
            char *endp = NULL;
            float val = strtof(p, &endp);
            if (endp == p) {
                td3_free(tmp);
                return false;
            }
            p = endp;
            if (dst) {
                if (dim < expected_dim) dst[dim] = val;
            } else {
                if (dim == cap) {
                    cap *= 2u;
                    tmp = (float *)td3_realloc(tmp, cap * sizeof(float));
                }
                tmp[dim] = val;
            }
            dim++;
        }

        if (expected_dim == 0) {
            expected_dim = dim;
            *io_dim = dim;
            if (out_vecs && dim > 0) {
                memcpy(out_vecs, tmp, dim * sizeof(float));
                td3_vec_l2_normalize(out_vecs, dim);
            }
            td3_free(tmp);
        } else {
            if (dim != expected_dim) {
                td3_free(tmp);
                return false;
            }
            if (dst) {
                td3_vec_l2_normalize(dst, expected_dim);
            }
            td3_free(tmp);
        }
        parsed_items++;
    }

    return parsed_items == count && expected_dim > 0;
}

static bool http_embed_batch(
    void *vctx,
    const char *const *texts,
    const size_t *lens,
    size_t count,
    float *out_vecs,
    uint32_t *io_dim
) {
    http_ctx *ctx = (http_ctx *)vctx;
    byte_buf body = {0};
    bb_append_cstr(&body, "{\"model\":");
    bb_append_json_str(&body, ctx->model, strlen(ctx->model));
    bb_append_cstr(&body, ",\"input\":[");
    for (size_t i = 0; i < count; ++i) {
        if (i > 0) bb_append(&body, ",", 1u);
        const char *t = texts[i] ? texts[i] : "";
        size_t l = lens ? lens[i] : strlen(t);
        bb_append_json_str(&body, t, l);
    }
    bb_append_cstr(&body, "]}");

    byte_buf req = {0};
    char hdr[512];
    int hn = snprintf(
        hdr,
        sizeof(hdr),
        "POST /v1/embeddings HTTP/1.1\r\n"
        "Host: %s:%u\r\n"
        "Content-Type: application/json\r\n"
        "Content-Length: %zu\r\n"
        "Connection: close\r\n\r\n",
        ctx->host,
        (unsigned int)ctx->port,
        body.len
    );
    if (hn > 0 && (size_t)hn < sizeof(hdr)) {
        bb_append(&req, hdr, (size_t)hn);
    }
    bb_append(&req, body.data, body.len);
    td3_free(body.data);

    int fd = connect_tcp(ctx->host, ctx->port);
    if (fd < 0) {
        fprintf(stderr, "td3_embed: failed to connect to %s:%u\n", ctx->host, (unsigned int)ctx->port);
        td3_free(req.data);
        return false;
    }

    bool ok = send_all(fd, req.data, req.len);
    td3_free(req.data);
    if (!ok) {
        close(fd);
        return false;
    }

    byte_buf resp = {0};
    char chunk[8192];
    for (;;) {
        ssize_t n = recv(fd, chunk, sizeof(chunk), 0);
        if (n <= 0) break;
        bb_append(&resp, chunk, (size_t)n);
    }
    close(fd);

    if (resp.len == 0) {
        td3_free(resp.data);
        return false;
    }

    const char *sep = strstr(resp.data, "\r\n\r\n");
    if (!sep) {
        td3_free(resp.data);
        return false;
    }
    size_t hdr_len = (size_t)(sep - resp.data);
    const char *resp_body = sep + 4u;
    size_t resp_body_len = resp.len - (hdr_len + 4u);

    /* Check HTTP 200 status */
    if (!strstr(resp.data, " 200 ")) {
        fprintf(stderr, "td3_embed: HTTP error from llama-server: %.160s\n", resp_body);
        td3_free(resp.data);
        return false;
    }

    char *decoded = NULL;
    const char *json = resp_body;
    if (str_contains_ci(resp.data, hdr_len, "transfer-encoding: chunked")) {
        size_t dlen = 0;
        decoded = decode_chunked(resp_body, resp_body_len, &dlen);
        json = decoded ? decoded : "";
    }

    bool parsed = parse_embeddings_json(json, count, out_vecs, io_dim);
    td3_free(decoded);
    td3_free(resp.data);
    return parsed;
}

static void http_destroy(void *vctx) {
    http_ctx *ctx = (http_ctx *)vctx;
    if (!ctx) return;
    td3_free(ctx->host);
    td3_free(ctx->model);
    td3_free(ctx);
}

td3_embed_provider *td3_embed_http_create(const char *host, uint16_t port, const char *model) {
    http_ctx *ctx = (http_ctx *)td3_calloc(1, sizeof(*ctx));
    ctx->host = dup_cstr(host && host[0] ? host : "127.0.0.1");
    ctx->port = port > 0 ? port : 8180u;
    ctx->model = dup_cstr(model && model[0] ? model : "EmbeddingGemma-2_Q8");

    td3_embed_provider *p = (td3_embed_provider *)td3_calloc(1, sizeof(*p));
    p->ctx = ctx;
    p->embed_batch = http_embed_batch;
    p->destroy = http_destroy;
    return p;
}

/* ---------- Deterministic mock embedder ---------- */
typedef struct mock_ctx {
    uint32_t dim;
} mock_ctx;

static bool mock_embed_batch(
    void *vctx,
    const char *const *texts,
    const size_t *lens,
    size_t count,
    float *out_vecs,
    uint32_t *io_dim
) {
    mock_ctx *ctx = (mock_ctx *)vctx;
    uint32_t dim = ctx->dim;
    *io_dim = dim;
    if (!out_vecs) return true;

    for (size_t item = 0; item < count; ++item) {
        float *v = out_vecs + item * (size_t)dim;
        memset(v, 0, (size_t)dim * sizeof(float));
        const char *t = texts[item] ? texts[item] : "";
        size_t len = lens ? lens[item] : strlen(t);

        if (len < 3u) {
            uint32_t h = 2166136261u;
            for (size_t i = 0; i < len; ++i) {
                h ^= (unsigned char)tolower((unsigned char)t[i]);
                h *= 16777619u;
            }
            v[h % dim] += 1.0f;
        } else {
            for (size_t i = 0; i + 3u <= len; ++i) {
                uint32_t h = 2166136261u;
                for (size_t k = 0; k < 3u; ++k) {
                    h ^= (unsigned char)tolower((unsigned char)t[i + k]);
                    h *= 16777619u;
                }
                uint32_t idx = h % dim;
                float sign = ((h >> 16) & 1u) ? 1.0f : -1.0f;
                v[idx] += sign;
            }
        }
        td3_vec_l2_normalize(v, dim);
    }
    return true;
}

static void mock_destroy(void *vctx) {
    td3_free(vctx);
}

td3_embed_provider *td3_embed_mock_create(uint32_t dim) {
    if (dim == 0) dim = 64u;
    mock_ctx *ctx = (mock_ctx *)td3_calloc(1, sizeof(*ctx));
    ctx->dim = dim;

    td3_embed_provider *p = (td3_embed_provider *)td3_calloc(1, sizeof(*p));
    p->ctx = ctx;
    p->embed_batch = mock_embed_batch;
    p->destroy = mock_destroy;
    return p;
}
