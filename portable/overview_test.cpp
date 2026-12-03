#include "overview.hpp"

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool condition, const char *message) {
    if (!condition)
        throw std::runtime_error(message);
}

class Fixture final : public Image {
public:
    explicit Fixture(std::vector<LevelSize> sizes) : sizes_(std::move(sizes)) {}
    const std::vector<LevelSize>& levels() const override { return sizes_; }
    std::vector<uint8_t> read(uint32_t level, uint32_t x, uint32_t y,
                              uint32_t width, uint32_t height) override {
        require(level < sizes_.size() && width && height && width <= 1024 && height <= 1024 &&
                x + width <= sizes_[level].width && y + height <= sizes_[level].height,
                "Unbounded or invalid overview read");
        ++reads;
        std::vector<uint8_t> data(static_cast<size_t>(width) * height * 4);
        for (uint32_t row = 0; row < height; ++row)
            for (uint32_t col = 0; col < width; ++col) {
                size_t p = (static_cast<size_t>(row) * width + col) * 4;
                data[p] = static_cast<uint8_t>((x + col) % 251);
                data[p + 1] = static_cast<uint8_t>((y + row) % 251);
                data[p + 2] = static_cast<uint8_t>(level);
                data[p + 3] = 255;
            }
        return data;
    }
    size_t reads = 0;
private:
    std::vector<LevelSize> sizes_;
};

uint32_t sample(uint32_t value, uint32_t source, uint32_t target) {
    return static_cast<uint32_t>((static_cast<uint64_t>(2) * value + 1) * source / (2 * target));
}
}

int main() {
    try {
        Fixture image({{10000, 5000}, {1001, 501}, {251, 126}, {20, 10}});
        Overview preview(image.levels(), 200, 200);
        require(preview.level() == 2 && preview.width() == 200 && preview.height() == 100,
                "Wrong overview level or dimensions");
        require(preview.step(image, 1) && preview.complete() && !preview.step(image, 1),
                "Incorrect progressive overview completion");
        for (uint32_t y = 0; y < preview.height(); ++y)
            for (uint32_t x = 0; x < preview.width(); ++x) {
                size_t p = (static_cast<size_t>(y) * preview.width() + x) * 4;
                require(preview.pixels()[p] == sample(x, 251, 200) % 251 &&
                        preview.pixels()[p + 1] == sample(y, 126, 100) % 251 &&
                        preview.pixels()[p + 2] == 2 && preview.pixels()[p + 3] == 255,
                        "Incorrect overview pixels");
            }
        Overview tall({{100, 1000}, {50, 500}}, 200, 100);
        require(tall.width() == 10 && tall.height() == 100, "Tall overview does not fit");
        Fixture huge({{100000, 50000}, {50000, 25000}});
        Overview sampled(huge.levels(), 20, 100);
        require(sampled.level() == 1 && sampled.width() == 20 && sampled.height() == 10,
                "Incorrect large-image overview");
        while (!sampled.complete()) {
            size_t before = huge.reads;
            sampled.step(huge, 2);
            require(huge.reads - before <= 2, "Overview exceeded per-frame read budget");
        }
        require(huge.reads == 200, "Overview did not sample large image incrementally");
        for (uint32_t y = 0; y < sampled.height(); ++y)
            for (uint32_t x = 0; x < sampled.width(); ++x) {
                size_t p = (static_cast<size_t>(y) * sampled.width() + x) * 4;
                require(sampled.pixels()[p] == sample(x, 50000, 20) % 251 &&
                        sampled.pixels()[p + 1] == sample(y, 25000, 10) % 251,
                        "Incorrect sparse overview pixels");
            }
        auto view = overview_viewport(-25, -10, 0.5, 0.5, 100, 50, {400, 200});
        require(view.visible && std::abs(view.left - 0.125) < 1e-9 &&
                std::abs(view.top - 0.1) < 1e-9 && std::abs(view.right - 0.625) < 1e-9 &&
                std::abs(view.bottom - 0.6) < 1e-9, "Incorrect overview viewport");
        view = overview_viewport(100, 100, 1, 1, 50, 50, {400, 200});
        require(!view.visible, "Offscreen viewport was drawn");
        view = overview_viewport(0, 0, 1, 1, 1000, 1000, {400, 200});
        require(view.visible && view.left == 0 && view.top == 0 &&
                view.right == 1 && view.bottom == 1, "Full-image viewport was not clipped");
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
    return 0;
}
