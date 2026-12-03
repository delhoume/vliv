#ifndef VLIV_PORTABLE_TILE_BUDGET_HPP
#define VLIV_PORTABLE_TILE_BUDGET_HPP

#include <cstdint>
#include <vector>

struct TilePosition {
    uint32_t x;
    uint32_t y;
};

struct TilePlan {
    uint64_t visible;
    uint64_t bytes;
    std::vector<TilePosition> tiles;
};

uint64_t available_memory();
TilePlan plan_tiles(uint32_t image_width, uint32_t image_height, uint32_t tile_size,
                    uint32_t first_x, uint32_t first_y, uint32_t last_x, uint32_t last_y,
                    uint64_t budget, uint64_t seed);

#endif
