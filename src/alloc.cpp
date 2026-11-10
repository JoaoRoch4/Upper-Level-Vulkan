#include <vkl/alloc.hpp>
#include <vkl/diagnosis.hpp>
#include <array>
#include <vkl/debug.hpp>
#include <vkl/log.hpp>
#include <vkl/vk_names.hpp>
#include <string>
#include <utility>

namespace
{
    /** ORs VMA bits with explicit casts (the bits are unscoped enums, OR would promote to int). */
    template <typename... Bits>
    consteval auto vma_flags(Bits... bits) noexcept -> VmaAllocationCreateFlags
    {
        return (VmaAllocationCreateFlags{ 0 } | ... | static_cast<VmaAllocationCreateFlags>(bits));
    }

    /** One place decides the VMA flags for each intent. */
    constexpr auto to_vma_flags(vke::Memory m) noexcept -> VmaAllocationCreateFlags
    {
        switch (m)
        {
            case vke::Memory::GpuOnly:  return vma_flags();
            case vke::Memory::Upload:   return vma_flags(VMA_ALLOCATION_CREATE_MAPPED_BIT,
                                                         VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
            case vke::Memory::Readback: return vma_flags(VMA_ALLOCATION_CREATE_MAPPED_BIT,
                                                         VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT);
        }
        std::unreachable();
    }

    // Compile-time tests of the intent -> flags table
    constexpr auto has_bit(VmaAllocationCreateFlags flags, VmaAllocationCreateFlagBits bit) noexcept -> bool
    {
        return (flags & static_cast<VmaAllocationCreateFlags>(bit)) != 0U;
    }
    static_assert(to_vma_flags(vke::Memory::GpuOnly) == 0U, "GPU-only memory must never be host-mapped");
    static_assert(has_bit(to_vma_flags(vke::Memory::Upload), VMA_ALLOCATION_CREATE_MAPPED_BIT));
    static_assert(has_bit(to_vma_flags(vke::Memory::Readback), VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT));

    /** Names the VMA allocation too, so VMA's JSON stats dump shows who owns each block. Debug only. */
    void name_allocation(VmaAllocator allocator, VmaAllocation allocation, [[maybe_unused]] std::string_view name)
    {
        if constexpr (vkl::build::debug)
        {
            if (!name.empty()) vmaSetAllocationName(allocator, allocation, std::string{ name }.c_str());
        }
    }
}

namespace vkl
{
    // ───────────── GpuBuffer ─────────────

    /**
     * Takes ownership of a buffer and its memory.
     * If VMA mapped the memory, exposes it as a byte span sized to the allocation.
     */
    GpuBuffer::GpuBuffer(Key, ref_ptr<Allocator> owner, vk::Buffer buffer, vk::DeviceSize size, VmaAllocation allocation,
                         const VmaAllocationInfo& info) noexcept
        : owner_{ std::move(owner) }
        , buffer_{ buffer }
        , size_{ size }
        , allocation_{ allocation }
        , mapped_{ info.pMappedData != nullptr
                       ? std::span{ static_cast<std::byte*>(info.pMappedData), static_cast<std::size_t>(info.size) }
                       : std::span<std::byte>{} }
    {
    }

    /**
     * Hands buffer + memory to the deletion queue: freed now, or after the frame
     * that may still use it. owner_ is released right after.
     */
    GpuBuffer::~GpuBuffer()
    {
        owner_->context()->deletion().retire(RetiredBuffer{ owner_->handle(), buffer_, allocation_ });
    }

    // ───────────── GpuImage ─────────────

    GpuImage::GpuImage(Key, ref_ptr<Allocator> owner, ImageState state, VmaAllocation allocation) noexcept
        : owner_{ std::move(owner) }
        , state_{ state }
        , allocation_{ allocation }
    {
    }

    /** Same as GpuBuffer: the deletion queue decides when it is safe to free. */
    GpuImage::~GpuImage()
    {
        owner_->context()->deletion().retire(RetiredImage{ owner_->handle(), state_.image(), allocation_ });
    }

    // ───────────── Allocator ─────────────

    Allocator::Allocator(Key, ref_ptr<GpuContext> ctx, VmaAllocator raw) noexcept
        : ctx_{ std::move(ctx) }
        , allocator_{ raw }
    {
    }

    /**
     * Queued buffers/images still point at this VMA instance: free them first.
     * ctx_ is released afterwards, so the device outlives everything here.
     */
    Allocator::~Allocator()
    {
        ctx_->deletion().flush_all();
        vmaDestroyAllocator(allocator_);
        APP_LOG("[alloc] VMA allocator destroyed");
    }

    /**
     * Creates the VMA allocator.
     * Every function pointer is imported from volk, so device-level calls go
     * straight to the driver instead of through the loader trampoline.
     */
    auto Allocator::create(ref_ptr<GpuContext> ctx) -> std::expected<ref_ptr<Allocator>, vk::Result>
    {
        VmaVulkanFunctions funcs{};
        VmaAllocatorCreateInfo info{
            .physicalDevice   = c(ctx->gpu()),
            .device           = c(ctx->device()),
            .instance         = c(ctx->instance()),
            .vulkanApiVersion = std::to_underlying(ctx->api()),   // enum -> its uint32_t value
        };
        if (const vk::Result r = result(vmaImportVulkanFunctionsFromVolk(&info, &funcs)); r != vk::Result::eSuccess)
            return detail::fail(r, "vmaImportVulkanFunctionsFromVolk");
        info.pVulkanFunctions = &funcs;

        VmaAllocator raw{ nullptr };
        if (const vk::Result r = result(vmaCreateAllocator(&info, &raw)); r != vk::Result::eSuccess)
        {
            APP_LOG("[alloc] vmaCreateAllocator failed: {}", vk::to_string(r));
            return detail::fail(r, "vmaCreateAllocator");
        }
        APP_LOG("[alloc] VMA allocator created");
        return make_ref<Allocator>(Key{}, std::move(ctx), raw);
    }

    /**
     * Creates a buffer and its memory in one step.
     * The memory intent enum decides where it lives and whether it's mapped.
     */
    auto Allocator::create_buffer_unique(const BufferDesc& desc) -> std::expected<vram_unique_ptr<GpuBuffer>, vk::Result>
    {
        auto shared = create_buffer(desc);
        if (!shared) return std::unexpected{ shared.error() };
        return vram_unique_ptr<GpuBuffer>::adopt(std::move(*shared));   // fresh object: this is its only reference
    }

    auto Allocator::create_image_unique(const ImageDesc& desc) -> std::expected<vram_unique_ptr<GpuImage>, vk::Result>
    {
        auto shared = create_image(desc);
        if (!shared) return std::unexpected{ shared.error() };
        return vram_unique_ptr<GpuImage>::adopt(std::move(*shared));
    }

    /** Sums VMA's per-heap statistics; cheap enough for a test or a debug panel, not for every frame. */
    auto Allocator::allocation_count() const -> std::uint32_t
    {
        std::array<VmaBudget, vk::MaxMemoryHeaps> budgets{};
        vmaGetHeapBudgets(allocator_, budgets.data());
        std::uint32_t total = 0;
        for (const VmaBudget& b : budgets) total += b.statistics.allocationCount;   // unused heaps report 0
        return total;
    }

    auto Allocator::stats_json(bool detailed) const -> std::string
    {
        char* raw = nullptr;
        vmaBuildStatsString(allocator_, &raw, detailed ? VK_TRUE : VK_FALSE);
        if (raw == nullptr) return {};
        std::string json{ raw };            // copy, then hand the C string back:
        vmaFreeStatsString(allocator_, raw);   // VMA allocated it with its own callbacks
        return json;
    }

    auto Allocator::create_buffer(const BufferDesc& desc) -> std::expected<ref_ptr<GpuBuffer>, vk::Result>
    {
        const vk::BufferCreateInfo buffer_info{ {}, desc.size, desc.usage, vk::SharingMode::eExclusive };
        const VmaAllocationCreateInfo alloc_info{
            .flags = to_vma_flags(desc.memory),
            .usage = VMA_MEMORY_USAGE_AUTO,   // VMA picks the heap from usage + flags
        };

        VkBuffer          raw{};   // value-initialized handle = null
        VmaAllocation     allocation{ nullptr };
        VmaAllocationInfo info{};

        // c(buffer_info): the C view of the same struct, by const reference (no copy)
        const vk::Result r = result(vmaCreateBuffer(allocator_, &c(buffer_info), &alloc_info, &raw, &allocation, &info));
        if (r != vk::Result::eSuccess)
        {
            APP_LOG("[alloc] buffer of {} bytes failed: {}", desc.size, vk::to_string(r));
            return detail::fail(r, "vmaCreateBuffer");
        }

        debug::name(ctx_->device(), vk::Buffer{ raw }, "{}", desc.name);
        name_allocation(allocator_, allocation, desc.name);
        APP_LOG("[alloc] buffer '{}' {} bytes, mapped={}", desc.name, desc.size, info.pMappedData != nullptr);
        return make_ref<GpuBuffer>(GpuBuffer::Key{}, get_strong(), vk::Buffer{ raw }, desc.size, allocation, info);
    }

    /**
     * Creates a 2D image (desc.mips levels, one layer) in device-local memory.
     * No host-access flags in the VMA request, so VMA_MEMORY_USAGE_AUTO picks VRAM.
     */
    auto Allocator::create_image(const ImageDesc& desc) -> std::expected<ref_ptr<GpuImage>, vk::Result>
    {
        const auto image_info = vk::ImageCreateInfo{}
                                    .setImageType(vk::ImageType::e2D)
                                    .setFormat(desc.format)
                                    .setExtent({ desc.extent.width, desc.extent.height, 1 })
                                    .setMipLevels(desc.mips)
                                    .setArrayLayers(1)
                                    .setSamples(vk::SampleCountFlagBits::e1)
                                    .setTiling(vk::ImageTiling::eOptimal)        // GPU swizzled layout, fast to sample
                                    .setUsage(desc.usage)
                                    .setInitialLayout(Layout::eUndef);

        const VmaAllocationCreateInfo alloc_info{ .usage = VMA_MEMORY_USAGE_AUTO };

        VkImage       raw{};
        VmaAllocation allocation{ nullptr };
        const vk::Result r = result(vmaCreateImage(allocator_, &c(image_info), &alloc_info, &raw, &allocation, nullptr));
        if (r != vk::Result::eSuccess)
        {
            APP_LOG("[alloc] image {}x{} failed: {}", desc.extent.width, desc.extent.height, vk::to_string(r));
            return detail::fail(r, "vmaCreateImage");
        }
        debug::name(ctx_->device(), vk::Image{ raw }, "{}", desc.name);
        name_allocation(allocator_, allocation, desc.name);
        // A new image starts Undefined: its first use() discards nothing that matters
        const ImageState state{ vk::Image{ raw }, desc.extent, desc.format, vke::Use::Undefined, desc.mips };
        return make_ref<GpuImage>(GpuImage::Key{}, get_strong(), state, allocation);
    }
}
