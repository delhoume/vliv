#include "viewer_status.hpp"

#include <cstdio>

std::string image_status(LevelSize base, LevelSize current, uint32_t level, size_t total_levels,
                         uint32_t left, uint32_t top, uint32_t right, uint32_t bottom) {
    char status[256];
    std::snprintf(status, sizeof(status),
                  "%.3f gigapixels | Level %u/%zu | %u x %u / %u x %u | Viewport (%u,%u) %u x %u",
                  static_cast<double>(base.width) * base.height / 1e9,
                  level + 1, total_levels, current.width, current.height, base.width, base.height,
                  left, top, right - left, bottom - top);
    return status;
}
