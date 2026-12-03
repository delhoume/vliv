#include "image.hpp"
#include "http.hpp"

#include <curl/curl.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <limits>
#include <memory>
#include <stdexcept>

namespace {
using json = nlohmann::json;

std::string info_url(const std::string& server) {
    if (!is_http_url(server) || server.find_first_of("?#") != std::string::npos)
        throw std::runtime_error("Khufu server must be an HTTP(S) URL without a query or fragment");
    std::string base = server;
    while (!base.empty() && base.back() == '/')
        base.pop_back();
    if (base.size() >= 5 && base.compare(base.size() - 5, 5, "/info") == 0)
        return base;
    return base + "/info";
}

uint32_t integer(const json& object, const char *name, uint32_t minimum, uint32_t maximum) {
    auto it = object.find(name);
    if (it == object.end() || (!it->is_number_unsigned() && !it->is_number_integer()))
        throw std::runtime_error(std::string("Invalid Khufu metadata field: ") + name);
    if (it->is_number_integer() && it->get<int64_t>() < 0)
        throw std::runtime_error(std::string("Invalid Khufu metadata field: ") + name);
    uint64_t value = it->get<uint64_t>();
    if (value < minimum || value > maximum)
        throw std::runtime_error(std::string("Khufu metadata field out of range: ") + name);
    return static_cast<uint32_t>(value);
}

bool safe_id(const std::string& id) {
    return !id.empty() && id != "." && id != ".." &&
        std::all_of(id.begin(), id.end(), [](unsigned char ch) {
            return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                   (ch >= '0' && ch <= '9') || ch == '-' || ch == '_' || ch == '.' || ch == '~';
        });
}

class KhufuImage final : public Image {
public:
    KhufuImage(const std::string& base, const KhufuImageInfo& info)
        : info_(info), base_(base + "/tile/" + info.id + "/") {}

    const std::vector<LevelSize>& levels() const override { return info_.levels; }

    std::vector<uint8_t> read(uint32_t level, uint32_t x, uint32_t y,
                              uint32_t width, uint32_t height) override {
        if (level >= info_.levels.size() || !width || !height ||
            x >= info_.levels[level].width || y >= info_.levels[level].height ||
            width > info_.levels[level].width - x || height > info_.levels[level].height - y ||
            static_cast<size_t>(width) > std::numeric_limits<size_t>::max() / 4 / height)
            throw std::runtime_error("Invalid Khufu region");
        std::vector<uint8_t> out(static_cast<size_t>(width) * height * 4);
        const auto dimensions = info_.levels[level];
        uint32_t last_x = (x + width - 1) / info_.tile_width;
        uint32_t last_y = (y + height - 1) / info_.tile_height;
        for (uint32_t row = y / info_.tile_height; row <= last_y; ++row) {
            for (uint32_t col = x / info_.tile_width; col <= last_x; ++col) {
                uint32_t ox = col * info_.tile_width, oy = row * info_.tile_height;
                std::string url = base_ + std::to_string(info_.indices[level]) + "/" +
                                  std::to_string(col) + "/" + std::to_string(row) + ".png";
                auto bytes = download_http(url, 32 * 1024 * 1024);
                auto tile = open_vips_buffer(bytes.data(), bytes.size());
                const auto actual = tile->levels()[0];
                uint32_t edge_width = std::min(info_.tile_width, dimensions.width - ox);
                uint32_t edge_height = std::min(info_.tile_height, dimensions.height - oy);
                if ((actual.width != info_.tile_width && actual.width != edge_width) ||
                    (actual.height != info_.tile_height && actual.height != edge_height))
                    throw std::runtime_error("Khufu tile has incorrect dimensions: " + url);
                uint32_t left = std::max(x, ox), top = std::max(y, oy);
                uint32_t right = std::min(x + width, ox + edge_width);
                uint32_t bottom = std::min(y + height, oy + edge_height);
                auto pixels = tile->read(0, left - ox, top - oy, right - left, bottom - top);
                for (uint32_t py = top; py < bottom; ++py) {
                    auto src = pixels.data() + static_cast<size_t>(py - top) * (right - left) * 4;
                    auto dst = out.data() + (static_cast<size_t>(py - y) * width + left - x) * 4;
                    std::copy(src, src + static_cast<size_t>(right - left) * 4, dst);
                }
            }
        }
        return out;
    }

private:
    KhufuImageInfo info_;
    std::string base_;
};
}

KhufuCatalog load_khufu_catalog(const std::string& server) {
    std::string effective;
    auto bytes = download_http(info_url(server), 1024 * 1024, &effective);
    auto data = json::parse(bytes.begin(), bytes.end(), nullptr, false);
    if (data.is_discarded() || (!data.is_object() && !data.is_null()))
        throw std::runtime_error("Invalid Khufu catalog JSON");
    if (effective.size() < 5 || effective.compare(effective.size() - 5, 5, "/info") != 0)
        throw std::runtime_error("Khufu catalog redirected to a URL not ending in /info");
    KhufuCatalog result{effective.substr(0, effective.size() - 5), {}};
    for (auto it = data.begin(); it != data.end(); ++it) {
        const auto& item = it.value();
        KhufuImageInfo info{it.key(), false, 0, 0, {}, {}, {}};
        try {
            if (!item.is_object() || !item.contains("tiled") || !item["tiled"].is_boolean() ||
                !item.contains("levels") || !item["levels"].is_array())
                throw std::runtime_error("Invalid Khufu image metadata");
            info.tiled = item["tiled"].get<bool>();
            if (info.tiled) {
                info.tile_width = integer(item, "tilewidth", 1, 8192);
                info.tile_height = integer(item, "tileheight", 1, 8192);
            }
            uint32_t count = integer(item, "nlevels", 1, 100000);
            if (item["levels"].size() != count)
                throw std::runtime_error("Invalid Khufu level count for image: " + info.id);
            std::vector<std::pair<LevelSize, uint32_t>> levels;
            for (const auto& entry : item["levels"]) {
                if (!entry.is_object())
                    throw std::runtime_error("Invalid Khufu level for image: " + info.id);
                levels.push_back({{integer(entry, "width", 1, INT32_MAX),
                                   integer(entry, "height", 1, INT32_MAX)},
                                  integer(entry, "index", 0, count - 1)});
            }
            std::sort(levels.begin(), levels.end(), [](const auto& a, const auto& b) {
                return a.first.width > b.first.width ||
                       (a.first.width == b.first.width && a.first.height > b.first.height);
            });
            std::vector<bool> seen(count, false);
            for (const auto& level : levels) {
                if (seen[level.second] || (!info.levels.empty() &&
                    (level.first.width > info.levels.back().width ||
                     level.first.height > info.levels.back().height)))
                    throw std::runtime_error("Khufu levels do not form a pyramid: " + info.id);
                seen[level.second] = true;
                info.levels.push_back(level.first);
                info.indices.push_back(level.second);
            }
        } catch (const std::runtime_error& e) {
            info.error = e.what();
        }
        result.images.push_back(std::move(info));
    }
    return result;
}

std::unique_ptr<Image> open_khufu_image(const KhufuCatalog& catalog, size_t index) {
    if (index >= catalog.images.size())
        throw std::runtime_error("Khufu image not found");
    const auto& info = catalog.images[index];
    if (!info.error.empty())
        throw std::runtime_error("Invalid Khufu image " + info.id + ": " + info.error);
    if (!info.tiled)
        throw std::runtime_error("Khufu image is not tiled: " + info.id);
    if (!safe_id(info.id))
        throw std::runtime_error("Khufu server cannot reliably address this image ID; use letters, digits, '-', '_', '.', or '~': " + info.id);
    return std::make_unique<KhufuImage>(catalog.base_url, info);
}
