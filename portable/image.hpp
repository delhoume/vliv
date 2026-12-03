#ifndef VLIV_PORTABLE_IMAGE_HPP
#define VLIV_PORTABLE_IMAGE_HPP

#include "plugin.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct LevelSize {
    uint32_t width;
    uint32_t height;
};

class Image {
public:
    virtual ~Image() = default;
    virtual const std::vector<LevelSize>& levels() const = 0;
    virtual std::vector<uint8_t> read(uint32_t level, uint32_t x, uint32_t y,
                                      uint32_t width, uint32_t height) = 0;
};

class Plugins {
public:
    Plugins();
    ~Plugins();
    Plugins(const Plugins&) = delete;
    Plugins& operator=(const Plugins&) = delete;
    void load(const std::string& path);
    std::vector<std::string> load_directory(const std::string& path);
    std::unique_ptr<Image> open(const std::string& path) const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

std::unique_ptr<Image> open_vips_image(const std::string& path);
std::unique_ptr<Image> open_avi_image(const std::string& path);
std::unique_ptr<Image> open_vips_buffer(const void *data, size_t size);
std::unique_ptr<Image> open_deepzoom_image(const std::string& path);
bool is_deepzoom_path(const std::string& path);

struct KhufuImageInfo {
    std::string id;
    bool tiled;
    uint32_t tile_width;
    uint32_t tile_height;
    std::vector<LevelSize> levels;
    std::vector<uint32_t> indices;
    std::string error;
};

struct KhufuCatalog {
    std::string base_url;
    std::vector<KhufuImageInfo> images;
};

KhufuCatalog load_khufu_catalog(const std::string& server);
std::unique_ptr<Image> open_khufu_image(const KhufuCatalog& catalog, size_t index);

#endif
