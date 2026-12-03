#include "image.hpp"

#include <algorithm>
#include <filesystem>
#include <limits>
#include <stdexcept>
#include <utility>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace {
struct Library {
#ifdef _WIN32
    HMODULE handle = nullptr;
#else
    void *handle = nullptr;
#endif
    const VlivPluginV1 *api = nullptr;
    ~Library() {
        if (handle) {
#ifdef _WIN32
            FreeLibrary(handle);
#else
            dlclose(handle);
#endif
        }
    }
};

std::string plugin_error(const char *action, const char *error) {
    return std::string(action) + ": " + (*error ? error : "plugin did not provide an error");
}

class PluginImage final : public Image {
public:
    PluginImage(std::shared_ptr<Library> library, void *instance)
        : library_(std::move(library)), instance_(instance) {
        const auto *api = library_->api;
        const uint32_t count = api->level_count(instance_);
        if (!count || count > 1024)
            throw std::runtime_error("Plugin returned an invalid level count");
        for (uint32_t i = 0; i < count; ++i) {
            LevelSize size{};
            char error[512] = {};
            if (!api->level_size(instance_, i, &size.width, &size.height, error, sizeof(error)))
                throw std::runtime_error(plugin_error("Reading plugin level", error));
            if (!size.width || !size.height ||
                (i && (size.width > levels_.back().width || size.height > levels_.back().height)))
                throw std::runtime_error("Plugin returned invalid or unordered level dimensions");
            levels_.push_back(size);
        }
    }
    ~PluginImage() override { library_->api->close(instance_); }
    const std::vector<LevelSize>& levels() const override { return levels_; }
    std::vector<uint8_t> read(uint32_t level, uint32_t x, uint32_t y,
                              uint32_t width, uint32_t height) override {
        if (level >= levels_.size() || !width || !height ||
            x >= levels_[level].width || y >= levels_[level].height ||
            width > levels_[level].width - x || height > levels_[level].height - y ||
            static_cast<size_t>(width) > std::numeric_limits<size_t>::max() / 4 / height)
            throw std::runtime_error("Invalid plugin region");
        std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 4);
        char error[512] = {};
        if (!library_->api->read_region(instance_, level, x, y, width, height,
                                         pixels.data(), error, sizeof(error)))
            throw std::runtime_error(plugin_error("Reading plugin region", error));
        return pixels;
    }
private:
    std::shared_ptr<Library> library_;
    void *instance_;
    std::vector<LevelSize> levels_;
};
}

struct Plugins::Impl {
    std::vector<std::shared_ptr<Library>> libraries;
};

Plugins::Plugins() : impl_(std::make_unique<Impl>()) {}
Plugins::~Plugins() = default;

void Plugins::load(const std::string& path) {
    auto library = std::make_shared<Library>();
#ifdef _WIN32
    library->handle = LoadLibraryW(std::filesystem::u8path(path).c_str());
    if (!library->handle)
        throw std::runtime_error("Cannot load plugin " + path + " (Windows error " +
                                 std::to_string(GetLastError()) + ")");
    auto entry = reinterpret_cast<VlivPluginEntryV1>(GetProcAddress(library->handle, "vliv_plugin_v1"));
#else
    library->handle = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!library->handle)
        throw std::runtime_error("Cannot load plugin " + path + ": " + dlerror());
    auto entry = reinterpret_cast<VlivPluginEntryV1>(dlsym(library->handle, "vliv_plugin_v1"));
#endif
    if (!entry)
        throw std::runtime_error("Missing vliv_plugin_v1 in " + path);
    library->api = entry();
    const auto *api = library->api;
    if (!api || api->abi_version != VLIV_PLUGIN_ABI_VERSION || !api->name ||
        !api->accepts || !api->open || !api->close || !api->level_count ||
        !api->level_size || !api->read_region)
        throw std::runtime_error("Invalid or incompatible plugin: " + path);
    impl_->libraries.push_back(std::move(library));
}

std::vector<std::string> Plugins::load_directory(const std::string& path) {
    std::vector<std::string> errors;
    auto directory = std::filesystem::u8path(path);
    if (!std::filesystem::exists(directory))
        return errors;
    for (const auto& entry : std::filesystem::directory_iterator(directory)) {
        auto filename = entry.path().filename().u8string();
        if (filename.rfind("._", 0) == 0)
            continue;
        auto extension = entry.path().extension().string();
#ifdef _WIN32
        bool library = extension == ".dll";
#elif defined(__APPLE__)
        bool library = extension == ".so" || extension == ".dylib";
#else
        bool library = extension == ".so";
#endif
        if (entry.is_regular_file() && library) {
            try {
                load(entry.path().u8string());
            } catch (const std::exception& e) {
                errors.emplace_back(e.what());
            }
        }
    }
    return errors;
}

std::unique_ptr<Image> Plugins::open(const std::string& path) const {
    for (const auto& library : impl_->libraries) {
        char error[512] = {};
        int accepted = library->api->accepts(path.c_str(), error, sizeof(error));
        if (accepted < 0)
            throw std::runtime_error(plugin_error("Checking plugin support", error));
        if (accepted) {
            void *instance = library->api->open(path.c_str(), error, sizeof(error));
            if (!instance)
                throw std::runtime_error(plugin_error("Opening plugin image", error));
            try {
                return std::make_unique<PluginImage>(library, instance);
            } catch (...) {
                library->api->close(instance);
                throw;
            }
        }
    }
    return nullptr;
}
