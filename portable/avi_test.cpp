#include "image.hpp"

#include <iostream>
#include <stdexcept>

static void require(bool value, const char *message) {
    if (!value)
        throw std::runtime_error(message);
}

int main(int argc, char **argv) {
    if (argc != 2)
        return 1;
    try {
        auto image = open_avi_image(argv[1]);
        require(image->levels().size() == 4, "Expected four AVI contact-sheet levels");
        require(image->levels()[0].width == 3200 && image->levels()[0].height == 32,
                "Incorrect AVI contact-sheet dimensions");
        auto first = image->read(0, 0, 0, 32, 16);
        auto third = image->read(0, 64, 0, 32, 16);
        require(first != third, "Different AVI frames produced identical images");
        require(first == image->read(0, 0, 0, 32, 16), "Backward frame access changed pixels");
        auto boundary = image->read(0, 31, 0, 2, 1);
        auto second = image->read(0, 32, 0, 1, 1);
        require(boundary.size() == 8 && boundary[0] == first[31 * 4] &&
                boundary[4] == second[0], "Incorrect frame boundary");
        require(image->read(3, 0, 0, 1, 1).size() == 4, "Cannot read reduced AVI level");
        auto last = image->read(0, 0, 16, 1, 1);
        auto empty = image->read(0, 32, 16, 1, 1);
        require(last[3] == 255 && empty[0] == 0 && empty[1] == 0 &&
                empty[2] == 0 && empty[3] == 255, "Incorrect partial AVI contact-sheet row");
        bool rejected = false;
        try { image->read(0, 3199, 0, 2, 1); } catch (const std::runtime_error&) { rejected = true; }
        require(rejected, "Out-of-bounds AVI region accepted");
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
    return 0;
}
