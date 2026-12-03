#include "image.hpp"

#include <vips/vips.h>

#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
void check_file(const std::string& path) {
    auto image = open_vips_image(path);
    auto size = image->levels().at(0);
    if (!size.width || !size.height || image->read(0, 0, 0, 1, 1).size() != 4)
        throw std::runtime_error("Cannot decode image: " + path);
}
}

int main(int argc, char **argv) {
    if (argc < 2 || VIPS_INIT(argv[0]))
        return 1;
    int result = 0;
    try {
        std::filesystem::path dir = std::filesystem::u8path(argv[1]) / "vliv-format-fixtures";
        if (!std::filesystem::create_directory(dir))
            throw std::runtime_error("Format fixture directory already exists");
        struct Cleanup {
            std::filesystem::path path;
            ~Cleanup() { std::error_code ec; std::filesystem::remove_all(path, ec); }
        } cleanup{dir};

        VipsImage *raw = nullptr;
        if (vips_black(&raw, 16, 16, "bands", 3, nullptr))
            throw std::runtime_error(vips_error_buffer());
        std::unique_ptr<VipsImage, void (*)(VipsImage *)> image(
            raw, [](VipsImage *p) { g_object_unref(p); });
        for (const char *extension : {"jpg", "png", "bmp", "ppm", "webp", "qoi", "jp2"}) {
            std::string path = (dir / (std::string("image.") + extension)).u8string();
            if (vips_image_write_to_file(image.get(), path.c_str(), nullptr))
                throw std::runtime_error(std::string("Cannot generate ") + extension +
                                         " fixture: " + vips_error_buffer());
            check_file(path);
        }
        for (int i = 2; i < argc; ++i)
            check_file(argv[i]);
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        result = 1;
    }
    vips_shutdown();
    return result;
}
