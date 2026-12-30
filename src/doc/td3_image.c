#include "doc/td3_image.h"

#include "core/td3_log.h"
#include "core/td3_mem.h"

#define TD3_IMAGE_MAX_PIXELS (64ull * 1024ull * 1024ull)

#include <stdio.h>
#include <jpeglib.h>
#include <png.h>
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>

typedef enum td3_img_fmt {
    TD3_IMG_UNKNOWN = 0,
    TD3_IMG_PNG,
    TD3_IMG_JPEG
} td3_img_fmt;

static td3_img_fmt detect_format(FILE *fp) {
    uint8_t hdr[8];
    size_t got = fread(hdr, 1, sizeof(hdr), fp);
    fseek(fp, 0, SEEK_SET);
    if (got >= 8u &&
        hdr[0] == 0x89u && hdr[1] == 0x50u && hdr[2] == 0x4Eu && hdr[3] == 0x47u &&
        hdr[4] == 0x0Du && hdr[5] == 0x0Au && hdr[6] == 0x1Au && hdr[7] == 0x0Au) {
        return TD3_IMG_PNG;
    }
    if (got >= 2u && hdr[0] == 0xFFu && hdr[1] == 0xD8u) {
        return TD3_IMG_JPEG;
    }
    return TD3_IMG_UNKNOWN;
}

typedef struct td3_jpeg_err {
    struct jpeg_error_mgr pub;
    jmp_buf env;
} td3_jpeg_err;

static void jpeg_err_exit(j_common_ptr cinfo) {
    td3_jpeg_err *err = (td3_jpeg_err *)cinfo->err;
    longjmp(err->env, 1);
}

static bool png_probe(FILE *fp, uint32_t *out_w, uint32_t *out_h) {
    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    if (!png) return false;
    png_infop info = png_create_info_struct(png);
    if (!info) {
        png_destroy_read_struct(&png, NULL, NULL);
        return false;
    }
    if (setjmp(png_jmpbuf(png))) {
        png_destroy_read_struct(&png, &info, NULL);
        return false;
    }
    png_init_io(png, fp);
    png_read_info(png, info);
    png_uint_32 w = png_get_image_width(png, info);
    png_uint_32 h = png_get_image_height(png, info);
    png_destroy_read_struct(&png, &info, NULL);
    if (w == 0 || h == 0) return false;
    if (out_w) *out_w = (uint32_t)w;
    if (out_h) *out_h = (uint32_t)h;
    return true;
}

static bool jpeg_probe(FILE *fp, uint32_t *out_w, uint32_t *out_h) {
    struct jpeg_decompress_struct cinfo;
    td3_jpeg_err jerr;
    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = jpeg_err_exit;
    if (setjmp(jerr.env)) {
        jpeg_destroy_decompress(&cinfo);
        return false;
    }
    jpeg_create_decompress(&cinfo);
    jpeg_stdio_src(&cinfo, fp);
    jpeg_read_header(&cinfo, TRUE);
    uint32_t w = (uint32_t)cinfo.image_width;
    uint32_t h = (uint32_t)cinfo.image_height;
    jpeg_destroy_decompress(&cinfo);
    if (w == 0 || h == 0) return false;
    if (out_w) *out_w = w;
    if (out_h) *out_h = h;
    return true;
}

static bool png_decode(FILE *fp, td3_image_data *out) {
    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    if (!png) return false;
    png_infop info = png_create_info_struct(png);
    if (!info) {
        png_destroy_read_struct(&png, NULL, NULL);
        return false;
    }
    uint8_t *volatile pixels = NULL;
    png_bytep *volatile rows = NULL;
    if (setjmp(png_jmpbuf(png))) {
        td3_free((void *)rows);
        td3_free((void *)pixels);
        png_destroy_read_struct(&png, &info, NULL);
        return false;
    }
    png_init_io(png, fp);
    png_read_info(png, info);

    png_uint_32 w = png_get_image_width(png, info);
    png_uint_32 h = png_get_image_height(png, info);
    int bit_depth = png_get_bit_depth(png, info);
    int color_type = png_get_color_type(png, info);

    if (w == 0 || h == 0 || w > 16384u || h > 16384u ||
        (uint64_t)w * (uint64_t)h > TD3_IMAGE_MAX_PIXELS) {
        td3_log_warn("image", "PNG dimensions rejected (%ux%u)", (unsigned)w, (unsigned)h);
        png_destroy_read_struct(&png, &info, NULL);
        return false;
    }

    if (bit_depth == 16) png_set_strip_16(png);
    if (color_type == PNG_COLOR_TYPE_PALETTE) png_set_palette_to_rgb(png);
    if (color_type == PNG_COLOR_TYPE_GRAY && bit_depth < 8) png_set_expand_gray_1_2_4_to_8(png);
    if (png_get_valid(png, info, PNG_INFO_tRNS)) png_set_tRNS_to_alpha(png);
    if (color_type == PNG_COLOR_TYPE_RGB || color_type == PNG_COLOR_TYPE_GRAY || color_type == PNG_COLOR_TYPE_PALETTE) {
        png_set_filler(png, 0xFF, PNG_FILLER_AFTER);
    }
    if (color_type == PNG_COLOR_TYPE_GRAY || color_type == PNG_COLOR_TYPE_GRAY_ALPHA) {
        png_set_gray_to_rgb(png);
    }
    png_read_update_info(png, info);

    size_t rowbytes = (size_t)w * 4u;
    uint8_t *buf = (uint8_t *)td3_try_alloc(rowbytes * (size_t)h);
    png_bytep *row_ptrs = (png_bytep *)td3_try_alloc((size_t)h * sizeof(*row_ptrs));
    if (!buf || !row_ptrs) {
        td3_log_err("image", "out of memory decoding PNG (%ux%u)", (unsigned)w, (unsigned)h);
        td3_free(buf);
        td3_free(row_ptrs);
        png_destroy_read_struct(&png, &info, NULL);
        return false;
    }
    pixels = buf;
    rows = row_ptrs;
    for (png_uint_32 y = 0; y < h; ++y) {
        row_ptrs[y] = buf + (size_t)y * rowbytes;
    }

    png_read_image(png, row_ptrs);
    td3_free(row_ptrs);
    rows = NULL;
    png_destroy_read_struct(&png, &info, NULL);

    out->width = (uint32_t)w;
    out->height = (uint32_t)h;
    out->rgba = buf;
    return true;
}

static bool jpeg_decode(FILE *fp, td3_image_data *out) {
    struct jpeg_decompress_struct cinfo;
    td3_jpeg_err jerr;
    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = jpeg_err_exit;
    uint8_t *volatile pixels = NULL;
    uint8_t *volatile scan = NULL;
    if (setjmp(jerr.env)) {
        td3_free((void *)scan);
        td3_free((void *)pixels);
        jpeg_destroy_decompress(&cinfo);
        return false;
    }
    jpeg_create_decompress(&cinfo);
    jpeg_stdio_src(&cinfo, fp);
    jpeg_read_header(&cinfo, TRUE);
    cinfo.out_color_space = JCS_RGB;
    jpeg_start_decompress(&cinfo);

    uint32_t w = (uint32_t)cinfo.output_width;
    uint32_t h = (uint32_t)cinfo.output_height;
    if (w == 0 || h == 0 || w > 16384u || h > 16384u ||
        (uint64_t)w * (uint64_t)h > TD3_IMAGE_MAX_PIXELS) {
        td3_log_warn("image", "JPEG dimensions rejected (%ux%u)", w, h);
        jpeg_destroy_decompress(&cinfo);
        return false;
    }

    uint8_t *buf = (uint8_t *)td3_try_alloc((size_t)w * (size_t)h * 4u);
    uint8_t *line = (uint8_t *)td3_try_alloc((size_t)w * 3u);
    if (!buf || !line) {
        td3_log_err("image", "out of memory decoding JPEG (%ux%u)", w, h);
        td3_free(buf);
        td3_free(line);
        jpeg_destroy_decompress(&cinfo);
        return false;
    }
    pixels = buf;
    scan = line;

    while (cinfo.output_scanline < cinfo.output_height) {
        uint32_t y = (uint32_t)cinfo.output_scanline;
        JSAMPROW rp = (JSAMPROW)line;
        jpeg_read_scanlines(&cinfo, &rp, 1u);
        uint8_t *dst = buf + (size_t)y * (size_t)w * 4u;
        for (uint32_t x = 0; x < w; ++x) {
            dst[x * 4u + 0u] = line[x * 3u + 0u];
            dst[x * 4u + 1u] = line[x * 3u + 1u];
            dst[x * 4u + 2u] = line[x * 3u + 2u];
            dst[x * 4u + 3u] = 255u;
        }
    }

    td3_free(line);
    scan = NULL;
    jpeg_finish_decompress(&cinfo);
    jpeg_destroy_decompress(&cinfo);

    out->width = w;
    out->height = h;
    out->rgba = buf;
    return true;
}

static void downscale_rgba(td3_image_data *img, uint32_t max_dim) {
    if (max_dim == 0 || (img->width <= max_dim && img->height <= max_dim)) {
        return;
    }
    uint32_t sw = img->width;
    uint32_t sh = img->height;
    uint32_t dw, dh;
    if (sw >= sh) {
        dw = max_dim;
        dh = (uint32_t)(((uint64_t)sh * (uint64_t)max_dim) / (uint64_t)sw);
    } else {
        dh = max_dim;
        dw = (uint32_t)(((uint64_t)sw * (uint64_t)max_dim) / (uint64_t)sh);
    }
    if (dw < 1u) dw = 1u;
    if (dh < 1u) dh = 1u;

    uint8_t *dst = (uint8_t *)td3_alloc((size_t)dw * (size_t)dh * 4u);
    for (uint32_t y = 0; y < dh; ++y) {
        uint32_t y0 = (uint32_t)(((uint64_t)y * (uint64_t)sh) / (uint64_t)dh);
        uint32_t y1 = (uint32_t)(((uint64_t)(y + 1u) * (uint64_t)sh) / (uint64_t)dh);
        if (y1 <= y0) y1 = y0 + 1u;
        if (y1 > sh) y1 = sh;
        for (uint32_t x = 0; x < dw; ++x) {
            uint32_t x0 = (uint32_t)(((uint64_t)x * (uint64_t)sw) / (uint64_t)dw);
            uint32_t x1 = (uint32_t)(((uint64_t)(x + 1u) * (uint64_t)sw) / (uint64_t)dw);
            if (x1 <= x0) x1 = x0 + 1u;
            if (x1 > sw) x1 = sw;
            uint64_t r = 0, g = 0, b = 0, a = 0, cnt = 0;
            for (uint32_t sy = y0; sy < y1; ++sy) {
                for (uint32_t sx = x0; sx < x1; ++sx) {
                    const uint8_t *p = img->rgba + ((size_t)sy * (size_t)sw + (size_t)sx) * 4u;
                    r += p[0];
                    g += p[1];
                    b += p[2];
                    a += p[3];
                    cnt++;
                }
            }
            uint8_t *dp = dst + ((size_t)y * (size_t)dw + (size_t)x) * 4u;
            dp[0] = (uint8_t)(r / cnt);
            dp[1] = (uint8_t)(g / cnt);
            dp[2] = (uint8_t)(b / cnt);
            dp[3] = (uint8_t)(a / cnt);
        }
    }
    td3_free(img->rgba);
    img->rgba = dst;
    img->width = dw;
    img->height = dh;
}

bool td3_image_probe_size(const char *path, uint32_t *out_w, uint32_t *out_h) {
    if (!path || !path[0]) return false;
    FILE *fp = fopen(path, "rb");
    if (!fp) return false;
    td3_img_fmt fmt = detect_format(fp);
    bool ok = false;
    if (fmt == TD3_IMG_PNG) ok = png_probe(fp, out_w, out_h);
    else if (fmt == TD3_IMG_JPEG) ok = jpeg_probe(fp, out_w, out_h);
    fclose(fp);
    return ok;
}

bool td3_image_load_file(const char *path, uint32_t max_dim, td3_image_data *out) {
    if (!path || !path[0] || !out) return false;
    memset(out, 0, sizeof(*out));
    FILE *fp = fopen(path, "rb");
    if (!fp) return false;
    td3_img_fmt fmt = detect_format(fp);
    bool ok = false;
    if (fmt == TD3_IMG_PNG) ok = png_decode(fp, out);
    else if (fmt == TD3_IMG_JPEG) ok = jpeg_decode(fp, out);
    fclose(fp);
    if (!ok) return false;
    downscale_rgba(out, max_dim);
    return true;
}

void td3_image_free(td3_image_data *img) {
    if (!img) return;
    td3_free(img->rgba);
    img->rgba = NULL;
    img->width = 0;
    img->height = 0;
}
