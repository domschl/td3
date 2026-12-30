#ifndef TD3_CACHE_H
#define TD3_CACHE_H

#include "sem/td3_corpus.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool td3_cache_path_for_dir(const char *root_dir, char *out_path, size_t out_cap);
bool td3_cache_path_for_corpus(const td3_corpus *corpus, char *out_path, size_t out_cap);

/*
 * Loads cached embeddings and 3D positions into corpus for every chunk matching
 * (rel_path_hash, chunk_hash). Returns number of chunks that were matched.
 * If out_matched_mask is non-NULL, it receives a newly td3_alloc()'d array of
 * corpus->node_count booleans (caller frees with td3_free()).
 * If out_has_layout is non-NULL, set to true if all matched nodes had non-zero
 * cached layout positions.
 */
size_t td3_cache_load_merge(
    const char *cache_path,
    td3_corpus *corpus,
    bool **out_matched_mask,
    bool *out_has_layout
);

bool td3_cache_save_masked(const char *cache_path, const td3_corpus *corpus, const bool *valid_mask);
bool td3_cache_save(const char *cache_path, const td3_corpus *corpus);

#endif /* TD3_CACHE_H */
