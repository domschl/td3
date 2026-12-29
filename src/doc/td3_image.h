#ifndef TD3_IMAGE_H
#define TD3_IMAGE_H

#include <stdbool.h>
#include <stdint.h>

typedef struct td3_image_data {
    uint32_t width;
    uint32_t height;
    uint8_t *rgba; /* width * height * 4 bytes, owned via td3_alloc */
} td3_image_data;

bool td3_image_probe_size(const char *path, uint32_t *out_w, uint32_t *out_h);
bool td3_image_load_file(const char *path, uint32_t max_dim, td3_image_data *out);
void td3_image_free(td3_image_data *img);

#endif /* TD3_IMAGE_H */
