#include "tile_budget.hpp"

#include <algorithm>
#include <fstream>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <string>

#if defined(__APPLE__)
#include <mach/mach.h>
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

uint64_t available_memory() {
#if defined(__APPLE__)
    mach_port_t host = mach_host_self();
    vm_size_t page_size = 0;
    vm_statistics64_data_t stats{};
    mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
    kern_return_t page_result = host_page_size(host, &page_size);
    kern_return_t stats_result = host_statistics64(host, HOST_VM_INFO64,
        reinterpret_cast<host_info64_t>(&stats), &count);
    mach_port_deallocate(mach_task_self(), host);
    if (page_result != KERN_SUCCESS || stats_result != KERN_SUCCESS || !page_size)
        throw std::runtime_error("Cannot determine available system memory");
    return (static_cast<uint64_t>(stats.free_count) + stats.inactive_count) * page_size;
#elif defined(_WIN32)
    MEMORYSTATUSEX stats{};
    stats.dwLength = sizeof(stats);
    if (!GlobalMemoryStatusEx(&stats))
        throw std::runtime_error("Cannot determine available system memory");
    return stats.ullAvailPhys;
#elif defined(__linux__)
    std::ifstream input("/proc/meminfo");
    std::string name, unit;
    uint64_t value;
    while (input >> name >> value >> unit) {
        if (name == "MemAvailable:") {
            if (unit != "kB" || value > std::numeric_limits<uint64_t>::max() / 1024)
                break;
            return value * 1024;
        }
    }
    throw std::runtime_error("Cannot determine available system memory from /proc/meminfo");
#else
    throw std::runtime_error("Available system memory is not supported on this platform");
#endif
}

namespace {
uint64_t mix(uint64_t value) {
    value += UINT64_C(0x9e3779b97f4a7c15);
    value = (value ^ (value >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
    value = (value ^ (value >> 27)) * UINT64_C(0x94d049bb133111eb);
    return value ^ (value >> 31);
}

struct Group {
    uint32_t x, y;
    uint64_t columns, rows, cost;
};
}

TilePlan plan_tiles(uint32_t image_width, uint32_t image_height, uint32_t tile_size,
                    uint32_t first_x, uint32_t first_y, uint32_t last_x, uint32_t last_y,
                    uint64_t budget, uint64_t seed) {
    if (!image_width || !image_height || !tile_size || first_x > last_x || first_y > last_y ||
        last_x > (image_width - 1) / tile_size || last_y > (image_height - 1) / tile_size)
        throw std::runtime_error("Invalid visible tile bounds");
    uint32_t edge_x = (image_width - 1) / tile_size, edge_y = (image_height - 1) / tile_size;
    uint32_t edge_width = (image_width - 1) % tile_size + 1;
    uint32_t edge_height = (image_height - 1) % tile_size + 1;
    uint64_t normal_columns = static_cast<uint64_t>(last_x) - first_x + 1 -
                              (last_x == edge_x && edge_width != tile_size);
    uint64_t normal_rows = static_cast<uint64_t>(last_y) - first_y + 1 -
                           (last_y == edge_y && edge_height != tile_size);
    uint64_t edge_columns = static_cast<uint64_t>(last_x) - first_x + 1 - normal_columns;
    uint64_t edge_rows = static_cast<uint64_t>(last_y) - first_y + 1 - normal_rows;
    std::vector<Group> groups;
    auto add = [&](uint32_t x, uint32_t y, uint64_t columns, uint64_t rows,
                   uint64_t width, uint64_t height) {
        if (columns && rows) {
            if (width > std::numeric_limits<uint64_t>::max() / 4 / height)
                throw std::runtime_error("Tile size exceeds supported memory range");
            groups.push_back({x, y, columns, rows, width * height * 4});
        }
    };
    add(first_x, first_y, normal_columns, normal_rows, tile_size, tile_size);
    add(edge_x, first_y, edge_columns, normal_rows, edge_width, tile_size);
    add(first_x, edge_y, normal_columns, edge_rows, tile_size, edge_height);
    add(edge_x, edge_y, edge_columns, edge_rows, edge_width, edge_height);
    std::stable_sort(groups.begin(), groups.end(), [](const Group& a, const Group& b) {
        return a.cost < b.cost;
    });
    TilePlan plan{(static_cast<uint64_t>(last_x) - first_x + 1) *
                  (static_cast<uint64_t>(last_y) - first_y + 1), 0, {}};
    for (const auto& group : groups) {
        uint64_t count = group.columns * group.rows;
        uint64_t take = std::min(count, (budget - plan.bytes) / group.cost);
        if (take > plan.tiles.max_size() - plan.tiles.size())
            throw std::runtime_error("Too many tiles to plan");
        uint64_t random = mix(seed ^ (static_cast<uint64_t>(group.x) << 32) ^ group.y);
        uint64_t index = random % count;
        uint64_t step = count == 1 ? 1 : mix(random) % count;
        if (!step)
            step = 1;
        while (std::gcd(step, count) != 1)
            step = step == count - 1 ? 1 : step + 1;
        for (uint64_t i = 0; i < take; ++i) {
            plan.tiles.push_back({static_cast<uint32_t>(group.x + index % group.columns),
                                  static_cast<uint32_t>(group.y + index / group.columns)});
            index = index >= count - step ? index - (count - step) : index + step;
        }
        plan.bytes += take * group.cost;
    }
    return plan;
}
