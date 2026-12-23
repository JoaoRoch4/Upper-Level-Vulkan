#pragma once
#include "annotations.hpp"
#include "alloc.hpp"
#include "barrier.hpp"
#include "image_state.hpp"
#include "ref_ptr.hpp"
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <mutex>
#include <ranges>
#include <span>
#include <string_view>
#include <type_traits>
#include <vector>

namespace vkl
{
    /**
     * References kept alive until a command buffer has finished on the GPU.
     * Type-erased: each entry is the object plus a function that releases it
     * as its real type, so one list holds buffers, images, textures...
     * Whoever owns the list (a frame slot, a GpuThread slot, a CmdBuffer)
     * clears it right after its fence or ticket confirms completion.
     */
    class KeepList
    {
    public:
        KeepList() noexcept = default;
        ~KeepList() { clear(); }

        KeepList(KeepList&& other) noexcept : items_{ std::move(other.items_) } {}
        auto operator=(KeepList&& other) noexcept -> KeepList&
        {
            clear();
            items_ = std::move(other.items_);
            return *this;
        }
        KeepList(const KeepList&) = delete;
        auto operator=(const KeepList&) -> KeepList& = delete;

        template <Intrusive T>
        void add(ref_ptr<T> ref)
        {
            if (!ref) return;
            const T* raw = ref.detach();   // the list now owns this reference
            items_.push_back(Item{ raw, &release_as<T> });
        }

        /** Drops every reference; objects whose last owner this was retire now. */
        void clear() noexcept
        {
            auto items = std::move(items_);   // moved out first: a release may add to a list again
            items_.clear();
            for (const Item& item : items) item.release(item.object);
        }

        [[nodiscard]] auto size() const noexcept -> std::size_t { return items_.size(); }

    private:
        struct Item
        {
            const void* object;
            void (*release)(const void*) noexcept;   // knows the real type behind 'object'
        };

        /** One instantiation per kept type: the cast back is exact, never a guess. */
        template <typename T>
        static void release_as(const void* object) noexcept
        {
            static_cast<const T*>(object)->release();
        }

        std::vector<Item> items_;
    };

    /** Ends a dynamic-rendering pass when it goes out of scope. */
    class RenderScope
    {
    public:
        explicit RenderScope(vk::CommandBuffer cmd) noexcept : cmd_{ cmd } {}
        ~RenderScope() { cmd_.endRendering(); }
        RenderScope(const RenderScope&) = delete;   // returned by value through guaranteed elision only
        auto operator=(const RenderScope&) -> RenderScope& = delete;

    private:
        vk::CommandBuffer cmd_;
    };

    /** A named region for RenderDoc / Nsight / validation messages; nothing in Release. */
    class LabelScope
    {
    public:
        LabelScope(vk::CommandBuffer cmd, std::string_view name);
        ~LabelScope();
        LabelScope(const LabelScope&) = delete;
        auto operator=(const LabelScope&) -> LabelScope& = delete;

    private:
        vk::CommandBuffer cmd_;
        bool              open_;
    };

    /** One color attachment for Cmd::render: where to draw and what to start from. */
    struct VKL_REFLECT RenderTarget
    {
        vk::ImageView        view;                                                  ///< Image to draw into
        vk::Extent2D         extent;                                                ///< Render area, from (0, 0)
        vk::AttachmentLoadOp load  = vk::AttachmentLoadOp::eClear;                  ///< eLoad keeps what is there
        vk::ClearColorValue  clear = vk::ClearColorValue{ 0.0F, 0.0F, 0.0F, 1.0F };   ///< Used when load is eClear
        vk::ImageView        resolve{};   ///< Set when 'view' is multisampled: gets the average, and the samples are dropped
    };

    /**
     * The command buffer every vkl recording hands out.
     *
     * It IS a vk::CommandBuffer (public base): every Vulkan-Hpp call works
     * as before (cmd.draw(...)), and it converts to one wherever a plain
     * handle is expected. On top: the operations that used to need a page
     * of barrier and struct code, and keep(), which ties an object's
     * lifetime to this buffer's completion on the GPU.
     */
    class Cmd : public vk::CommandBuffer
    {
    public:
        Cmd() noexcept = default;   // null, like vk::CommandBuffer{}
        Cmd(vk::CommandBuffer cmd, KeepList* keep OWL_LIFETIMEBOUND) noexcept : vk::CommandBuffer{ cmd }, keep_{ keep } {}

        /** Barrier from the image's tracked use to 'next' (if one is needed). */
        auto use(ImageState& image, vke::Use next) const -> bool { return image.use(*this, next); }

        void blit_fit(ImageState& src, ImageState& dst) const;

        /*
         * Buffer writes below end with a barrier on 'dst': the next command,
         * in this buffer or a later one, can read or write it with no extra
         * code. Sync validation caught the bare version at once (upload, then
         * copy out of the same buffer: READ_AFTER_WRITE). Cost: one barrier
         * per call; for hundreds of small writes, record them raw and put
         * one barrier at the end.
         */
        void fill(const GpuBuffer& dst, std::uint32_t value = 0) const;
        void copy(const GpuBuffer& src, const GpuBuffer& dst) const;   ///< min(src, dst) bytes

        /**
         * CPU data -> 'dst', through a staging buffer this call creates and
         * keeps until the GPU is done. Recording only: the bytes are copied
         * into staging now, the GPU copy runs at submit.
         */
        template <std::ranges::contiguous_range R>
            requires std::is_trivially_copyable_v<std::ranges::range_value_t<R>>
        auto upload(const R& data, const ref_ptr<GpuBuffer>& dst) const -> std::expected<void, vk::Result>
        {
            return upload_bytes(std::as_bytes(std::span{ data }), dst);
        }

        /** GPU writes so far become visible to the CPU (needed before reading mapped memory). */
        void to_host() const;

        /** Begins dynamic rendering into one color target; ends when the scope dies. */
        [[nodiscard]] auto render(const RenderTarget& target) const -> RenderScope;
        [[nodiscard]] auto label(std::string_view name) const -> LabelScope { return LabelScope{ *this, name }; }

        /** 'ref' lives at least until this command buffer has finished on the GPU. */
        template <Intrusive T>
        void keep(ref_ptr<T> ref) const
        {
            if (keep_ != nullptr) keep_->add(std::move(ref));
        }

        /** A unique owner gives its object up to the buffer: it dies right after the GPU is done. */
        template <Intrusive T>
        void keep(unique_ref<T> owner) const
        {
            keep(std::move(owner).share());
        }

        [[nodiscard]] auto can_keep() const noexcept -> bool { return keep_ != nullptr; }

    private:
        void written(vk::Buffer buffer) const;   // transfer write -> any later access
        [[nodiscard]] auto upload_bytes(std::span<const std::byte> bytes, const ref_ptr<GpuBuffer>& dst) const
            -> std::expected<void, vk::Result>;

        KeepList* keep_ = nullptr;   // owned by whoever handed this buffer out
    };

    // A Cmd must convert like the handle it is: c(cmd) -> VkCommandBuffer, never the struct path
    static_assert(Handle<Cmd> && !NativeStruct<Cmd>);
    static_assert(std::is_same_v<decltype(c(Cmd{})), VkCommandBuffer>);

    /**
     * Full memory barrier, recorded last in every vkl submission (frames,
     * GpuThread jobs, CmdBuffer). Memory freed after one submission can be
     * reused by any other on the queue; a barrier's second scope reaches
     * everything later in submission order, so the next user of that memory
     * is ordered after these writes. Sync validation caught the bare case:
     * a GpuThread job's fillBuffer, then a CmdBuffer filling a new buffer at
     * the same address: WRITE_AFTER_WRITE. Cost: one barrier per submit.
     */
    void finish_writes(vk::CommandBuffer cmd);

    /** A recycled one-shot pool + buffer + fence; lives in GpuContext's CmdCache. */
    struct CmdSlot
    {
        vk::UniqueCommandPool   pool;    // first: freed last, after the buffer
        vk::UniqueCommandBuffer cmd;
        vk::UniqueFence         done;
        KeepList                keep;
    };

    class Pending;

    /**
     * A command buffer you can just declare:
     *
     *     vkl::CmdBuffer cmd;                  // global device, recording already
     *     cmd.upload(data, buffer);
     *     std::move(cmd).submit().wait();
     *
     * The pool/buffer/fence come from a cache in the GpuContext, so after the
     * first few uses no Vulkan object is created. Any thread may use one; a
     * cached slot is only ever recorded by one CmdBuffer at a time.
     * For a steady stream of work, a GpuThread is the better tool.
     */
    class CmdBuffer : public Cmd
    {
    public:
        CmdBuffer();                                     ///< On vkl::global::gpu
        explicit CmdBuffer(ref_ptr<GpuContext> ctx);
        ~CmdBuffer();

        CmdBuffer(CmdBuffer&& other) noexcept;
        auto operator=(CmdBuffer&&) -> CmdBuffer& = delete;   // keep it simple: one buffer, one variable
        CmdBuffer(const CmdBuffer&) = delete;
        auto operator=(const CmdBuffer&) -> CmdBuffer& = delete;

        /** Did the constructor get a buffer? On failure every call is a no-op and submit reports it. */
        [[nodiscard]] auto status() const noexcept -> vk::Result { return status_; }

        /** Ends and submits; the Pending waits in its destructor if nobody waited before. */
        [[nodiscard]] auto submit() && -> Pending;

        /** submit + wait, for code that needs the result right away. */
        [[nodiscard]] auto run() && -> std::expected<void, vk::Result>;

    private:
        ref_ptr<GpuContext>      ctx_;
        std::unique_ptr<CmdSlot> slot_;
        vk::Result               status_;
    };

    /** A submitted CmdBuffer. Like std::future from std::async: its destructor waits. */
    class Pending
    {
    public:
        Pending(ref_ptr<GpuContext> ctx, std::unique_ptr<CmdSlot> slot, vk::Result status) noexcept;
        ~Pending();
        Pending(Pending&&) noexcept = default;
        auto operator=(Pending&&) -> Pending& = delete;
        Pending(const Pending&) = delete;
        auto operator=(const Pending&) -> Pending& = delete;

        [[nodiscard]] auto wait(std::uint64_t timeout_ns = UINT64_MAX) -> std::expected<void, vk::Result>;
        [[nodiscard]] auto finished() const -> bool;

    private:
        void recycle() noexcept;

        ref_ptr<GpuContext>      ctx_;
        std::unique_ptr<CmdSlot> slot_;   // empty once waited and recycled
        vk::Result               status_;
    };
}
