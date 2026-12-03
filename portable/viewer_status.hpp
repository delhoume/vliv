#ifndef VLIV_PORTABLE_VIEWER_STATUS_HPP
#define VLIV_PORTABLE_VIEWER_STATUS_HPP

#include "image.hpp"

#include <string>

std::string image_status(LevelSize base, LevelSize current, uint32_t level, size_t total_levels,
                         uint32_t left, uint32_t top, uint32_t right, uint32_t bottom);

#endif
