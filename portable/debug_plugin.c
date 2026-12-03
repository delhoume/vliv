#include "plugin.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#endif

static int accepts(const char *path, char *error, size_t error_size) {
    size_t length = strlen(path);
    (void)error;
    (void)error_size;
    return length >= 4 && strcmp(path + length - 4, ".vld") == 0;
}

static void *open_image(const char *path, char *error, size_t error_size) {
#ifdef _WIN32
    int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, NULL, 0);
    if (!length) {
        snprintf(error, error_size, "Invalid UTF-8 path");
        return NULL;
    }
    wchar_t *wide = (wchar_t *)malloc((size_t)length * sizeof(wchar_t));
    if (!wide) {
        snprintf(error, error_size, "Out of memory");
        return NULL;
    }
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, length)) {
        free(wide);
        snprintf(error, error_size, "Cannot convert path");
        return NULL;
    }
    FILE *file = _wfopen(wide, L"rb");
    free(wide);
#else
    FILE *file = fopen(path, "rb");
#endif
    if (!file) {
        snprintf(error, error_size, "Cannot open debug image");
        return NULL;
    }
    fclose(file);
    void *image = malloc(1);
    if (!image)
        snprintf(error, error_size, "Out of memory");
    return image;
}

static void close_image(void *image) { free(image); }
static uint32_t level_count(void *image) { (void)image; return 9; }

static int level_size(void *image, uint32_t level, uint32_t *width, uint32_t *height,
                      char *error, size_t error_size) {
    (void)image;
    if (level >= 9) {
        snprintf(error, error_size, "Invalid level");
        return 0;
    }
    *width = *height = 65536u >> level;
    return 1;
}

static int read_region(void *image, uint32_t level, uint32_t x, uint32_t y,
                       uint32_t width, uint32_t height, uint8_t *rgba,
                       char *error, size_t error_size) {
    uint32_t size;
    (void)image;
    if (level >= 9) {
        snprintf(error, error_size, "Invalid level");
        return 0;
    }
    size = 65536u >> level;
    if (!width || !height || x >= size || y >= size ||
        width > size - x || height > size - y) {
        snprintf(error, error_size, "Invalid region");
        return 0;
    }
    for (uint32_t row = 0; row < height; ++row) {
        for (uint32_t col = 0; col < width; ++col) {
            size_t pos = ((size_t)row * width + col) * 4;
            uint32_t px = x + col, py = y + row;
            int grid = px % 256 == 0 || py % 256 == 0;
            rgba[pos] = grid ? 255 : (uint8_t)(px / 256);
            rgba[pos + 1] = grid ? 255 : (uint8_t)(py / 256);
            rgba[pos + 2] = grid ? 255 : (uint8_t)(level * 28);
            rgba[pos + 3] = 255;
        }
    }
    return 1;
}

VLIV_PLUGIN_EXPORT const VlivPluginV1 *vliv_plugin_v1(void) {
    static const VlivPluginV1 plugin = {
        VLIV_PLUGIN_ABI_VERSION, "Debug tiles", accepts, open_image, close_image,
        level_count, level_size, read_region
    };
    return &plugin;
}
