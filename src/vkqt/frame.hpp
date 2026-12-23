#pragma once
// What Item and Window have in common: the images a Painter draws into and
// the recording around it. Private to libvkqt.
#include <vkqt/painter.hpp>
#include <vkl/alloc.hpp>
#include <vkl/gpu_factory.hpp>
#include <QString>

namespace vkqt::detail
{
    /** Vulkan guarantees 4 for every color format that can be drawn into. */
    inline constexpr vk::SampleCountFlagBits samples = vk::SampleCountFlagBits::e4;

    /** An image that is drawn into, with its view. */
    class Attachment final : public vkl::RefCounted<Attachment>
    {
    public:
        class Key { Key() = default; friend class Attachment; };

        [[nodiscard]] static auto create(const vkl::ImageDesc& desc) -> Result<vkl::ref_ptr<Attachment>>;

        Attachment(Key, vkl::ref_ptr<vkl::GpuImage> image, vk::UniqueImageView view) noexcept;

        [[nodiscard]] auto state() noexcept OWL_LIFETIMEBOUND -> vkl::ImageState& { return image_->state(); }
        [[nodiscard]] auto view() const noexcept -> vk::ImageView { return *view_; }

    private:
        vkl::ref_ptr<vkl::GpuImage> image_;
        vk::UniqueImageView         view_;   // after image_: destroyed before it
    };

    /**
     * Records the painter's frame: drawn into 'many' (multisampled), averaged
     * into 'picture', which ends in Use::ColorTarget whether the painter
     * succeeds or not. What it is used for next is the caller's barrier.
     */
    [[nodiscard]] auto record(vkl::Cmd cmd, Painter& painter, Attachment& many, vkl::ImageState& picture,
                              vk::ImageView picture_view, const Canvas& canvas) -> Result<void>;

    /** "llvmpipe (...) | Vulkan 1.3": what the driver property says when all is well. */
    [[nodiscard]] auto describe(const vkl::GpuContext& gpu) -> QString;

    /** Writes the full report to Qt's log and returns the one line for the driver property. */
    [[nodiscard]] auto report(const Error& error) -> QString;
}
