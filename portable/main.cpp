#include "image.hpp"
#include "http.hpp"
#include "tile_budget.hpp"
#include "viewer_status.hpp"
#include "overview.hpp"

#include <vips/vips.h>
#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl2.h>
#include <nfd.h>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define GLFW_EXPOSE_NATIVE_WIN32
#elif defined(__APPLE__)
#define GLFW_EXPOSE_NATIVE_COCOA
#include <mach-o/dyld.h>
#endif
#if defined(_WIN32) || defined(__APPLE__)
#include <nfd_glfw3.h>
#endif

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif

namespace {
constexpr uint32_t tile_size = 1024;
using TileKey = std::tuple<uint32_t, uint32_t, uint32_t>;
using ViewKey = std::tuple<uint32_t, uint32_t, uint32_t, uint32_t, uint32_t>;

struct Texture {
    GLuint id = 0;
    uint32_t width = 0, height = 0;
};

struct Viewer {
    Plugins plugins;
    std::unique_ptr<Image> image;
    std::map<TileKey, Texture> textures;
    std::set<TileKey> failed_tiles;
    ViewKey tile_view{};
    bool has_tile_view = false;
    bool tile_memory_failed = false;
    bool memory_check_failed = false;
    uint64_t tile_memory_budget = 0;
    TilePlan tile_plan{};
    std::unique_ptr<Overview> overview;
    GLuint overview_texture = 0;
    uint32_t overview_target_width = 0, overview_target_height = 0;
    bool overview_failed = false;
    std::chrono::steady_clock::time_point next_memory_check{};
    std::string error;
    std::string status = "No image";
    std::string pending_path;
    std::unique_ptr<KhufuCatalog> khufu;
    size_t khufu_selected = 0;
    bool khufu_image_selected = false;
    char path[4096] = {};
    double zoom = 1, offset_x = 0, offset_y = 0;
    bool fit = false;

    ~Viewer() { clear_textures(); clear_overview(); }
    void clear_overview() {
        if (overview_texture)
            glDeleteTextures(1, &overview_texture);
        overview_texture = 0;
        overview.reset();
        overview_target_width = overview_target_height = 0;
        overview_failed = false;
    }
    void clear_textures() {
        for (auto& entry : textures)
            glDeleteTextures(1, &entry.second.id);
        textures.clear();
        failed_tiles.clear();
        has_tile_view = false;
        tile_memory_failed = false;
        memory_check_failed = false;
        tile_plan = {};
        next_memory_check = {};
    }
    void open(const std::string& filename) {
        try {
            auto next = plugins.open(filename);
            if (!next) {
                std::string ext = std::filesystem::u8path(filename).extension().u8string();
                std::transform(ext.begin(), ext.end(), ext.begin(),
                               [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
                if (is_deepzoom_path(filename))
                    next = open_deepzoom_image(filename);
                else if (is_http_url(filename)) {
                    auto catalog = std::make_unique<KhufuCatalog>(load_khufu_catalog(filename));
                    khufu = std::move(catalog);
                    khufu_image_selected = false;
                    std::snprintf(path, sizeof(path), "%s", filename.c_str());
                    error.clear();
                    return;
                }
                else
                    next = ext == ".avi" ? open_avi_image(filename) : open_vips_image(filename);
            }
            clear_textures();
            clear_overview();
            image = std::move(next);
            khufu.reset();
            std::snprintf(path, sizeof(path), "%s", filename.c_str());
            fit = true;
            error.clear();
        } catch (const std::exception& e) {
            error = e.what();
        }
    }
    void open_khufu(size_t index) {
        try {
            auto next = open_khufu_image(*khufu, index);
            clear_textures();
            clear_overview();
            image = std::move(next);
            khufu_selected = index;
            khufu_image_selected = true;
            fit = true;
            error.clear();
        } catch (const std::exception& e) {
            error = e.what();
        }
    }
};

void browse_file(Viewer& viewer, GLFWwindow *window) {
    if (NFD_Init() != NFD_OKAY) {
        const char *error = NFD_GetError();
        viewer.error = std::string("Cannot initialize file selector: ") +
                       (error ? error : "unknown error");
        return;
    }
    struct DialogGuard {
        ~DialogGuard() { NFD_Quit(); }
    } guard;
    nfdopendialogu8args_t args = {};
#if defined(_WIN32) || defined(__APPLE__)
    NFD_GetNativeWindowFromGLFWWindow(window, &args.parentWindow);
#else
    (void)window;
#endif
    nfdu8char_t *path = nullptr;
    nfdresult_t result = NFD_OpenDialogU8_With(&path, &args);
    if (result == NFD_OKAY) {
        std::unique_ptr<nfdu8char_t, decltype(&NFD_FreePathU8)> selected(path, &NFD_FreePathU8);
        viewer.open(selected.get());
    } else if (result == NFD_ERROR) {
        const char *error = NFD_GetError();
        viewer.error = std::string("Cannot open file selector: ") +
                       (error ? error : "unknown error");
    }
}

void drop_callback(GLFWwindow *window, int count, const char **paths) {
    if (count)
        static_cast<Viewer *>(glfwGetWindowUserPointer(window))->pending_path = paths[0];
}

void glfw_error(int code, const char *description) {
    std::cerr << "GLFW error " << code << ": " << description << '\n';
}

uint32_t choose_level(const Image& image, double zoom) {
    const auto& levels = image.levels();
    uint32_t selected = 0;
    for (uint32_t i = 1; i < levels.size(); ++i) {
        double x = static_cast<double>(levels[i].width) / levels[0].width;
        double y = static_cast<double>(levels[i].height) / levels[0].height;
        if (std::min(x, y) < zoom)
            break;
        selected = i;
    }
    return selected;
}

void draw_overview(Viewer& viewer, ImDrawList *draw, ImVec2 origin, ImVec2 available,
                   LevelSize level_size, double scale_x, double scale_y) {
    if (viewer.image->levels().size() < 2)
        return;
    float margin = std::min(8.0f, std::min(available.x, available.y) / 4);
    GLint max_texture = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_texture);
    if (max_texture <= 0) {
        if (!viewer.overview_failed)
            viewer.error = "Cannot determine maximum overview texture size";
        viewer.overview_failed = true;
        return;
    }
    uint32_t target_width = static_cast<uint32_t>(std::max(1.0f, std::floor(std::min({
        ImGui::GetWindowWidth() * 0.25f, available.x - 2 * margin, static_cast<float>(max_texture)}))));
    uint32_t target_height = static_cast<uint32_t>(std::max(1.0f, std::floor(std::min(
        available.y - 2 * margin, static_cast<float>(max_texture)))));
    if (target_width != viewer.overview_target_width || target_height != viewer.overview_target_height) {
        viewer.clear_overview();
        viewer.overview_target_width = target_width;
        viewer.overview_target_height = target_height;
    }
    if (!viewer.overview_failed) {
        try {
            if (!viewer.overview) {
                auto overview = std::make_unique<Overview>(viewer.image->levels(), target_width, target_height);
                GLuint texture = 0;
                glGenTextures(1, &texture);
                if (!texture)
                    throw std::runtime_error("Cannot allocate overview texture");
                struct TextureGuard {
                    GLuint& id;
                    ~TextureGuard() { if (id) glDeleteTextures(1, &id); }
                } guard{texture};
                glBindTexture(GL_TEXTURE_2D, texture);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, overview->width(), overview->height(), 0,
                             GL_RGBA, GL_UNSIGNED_BYTE, overview->pixels().data());
                GLenum error = glGetError();
                if (error != GL_NO_ERROR)
                    throw std::runtime_error("Cannot upload overview texture: " + std::to_string(error));
                viewer.overview_texture = texture;
                texture = 0;
                viewer.overview = std::move(overview);
            }
            if (viewer.overview->step(*viewer.image, 2)) {
                glBindTexture(GL_TEXTURE_2D, viewer.overview_texture);
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, viewer.overview->width(),
                                viewer.overview->height(), GL_RGBA, GL_UNSIGNED_BYTE,
                                viewer.overview->pixels().data());
                GLenum error = glGetError();
                if (error != GL_NO_ERROR)
                    throw std::runtime_error("Cannot update overview texture: " + std::to_string(error));
            }
        } catch (const std::exception& e) {
            viewer.error = std::string("Overview: ") + e.what();
            viewer.overview_failed = true;
        }
    }
    if (!viewer.overview || !viewer.overview_texture)
        return;
    ImVec2 begin(origin.x + available.x - margin - viewer.overview->width(), origin.y + margin);
    ImVec2 end(begin.x + viewer.overview->width(), begin.y + viewer.overview->height());
    draw->PushClipRect(origin, ImVec2(origin.x + available.x, origin.y + available.y), true);
    draw->AddImage((ImTextureID)(intptr_t)viewer.overview_texture, begin, end);
    draw->AddRect(begin, end, IM_COL32(255, 255, 255, 220));
    auto viewport = overview_viewport(viewer.offset_x, viewer.offset_y, scale_x, scale_y,
                                      available.x, available.y, level_size);
    if (viewport.visible) {
        ImVec2 top_left(begin.x + static_cast<float>(viewport.left * viewer.overview->width()),
                        begin.y + static_cast<float>(viewport.top * viewer.overview->height()));
        ImVec2 bottom_right(begin.x + static_cast<float>(viewport.right * viewer.overview->width()),
                            begin.y + static_cast<float>(viewport.bottom * viewer.overview->height()));
        draw->AddRectFilled(top_left, bottom_right, IM_COL32(255, 50, 50, 55));
        draw->AddRect(top_left, bottom_right, IM_COL32(255, 50, 50, 255), 0, 0, 2.0f);
    }
    draw->PopClipRect();
}

void draw_view(Viewer& viewer) {
    ImVec2 origin = ImGui::GetCursorScreenPos();
    ImVec2 available = ImGui::GetContentRegionAvail();
    available.x = std::max(1.0f, available.x);
    available.y = std::max(1.0f, available.y - ImGui::GetTextLineHeightWithSpacing());
    ImGui::InvisibleButton("image", available, ImGuiButtonFlags_MouseButtonLeft);
    ImDrawList *draw = ImGui::GetWindowDrawList();
    ImVec2 end(origin.x + available.x, origin.y + available.y);
    draw->AddRectFilled(origin, end, IM_COL32(30, 30, 30, 255));
    if (!viewer.image) {
        viewer.status = "No image";
        return;
    }

    const auto& levels = viewer.image->levels();
    const auto base = levels[0];
    if (viewer.fit) {
        viewer.zoom = std::min(static_cast<double>(available.x) / base.width,
                               static_cast<double>(available.y) / base.height);
        viewer.offset_x = (available.x - base.width * viewer.zoom) / 2;
        viewer.offset_y = (available.y - base.height * viewer.zoom) / 2;
        viewer.fit = false;
    }
    ImGuiIO& io = ImGui::GetIO();
    if (ImGui::IsItemHovered() && io.MouseWheel != 0) {
        double old = viewer.zoom;
        viewer.zoom = std::clamp(old * std::pow(1.25, io.MouseWheel), 1e-9, 64.0);
        double x = io.MousePos.x - origin.x, y = io.MousePos.y - origin.y;
        viewer.offset_x = x - (x - viewer.offset_x) * viewer.zoom / old;
        viewer.offset_y = y - (y - viewer.offset_y) * viewer.zoom / old;
    }
    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
        viewer.offset_x += io.MouseDelta.x;
        viewer.offset_y += io.MouseDelta.y;
    }

    uint32_t level = choose_level(*viewer.image, viewer.zoom);
    LevelSize size = levels[level];
    double scale_x = viewer.zoom * base.width / size.width;
    double scale_y = viewer.zoom * base.height / size.height;
    auto coordinate = [](double value, uint32_t maximum) {
        return static_cast<uint32_t>(std::clamp(value, 0.0, static_cast<double>(maximum)));
    };
    uint32_t left = coordinate(std::floor(-viewer.offset_x / scale_x), size.width);
    uint32_t top = coordinate(std::floor(-viewer.offset_y / scale_y), size.height);
    uint32_t right = coordinate(std::ceil((available.x - viewer.offset_x) / scale_x), size.width);
    uint32_t bottom = coordinate(std::ceil((available.y - viewer.offset_y) / scale_y), size.height);
    viewer.status = image_status(base, size, level, levels.size(), left, top, right, bottom);
    if (right <= left || bottom <= top) {
        viewer.clear_textures();
        draw_overview(viewer, draw, origin, available, size, scale_x, scale_y);
        return;
    }
    uint32_t first_x = left / tile_size, first_y = top / tile_size;
    uint32_t last_x = (right - 1) / tile_size, last_y = (bottom - 1) / tile_size;
    ViewKey view(level, first_x, first_y, last_x, last_y);
    bool view_changed = !viewer.has_tile_view || view != viewer.tile_view;
    auto now = std::chrono::steady_clock::now();
    if (view_changed || now >= viewer.next_memory_check) {
        try {
            uint64_t resident = 0;
            for (const auto& entry : viewer.textures)
                resident += static_cast<uint64_t>(entry.second.width) * entry.second.height * 4;
            uint64_t free = available_memory();
            uint64_t total = free > UINT64_MAX - resident ? UINT64_MAX : free + resident;
            uint64_t budget = total / 2;
            if (view_changed || budget != viewer.tile_memory_budget) {
                uint64_t seed = (static_cast<uint64_t>(level) << 48) ^
                                (static_cast<uint64_t>(first_x) << 32) ^ first_y ^
                                (static_cast<uint64_t>(last_x) << 16) ^ last_y;
                auto plan = plan_tiles(size.width, size.height, tile_size,
                                       first_x, first_y, last_x, last_y, budget, seed);
                std::set<TileKey> selected;
                for (const auto& tile : plan.tiles)
                    selected.emplace(level, tile.x, tile.y);
                for (auto it = viewer.textures.begin(); it != viewer.textures.end();) {
                    if (!selected.count(it->first)) {
                        glDeleteTextures(1, &it->second.id);
                        it = viewer.textures.erase(it);
                    } else {
                        ++it;
                    }
                }
                for (auto it = viewer.failed_tiles.begin(); it != viewer.failed_tiles.end();) {
                    if (!selected.count(*it))
                        it = viewer.failed_tiles.erase(it);
                    else
                        ++it;
                }
                viewer.tile_plan = std::move(plan);
                viewer.tile_memory_budget = budget;
            }
            if (view_changed)
                viewer.tile_memory_failed = false;
            viewer.tile_view = view;
            viewer.has_tile_view = true;
            viewer.memory_check_failed = false;
            viewer.next_memory_check = now + std::chrono::seconds(2);
        } catch (const std::exception& e) {
            viewer.error = e.what();
            viewer.memory_check_failed = true;
            viewer.next_memory_check = now + std::chrono::seconds(2);
            if (view_changed) {
                viewer.clear_textures();
                viewer.next_memory_check = now + std::chrono::seconds(2);
                draw_overview(viewer, draw, origin, available, size, scale_x, scale_y);
                return;
            }
        }
    }
    int load_budget = 8;
    draw->PushClipRect(origin, end, true);
    for (const auto& position : viewer.tile_plan.tiles) {
        uint32_t tx = position.x, ty = position.y;
        TileKey key(level, tx, ty);
        auto it = viewer.textures.find(key);
        if (it == viewer.textures.end() && !viewer.failed_tiles.count(key) &&
            !viewer.tile_memory_failed && !viewer.memory_check_failed && load_budget > 0) {
            --load_budget;
            uint32_t x = tx * tile_size, y = ty * tile_size;
            uint32_t width = std::min(tile_size, size.width - x);
            uint32_t height = std::min(tile_size, size.height - y);
            try {
                auto pixels = viewer.image->read(level, x, y, width, height);
                Texture texture;
                texture.width = width;
                texture.height = height;
                glGenTextures(1, &texture.id);
                if (!texture.id) {
                    if (glGetError() == GL_OUT_OF_MEMORY)
                        viewer.tile_memory_failed = true;
                    throw std::runtime_error("Could not allocate an OpenGL texture");
                }
                struct TextureGuard {
                    GLuint& id;
                    ~TextureGuard() { if (id) glDeleteTextures(1, &id); }
                } guard{texture.id};
                glBindTexture(GL_TEXTURE_2D, texture.id);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0,
                             GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
                GLenum gl_error = glGetError();
                if (gl_error != GL_NO_ERROR) {
                    if (gl_error == GL_OUT_OF_MEMORY)
                        viewer.tile_memory_failed = true;
                    throw std::runtime_error("OpenGL texture upload failed: " + std::to_string(gl_error));
                }
                it = viewer.textures.emplace(key, texture).first;
                texture.id = 0;
            } catch (const std::bad_alloc&) {
                viewer.error = "Not enough memory to load more tiles";
                viewer.tile_memory_failed = true;
                load_budget = 0;
            } catch (const std::exception& e) {
                viewer.error = e.what();
                if (!viewer.tile_memory_failed)
                    viewer.failed_tiles.insert(key);
                load_budget = 0;
            }
        }
        if (it != viewer.textures.end()) {
            float x = static_cast<float>(origin.x + viewer.offset_x + tx * tile_size * scale_x);
            float y = static_cast<float>(origin.y + viewer.offset_y + ty * tile_size * scale_y);
            draw->AddImage((ImTextureID)(intptr_t)it->second.id, ImVec2(x, y),
                           ImVec2(static_cast<float>(x + it->second.width * scale_x),
                                  static_cast<float>(y + it->second.height * scale_y)));
        }
    }
    draw->PopClipRect();
    if (viewer.tile_plan.tiles.size() < viewer.tile_plan.visible ||
        viewer.tile_memory_failed || viewer.memory_check_failed) {
        std::string message = "Showing " + std::to_string(viewer.textures.size()) + " of " +
                              std::to_string(viewer.tile_plan.visible) +
                              " visible tiles (memory limited). Zoom in or use a pyramidal image.";
        draw->AddText(ImVec2(origin.x + 10, origin.y + 10), IM_COL32_WHITE, message.c_str());
    }
    draw_overview(viewer, draw, origin, available, size, scale_x, scale_y);
}

void load_plugins(Viewer& viewer, const std::filesystem::path& directory) {
    for (const auto& error : viewer.plugins.load_directory(directory.u8string())) {
        if (!viewer.error.empty())
            viewer.error += "\n";
        viewer.error += error;
    }
}
}

int main(int argc, char **argv) {
    if (!g_setenv("MAGICK_DISK_LIMIT", "0", TRUE)) {
        std::cerr << "Cannot disable ImageMagick's disk cache\n";
        return 1;
    }
#ifdef VLIV_MACOS_BUNDLE
    uint32_t executable_size = 0;
    _NSGetExecutablePath(nullptr, &executable_size);
    std::vector<char> executable(executable_size);
    if (_NSGetExecutablePath(executable.data(), &executable_size) != 0) {
        std::cerr << "Cannot locate the executable\n";
        return 1;
    }
    std::error_code path_error;
    auto binary_path = std::filesystem::canonical(executable.data(), path_error);
    if (path_error) {
        std::cerr << "Cannot resolve the executable path: " << path_error.message() << '\n';
        return 1;
    }
    auto contents = binary_path.parent_path().parent_path();
    if (setenv("VIPSHOME", contents.string().c_str(), 1) != 0) {
        std::cerr << "Cannot set the bundled libvips module path\n";
        return 1;
    }
    if (std::filesystem::is_directory(contents / "lib" / "magick-coders") &&
        setenv("MAGICK_CODER_MODULE_PATH", (contents / "lib" / "magick-coders").string().c_str(), 1) != 0) {
        std::cerr << "Cannot set the bundled ImageMagick coder path\n";
        return 1;
    }
    if (std::filesystem::is_directory(contents / "etc" / "ImageMagick-7") &&
        setenv("MAGICK_CONFIGURE_PATH", (contents / "etc" / "ImageMagick-7").string().c_str(), 1) != 0) {
        std::cerr << "Cannot set the bundled ImageMagick configuration path\n";
        return 1;
    }
#endif
    if (VIPS_INIT(argv[0])) {
        std::cerr << "libvips initialization failed: " << vips_error_buffer() << '\n';
        return 1;
    }
    vips_cache_set_max_mem(64 * 1024 * 1024);
    glfwSetErrorCallback(glfw_error);
    if (!glfwInit()) {
        vips_shutdown();
        return 1;
    }
    GLFWwindow *window = glfwCreateWindow(1200, 800, "vliv portable", nullptr, nullptr);
    if (!window) {
        glfwTerminate();
        vips_shutdown();
        return 1;
    }
    glfwMakeContextCurrent(window);
    glfwSwapInterval(1);
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::StyleColorsDark();
    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL2_Init();
    {
        Viewer viewer;
        glfwSetWindowUserPointer(window, &viewer);
        glfwSetDropCallback(window, drop_callback);
        try {
            load_plugins(viewer, std::filesystem::current_path() / "plugins");
            std::string plugin_errors = viewer.error;
            if (argc > 1) {
                viewer.open(argv[1]);
                if (!plugin_errors.empty()) {
                    if (!viewer.error.empty())
                        plugin_errors += "\n" + viewer.error;
                    viewer.error = plugin_errors;
                }
            }
        } catch (const std::exception& e) {
            viewer.error = e.what();
        }
        while (!glfwWindowShouldClose(window)) {
            glfwPollEvents();
            if (!viewer.pending_path.empty()) {
                viewer.open(viewer.pending_path);
                viewer.pending_path.clear();
            }
            ImGui_ImplOpenGL2_NewFrame();
            ImGui_ImplGlfw_NewFrame();
            ImGui::NewFrame();
            ImGuiViewport *viewport = ImGui::GetMainViewport();
            ImGui::SetNextWindowPos(viewport->WorkPos);
            ImGui::SetNextWindowSize(viewport->WorkSize);
            ImGui::Begin("Viewer", nullptr, ImGuiWindowFlags_NoDecoration |
                         ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
            ImGui::SetNextItemWidth(-160);
            bool enter = ImGui::InputText("##path", viewer.path, sizeof(viewer.path),
                                          ImGuiInputTextFlags_EnterReturnsTrue);
            ImGui::SameLine();
            if (ImGui::Button("Open"))
                browse_file(viewer, window);
            if (enter)
                viewer.open(viewer.path);
            ImGui::SameLine();
            if (ImGui::Button("Fit"))
                viewer.fit = true;
            if (viewer.khufu) {
                if (viewer.khufu->images.empty()) {
                    ImGui::TextUnformatted("Khufu server has no images.");
                } else {
                    const char *selected = viewer.khufu_image_selected
                        ? viewer.khufu->images[viewer.khufu_selected].id.c_str()
                        : "Select an image";
                    if (ImGui::BeginCombo("Khufu image", selected)) {
                        for (size_t i = 0; i < viewer.khufu->images.size(); ++i) {
                            const auto& info = viewer.khufu->images[i];
                            ImGui::PushID(static_cast<int>(i));
                            std::string label = info.id + (info.error.empty() ? "" : " (invalid metadata)");
                            if (ImGui::Selectable(label.c_str(),
                                                  viewer.khufu_image_selected && viewer.khufu_selected == i))
                                viewer.open_khufu(i);
                            ImGui::PopID();
                        }
                        ImGui::EndCombo();
                    }
                }
            }
            if (!viewer.error.empty()) {
                ImGui::TextWrapped("Error: %s", viewer.error.c_str());
                ImGui::SameLine();
                if (ImGui::SmallButton("Dismiss"))
                    viewer.error.clear();
            }
            draw_view(viewer);
            ImGui::TextUnformatted(viewer.status.c_str());
            ImGui::End();
            ImGui::Render();
            int width, height;
            glfwGetFramebufferSize(window, &width, &height);
            glViewport(0, 0, width, height);
            glClearColor(0, 0, 0, 1);
            glClear(GL_COLOR_BUFFER_BIT);
            ImGui_ImplOpenGL2_RenderDrawData(ImGui::GetDrawData());
            glfwSwapBuffers(window);
        }
    }
    ImGui_ImplOpenGL2_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(window);
    glfwTerminate();
    vips_shutdown();
    return 0;
}
