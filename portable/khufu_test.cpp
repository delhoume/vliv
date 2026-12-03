#include "image.hpp"

#include <vips/vips.h>

#include <iostream>
#include <stdexcept>
#include <string>

namespace {
void require(bool condition, const char *message) {
    if (!condition)
        throw std::runtime_error(message);
}

template<typename F>
void rejects(F function, const char *message) {
    try {
        function();
    } catch (const std::exception&) {
        return;
    }
    throw std::runtime_error(message);
}
}

int main(int argc, char **argv) {
    if ((argc != 2 && argc != 3) || VIPS_INIT(argv[0]))
        return 1;
    int status = 0;
    try {
        std::string url = argv[1];
        if (argc == 3 && std::string(argv[2]) == "--real") {
            auto catalog = load_khufu_catalog(url);
            require(catalog.images.size() == 1 && catalog.images[0].id == "fixture",
                    "Incorrect real Khufu catalog");
            auto image = open_khufu_image(catalog, 0);
            require(image->levels().size() > 1 && image->levels()[0].width == 513 &&
                    image->levels()[0].height == 257, "Incorrect real Khufu pyramid");
            auto pixels = image->read(0, 250, 250, 263, 7);
            for (size_t i = 0; i < pixels.size(); i += 4)
                require(pixels[i] == 100 && pixels[i + 1] == 120 &&
                        pixels[i + 2] == 140 && pixels[i + 3] == 255,
                        "Incorrect real Khufu tile pixels");
            pixels = image->read(1, 0, 0, 1, 1);
            require(pixels[0] == 100 && pixels[1] == 120 && pixels[2] == 140 &&
                    pixels[3] == 255, "Incorrect real Khufu reduced level");
            image.reset();
            vips_shutdown();
            return 0;
        }
        auto catalog = load_khufu_catalog(url + "/base/");
        require(catalog.images.size() == 4, "Incorrect Khufu catalog");
        size_t image_index = 0;
        while (image_index < catalog.images.size() && catalog.images[image_index].id != "pyramid")
            ++image_index;
        auto image = open_khufu_image(catalog, image_index);
        require(image->levels().size() == 2 && image->levels()[0].width == 5 &&
                image->levels()[1].width == 2, "Incorrect Khufu pyramid order");
        auto pixels = image->read(0, 2, 1, 3, 2);
        for (size_t row = 0; row < 2; ++row) {
            for (size_t col = 0; col < 3; ++col) {
                size_t p = (row * 3 + col) * 4;
                require(pixels[p] == 2 + col && pixels[p + 1] == 1 + row &&
                        pixels[p + 2] == 100 && pixels[p + 3] == 255,
                        "Incorrect Khufu cross-tile or edge pixels");
            }
        }
        pixels = image->read(1, 1, 0, 1, 1);
        require(pixels[0] == 1 && pixels[2] == 10, "Incorrect Khufu directory index");
        rejects([&] { image->read(0, 4, 2, 2, 1); }, "Out-of-bounds region accepted");
        for (size_t i = 0; i < catalog.images.size(); ++i) {
            if (catalog.images[i].id != "pyramid")
                rejects([&] { open_khufu_image(catalog, i); }, "Unsupported Khufu image accepted");
        }
        auto cropped = load_khufu_catalog(url + "/cropped");
        auto cropped_image = open_khufu_image(cropped, image_index);
        require(cropped_image->read(0, 2, 1, 3, 2) == image->read(0, 2, 1, 3, 2),
                "Incorrect cropped Khufu edge tiles");
        auto wrong = load_khufu_catalog(url + "/wrong");
        auto wrong_image = open_khufu_image(wrong, image_index);
        rejects([&] { wrong_image->read(0, 0, 0, 1, 1); }, "Wrong tile dimensions accepted");
        require(load_khufu_catalog(url + "/base/info").images.size() == 4, "Cannot use /info URL");
        require(load_khufu_catalog(url + "/empty").images.empty(), "Empty catalog not recognized");
        rejects([&] { load_khufu_catalog(url + "/invalid"); }, "Invalid JSON accepted");
        auto bad_levels = load_khufu_catalog(url + "/bad-levels");
        rejects([&] { open_khufu_image(bad_levels, 0); }, "Invalid levels accepted");
        rejects([&] { load_khufu_catalog(url + "/oversized"); }, "Oversized metadata accepted");
        rejects([&] { load_khufu_catalog(url + "/absent"); }, "Missing catalog accepted");
        rejects([&] { load_khufu_catalog("http://127.0.0.1:0"); }, "Network failure accepted");
        auto broken = load_khufu_catalog(url + "/broken");
        image = open_khufu_image(broken, image_index);
        rejects([&] { image->read(0, 0, 0, 1, 1); }, "Missing tile accepted");
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        status = 1;
    }
    vips_shutdown();
    return status;
}
