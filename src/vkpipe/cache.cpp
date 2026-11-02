#include <vkpipe/vkpipe.hpp>
#include <vkl/debug.hpp>
#include <vkl/gpu_global.hpp>
#include <vkl/os_process.hpp>
#include <cstdlib>
#include <format>
#include <fstream>
#include <iterator>
#include <system_error>

namespace vkpipe
{
    auto Cache::default_path() -> std::filesystem::path
    {
        if (const char* forced = std::getenv("VKL_PIPELINE_CACHE"); forced != nullptr && *forced != '\0') return forced;   // NOLINT: read only
        const std::filesystem::path exe = vkl::os::executable_path();
        std::error_code             error;
        return (exe.empty() ? std::filesystem::current_path(error) : exe.parent_path()) / "vkl-pipelines.cache";
    }

    /**
     * The file's bytes go to the driver as they are: its header (vendor,
     * device, driver UUID) is checked by the driver, which starts empty on a
     * mismatch. A file it refuses outright is dropped and the cache starts empty.
     */
    auto Cache::open(const std::filesystem::path& file) -> Result<vkl::ref_ptr<Cache>>
    {
        if (!vkl::global::gpu) return std::unexpected{ Error{ .kind = ErrorKind::Vulkan, .message = "vkl::global::gpu is not initialized" } };
        const vk::Device device = vkl::global::gpu->device();

        std::string bytes;
        if (std::ifstream in{ file, std::ios::binary }; in) bytes.assign(std::istreambuf_iterator<char>{ in }, {});

        auto [result, cache] = device.createPipelineCache(vk::PipelineCacheCreateInfo{ {}, bytes.size(), bytes.data() });
        if (result != vk::Result::eSuccess && !bytes.empty())
        {
            bytes.clear();
            auto empty = device.createPipelineCache(vk::PipelineCacheCreateInfo{});
            result     = empty.result;
            cache      = empty.value;
        }
        if (result != vk::Result::eSuccess)
            return std::unexpected{ Error{ .kind = ErrorKind::Vulkan, .message = std::format("vkCreatePipelineCache: {}", vk::to_string(result)), .file = file } };
        vkl::debug::name(device, cache, "pipeline cache {}", file.filename().string());
        return vkl::make_ref<Cache>(Key{}, vkl::global::gpu, cache, file, bytes.size());
    }

    Cache::Cache(Key, vkl::ref_ptr<vkl::GpuContext> ctx, vk::PipelineCache cache, std::filesystem::path file, std::size_t loaded) noexcept
        : ctx_{ std::move(ctx) }
        , cache_{ cache }
        , file_{ std::move(file) }
        , loaded_{ loaded }
    {
    }

    Cache::~Cache()
    {
        static_cast<void>(save());   // best effort: a cache that can't be saved only costs the next start-up
        ctx_->deletion().retire(cache_);
    }

    auto Cache::save() const -> Result<std::size_t>
    {
        auto [result, data] = ctx_->device().getPipelineCacheData(cache_);
        if (result != vk::Result::eSuccess)
            return std::unexpected{ Error{ .kind = ErrorKind::Vulkan, .message = std::format("vkGetPipelineCacheData: {}", vk::to_string(result)), .file = file_ } };

        std::error_code error;
        std::filesystem::create_directories(file_.parent_path(), error);
        std::filesystem::path temporary = file_;
        temporary += ".tmp";
        {
            std::ofstream out{ temporary, std::ios::binary | std::ios::trunc };
            for (const std::uint8_t byte : data) out.put(static_cast<char>(byte));
            if (!out.flush()) return std::unexpected{ Error{ .kind = ErrorKind::Io, .message = "can't write the pipeline cache", .file = temporary } };
        }
        std::filesystem::rename(temporary, file_, error);   // atomic on the same file system
        if (error) return std::unexpected{ Error{ .kind = ErrorKind::Io, .message = error.message(), .file = file_ } };
        return data.size();
    }
}
