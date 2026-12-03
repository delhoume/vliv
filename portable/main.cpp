#include "image.hpp"
#include "http.hpp"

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
#endif
#if defined(_WIN32) || defined(__APPLE__)
#include <nfd_glfw3.h>
#endif

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <tuple>

#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif

namespace {
constexpr uint32_t tile_size = 1024;
constexpr size_t max_visible_tiles = 1000;
using TileKey = std::tuple<uint32_t, uint32_t, uint32_t>;

struct Texture {
    GLuint id = 0;
    uint32_t width = 0, height = 0;
};

struct Viewer {
    Plugins plugins;
    std::unique_ptr<Image> image;
    std::map<TileKey, Texture> textures;
    std::set<TileKey> failed_tiles;
    std::string error;
    std::string pending_path;
    std::unique_ptr<KhufuCatalog> khufu;
    size_t khufu_selected = 0;
    bool khufu_image_selected = false;
    char path[4096] = {};
    double zoom = 1, offset_x = 0, offset_y = 0;
    bool fit = false;

    ~Viewer() { clear_textures(); }
    void clear_textures() {
        for (auto& entry : textures)
            glDeleteTextures(1, &entry.second.id);
        textures.clear();
        failed_tiles.clear();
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

void draw_view(Viewer& viewer) {
    ImVec2 origin = ImGui::GetCursorScreenPos();
    ImVec2 available = ImGui::GetContentRegionAvail();
    available.x = std::max(1.0f, available.x);
    available.y = std::max(1.0f, available.y);
    ImGui::InvisibleButton("image", available, ImGuiButtonFlags_MouseButtonLeft);
    ImDrawList *draw = ImGui::GetWindowDrawList();
    ImVec2 end(origin.x + available.x, origin.y + available.y);
    draw->AddRectFilled(origin, end, IM_COL32(30, 30, 30, 255));
    if (!viewer.image)
        return;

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
    if (right <= left || bottom <= top) {
        viewer.clear_textures();
        return;
    }
    uint32_t first_x = left / tile_size, first_y = top / tile_size;
    uint32_t last_x = (right - 1) / tile_size, last_y = (bottom - 1) / tile_size;
    uint64_t count = (static_cast<uint64_t>(last_x) - first_x + 1) *
                     (static_cast<uint64_t>(last_y) - first_y + 1);
    if (count > max_visible_tiles) {
        viewer.clear_textures();
        std::string message = "Too many tiles (" + std::to_string(count) +
                              "; limit " + std::to_string(max_visible_tiles) +
                              "). Zoom in or use a pyramidal image.";
        draw->AddText(ImVec2(origin.x + 10, origin.y + 10), IM_COL32_WHITE, message.c_str());
        return;
    }
    for (auto it = viewer.textures.begin(); it != viewer.textures.end();) {
        auto [l, x, y] = it->first;
        if (l != level || x < first_x || x > last_x || y < first_y || y > last_y) {
            glDeleteTextures(1, &it->second.id);
            it = viewer.textures.erase(it);
        } else {
            ++it;
        }
    }
    int load_budget = 8;
    draw->PushClipRect(origin, end, true);
    for (uint32_t ty = first_y; ty <= last_y; ++ty) {
        for (uint32_t tx = first_x; tx <= last_x; ++tx) {
            TileKey key(level, tx, ty);
            auto it = viewer.textures.find(key);
            if (it == viewer.textures.end() && !viewer.failed_tiles.count(key) && load_budget > 0) {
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
                    if (!texture.id)
                        throw std::runtime_error("Could not allocate an OpenGL texture");
                    glBindTexture(GL_TEXTURE_2D, texture.id);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
                    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0,
                                 GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
                    GLenum gl_error = glGetError();
                    if (gl_error != GL_NO_ERROR) {
                        glDeleteTextures(1, &texture.id);
                        throw std::runtime_error("OpenGL texture upload failed: " + std::to_string(gl_error));
                    }
                    it = viewer.textures.emplace(key, texture).first;
                } catch (const std::exception& e) {
                    viewer.error = e.what();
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
    }
    draw->PopClipRect();
}

void load_plugins(Viewer& viewer, const std::filesystem::path& directory) {
    if (!std::filesystem::exists(directory))
        return;
    for (const auto& entry : std::filesystem::directory_iterator(directory)) {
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
                viewer.plugins.load(entry.path().u8string());
            } catch (const std::exception& e) {
                if (!viewer.error.empty())
                    viewer.error += "\n";
                viewer.error += e.what();
            }
        }
    }
}
}

int main(int argc, char **argv) {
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
