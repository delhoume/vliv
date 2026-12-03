#include "image.hpp"

#include <vips/vips.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <utility>

namespace {
using VipsPtr = std::unique_ptr<VipsImage, void (*)(VipsImage *)>;

VipsPtr owned(VipsImage *image) {
    return VipsPtr(image, [](VipsImage *p) { if (p) g_object_unref(p); });
}

std::runtime_error vips_error(const std::string& action) {
    std::string message = vips_error_buffer();
    vips_error_clear();
    return std::runtime_error(action + ": " + (message.empty() ? "libvips error" : message));
}

VipsPtr load_level(const std::string& path, int page, int subifd, bool tiff) {
    VipsImage *image = nullptr;
    if (tiff) {
        if (vips_tiffload(path.c_str(), &image, "page", page, "subifd", subifd,
                          "access", VIPS_ACCESS_RANDOM, nullptr))
            throw vips_error("Opening TIFF level");
    } else {
        image = vips_image_new_from_file(path.c_str(), "access", VIPS_ACCESS_RANDOM, nullptr);
        if (!image)
            throw vips_error("Opening image");
    }
    return owned(image);
}

VipsPtr to_display(VipsPtr input) {
    VipsImage *converted = nullptr;
    if (vips_colourspace(input.get(), &converted, VIPS_INTERPRETATION_sRGB, nullptr))
        throw vips_error("Converting image to sRGB");
    auto rgb = owned(converted);
    VipsImage *cast = nullptr;
    if (vips_cast(rgb.get(), &cast, VIPS_FORMAT_UCHAR, nullptr))
        throw vips_error("Converting image to 8-bit pixels");
    auto result = owned(cast);
    int bands = vips_image_get_bands(result.get());
    if (bands != 3 && bands != 4)
        throw std::runtime_error("Image cannot be represented as RGB or RGBA");
    return result;
}

bool reduced(LevelSize previous, LevelSize next) {
    if (!next.width || !next.height || next.width > previous.width ||
        next.height > previous.height ||
        (next.width == previous.width && next.height == previous.height))
        return false;
    double rx = static_cast<double>(next.width) / previous.width;
    double ry = static_cast<double>(next.height) / previous.height;
    return std::abs(rx - ry) <= 0.02;
}

class VipsImageSource final : public Image {
public:
    VipsImageSource(const void *data, size_t bytes) {
        VipsImage *raw = vips_image_new_from_buffer(data, bytes, "",
                                                    "access", VIPS_ACCESS_RANDOM, nullptr);
        if (!raw)
            throw vips_error("Opening image buffer");
        add(owned(raw));
    }
    explicit VipsImageSource(const std::string& path) {
        const char *loader = vips_foreign_find_load(path.c_str());
        if (!loader)
            throw vips_error("Finding an image loader");
        bool tiff = std::strstr(loader, "Tiff") != nullptr;
        auto base = load_level(path, 0, -1, tiff);
        int subifds = tiff ? vips_image_get_n_subifds(base.get()) : 0;
        int pages = tiff ? vips_image_get_n_pages(base.get()) : 1;
        add(std::move(base));
        if (subifds > 0) {
            for (int i = 0; i < subifds; ++i) {
                auto level = load_level(path, 0, i, true);
                if (!reduced(levels_.back(), size(level.get())))
                    throw std::runtime_error("TIFF sub-IFDs are not a descending image pyramid");
                add(std::move(level));
            }
        } else if (pages > 1) {
            // Some pyramidal TIFFs store reduced levels as top-level IFDs.
            // Do not mistake unrelated, same-sized pages for pyramid levels.
            for (int i = 1; i < pages; ++i) {
                auto level = load_level(path, i, -1, true);
                if (!reduced(levels_.back(), size(level.get())))
                    break;
                add(std::move(level));
            }
        }
    }
    const std::vector<LevelSize>& levels() const override { return levels_; }
    std::vector<uint8_t> read(uint32_t level, uint32_t x, uint32_t y,
                              uint32_t width, uint32_t height) override {
        if (level >= levels_.size() || !width || !height ||
            x >= levels_[level].width || y >= levels_[level].height ||
            width > levels_[level].width - x || height > levels_[level].height - y ||
            static_cast<size_t>(width) > std::numeric_limits<size_t>::max() / 4 / height)
            throw std::runtime_error("Invalid image region");
        VipsImage *crop = nullptr;
        if (vips_extract_area(images_[level].get(), &crop, static_cast<int>(x),
                              static_cast<int>(y), static_cast<int>(width),
                              static_cast<int>(height), nullptr))
            throw vips_error("Extracting image region");
        auto region = owned(crop);
        size_t bytes = 0;
        auto *raw = static_cast<uint8_t *>(vips_image_write_to_memory(region.get(), &bytes));
        if (!raw)
            throw vips_error("Decoding image region");
        std::unique_ptr<uint8_t, decltype(&g_free)> data(raw, &g_free);
        const int bands = vips_image_get_bands(region.get());
        size_t count = static_cast<size_t>(width) * height;
        if (bytes != count * static_cast<size_t>(bands))
            throw std::runtime_error("Unexpected decoded region size");
        std::vector<uint8_t> rgba(count * 4);
        for (size_t i = 0; i < count; ++i) {
            rgba[4 * i] = raw[bands * i];
            rgba[4 * i + 1] = raw[bands * i + 1];
            rgba[4 * i + 2] = raw[bands * i + 2];
            rgba[4 * i + 3] = bands == 4 ? raw[bands * i + 3] : 255;
        }
        return rgba;
    }
private:
    static LevelSize size(VipsImage *image) {
        return {static_cast<uint32_t>(vips_image_get_width(image)),
                static_cast<uint32_t>(vips_image_get_height(image))};
    }
    void add(VipsPtr image) {
        auto dimensions = size(image.get());
        if (!dimensions.width || !dimensions.height)
            throw std::runtime_error("Image has invalid dimensions");
        images_.push_back(to_display(std::move(image)));
        levels_.push_back(dimensions);
    }
    std::vector<VipsPtr> images_;
    std::vector<LevelSize> levels_;
};
}

std::unique_ptr<Image> open_vips_image(const std::string& path) {
    return std::make_unique<VipsImageSource>(path);
}

std::unique_ptr<Image> open_vips_buffer(const void *data, size_t size) {
    return std::make_unique<VipsImageSource>(data, size);
}
