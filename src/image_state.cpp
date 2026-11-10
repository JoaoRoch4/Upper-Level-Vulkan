#include <vkl/image_state.hpp>

namespace vkl
{
    ImageState::ImageState(vk::Image image, vk::Extent2D extent, vk::Format format, vke::Use initial, std::uint32_t mips) noexcept
        : image_{ image }
        , extent_{ extent }
        , format_{ format }
        , current_{ initial }
        , mips_{ mips }
    {
    }

    /**
     * Moves the image to its next use. Records a barrier only when the
     * table says one is needed (a read after a read records nothing).
     * Returns whether a barrier was recorded, so tests can check it.
     */
    auto ImageState::use(vk::CommandBuffer cmd, vke::Use next) -> bool
    {
        const std::optional<Transition> t = barrier(current_, next);
        current_ = next;
        if (!t) return false;
        transition(cmd, image_, *t, mips_);
        return true;
    }

    /**
     * The image changed outside any command buffer, e.g. the swapchain
     * handed it back on acquire: its old contents and layout don't matter.
     */
    void ImageState::reset(vke::Use current) noexcept { current_ = current; }
}
