#include "context_state.hpp"
#include <vkl/log.hpp>
#include <vkl/os_thread.hpp>
#include <algorithm>
#include <array>
#include <bit>
#include <cstdio>
#include <dlfcn.h>
#include <format>
#include <ranges>

namespace glesk
{
    namespace
    {
        /** One GL function: eglGetProcAddress, else the libraries' own symbol (an EGL that names only extensions). */
        auto gl_proc(const char* name) -> vkg::Proc
        {
            if (const auto found = eglGetProcAddress(name)) return found;
            return std::bit_cast<vkg::Proc>(dlsym(RTLD_DEFAULT, name));   // dlsym's contract: void* to a function pointer
        }

        template <typename Fn>
        auto gl_function(const char* name) -> Fn
        {
            return std::bit_cast<Fn>(gl_proc(name));
        }

        constexpr auto egl_error_name(EGLint error) noexcept -> std::string_view
        {
            struct Name { EGLint code; std::string_view text; };
            constexpr auto names = std::to_array<Name>({
                { EGL_SUCCESS, "EGL_SUCCESS" },
                { EGL_NOT_INITIALIZED, "EGL_NOT_INITIALIZED" },
                { EGL_BAD_ACCESS, "EGL_BAD_ACCESS" },
                { EGL_BAD_ALLOC, "EGL_BAD_ALLOC" },
                { EGL_BAD_ATTRIBUTE, "EGL_BAD_ATTRIBUTE" },
                { EGL_BAD_CONTEXT, "EGL_BAD_CONTEXT" },
                { EGL_BAD_CONFIG, "EGL_BAD_CONFIG" },
                { EGL_BAD_CURRENT_SURFACE, "EGL_BAD_CURRENT_SURFACE" },
                { EGL_BAD_DISPLAY, "EGL_BAD_DISPLAY" },
                { EGL_BAD_SURFACE, "EGL_BAD_SURFACE" },
                { EGL_BAD_MATCH, "EGL_BAD_MATCH" },
                { EGL_BAD_PARAMETER, "EGL_BAD_PARAMETER" },
                { EGL_CONTEXT_LOST, "EGL_CONTEXT_LOST" },
            });
            const auto found = std::ranges::find(names, error, &Name::code);
            return found == names.end() ? std::string_view{ "unknown EGL error" } : found->text;
        }
        static_assert(egl_error_name(EGL_BAD_ACCESS) == "EGL_BAD_ACCESS");
        static_assert(egl_error_name(0) == "unknown EGL error");

        /** What failed, with EGL's reason. Reads (and clears) eglGetError: call it right after the failure. */
        auto egl_failure(ErrorKind kind, std::string_view call) -> std::unexpected<Error>
        {
            return std::unexpected{ Error{ .kind = kind, .message = std::format("{}: {}", call, egl_error_name(eglGetError())) } };
        }

        /** Whether a space-separated list (EGL's extension strings) has this word, and not just a longer one. */
        constexpr auto has_word(std::string_view list, std::string_view word) noexcept -> bool
        {
            for (std::size_t at = list.find(word); at != std::string_view::npos; at = list.find(word, at + 1))
            {
                const std::size_t end = at + word.size();
                if ((at == 0 || list[at - 1] == ' ') && (end == list.size() || list[end] == ' ')) return true;
            }
            return false;
        }
        static_assert(has_word("EGL_A EGL_AB", "EGL_AB"));
        static_assert(!has_word("EGL_ABC", "EGL_AB"));

        struct Display
        {
            EGLDisplay handle;
            EGLConfig  config;
        };

        auto initialized(EGLDisplay display) -> bool
        {
            return display != EGL_NO_DISPLAY && eglInitialize(display, nullptr, nullptr) == EGL_TRUE;
        }

        /**
         * Off Android, Mesa's surfaceless display first: it needs no window system
         * and is not the one Qt or SDL use. Otherwise the default display.
         */
        auto open_display() -> Result<Display>
        {
            EGLDisplay display = EGL_NO_DISPLAY;
#if !defined(__ANDROID__)
            const char* const client = eglQueryString(EGL_NO_DISPLAY, EGL_EXTENSIONS);   // null before EGL 1.5
            if (client != nullptr && has_word(client, "EGL_MESA_platform_surfaceless"))
                if (const auto platform = gl_function<PFNEGLGETPLATFORMDISPLAYEXTPROC>("eglGetPlatformDisplayEXT"))
                    display = platform(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
#endif
            if (!initialized(display))
            {
                display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
                if (!initialized(display)) return egl_failure(ErrorKind::Display, "eglInitialize");
            }
            constexpr std::array wanted{ EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_NONE };
            EGLConfig config = nullptr;
            EGLint    count  = 0;
            if (eglChooseConfig(display, wanted.data(), &config, 1, &count) == EGL_FALSE)
                return egl_failure(ErrorKind::Display, "eglChooseConfig");
            if (count == 0) return std::unexpected{ Error{ .kind = ErrorKind::Display, .message = "no config with GLES 3 and pbuffers" } };
            return Display{ display, config };
        }

        /**
         * One display for the whole process, opened once and never terminated.
         * eglInitialize doesn't count: a single eglTerminate would take down every
         * other context on it, a second GpuThread's or, on Android, Qt's.
         */
        auto shared_display() -> const Result<Display>&
        {
            static const Result<Display> display = open_display();
            return display;
        }

        /**
         * GLES 3.2, asking for messages and for a report when the GPU is reset.
         * Both are extras: a driver without one refuses the whole context, so
         * they are given up one at a time.
         */
        auto create_context(const Display& display, bool debug) -> EGLContext
        {
            struct Extras { bool debug; bool reset; };
            for (const Extras extras : { Extras{ true, true }, Extras{ true, false }, Extras{ false, true }, Extras{ false, false } })
            {
                if (extras.debug && !debug) continue;
                std::vector<EGLint> attributes{ EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 2 };
                if (extras.debug) attributes.insert(attributes.end(), { EGL_CONTEXT_OPENGL_DEBUG, EGL_TRUE });
                if (extras.reset)
                    attributes.insert(attributes.end(), { EGL_CONTEXT_OPENGL_RESET_NOTIFICATION_STRATEGY, EGL_LOSE_CONTEXT_ON_RESET });
                attributes.push_back(EGL_NONE);
                const EGLContext context = eglCreateContext(display.handle, display.config, EGL_NO_CONTEXT, attributes.data());
                if (context != EGL_NO_CONTEXT) return context;
            }
            return EGL_NO_CONTEXT;
        }

        constexpr auto severity_of(GLenum severity) noexcept -> Severity
        {
            switch (severity)
            {
                case GL_DEBUG_SEVERITY_HIGH:   return Severity::High;
                case GL_DEBUG_SEVERITY_MEDIUM: return Severity::Medium;
                case GL_DEBUG_SEVERITY_LOW:    return Severity::Low;
                default:                       return Severity::Note;
            }
        }
        static_assert(severity_of(GL_DEBUG_SEVERITY_NOTIFICATION) == Severity::Note);

        constexpr auto type_name(GLenum type) noexcept -> std::string_view
        {
            switch (type)
            {
                case GL_DEBUG_TYPE_ERROR:               return "error";
                case GL_DEBUG_TYPE_DEPRECATED_BEHAVIOR: return "deprecated";
                case GL_DEBUG_TYPE_UNDEFINED_BEHAVIOR:  return "undefined behavior";
                case GL_DEBUG_TYPE_PORTABILITY:         return "portability";
                case GL_DEBUG_TYPE_PERFORMANCE:         return "performance";
                default:                                return "other";
            }
        }

        /** The driver's callback. Synchronous (see watch): it runs inside the GL call that caused it. */
        void GL_APIENTRY on_driver_message(GLenum, GLenum type, GLuint id, GLenum severity, GLsizei length, const GLchar* text, const void* user)
        {
            // KHR_debug hands back a const void*; it is the State given to DebugMessageCallback
            auto& state = *static_cast<Context::State*>(const_cast<void*>(user));
            const std::string_view words = length < 0 ? std::string_view{ text } : std::string_view{ text, static_cast<std::size_t>(length) };
            state.tell(severity_of(severity), type_name(type), id, words);
        }
    }

    // ───────────── errors ─────────────

    auto Error::report() const -> std::string
    {
        std::string out = std::format("glesk: {}: {}\n", to_string(kind), message);
        if (!output.empty()) out += std::format("  output\n    {}\n", output);
        return out;
    }

    auto detail::job_error(const vkg::Error& error) -> Error
    {
        return Error{ .kind = ErrorKind::Job, .message = error.message, .output = error.report() };
    }

    // ───────────── Current ─────────────

    /** What to put back: another library's context (Qt's, on its render thread), or nothing. */
    struct Current::Before
    {
        EGLenum    api     = eglQueryAPI();   // eglGetCurrentContext answers for this API only
        EGLDisplay display = eglGetCurrentDisplay();
        EGLSurface draw    = eglGetCurrentSurface(EGL_DRAW);
        EGLSurface read    = eglGetCurrentSurface(EGL_READ);
        EGLContext context = eglGetCurrentContext();
        EGLDisplay ours    = EGL_NO_DISPLAY;

        void restore() const
        {
            eglMakeCurrent(ours, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            eglBindAPI(api);
            if (context != EGL_NO_CONTEXT) eglMakeCurrent(display, draw, read, context);
        }
    };

    Current::Current(std::unique_ptr<Before> before) noexcept : before_{ std::move(before) } {}
    Current::Current(Current&& other) noexcept = default;
    Current::~Current()
    {
        if (before_) before_->restore();
    }

    // ───────────── Context ─────────────

    Context::State::~State()
    {
        if (context != EGL_NO_CONTEXT) eglDestroyContext(display, context);
        if (surface != EGL_NO_SURFACE) eglDestroySurface(display, surface);
    }

    void Context::State::tell(Severity severity, std::string_view type, std::uint32_t id, std::string_view text) noexcept
    {
        try
        {
            while (text.ends_with('\n')) text.remove_suffix(1);   // some drivers end their lines
            if (type == "error") last_error = text;
            if (severity < least) return;
            const std::string thread = vkl::os::current_thread_name();
            if (on_message) on_message(Message{ .severity = severity, .type = type, .id = id, .text = text, .thread = thread });
            else vkl::println(stderr, "[glesk] {}: {} {}: {}", thread, to_string(severity), type, text);
        }
        catch (...)   // a lost message is better than an exception going through the driver's C frames
        {
        }
    }

    Context::Context(std::unique_ptr<State> state) noexcept : state_{ std::move(state) } {}
    Context::Context(Context&& other) noexcept                    = default;
    auto Context::operator=(Context&& other) noexcept -> Context& = default;
    Context::~Context()                                           = default;

    auto Context::create(ContextDesc desc) -> Result<Context>
    {
        const auto& display = shared_display();
        if (!display) return std::unexpected{ display.error() };

        auto state        = std::make_unique<State>();
        state->display    = display->handle;
        state->least      = desc.least;
        state->on_message = std::move(desc.on_message);

        const EGLenum api = eglQueryAPI();
        eglBindAPI(EGL_OPENGL_ES_API);   // per thread: eglCreateContext makes one of the bound API
        state->context = create_context(*display, desc.debug);
        auto refused   = state->context == EGL_NO_CONTEXT ? std::optional{ egl_failure(ErrorKind::Context, "eglCreateContext") } : std::nullopt;
        eglBindAPI(api);
        if (refused) return std::move(*refused);

        // No surfaceless extension needed: one pixel nobody draws into
        constexpr std::array size{ EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE };
        state->surface = eglCreatePbufferSurface(display->handle, display->config, size.data());
        if (state->surface == EGL_NO_SURFACE) return egl_failure(ErrorKind::Context, "eglCreatePbufferSurface");

        Context    context{ std::move(state) };
        const auto current = context.make_current();
        if (!current) return std::unexpected{ current.error() };
        if (!vkg::ready())   // functions belong to the driver, not to a context: once is enough
            if (const auto loaded = vkg::init(&gl_proc); !loaded)
                return std::unexpected{ Error{ .kind = ErrorKind::Functions, .message = loaded.error().message, .output = loaded.error().output } };
        context.state_->reset_status = gl_function<PFNGLGETGRAPHICSRESETSTATUSPROC>("glGetGraphicsResetStatus");

        if (desc.debug)
        {
            const auto enable   = gl_function<PFNGLENABLEPROC>("glEnable");
            const auto callback = gl_function<PFNGLDEBUGMESSAGECALLBACKPROC>("glDebugMessageCallback");
            if (enable != nullptr && callback != nullptr)
            {
                enable(GL_DEBUG_OUTPUT);
                enable(GL_DEBUG_OUTPUT_SYNCHRONOUS);   // on the calling thread, inside the call: no lock, and a useful stack
                callback(&on_driver_message, context.state_.get());
            }
        }
        return context;
    }

    auto Context::make_current() const -> Result<Current>
    {
        auto before  = std::make_unique<Current::Before>();
        before->ours = state_->display;
        eglBindAPI(EGL_OPENGL_ES_API);
        if (eglMakeCurrent(state_->display, state_->surface, state_->surface, state_->context) == EGL_FALSE)
        {
            auto failure = egl_failure(ErrorKind::Current, "eglMakeCurrent");   // what was current still is
            eglBindAPI(before->api);
            return failure;
        }
        return Current{ std::move(before) };
    }
}
