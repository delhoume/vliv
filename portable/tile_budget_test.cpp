#include "tile_budget.hpp"
#include "viewer_status.hpp"

#include <algorithm>
#include <iostream>
#include <set>
#include <stdexcept>
#include <vector>

namespace {
void require(bool condition, const char *message) {
    if (!condition)
        throw std::runtime_error(message);
}
}

int main() {
    try {
        require(available_memory() > 0, "Available memory was not detected");
        require(image_status({100001, 50001}, {33333, 16667}, 1, 4, 1, 2, 3, 5) ==
                "5.000 gigapixels | Level 2/4 | 33333 x 16667 / 100001 x 50001 | Viewport (1,2) 2 x 3",
                "Incorrect pyramid status or viewport coordinates");
        for (uint32_t width = 1; width <= 12; ++width) {
            for (uint32_t height = 1; height <= 12; ++height) {
                constexpr uint32_t tile_size = 4;
                uint32_t last_x = (width - 1) / tile_size;
                uint32_t last_y = (height - 1) / tile_size;
                for (uint64_t budget = 0; budget <= 400; budget += 7) {
                    auto plan = plan_tiles(width, height, tile_size, 0, 0, last_x, last_y, budget, 42);
                    auto repeat = plan_tiles(width, height, tile_size, 0, 0, last_x, last_y, budget, 42);
                    std::vector<uint64_t> costs;
                    std::set<std::pair<uint32_t, uint32_t>> unique;
                    uint64_t bytes = 0;
                    for (uint32_t y = 0; y <= last_y; ++y)
                        for (uint32_t x = 0; x <= last_x; ++x)
                            costs.push_back(static_cast<uint64_t>(std::min(tile_size, width - x * tile_size)) *
                                            std::min(tile_size, height - y * tile_size) * 4);
                    for (size_t i = 0; i < plan.tiles.size(); ++i) {
                        auto tile = plan.tiles[i];
                        require(tile.x <= last_x && tile.y <= last_y && unique.emplace(tile.x, tile.y).second,
                                "Duplicate or out-of-range tile");
                        require(tile.x == repeat.tiles[i].x && tile.y == repeat.tiles[i].y,
                                "Tile selection changed unexpectedly");
                        bytes += static_cast<uint64_t>(std::min(tile_size, width - tile.x * tile_size)) *
                                 std::min(tile_size, height - tile.y * tile_size) * 4;
                    }
                    std::sort(costs.begin(), costs.end());
                    uint64_t optimal = 0, minimum_bytes = 0;
                    for (auto cost : costs) {
                        if (minimum_bytes + cost > budget)
                            break;
                        minimum_bytes += cost;
                        ++optimal;
                    }
                    require(plan.visible == costs.size() && plan.tiles.size() == optimal &&
                            bytes == plan.bytes && bytes <= budget, "Incorrect memory-limited tile count");
                }
            }
        }
        auto subset = plan_tiles(1000, 1000, 10, 20, 30, 80, 90, 4000, 123);
        auto other = plan_tiles(1000, 1000, 10, 20, 30, 80, 90, 4000, 456);
        require(subset.visible == 61 * 61 && subset.tiles.size() == 10, "Wrong partial view");
        require(subset.tiles[0].x != other.tiles[0].x || subset.tiles[0].y != other.tiles[0].y,
                "Random seed does not affect partial selection");
        auto huge = plan_tiles(2147483647, 2147483647, 1024, 0, 0, 2097151, 2097151,
                               12 * 1024 * 1024, 42);
        require(huge.visible == UINT64_C(2097152) * 2097152 && !huge.tiles.empty(),
                "Large view planning failed");
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
    return 0;
}
