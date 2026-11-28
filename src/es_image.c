/*
 * es_image.c - BGRA to PNG/JPEG/BMP via stb_image_write.
 */
#include "es.h"
#include "../third_party/stb_image_write.h"

static unsigned char *to_rgba(const EsImage *img)
{
    size_t pixels = (size_t)img->w * (size_t)img->h;
    unsigned char *rgba = (unsigned char *)es_xmalloc(pixels * 4);
    size_t i;
    for (i = 0; i < pixels; ++i) {
        const unsigned char *src = img->px + i * 4;
        unsigned char *dst = rgba + i * 4;
        dst[0] = src[2];
        dst[1] = src[1];
        dst[2] = src[0];
        dst[3] = 255;
    }
    return rgba;
}

static unsigned char *to_rgb(const EsImage *img)
{
    size_t pixels = (size_t)img->w * (size_t)img->h;
    unsigned char *rgb = (unsigned char *)es_xmalloc(pixels * 3);
    size_t i;
    for (i = 0; i < pixels; ++i) {
        const unsigned char *src = img->px + i * 4;
        unsigned char *dst = rgb + i * 3;
        dst[0] = src[2];
        dst[1] = src[1];
        dst[2] = src[0];
    }
    return rgb;
}

int es_encode_png(const EsImage *img, EsBuffer *out)
{
    unsigned char *rgba;
    int ok;
    if (!img || !out || !img->px) return 0;
    if (!es_image_size_ok(img->w, img->h)) return 0;
    rgba = to_rgba(img);
    es_buffer_reset(out);
    ok = stbi_write_png_to_func(es_buffer_write, out, img->w, img->h, 4, rgba,
                                img->w * 4);
    free(rgba);
    return ok != 0;
}

int es_encode_jpeg(const EsImage *img, int quality, EsBuffer *out)
{
    unsigned char *rgb;
    int ok;
    if (!img || !out || !img->px) return 0;
    if (!es_image_size_ok(img->w, img->h)) return 0;
    if (quality < 1) quality = 1;
    if (quality > 100) quality = 100;
    rgb = to_rgb(img);
    es_buffer_reset(out);
    ok = stbi_write_jpg_to_func(es_buffer_write, out, img->w, img->h, 3, rgb,
                                quality);
    free(rgb);
    return ok != 0;
}

BOOL es_image_size_ok(int width, int height)
{
    return width > 0 && height > 0 && width <= ES_MAX_DIM && height <= ES_MAX_DIM;
}

BOOL es_format_from_path(const WCHAR *path, int *format)
{
    const WCHAR *dot;
    if (!path || !format) return FALSE;
    dot = wcsrchr(path, L'.');
    if (!dot) return FALSE;
    if (!_wcsicmp(dot, L".png")) { *format = 0; return TRUE; }
    if (!_wcsicmp(dot, L".jpg") || !_wcsicmp(dot, L".jpeg")) { *format = 1; return TRUE; }
    if (!_wcsicmp(dot, L".bmp")) { *format = 2; return TRUE; }
    return FALSE;
}

const char *es_format_name(int format)
{
    switch (format) {
    case 1: return "jpg";
    case 2: return "bmp";
    default: return "png";
    }
}

int es_write_image(const EsImage *img, const WCHAR *path, int *format_out)
{
    EsBuffer buffer = {0};
    int format = 0;
    FILE *file;
    int ok = 0;

    if (!img || !path || !img->px) return 0;
    if (!es_format_from_path(path, &format)) format = 0;
    if (format_out) *format_out = format;

    if (format == 1) {
        ok = es_encode_jpeg(img, 92, &buffer);
    } else if (format == 2) {
        unsigned char *rgb = to_rgb(img);
        ok = stbi_write_bmp_to_func(es_buffer_write, &buffer, img->w, img->h, 3,
                                    rgb) != 0;
        free(rgb);
    } else {
        ok = es_encode_png(img, &buffer);
    }
    if (!ok) {
        es_buffer_free(&buffer);
        return 0;
    }
    file = _wfopen(path, L"wb");
    if (!file) {
        es_buffer_free(&buffer);
        return 0;
    }
    if (fwrite(buffer.data, 1, buffer.len, file) != buffer.len) ok = 0;
    if (fclose(file) != 0) ok = 0;
    es_buffer_free(&buffer);
    return ok;
}
