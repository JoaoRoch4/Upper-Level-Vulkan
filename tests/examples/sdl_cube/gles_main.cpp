// A rock cube in a Wayland window made by SDL3 alone, drawn in GLES by the vkg.
#include "../qml_cube/shaders.hpp"
#include "stone.hpp"
#include "window.hpp"

#include <owl/sdl/gles.h>
#include <vkg/vkg.hpp>
#include <vkl/build.hpp>

#include <GLES3/gl32.h>

#include <atomic>
#include <bit>
#include <filesystem>
#include <format>
#include <functional>
#include <utility>
#include <vector>

namespace
{
    using owl::sdl::Picture;
    using Pipeline = vkg::pipeline<vkg::kind::graphics>;

    struct Rock
    {
        vkg::Texture color;
        vkg::Texture normal;
        vkg::Texture arm;
    };

    struct Stage
    {
        Pipeline room;
        Pipeline cube;
        Pipeline lamp;
        Rock     rock;
    };

    std::atomic<unsigned> driver_errors{ 0 };

    // The driver's own messages; it may call from another thread. Release never asks for them
    [[maybe_unused]] void GL_APIENTRY on_message(GLenum, GLenum type, GLuint, GLenum, GLsizei, const GLchar* text, const void*)
    {
        if (type != GL_DEBUG_TYPE_ERROR) return;
        driver_errors.fetch_add(1);
        vkl::println("GLES: {}", text);
    }

    [[nodiscard]] auto make_pipeline(const std::string& name, vkg::DrawState state) -> vkg::Result<Pipeline>
    {
        const std::filesystem::path folder{ VKL_CUBE_GLES };
        auto vertex = vkg::shader<vkg::Stage::vertex>::load(folder / (name + ".vert.glsl.gles"));
        if (!vertex) return std::unexpected{ std::move(vertex.error()) };
        auto fragment = vkg::shader<vkg::Stage::fragment>::load(folder / (name + ".frag.glsl.gles"));
        if (!fragment) return std::unexpected{ std::move(fragment.error()) };
        return Pipeline::create({ .vertex = std::move(*vertex), .fragment = std::move(*fragment), .state = state, .name = name });
    }

    [[nodiscard]] auto texture(const Pyramid& pyramid) -> vkg::Result<vkg::Texture>
    {
        std::vector<vkg::Level> levels;
        levels.reserve(pyramid.size());
        for (const Picture& picture : pyramid)
            levels.push_back({ .width  = static_cast<std::uint32_t>(picture.size.width),
                               .height = static_cast<std::uint32_t>(picture.size.height),
                               .bytes  = std::as_bytes(std::span{ picture.texels }) });
        return vkg::Texture::create({ .width = levels.front().width, .height = levels.front().height, .levels = levels });
    }

    [[nodiscard]] auto make_rock() -> vkg::Result<Rock>
    {
        const auto stone = Stone::load();
        if (!stone) return std::unexpected{ vkg::Error{ .kind = vkg::ErrorKind::Io, .message = stone.error() } };
        auto color = texture(stone->color);
        if (!color) return std::unexpected{ std::move(color.error()) };
        auto normal = texture(stone->normal);
        if (!normal) return std::unexpected{ std::move(normal.error()) };
        auto arm = texture(stone->arm);
        if (!arm) return std::unexpected{ std::move(arm.error()) };
        return Rock{ .color = std::move(*color), .normal = std::move(*normal), .arm = std::move(*arm) };
    }

    [[nodiscard]] auto make_stage() -> vkg::Result<Stage>
    {
        auto room = make_pipeline("room", { .blend = true });
        if (!room) return std::unexpected{ std::move(room.error()) };
        auto cube = make_pipeline("cube", { .cull = vkg::Cull::back, .blend = true });
        if (!cube) return std::unexpected{ std::move(cube.error()) };
        auto lamp = make_pipeline("lamp", { .blend = true });
        if (!lamp) return std::unexpected{ std::move(lamp.error()) };
        auto rock = make_rock();
        if (!rock) return std::unexpected{ std::move(rock.error()) };
        return Stage{ .room = std::move(*room), .cube = std::move(*cube), .lamp = std::move(*lamp), .rock = std::move(*rock) };
    }

    class GlesPainter
    {
    public:
        static constexpr std::string_view api = "OpenGL ES";
        static constexpr owl::sdl::Gles   graphics{ .samples = 4, .debug = vkl::build::debug };

        GlesPainter(owl::sdl::GlesContext context, Stage stage) noexcept
            : context_{ std::move(context) }
            , stage_{ std::move(stage) }
        {
        }

        [[nodiscard]] static auto start(owl::sdl::Window& window) -> std::expected<std::unique_ptr<GlesPainter>, std::string>
        {
            if (const std::string why = translate_shaders(); !why.empty()) return std::unexpected{ why };
            auto context = owl::sdl::GlesContext::create(window);
            if (!context) return std::unexpected{ context.error().text() };
            if (const auto paced = context->swap_interval(1); !paced) return std::unexpected{ paced.error().text() };
            if (const auto ready = vkg::init(&owl::sdl::GlesContext::proc); !ready) return std::unexpected{ ready.error().report() };
            if constexpr (vkl::build::debug)
            {
                glEnable(GL_DEBUG_OUTPUT);
                glDebugMessageCallback(&on_message, nullptr);
            }
            auto stage = make_stage();
            if (!stage) return std::unexpected{ stage.error().report() };
            return std::make_unique<GlesPainter>(std::move(*context), std::move(*stage));
        }

        // GLES's own function: GLubyte is an unsigned char, the text is ASCII
        [[nodiscard]] auto driver() const -> std::string { return std::bit_cast<const char*>(glGetString(GL_VERSION)); }

        [[nodiscard]] auto draw(owl::sdl::Size size, const Pose& pose) -> Outcome
        {
            if (const auto painted = paint(size, pose); !painted) return painted;
            return context_.swap().transform_error(&owl::sdl::Error::text);
        }

        [[nodiscard]] auto capture(owl::sdl::Size size, const Pose& pose) -> std::expected<Picture, std::string>
        {
            if (const auto painted = paint(size, pose); !painted) return std::unexpected{ painted.error() };
            const auto width  = static_cast<std::size_t>(size.width);
            const auto height = static_cast<std::size_t>(size.height);
            Picture    upside_down{ .size = size, .texels = std::vector<Picture::Texel>(width * height) };
            glReadPixels(0, 0, size.width, size.height, GL_RGBA, GL_UNSIGNED_BYTE, upside_down.texels.data());
            if (const GLenum error = glGetError(); error != GL_NO_ERROR) return std::unexpected{ std::format("glReadPixels: {:#x}", error) };

            Picture picture{ .size = size, .texels = {} };
            picture.texels.reserve(width * height);
            for (std::size_t row = height; row-- > 0;)   // GL's first row is the bottom one
            {
                const auto line = std::span{ upside_down.texels }.subspan(row * width, width);
                picture.texels.insert(picture.texels.end(), line.begin(), line.end());
            }
            return picture;
        }

        [[nodiscard]] static auto complaints() -> unsigned { return driver_errors.load(); }

    private:
        [[nodiscard]] auto paint(owl::sdl::Size size, const Pose& pose) const -> Outcome
        {
            const Scene scene = compose(size, pose);
            glViewport(0, 0, size.width, size.height);
            glClearColor(background, background, background, 1.0F);
            glClear(GL_COLOR_BUFFER_BIT);
            return put(size, stage_.room, 6, scene.room)
                .and_then([&] { return put(size, stage_.lamp, 6, scene.glow_under); })
                .and_then([&] { return put(size, stage_.cube, 36, scene.cube, &stage_.rock); })
                .and_then([&] { return put(size, stage_.lamp, 6, scene.glow_over); })
                .transform_error(&vkg::Error::report);
        }

        template <typename Push>
        [[nodiscard]] static auto put(owl::sdl::Size size, const Pipeline& pipeline, std::uint32_t vertices, const Push& push,
                                      const Rock* rock = nullptr) -> vkg::Result<void>
        {
            auto bound = vkg::use(pipeline);
            if (rock != nullptr) bound.bind("color_map", rock->color).bind("normal_map", rock->normal).bind("arm_map", rock->arm);
            return bound.push(push).viewport(static_cast<std::uint32_t>(size.width), static_cast<std::uint32_t>(size.height)).draw(vertices);
        }

        owl::sdl::GlesContext context_;   // first: the stage's objects die while it is current
        Stage                 stage_;
    };
}

auto main(int argc, char** argv) -> int
{
    return cube::run<GlesPainter>({ argv, static_cast<std::size_t>(argc) });
}
