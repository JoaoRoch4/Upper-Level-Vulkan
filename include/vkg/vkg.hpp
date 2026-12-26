#pragma once
#include <GLES3/gl32.h>   // types and enums only: every function is loaded through vkg::init
#include <owl/attributes.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

/**
 * vkg: the vkpipe way of working on OpenGL ES 3.2, for the Android player
 * (which draws through Qt Quick's GLES, never Vulkan). Same shader source
 * as the PC: vkc translates it at build time (BuildDesc::gles), vkg loads
 * the .gles text on the phone.
 *
 *   vkg::init(getProcAddress);                          // once, on the GL thread
 *   auto cs   = vkg::shader<vkg::Stage::compute>::load("blur.comp.glsl.gles");
 *   auto pipe = vkg::pipeline<vkg::kind::compute>::create({ .shader = *cs });
 *   vkg::use(*pipe).bind("values", buffer).dispatch(16);
 *
 * Inside Qt Quick, vkg runs in a QSGRenderNode, on the render thread, in Qt's
 * context: it never creates a context, it gets Qt's loader, and the node's
 * changedStates() reports what vkg touches (end of this file).
 *
 * Plain C++ RAII, move-only types, no reference counting: GL deletes an
 * object only after the commands using it are done, so nothing here has to
 * wait for the GPU the way vkl does.
 */
namespace vkg
{
    // ───────────── errors ─────────────

    enum class ErrorKind : std::uint8_t
    {
        Missing,     ///< A GL function or extension isn't there
        Compile,     ///< glCompileShader failed: the log says why
        Link,        ///< glLinkProgram failed, or the GL layout disagrees with the reflection
        WrongType,   ///< Bad name, wrong kind of resource, missing binding...
        Io,
        Limit,       ///< Beyond what this GL implementation allows
    };

    [[nodiscard]] constexpr auto to_string(ErrorKind kind) noexcept -> std::string_view
    {
        switch (kind)
        {
            case ErrorKind::Missing:   return "missing";
            case ErrorKind::Compile:   return "compile error";
            case ErrorKind::Link:      return "link error";
            case ErrorKind::WrongType: return "wrong type";
            case ErrorKind::Io:        return "file error";
            case ErrorKind::Limit:     return "over a GL limit";
        }
        std::unreachable();
    }

    struct Error
    {
        ErrorKind   kind;
        std::string message;
        std::string file{};     ///< Shader or file involved
        std::string output{};   ///< The driver's log

        [[nodiscard]] auto report() const -> std::string;
    };

    template <typename T>
    using Result = std::expected<T, Error>;

    // ───────────── GL functions ─────────────

    using Proc    = void (*)();
    using GetProc = Proc (*)(const char* name);   ///< eglGetProcAddress; Qt: QOpenGLContext::getProcAddress

    /**
     * Loads every GL function vkg calls, through the context's own loader.
     * Call once, with a GLES 3.2 context current (Qt: in the render node).
     * A missing function is an error naming it. Safe to call again and from
     * any thread, even while another one is using vkg (glesk's worker beside
     * Qt's render thread): the functions in use are never overwritten.
     */
    [[nodiscard]] auto init(GetProc get_proc) -> Result<void>;
    [[nodiscard]] auto ready() noexcept -> bool;

    /** GL_TEXTURE_EXTERNAL_OES, from gl2ext.h (kept here so this header needs only gl32.h). */
    inline constexpr GLenum texture_external = 0x8D65;

    // ───────────── objects ─────────────

    enum class Usage : std::uint8_t
    {
        storage,    ///< SSBO: compute and fragment shaders read and write it
        uniform,    ///< UBO
        readback,   ///< Written by the GPU, read by the CPU
    };

    /** A GL buffer: deleted with this object (GL keeps it alive for commands already issued). */
    class Buffer
    {
    public:
        struct Desc
        {
            std::size_t                size;
            Usage                      usage = Usage::storage;
            std::span<const std::byte> data{};   ///< Initial contents (size bytes), or zeros
        };

        [[nodiscard]] static auto create(const Desc& desc) -> Result<Buffer>;
        ~Buffer();
        Buffer(Buffer&& other) noexcept;
        auto operator=(Buffer&& other) noexcept -> Buffer&;
        Buffer(const Buffer&)                    = delete;
        auto operator=(const Buffer&) -> Buffer& = delete;

        void update(std::span<const std::byte> bytes, std::size_t offset = 0) const;
        /** Reads it back now: the CPU waits for the GPU. Tests and tools; frames use vkg::Readback. */
        [[nodiscard]] auto read() const -> std::vector<std::byte>;

        [[nodiscard]] auto id() const noexcept -> GLuint { return id_; }
        [[nodiscard]] auto size() const noexcept -> std::size_t { return size_; }

    private:
        Buffer(GLuint id, std::size_t size) noexcept : id_{ id }, size_{ size } {}
        GLuint      id_;
        std::size_t size_;
    };

    /** A texture's storage format on the GPU. */
    enum class Format : std::uint8_t
    {
        rgba8,      ///< 4 bytes a pixel
        astc_4x4,   ///< GL_COMPRESSED_RGBA_ASTC_4x4: 16 bytes per 4x4 block, 8 bits a pixel (GLES 3.2, KHR_texture_compression_astc_ldr)
        astc_8x8,   ///< GL_COMPRESSED_RGBA_ASTC_8x8: the same 16 bytes for 64 pixels, 2 bits each (the user, 2026-12-26: "Usa 8x8")
        rgba16f,    ///< Half floats, 8 bytes a pixel: light brighter than white, as an EXR's (the user, 2026-12-26: "é para usar EXR")
        depth24,    ///< How far, drawn by a Target and never sent: a sampler2DShadow compares with it, smoothly
    };
    /** How many Formats there are: the last one's place, and one. */
    inline constexpr std::size_t format_count = static_cast<std::size_t>(Format::depth24) + 1;

    /** The pixels a block of format covers along each side; 1, no blocks. */
    [[nodiscard]] constexpr auto block_side(Format format) noexcept -> std::uint32_t
    {
        switch (format)
        {
            case Format::rgba8:
            case Format::rgba16f:
            case Format::depth24:  return 1;
            case Format::astc_4x4: return 4;
            case Format::astc_8x8: return 8;
        }
        std::unreachable();
    }

    [[nodiscard]] constexpr auto to_string(Format format) noexcept -> std::string_view
    {
        switch (format)
        {
            case Format::rgba8:    return "RGBA8";
            case Format::astc_4x4: return "ASTC 4x4";
            case Format::astc_8x8: return "ASTC 8x8";
            case Format::rgba16f:  return "RGBA16F";
            case Format::depth24:  return "depth 24";
        }
        std::unreachable();
    }

    /** The bytes one mip level of format takes at width x height. */
    [[nodiscard]] constexpr auto level_bytes(Format format, std::uint32_t width, std::uint32_t height) noexcept -> std::size_t
    {
        const std::uint32_t side = block_side(format);
        if (side == 1) return std::size_t{ width } * height * (format == Format::rgba16f ? 8 : 4);
        return std::size_t{ (width + side - 1) / side } * ((height + side - 1) / side) * 16;   // partial blocks are whole blocks
    }
    static_assert(level_bytes(Format::rgba8, 8, 8) == 256);
    static_assert(level_bytes(Format::rgba16f, 8, 8) == 512);
    static_assert(level_bytes(Format::astc_4x4, 8, 8) == 64);
    static_assert(level_bytes(Format::astc_4x4, 1, 1) == 16);   // a 1x1 level is still a whole block
    static_assert(level_bytes(Format::astc_4x4, 333, 77) == 84 * 20 * 16);
    static_assert(level_bytes(Format::astc_8x8, 8, 8) == 16);
    static_assert(level_bytes(Format::astc_8x8, 333, 77) == 42 * 10 * 16);

    /** The size of the level after one of `side` pixels: half, rounded down, at least 1 (GL's rule). */
    [[nodiscard]] constexpr auto next_level(std::uint32_t side) noexcept -> std::uint32_t { return side > 1 ? side / 2 : 1; }
    static_assert(next_level(8) == 4 && next_level(333) == 166 && next_level(1) == 1);

    /** One mip level: levels[0] is the largest, each next one next_level() of it. */
    struct Level
    {
        std::uint32_t              width;
        std::uint32_t              height;
        std::span<const std::byte> bytes;   ///< level_bytes(format, width, height), first row at the bottom (GL's order)
    };

    /**
     * Whether this GL samples format (rgba8, rgba16f and depth24: always; the ASTC ones: with
     * GL_KHR_texture_compression_astc_ldr). GL thread, after init(); read once.
     */
    [[nodiscard]] auto supports(Format format) -> bool;

    /**
     * A 2D texture, or an external one (the MediaCodec frame on Android,
     * GL_TEXTURE_EXTERNAL_OES) adopted by id: vkg samples it, its owner
     * (SurfaceTexture, the decoder) deletes it.
     */
    class Texture
    {
    public:
        struct Desc
        {
            std::uint32_t              width;
            std::uint32_t              height;
            Format                     format = Format::rgba8;
            std::span<const std::byte> pixels{};   ///< width * height * 4 bytes, first row at the bottom (GL's order)
            /**
             * The mip levels, in place of width, height and pixels when not
             * empty: sampled with trilinear filtering. Checked before any GL
             * call (sizes, byte counts, the format's support).
             */
            std::span<const Level>     levels{};
            bool                       repeats = false;   ///< Past its edges, it again; else its last texels
        };

        [[nodiscard]] static auto create(const Desc& desc) -> Result<Texture>;
        /**
         * A KTX2 file with all its levels: UASTC or ETC1S is transcoded to
         * ASTC 4x4 where supports(astc_4x4), else RGBA8; an RGBA8, ASTC 4x4
         * or ASTC 8x8 file is sent as it is, and an ASTC one decoded to RGBA8
         * where this GL samples none. Rows from the top, as the file has them: the
         * picture shows upright, as the same file does on Vulkan. Needs
         * VKL_KTX (else an error saying so).
         */
        [[nodiscard]] static auto from_ktx2(std::span<const std::byte> file, bool repeats = false) -> Result<Texture>;
        /** Not owned; linear filtering and clamping are set on it (the only ones external textures allow). */
        [[nodiscard]] static auto adopt_external(GLuint id, std::uint32_t width, std::uint32_t height) -> Texture;
        ~Texture();
        Texture(Texture&& other) noexcept;
        auto operator=(Texture&& other) noexcept -> Texture&;
        Texture(const Texture&)                    = delete;
        auto operator=(const Texture&) -> Texture& = delete;

        [[nodiscard]] auto id() const noexcept -> GLuint { return id_; }
        [[nodiscard]] auto target() const noexcept -> GLenum { return external_ ? texture_external : GL_TEXTURE_2D; }
        [[nodiscard]] auto external() const noexcept -> bool { return external_; }
        [[nodiscard]] auto width() const noexcept -> std::uint32_t { return width_; }
        [[nodiscard]] auto height() const noexcept -> std::uint32_t { return height_; }
        [[nodiscard]] auto format() const noexcept -> Format { return format_; }
        /** Its mip levels (1 for a plain texture). */
        [[nodiscard]] auto levels() const noexcept -> std::uint32_t { return levels_; }

    private:
        Texture(GLuint id, std::uint32_t width, std::uint32_t height, bool external, bool owned, std::uint32_t levels = 1, Format format = Format::rgba8) noexcept
            : id_{ id }, width_{ width }, height_{ height }, levels_{ levels }, format_{ format }, external_{ external }, owned_{ owned } {}
        GLuint        id_;
        std::uint32_t width_;
        std::uint32_t height_;
        std::uint32_t levels_;   ///< Mip levels in the storage (1 without a pyramid)
        Format        format_;
        bool          external_;
        bool          owned_;
    };

    /** A framebuffer drawing into a texture (offscreen: thumbnails, previews, reduction); into a depth24 one, only how far. */
    class Target
    {
    public:
        [[nodiscard]] static auto create(const Texture& picture) -> Result<Target>;
        ~Target();
        Target(Target&& other) noexcept;
        auto operator=(Target&& other) noexcept -> Target&;
        Target(const Target&)                    = delete;
        auto operator=(const Target&) -> Target& = delete;

        [[nodiscard]] auto id() const noexcept -> GLuint { return fbo_; }
        [[nodiscard]] auto width() const noexcept -> std::uint32_t { return width_; }
        [[nodiscard]] auto height() const noexcept -> std::uint32_t { return height_; }

    private:
        Target(GLuint fbo, std::uint32_t width, std::uint32_t height) noexcept : fbo_{ fbo }, width_{ width }, height_{ height } {}
        GLuint        fbo_;
        std::uint32_t width_;
        std::uint32_t height_;
    };

    /**
     * Pixels back to the CPU without stalling: glReadPixels into a PBO plus
     * a fence now, map it a frame later when ready() says so. On Adreno
     * (tile-based) a synchronous glReadPixels forces the whole tile resolve
     * and waits for it; this lets the GPU keep going.
     */
    class Readback
    {
    public:
        /** Starts reading 'width' x 'height' RGBA8 pixels at (x, y) of the target. */
        [[nodiscard]] static auto start(const Target& from, std::uint32_t x, std::uint32_t y, std::uint32_t width, std::uint32_t height)
            -> Result<Readback>;
        ~Readback();
        Readback(Readback&& other) noexcept;
        auto operator=(Readback&& other) noexcept -> Readback&;
        Readback(const Readback&)                    = delete;
        auto operator=(const Readback&) -> Readback& = delete;

        /** The GPU has written the pixels (fence signaled); never waits. */
        [[nodiscard]] auto ready() const -> bool;
        /** The pixels, rows bottom-up (GL's order); waits if not ready yet. */
        [[nodiscard]] auto pixels() const -> std::vector<std::byte>;

    private:
        Readback(GLuint pbo, GLsync fence, std::size_t bytes) noexcept : pbo_{ pbo }, fence_{ fence }, bytes_{ bytes } {}
        GLuint      pbo_;
        GLsync      fence_;
        std::size_t bytes_;
    };

    // ───────────── shaders: the .gles text vkc writes, with its reflection header ─────────────

    enum class Stage : std::uint8_t
    {
        vertex,
        fragment,
        compute,
    };

    enum class Kind : std::uint8_t
    {
        storage_buffer,
        uniform_buffer,
        texture,         ///< sampler2D
        external,        ///< samplerExternalOES (marked // vkg:external in the source)
        storage_image,
    };

    struct Binding
    {
        std::string name;
        std::string block;   ///< Block type name; binding by it works too ("-" in the file = none)
        Kind        kind;
        GLuint      gl;      ///< The GL binding / texture unit vkc assigned (set * 8 + binding)

        [[nodiscard]] auto named(std::string_view n) const noexcept -> bool { return n == name || n == block; }
    };

    struct PushMember
    {
        std::string   name;
        std::uint32_t offset;   ///< As in SPIR-V; checked against GL's std140 at link
        std::uint32_t size;
    };

    struct Push
    {
        std::string             block;
        GLuint                  gl;
        std::uint32_t           size;
        std::vector<PushMember> members;
    };

    struct Reflection
    {
        Stage                        stage;
        std::array<std::uint32_t, 3> local_size{};
        std::vector<Binding>         bindings;
        std::optional<Push>          push;
    };

    /** The "// vkg ..." header of a .gles text. */
    [[nodiscard]] auto parse(std::string_view text) -> Result<Reflection>;

    namespace detail
    {
        struct ShaderData
        {
            std::string source;   ///< The .gles text from its #version on, as the driver wants it
            Reflection  reflection;
            std::string label;    ///< File name, for errors
        };
        [[nodiscard]] auto make_shader(Stage expected, std::string text, std::string label) -> Result<std::shared_ptr<const ShaderData>>;
        [[nodiscard]] auto read_file(const std::filesystem::path& path) -> Result<std::string>;
    }

    /** A translated shader whose stage is part of its type, like vkshd::shader. Cheap to copy. */
    template <Stage S>
    class shader
    {
    public:
        static constexpr Stage stage = S;

        [[nodiscard]] static auto load(const std::filesystem::path& gles) -> Result<shader>
        {
            auto text = detail::read_file(gles);
            if (!text) return std::unexpected{ std::move(text.error()) };
            return from_text(std::move(*text), gles.filename().string());
        }

        /** From memory: a Qt resource (qrc), an asset, a string compiled into the app. */
        [[nodiscard]] static auto from_text(std::string text, std::string label) -> Result<shader>
        {
            auto data = detail::make_shader(S, std::move(text), std::move(label));
            if (!data) return std::unexpected{ std::move(data.error()) };
            return shader{ std::move(*data) };
        }

        [[nodiscard]] auto reflection() const noexcept -> const Reflection& { return data_->reflection; }
        [[nodiscard]] auto bindings() const noexcept -> std::span<const Binding> { return data_->reflection.bindings; }
        [[nodiscard]] auto data() const noexcept OWL_LIFETIMEBOUND -> const std::shared_ptr<const detail::ShaderData>& { return data_; }

    private:
        explicit shader(std::shared_ptr<const detail::ShaderData> data) : data_{ std::move(data) } {}
        std::shared_ptr<const detail::ShaderData> data_;
    };

    // ───────────── pipelines ─────────────

    enum class kind : std::uint8_t
    {
        compute,
        graphics,
    };

    enum class Cull : std::uint8_t
    {
        none,
        back,
        front,
    };

    /** The same choices as vkshd::DrawState, set at draw time. */
    struct DrawState
    {
        GLenum mode        = GL_TRIANGLES;
        Cull   cull        = Cull::none;
        bool   blend       = false;   ///< Premultiplied alpha (Qt Quick's scene graph is premultiplied)
        bool   depth_test  = false;
        bool   depth_write = false;
    };

    struct ComputeDesc
    {
        vkg::shader<Stage::compute> shader;   // qualified: an unqualified 'shader' here would change meaning
        std::string                 name = "compute";
    };

    struct GraphicsDesc
    {
        vkg::shader<Stage::vertex>   vertex;
        vkg::shader<Stage::fragment> fragment;
        DrawState               state{};
        std::string             name = "graphics";
    };

    template <kind K>
    using desc_for = std::conditional_t<K == kind::compute, ComputeDesc, GraphicsDesc>;

    namespace detail
    {
        /** What a linked program needs at use time: bindings of all stages, the push UBO, the empty VAO. */
        struct ProgramData
        {
            GLuint               program = 0;
            GLuint               vao     = 0;   // graphics: vertices come from the shader (gl_VertexID)
            GLuint               push    = 0;   // UBO holding the push constants
            bool                 compute = false;
            std::vector<Binding> bindings;
            std::optional<Push>  push_layout;
            DrawState            state{};
            std::string          name;
            ~ProgramData();
        };
        [[nodiscard]] auto link(std::span<const std::shared_ptr<const ShaderData>> stages, const DrawState& state, std::string name)
            -> Result<std::unique_ptr<ProgramData>>;
        [[nodiscard]] inline auto link(const ComputeDesc& desc) -> Result<std::unique_ptr<ProgramData>>
        {
            const std::array stages{ desc.shader.data() };
            return link(stages, {}, desc.name);
        }
        [[nodiscard]] inline auto link(const GraphicsDesc& desc) -> Result<std::unique_ptr<ProgramData>>
        {
            const std::array stages{ desc.vertex.data(), desc.fragment.data() };
            return link(stages, desc.state, desc.name);
        }
    }

    /** A linked GL program from translated shaders: compiled, linked and checked against the reflection. */
    template <kind K>
    class pipeline
    {
    public:
        using Desc = desc_for<K>;

        [[nodiscard]] static auto create(const Desc& desc) -> Result<pipeline>
        {
            auto linked = detail::link(desc);
            if (!linked) return std::unexpected{ std::move(linked.error()) };
            return pipeline{ std::move(*linked) };
        }

        [[nodiscard]] auto data() const noexcept OWL_LIFETIMEBOUND -> const detail::ProgramData& { return *program_; }

    private:
        explicit pipeline(std::unique_ptr<detail::ProgramData> program) : program_{ std::move(program) } {}
        std::unique_ptr<detail::ProgramData> program_;
    };

    /**
     * One use of a pipeline, like vkpipe::Bound: bind by name, push, then
     * dispatch or draw. GL runs commands in order, so binding is immediate;
     * errors come back from dispatch()/draw() and nothing is drawn then.
     */
    class Bound
    {
    public:
        explicit Bound(const detail::ProgramData& program OWL_LIFETIMEBOUND) noexcept : program_{ &program } {}

        auto bind(std::string_view name, const Buffer& buffer) OWL_LIFETIMEBOUND -> Bound&;
        auto bind(std::string_view name, const Texture& texture) OWL_LIFETIMEBOUND -> Bound&;

        template <typename T>
        auto push(const T& value) OWL_LIFETIMEBOUND -> Bound&
        {
            static_assert(std::is_trivially_copyable_v<T>, "push constants are copied as bytes");
            return push_bytes(std::as_bytes(std::span{ &value, 1 }));
        }

        /** Graphics: where to draw. Without into(), the framebuffer bound now (Qt's, in a render node). */
        auto into(const Target& target) OWL_LIFETIMEBOUND -> Bound&;
        auto viewport(std::uint32_t width, std::uint32_t height) OWL_LIFETIMEBOUND -> Bound&;

        [[nodiscard]] auto dispatch(std::uint32_t x, std::uint32_t y = 1, std::uint32_t z = 1) -> Result<void>;
        [[nodiscard]] auto draw(std::uint32_t vertices, std::uint32_t instances = 1) -> Result<void>;
        /**
         * A mesh: 'count' of the 32-bit indices from 'first' on. The vertex
         * array is the caller's own, and has their buffer and the vertices'.
         */
        [[nodiscard]] auto draw_indexed(GLuint vertex_array, std::uint32_t first, std::uint32_t count) -> Result<void>;

    private:
        struct Use
        {
            const Binding* binding;
            GLuint         id;
            GLenum         target;   // texture target (2D or external)
        };

        auto fail(Error error) OWL_LIFETIMEBOUND -> Bound&;
        auto push_bytes(std::span<const std::byte> bytes) OWL_LIFETIMEBOUND -> Bound&;
        [[nodiscard]] auto apply(bool graphics) -> Result<void>;

        const detail::ProgramData*  program_;
        std::vector<Use>            uses_;
        std::vector<std::byte>      push_;
        std::optional<GLuint>       framebuffer_;
        std::optional<std::array<std::uint32_t, 2>> viewport_;
        std::optional<Error>        error_;
    };

    template <kind K>
    [[nodiscard]] auto use(const pipeline<K>& p OWL_LIFETIMEBOUND) -> Bound
    {
        return Bound{ p.data() };
    }

    // GL state a draw or dispatch may leave changed: program, buffer and texture
    // bindings, VAO, framebuffer, viewport, blend, cull, depth. A QSGRenderNode
    // using vkg returns from changedStates():
    //   DepthState | StencilState | ScissorState | ColorState | BlendState | CullState | ViewportState | RenderTargetState
}
