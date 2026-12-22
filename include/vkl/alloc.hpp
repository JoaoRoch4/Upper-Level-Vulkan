#pragma once
#include "annotations.hpp"
#include "gpu_factory.hpp"
#include "image_state.hpp"
#include "ref_ptr.hpp"
#include "unique_ref.hpp"
#include "vk_types.hpp"
#include <expected>
#include <span>
#include <string>
#include <vk_mem_alloc.h>

namespace vkl
{
    class Allocator;

    class GpuBuffer final : public RefCounted<GpuBuffer>
    {
    public:
        class Key { Key() = default; friend class Allocator; };   // only the allocator creates buffers
        using vram_tag = void;                                       // may live in a vram_unique_ptr

        GpuBuffer(Key, ref_ptr<Allocator> owner, vk::Buffer buffer, vk::DeviceSize size, VmaAllocation allocation,
                  const VmaAllocationInfo& info) noexcept;
        ~GpuBuffer();

        [[nodiscard]] auto buffer() const noexcept -> vk::Buffer { return buffer_; }
        [[nodiscard]] auto mapped() const noexcept OWL_LIFETIMEBOUND -> std::span<std::byte> { return mapped_; }   ///< Empty if not mapped
        [[nodiscard]] auto size() const noexcept -> vk::DeviceSize { return size_; }               ///< As requested (allocation may be bigger)
        [[nodiscard]] auto owner() const noexcept OWL_LIFETIMEBOUND -> const ref_ptr<Allocator>& { return owner_; }

    private:
        ref_ptr<Allocator>   owner_;   // the allocator can't die while this buffer lives
        vk::Buffer           buffer_;
        vk::DeviceSize       size_;
        VmaAllocation        allocation_;
        std::span<std::byte> mapped_;
    };

    class GpuImage final : public RefCounted<GpuImage>
    {
    public:
        class Key { Key() = default; friend class Allocator; };
        using vram_tag = void;

        GpuImage(Key, ref_ptr<Allocator> owner, ImageState state, VmaAllocation allocation) noexcept;
        ~GpuImage();

        [[nodiscard]] auto image() const noexcept -> vk::Image { return state_.image(); }
        [[nodiscard]] auto state() noexcept OWL_LIFETIMEBOUND -> ImageState& { return state_; }
        [[nodiscard]] auto owner() const noexcept OWL_LIFETIMEBOUND -> const ref_ptr<Allocator>& { return owner_; }

    private:
        ref_ptr<Allocator> owner_;
        ImageState         state_;   // handle + size + format + current use
        VmaAllocation      allocation_;
    };

    class Allocator final : public RefCounted<Allocator>
    {
    public:
        class Key { Key() = default; friend class Allocator; };

        Allocator(Key, ref_ptr<GpuContext> ctx, VmaAllocator raw) noexcept;
        ~Allocator();

        [[nodiscard]] static auto create(ref_ptr<GpuContext> ctx) -> std::expected<ref_ptr<Allocator>, vk::Result>;

        [[nodiscard]] auto create_buffer(const BufferDesc& desc) -> std::expected<ref_ptr<GpuBuffer>, vk::Result>;
        [[nodiscard]] auto create_image(const ImageDesc& desc) -> std::expected<ref_ptr<GpuImage>, vk::Result>;

        /** Same objects, owned by one vram_unique_ptr: no ref counting, freed at the end of the owner's scope. */
        [[nodiscard]] auto create_buffer_unique(const BufferDesc& desc) -> std::expected<vram_unique_ptr<GpuBuffer>, vk::Result>;
        [[nodiscard]] auto create_image_unique(const ImageDesc& desc) -> std::expected<vram_unique_ptr<GpuImage>, vk::Result>;

        /** Live VMA allocations, all heaps: a leak or a double free shows up as a wrong number. */
        [[nodiscard]] auto allocation_count() const -> std::uint32_t;

        [[nodiscard]] auto handle() const noexcept -> VmaAllocator { return allocator_; }

        /**
         * GPU heap snapshot as VMA's JSON: every heap, block and allocation
         * with its name. deps/VulkanMemoryAllocator/tools/GpuMemDumpVis turns
         * it into a picture of the heaps (fragmentation, who holds what).
         */
        [[nodiscard]] auto stats_json(bool detailed = true) const -> std::string;
        [[nodiscard]] auto context() const noexcept OWL_LIFETIMEBOUND -> const ref_ptr<GpuContext>& { return ctx_; }

    private:
        ref_ptr<GpuContext> ctx_;   // keeps the device alive while the allocator exists
        VmaAllocator        allocator_;
    };
}
