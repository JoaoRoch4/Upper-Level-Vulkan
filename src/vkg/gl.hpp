#pragma once
// Private to src/vkg: the GL functions vkg calls, loaded once by vkg::init.
#include <vkg/vkg.hpp>

namespace vkg::detail
{
    /** One pointer per GL function. Filled through the caller's loader: no libGLESv3 link, works in any context. */
    struct Gl
    {
        PFNGLGETERRORPROC                 GetError{};
        PFNGLGETINTEGERVPROC              GetIntegerv{};
        PFNGLGETSTRINGIPROC               GetStringi{};
        PFNGLENABLEPROC                   Enable{};
        PFNGLDISABLEPROC                  Disable{};
        PFNGLBLENDFUNCPROC                BlendFunc{};
        PFNGLCULLFACEPROC                 CullFace{};
        PFNGLDEPTHMASKPROC                DepthMask{};
        PFNGLVIEWPORTPROC                 Viewport{};
        // buffers
        PFNGLGENBUFFERSPROC               GenBuffers{};
        PFNGLDELETEBUFFERSPROC            DeleteBuffers{};
        PFNGLBINDBUFFERPROC               BindBuffer{};
        PFNGLBINDBUFFERBASEPROC           BindBufferBase{};
        PFNGLBUFFERDATAPROC               BufferData{};
        PFNGLBUFFERSUBDATAPROC            BufferSubData{};
        PFNGLMAPBUFFERRANGEPROC           MapBufferRange{};
        PFNGLUNMAPBUFFERPROC              UnmapBuffer{};
        // textures and framebuffers
        PFNGLGENTEXTURESPROC              GenTextures{};
        PFNGLDELETETEXTURESPROC           DeleteTextures{};
        PFNGLBINDTEXTUREPROC              BindTexture{};
        PFNGLACTIVETEXTUREPROC            ActiveTexture{};
        PFNGLTEXSTORAGE2DPROC             TexStorage2D{};
        PFNGLTEXSUBIMAGE2DPROC            TexSubImage2D{};
        PFNGLCOMPRESSEDTEXSUBIMAGE2DPROC  CompressedTexSubImage2D{};
        PFNGLTEXPARAMETERIPROC            TexParameteri{};
        PFNGLGENFRAMEBUFFERSPROC          GenFramebuffers{};
        PFNGLDELETEFRAMEBUFFERSPROC       DeleteFramebuffers{};
        PFNGLBINDFRAMEBUFFERPROC          BindFramebuffer{};
        PFNGLFRAMEBUFFERTEXTURE2DPROC     FramebufferTexture2D{};
        PFNGLCHECKFRAMEBUFFERSTATUSPROC   CheckFramebufferStatus{};
        PFNGLREADPIXELSPROC               ReadPixels{};
        PFNGLGENRENDERBUFFERSPROC         GenRenderbuffers{};
        PFNGLDELETERENDERBUFFERSPROC      DeleteRenderbuffers{};
        PFNGLBINDRENDERBUFFERPROC         BindRenderbuffer{};
        PFNGLRENDERBUFFERSTORAGEMULTISAMPLEPROC RenderbufferStorageMultisample{};
        PFNGLFRAMEBUFFERRENDERBUFFERPROC  FramebufferRenderbuffer{};
        PFNGLBLITFRAMEBUFFERPROC          BlitFramebuffer{};
        PFNGLINVALIDATEFRAMEBUFFERPROC    InvalidateFramebuffer{};
        PFNGLCOLORMASKPROC                ColorMask{};
        PFNGLDEPTHFUNCPROC                DepthFunc{};
        PFNGLCLEARCOLORPROC               ClearColor{};
        PFNGLCLEARDEPTHFPROC              ClearDepthf{};
        PFNGLCLEARPROC                    Clear{};
        // sync
        PFNGLFENCESYNCPROC                FenceSync{};
        PFNGLCLIENTWAITSYNCPROC           ClientWaitSync{};
        PFNGLDELETESYNCPROC               DeleteSync{};
        PFNGLMEMORYBARRIERPROC            MemoryBarrier{};
        // programs
        PFNGLCREATESHADERPROC             CreateShader{};
        PFNGLSHADERSOURCEPROC             ShaderSource{};
        PFNGLCOMPILESHADERPROC            CompileShader{};
        PFNGLGETSHADERIVPROC              GetShaderiv{};
        PFNGLGETSHADERINFOLOGPROC         GetShaderInfoLog{};
        PFNGLDELETESHADERPROC             DeleteShader{};
        PFNGLCREATEPROGRAMPROC            CreateProgram{};
        PFNGLATTACHSHADERPROC             AttachShader{};
        PFNGLLINKPROGRAMPROC              LinkProgram{};
        PFNGLGETPROGRAMIVPROC             GetProgramiv{};
        PFNGLGETPROGRAMINFOLOGPROC        GetProgramInfoLog{};
        PFNGLDELETEPROGRAMPROC            DeleteProgram{};
        PFNGLUSEPROGRAMPROC               UseProgram{};
        PFNGLGETUNIFORMINDICESPROC        GetUniformIndices{};
        PFNGLGETACTIVEUNIFORMSIVPROC      GetActiveUniformsiv{};
        // drawing and compute
        PFNGLGENVERTEXARRAYSPROC          GenVertexArrays{};
        PFNGLDELETEVERTEXARRAYSPROC       DeleteVertexArrays{};
        PFNGLBINDVERTEXARRAYPROC          BindVertexArray{};
        PFNGLDRAWARRAYSPROC               DrawArrays{};
        PFNGLDRAWARRAYSINSTANCEDPROC      DrawArraysInstanced{};
        PFNGLDRAWELEMENTSPROC             DrawElements{};
        PFNGLENABLEVERTEXATTRIBARRAYPROC  EnableVertexAttribArray{};
        PFNGLVERTEXATTRIBPOINTERPROC      VertexAttribPointer{};
        PFNGLDISPATCHCOMPUTEPROC          DispatchCompute{};

        auto operator==(const Gl&) const -> bool = default;   // init() again with the same driver: the same table
    };

    [[nodiscard]] auto gl() noexcept -> const Gl&;
}
