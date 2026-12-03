#ifndef VLIV_PORTABLE_PLUGIN_H
#define VLIV_PORTABLE_PLUGIN_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VLIV_PLUGIN_ABI_VERSION 1
#if defined(_WIN32)
#define VLIV_PLUGIN_EXPORT __declspec(dllexport)
#else
#define VLIV_PLUGIN_EXPORT __attribute__((visibility("default")))
#endif

/* All functions are called on the main thread. Paths are UTF-8. Errors must
   be written as a NUL-terminated UTF-8 string into the supplied buffer. */
typedef struct VlivPluginV1 {
    uint32_t abi_version;
    const char *name;
    /* Return 1 if supported, 0 if not, or -1 on error. */
    int (*accepts)(const char *path, char *error, size_t error_size);
    void *(*open)(const char *path, char *error, size_t error_size);
    void (*close)(void *image);
    uint32_t (*level_count)(void *image);
    int (*level_size)(void *image, uint32_t level, uint32_t *width,
                      uint32_t *height, char *error, size_t error_size);
    /* Write tightly packed, top-down RGBA8 pixels to the caller's buffer.
       Coordinates and dimensions are in pixels of the selected level. */
    int (*read_region)(void *image, uint32_t level, uint32_t x, uint32_t y,
                       uint32_t width, uint32_t height, uint8_t *rgba,
                       char *error, size_t error_size);
} VlivPluginV1;

typedef const VlivPluginV1 *(*VlivPluginEntryV1)(void);
VLIV_PLUGIN_EXPORT const VlivPluginV1 *vliv_plugin_v1(void);

#ifdef __cplusplus
}
#endif
#endif
