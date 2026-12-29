#ifndef TD3_EMBED_H
#define TD3_EMBED_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct td3_embed_provider td3_embed_provider;

struct td3_embed_provider {
    void *ctx;
    bool (*embed_batch)(
        void *ctx,
        const char *const *texts,
        const size_t *lens,
        size_t count,
        float *out_vecs,
        uint32_t *io_dim
    );
    void (*destroy)(void *ctx);
};

/* HTTP/1.1 client targeting llama-server OpenAI-compatible /v1/embeddings */
td3_embed_provider *td3_embed_http_create(const char *host, uint16_t port, const char *model);

/* Deterministic offline mock embedder (bag-of-trigrams random projection) */
td3_embed_provider *td3_embed_mock_create(uint32_t dim);

bool td3_embed_batch(
    td3_embed_provider *provider,
    const char *const *texts,
    const size_t *lens,
    size_t count,
    float *out_vecs,
    uint32_t *io_dim
);
void td3_embed_destroy(td3_embed_provider *provider);

void td3_vec_l2_normalize(float *vec, uint32_t dim);

#endif /* TD3_EMBED_H */
