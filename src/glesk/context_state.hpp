#pragma once
// Private to src/glesk: what a Context is made of. EGL's headers stay out of the
// public one (on Linux they pull in X11's, with its macros None, Status, Always).
#ifndef EGL_NO_X11
    #define EGL_NO_X11
#endif
#include <glesk/glesk.hpp>
#include <EGL/egl.h>
#include <EGL/eglext.h>

namespace glesk
{
    struct Context::State
    {
        EGLDisplay  display = EGL_NO_DISPLAY;   // the process's, never terminated here
        EGLContext  context = EGL_NO_CONTEXT;
        EGLSurface  surface = EGL_NO_SURFACE;
        Severity    least   = Severity::Low;
        OnMessage   on_message{};
        std::string last_error{};               // the driver's text for the latest GL error; context's thread only
        PFNGLGETGRAPHICSRESETSTATUSPROC reset_status = nullptr;   // null: this context can't tell

        State() = default;
        State(const State&)                    = delete;
        auto operator=(const State&) -> State& = delete;
        ~State();

        /** To on_message, or stderr. Never throws: the driver calls this through C. */
        void tell(Severity severity, std::string_view type, std::uint32_t id, std::string_view text) noexcept;
    };
}
