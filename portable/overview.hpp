#ifndef VLIV_PORTABLE_OVERVIEW_HPP
#define VLIV_PORTABLE_OVERVIEW_HPP

#include "image.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

class Overview {
public:
    Overview(const std::vector<LevelSize>& levels, uint32_t target_width, uint32_t target_height);
    bool step(Image& image, size_t max_regions);
    bool complete() const { return next_y_ == height_; }
    uint32_t level() const { return level_; }
    uint32_t width() const { return width_; }
    uint32_t height() const { return height_; }
    const std::vector<uint8_t>& pixels() const { return pixels_; }

private:
    uint32_t level_ = 0, width_ = 0, height_ = 0, next_x_ = 0, next_y_ = 0;
    LevelSize source_{};
    std::vector<uint8_t> pixels_;
};

struct OverviewViewport {
    double left, top, right, bottom;
    bool visible;
};

OverviewViewport overview_viewport(double offset_x, double offset_y, double scale_x, double scale_y,
                                   double view_width, double view_height, LevelSize level);

#endif
