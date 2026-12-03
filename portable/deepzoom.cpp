#include "image.hpp"
#include "http.hpp"

#include <curl/curl.h>
#include <libxml/parser.h>
#include <libxml/tree.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
std::vector<uint8_t> load(const std::string& path, size_t limit, std::string *effective = nullptr) {
    if (!is_http_url(path)) {
        if (effective)
            *effective = path;
        std::ifstream file(std::filesystem::u8path(path), std::ios::binary | std::ios::ate);
        if (!file)
            throw std::runtime_error("Cannot open Deep Zoom file: " + path);
        auto length = file.tellg();
        if (length < 0 || static_cast<uint64_t>(length) > limit)
            throw std::runtime_error("Deep Zoom file exceeds size limit: " + path);
        std::vector<uint8_t> bytes(static_cast<size_t>(length));
        file.seekg(0);
        if (!file.read(reinterpret_cast<char *>(bytes.data()), length))
            throw std::runtime_error("Cannot read Deep Zoom file: " + path);
        return bytes;
    }
    return download_http(path, limit, effective);
}

std::string attribute(xmlNode *node, const char *name) {
    xmlChar *raw = xmlGetProp(node, reinterpret_cast<const xmlChar *>(name));
    if (!raw)
        throw std::runtime_error(std::string("Missing Deep Zoom attribute: ") + name);
    std::unique_ptr<xmlChar, xmlFreeFunc> value(raw, xmlFree);
    return reinterpret_cast<const char *>(value.get());
}

uint32_t number(xmlNode *node, const char *name, uint32_t minimum, uint32_t maximum) {
    std::string value = attribute(node, name);
    if (value.empty() || !std::all_of(value.begin(), value.end(),
                                       [](unsigned char ch) { return std::isdigit(ch); }))
        throw std::runtime_error(std::string("Invalid Deep Zoom attribute: ") + name);
    uint64_t result = 0;
    for (char ch : value) {
        result = result * 10 + static_cast<unsigned>(ch - '0');
        if (result > maximum)
            throw std::runtime_error(std::string("Deep Zoom attribute out of range: ") + name);
    }
    if (result < minimum)
        throw std::runtime_error(std::string("Deep Zoom attribute out of range: ") + name);
    return static_cast<uint32_t>(result);
}

class DeepZoomImage final : public Image {
public:
    explicit DeepZoomImage(const std::string& path) {
        std::string location;
        auto bytes = load(path, 1024 * 1024, &location);
        xmlDoc *raw = xmlReadMemory(reinterpret_cast<const char *>(bytes.data()),
                                    static_cast<int>(bytes.size()), nullptr, nullptr,
                                    XML_PARSE_NONET | XML_PARSE_NOERROR | XML_PARSE_NOWARNING);
        if (!raw)
            throw std::runtime_error("Invalid Deep Zoom XML descriptor");
        std::unique_ptr<xmlDoc, decltype(&xmlFreeDoc)> doc(raw, &xmlFreeDoc);
        if (doc->intSubset || doc->extSubset)
            throw std::runtime_error("Deep Zoom descriptors must not contain a DTD");
        xmlNode *root = xmlDocGetRootElement(doc.get());
        if (!root || xmlStrcmp(root->name, BAD_CAST "Image"))
            throw std::runtime_error("Invalid Deep Zoom root element");
        tile_size_ = number(root, "TileSize", 1, 8192);
        overlap_ = number(root, "Overlap", 0, tile_size_);
        format_ = attribute(root, "Format");
        std::transform(format_.begin(), format_.end(), format_.begin(),
                       [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        if (format_ != "jpg" && format_ != "jpeg" && format_ != "png" && format_ != "webp")
            throw std::runtime_error("Unsupported Deep Zoom tile format: " + format_);
        xmlNode *size = root->children;
        while (size && (size->type != XML_ELEMENT_NODE || xmlStrcmp(size->name, BAD_CAST "Size")))
            size = size->next;
        if (!size)
            throw std::runtime_error("Missing Deep Zoom image size");
        LevelSize level{number(size, "Width", 1, INT32_MAX), number(size, "Height", 1, INT32_MAX)};
        levels_.push_back(level);
        while (level.width > 1 || level.height > 1) {
            level.width = (level.width + 1) / 2;
            level.height = (level.height + 1) / 2;
            levels_.push_back(level);
        }
        std::string clean = is_http_url(location) ? location.substr(0, location.find_first_of("?#")) : location;
        if (clean.size() < 4)
            throw std::runtime_error("Invalid Deep Zoom descriptor path");
        base_ = clean.substr(0, clean.size() - 4) + "_files/";
        xmlChar *url = xmlGetProp(root, BAD_CAST "Url");
        if (url) {
            std::unique_ptr<xmlChar, xmlFreeFunc> holder(url, xmlFree);
            base_ = reinterpret_cast<const char *>(holder.get());
            if (base_.empty())
                throw std::runtime_error("Deep Zoom Url must not be empty");
            if (!is_http_url(base_)) {
                if (base_.find(':') != std::string::npos || base_.rfind("//", 0) == 0)
                    throw std::runtime_error("Unsupported Deep Zoom tile URL");
                if (is_http_url(location)) {
                    std::unique_ptr<CURLU, decltype(&curl_url_cleanup)> parsed(curl_url(), &curl_url_cleanup);
                    if (!parsed || curl_url_set(parsed.get(), CURLUPART_URL, location.c_str(), 0) != CURLUE_OK ||
                        curl_url_set(parsed.get(), CURLUPART_URL, base_.c_str(), 0) != CURLUE_OK)
                        throw std::runtime_error("Invalid Deep Zoom tile URL");
                    char *resolved = nullptr;
                    if (curl_url_get(parsed.get(), CURLUPART_URL, &resolved, 0) != CURLUE_OK)
                        throw std::runtime_error("Cannot resolve Deep Zoom tile URL");
                    std::unique_ptr<char, decltype(&curl_free)> holder_url(resolved, &curl_free);
                    base_ = holder_url.get();
                } else {
                    base_ = (std::filesystem::u8path(location).parent_path() /
                             std::filesystem::u8path(base_)).u8string();
                }
            }
            if (base_.back() != '/')
                base_ += '/';
        }
    }
    const std::vector<LevelSize>& levels() const override { return levels_; }
    std::vector<uint8_t> read(uint32_t level, uint32_t x, uint32_t y,
                              uint32_t width, uint32_t height) override {
        if (level >= levels_.size() || !width || !height || x >= levels_[level].width ||
            y >= levels_[level].height || width > levels_[level].width - x ||
            height > levels_[level].height - y ||
            static_cast<size_t>(width) > std::numeric_limits<size_t>::max() / 4 / height)
            throw std::runtime_error("Invalid Deep Zoom region");
        std::vector<uint8_t> out(static_cast<size_t>(width) * height * 4);
        auto dimensions = levels_[level];
        uint32_t last_x = (x + width - 1) / tile_size_;
        uint32_t last_y = (y + height - 1) / tile_size_;
        for (uint32_t row = y / tile_size_; row <= last_y; ++row) {
            for (uint32_t col = x / tile_size_; col <= last_x; ++col) {
                uint32_t origin_x = col * tile_size_, origin_y = row * tile_size_;
                uint32_t file_x = origin_x - (col ? overlap_ : 0);
                uint32_t file_y = origin_y - (row ? overlap_ : 0);
                uint32_t file_right = static_cast<uint32_t>(std::min<uint64_t>(dimensions.width,
                    static_cast<uint64_t>(origin_x) + tile_size_ + overlap_));
                uint32_t file_bottom = static_cast<uint32_t>(std::min<uint64_t>(dimensions.height,
                    static_cast<uint64_t>(origin_y) + tile_size_ + overlap_));
                std::string tile = base_ + std::to_string(levels_.size() - 1 - level) + "/" +
                                   std::to_string(col) + "_" + std::to_string(row) + "." + format_;
                auto bytes = load(tile, 32 * 1024 * 1024);
                auto image = open_vips_buffer(bytes.data(), bytes.size());
                if (image->levels()[0].width != file_right - file_x ||
                    image->levels()[0].height != file_bottom - file_y)
                    throw std::runtime_error("Deep Zoom tile has incorrect dimensions: " + tile);
                uint32_t left = std::max(x, origin_x), top = std::max(y, origin_y);
                uint32_t right = static_cast<uint32_t>(std::min<uint64_t>(x + width,
                                          static_cast<uint64_t>(origin_x) + tile_size_));
                uint32_t bottom = static_cast<uint32_t>(std::min<uint64_t>(y + height,
                                           static_cast<uint64_t>(origin_y) + tile_size_));
                auto pixels = image->read(0, left - file_x, top - file_y, right - left, bottom - top);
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
    uint32_t tile_size_ = 0, overlap_ = 0;
    std::string format_, base_;
    std::vector<LevelSize> levels_;
};
}

bool is_deepzoom_path(const std::string& path) {
    std::string clean = is_http_url(path) ? path.substr(0, path.find_first_of("?#")) : path;
    if (clean.size() < 4)
        return false;
    std::string extension = clean.substr(clean.size() - 4);
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return extension == ".dzi";
}

std::unique_ptr<Image> open_deepzoom_image(const std::string& path) {
    return std::make_unique<DeepZoomImage>(path);
}
