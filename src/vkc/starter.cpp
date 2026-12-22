// What file<T>::create() writes: the smallest source of each kind that compiles and does
// something checkable. The compute starters all double a uint buffer at set 0, binding 0,
// so one test dispatches any of them and compares the numbers.
#include <vkc/vkc.hpp>
#include <format>
#include <fstream>
#include <system_error>

namespace vkc::detail
{
    namespace
    {
        constexpr std::string_view glsl_compute = R"(#version 460
// Doubles every value of a uint buffer (set 0, binding 0); dispatch ceil(count / 64) groups
layout(local_size_x = 64) in;
layout(set = 0, binding = 0) buffer Values { uint v[]; } values;   // "values": vkpipe binds by this name

void main()
{
    const uint i = gl_GlobalInvocationID.x;
    if (i < values.v.length()) values.v[i] *= 2u;
}
)";

        constexpr std::string_view glsl_vertex = R"(#version 460
// Full-screen triangle: no vertex buffer, draw 3 vertices
layout(location = 0) out vec2 uv;

void main()
{
    uv          = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(uv * 2.0 - 1.0, 0.0, 1.0);
}
)";

        constexpr std::string_view glsl_fragment = R"(#version 460
// The uv of the full-screen triangle as a color
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 color;

void main() { color = vec4(uv, 0.5, 1.0); }
)";

        constexpr std::string_view hlsl_compute = R"(// Doubles every value of a uint buffer (set 0, binding 0); dispatch ceil(count / 64) groups
[[vk::binding(0, 0)]] RWStructuredBuffer<uint> values;

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint count, stride;
    values.GetDimensions(count, stride);
    if (id.x < count) values[id.x] *= 2;
}
)";

        constexpr std::string_view hlsl_vertex = R"(// Full-screen triangle: no vertex buffer, draw 3 vertices
struct Out
{
    float4 position : SV_Position;
    [[vk::location(0)]] float2 uv : TEXCOORD0;
};

Out main(uint id : SV_VertexID)
{
    Out o;
    o.uv       = float2((id << 1) & 2, id & 2);
    o.position = float4(o.uv * 2.0 - 1.0, 0.0, 1.0);
    return o;
}
)";

        constexpr std::string_view hlsl_fragment = R"(// The uv of the full-screen triangle as a color
float4 main([[vk::location(0)]] float2 uv : TEXCOORD0) : SV_Target
{
    return float4(uv, 0.5, 1.0);
}
)";

        constexpr std::string_view slang_compute = R"(// Doubles every value of a uint buffer (set 0, binding 0); dispatch ceil(count / 64) groups
[[vk::binding(0, 0)]] RWStructuredBuffer<uint> values;

[shader("compute")]
[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint count, stride;
    values.GetDimensions(count, stride);
    if (id.x < count) values[id.x] *= 2;
}
)";

        // Both stages: one file, one .spv. SV_VulkanVertexID and not SV_VertexID: it needs no device feature, and GLES has it
        constexpr std::string_view slang_graphics = R"(// Full-screen triangle with its uv as a color: no vertex buffer, draw 3 vertices
struct Varyings
{
    float4 position : SV_Position;
    float2 uv;
};

[shader("vertex")]
Varyings vertexMain(uint id : SV_VulkanVertexID)
{
    Varyings o;
    o.uv       = float2((id << 1) & 2, id & 2);
    o.position = float4(o.uv * 2.0 - 1.0, 0.0, 1.0);
    return o;
}

[shader("fragment")]
float4 fragmentMain(Varyings i) : SV_Target
{
    return float4(i.uv, 0.5, 1.0);
}
)";

        // clspv turns each kernel argument into a binding, in order: values -> set 0, binding 0
        constexpr std::string_view opencl_compute = R"(// Doubles every value of a uint buffer (set 0, binding 0)
kernel void main_kernel(global uint* values)
{
    const size_t i = get_global_id(0);
    values[i] *= 2u;
}
)";

        // Hand-written SPIR-V (assembled by SPIRV-Tools), the same compute shader as the GLSL one
        constexpr std::string_view spirv_compute = R"(; Doubles every value of a uint buffer (set 0, binding 0); dispatch ceil(count / 64) groups
               OpCapability Shader
               OpMemoryModel Logical GLSL450
               OpEntryPoint GLCompute %main "main" %gid %values
               OpExecutionMode %main LocalSize 64 1 1
               OpName %main "main"
               OpName %values "values"
               OpName %gid "gl_GlobalInvocationID"
               OpDecorate %gid BuiltIn GlobalInvocationId
               OpDecorate %uint_array ArrayStride 4
               OpDecorate %Data Block
               OpMemberDecorate %Data 0 Offset 0
               OpDecorate %values DescriptorSet 0
               OpDecorate %values Binding 0
       %void = OpTypeVoid
         %fn = OpTypeFunction %void
       %uint = OpTypeInt 32 0
      %uint3 = OpTypeVector %uint 3
 %uint_array = OpTypeRuntimeArray %uint
       %Data = OpTypeStruct %uint_array
   %ptr_data = OpTypePointer StorageBuffer %Data
   %ptr_uint = OpTypePointer StorageBuffer %uint
  %ptr_uint3 = OpTypePointer Input %uint3
       %bool = OpTypeBool
     %uint_0 = OpConstant %uint 0
     %uint_2 = OpConstant %uint 2
     %values = OpVariable %ptr_data StorageBuffer
        %gid = OpVariable %ptr_uint3 Input
       %main = OpFunction %void None %fn
      %entry = OpLabel
        %id3 = OpLoad %uint3 %gid
          %i = OpCompositeExtract %uint %id3 0
      %count = OpArrayLength %uint %values 0
     %inside = OpULessThan %bool %i %count
               OpSelectionMerge %done None
               OpBranchConditional %inside %work %done
       %work = OpLabel
        %ptr = OpAccessChain %ptr_uint %values %uint_0 %i
        %old = OpLoad %uint %ptr
     %result = OpIMul %uint %old %uint_2
               OpStore %ptr %result
               OpBranch %done
       %done = OpLabel
               OpReturn
               OpFunctionEnd
)";

        /** The starter text for a type and stage; empty when there is none. */
        constexpr auto starter(vkl::file::type kind, Stage stage) noexcept -> std::string_view
        {
            using vkl::file::type;
            const auto pick = [stage](std::string_view compute, std::string_view vertex, std::string_view fragment) {
                return stage == Stage::compute ? compute : stage == Stage::vertex ? vertex : stage == Stage::fragment ? fragment : "";
            };
            switch (kind)
            {
                case type::glsl:   return pick(glsl_compute, glsl_vertex, glsl_fragment);
                case type::hlsl:   return pick(hlsl_compute, hlsl_vertex, hlsl_fragment);
                case type::slang:  return pick(slang_compute, slang_graphics, slang_graphics);
                case type::opencl: return stage == Stage::compute ? opencl_compute : "";   // OpenCL is compute only
                case type::spirv:  return stage == Stage::compute ? spirv_compute : "";
            }
            return "";
        }
        static_assert(!starter(vkl::file::type::hlsl, Stage::fragment).empty() && starter(vkl::file::type::opencl, Stage::vertex).empty());

        /** GLSL and HLSL carry the stage in the name, the compilers need it: blur -> blur.comp.glsl. */
        constexpr auto stage_in_name(vkl::file::type kind) noexcept -> bool
        {
            return kind == vkl::file::type::glsl || kind == vkl::file::type::hlsl;
        }
    }

    auto create_file(vkl::file::type kind, std::string_view name, const vkl::file::Folder& where, const CreateDesc& desc)
        -> Result<std::filesystem::path>
    {
        const auto& type_info = vkl::file::info(kind);
        if (name.empty() || name.find_first_of("/\\") != std::string_view::npos)
            return std::unexpected{ Error{ .kind = ErrorKind::WrongType,
                                           .message = std::format("\"{}\": a file name, without folders (those go in 'where')", name) } };
        const std::string_view text = starter(kind, desc.stage);
        if (text.empty())
            return std::unexpected{ Error{ .kind    = ErrorKind::WrongType,
                                           .message = std::format("no {} starter for a {} shader", type_info.name, info(desc.stage).slang_name) } };

        const std::filesystem::path folder = where.resolve();
        std::error_code             fs_error;
        std::filesystem::create_directories(folder, fs_error);
        std::string file_name{ name };
        if (stage_in_name(kind)) file_name += std::format(".{}", info(desc.stage).short_name);
        file_name += type_info.extension;
        const std::filesystem::path path = folder / file_name;

        if (!desc.overwrite && std::filesystem::exists(path, fs_error))
            return std::unexpected{ Error{ .kind = ErrorKind::Exists, .message = "already there (CreateDesc::overwrite replaces it)",
                                           .file = path } };

        if (kind == vkl::file::type::spirv)
        {
            auto words = spirv::assemble(text);
            if (!words) return std::unexpected{ std::move(words.error()) };
            if (auto written = spirv::write(path, *words); !written) return std::unexpected{ std::move(written.error()) };
            return path;
        }
        std::ofstream out{ path, std::ios::trunc };
        if (!(out << text).flush()) return std::unexpected{ Error{ .kind = ErrorKind::Io, .message = "can't write", .file = path } };
        return path;
    }

    auto open_file(vkl::file::type kind, const std::filesystem::path& path) -> Result<std::filesystem::path>
    {
        std::error_code error;
        const std::filesystem::path absolute = std::filesystem::absolute(path, error);
        if (!std::filesystem::is_regular_file(absolute, error))
            return std::unexpected{ Error{ .kind = ErrorKind::Io, .message = "no such file", .file = absolute } };
        if (absolute.extension() != vkl::file::info(kind).extension)
            return std::unexpected{ Error{ .kind    = ErrorKind::WrongType,
                                           .message = std::format("a {} file ends in {}", vkl::file::info(kind).name, vkl::file::info(kind).extension),
                                           .file    = absolute } };
        return absolute;
    }
}
