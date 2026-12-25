#pragma once
#include <vkc/error.hpp>
#include <vkl/cmd.hpp>

namespace vkqt
{
    using vkc::Error;
    using vkc::ErrorKind;
    template <typename T>
    using Result = vkc::Result<T>;

    /** What a Painter draws into, the same for its whole life: its pipelines are made for this. */
    struct Surface
    {
        vk::Format              format;    ///< Of the color attachment (UNORM: Qt takes the values as they are)
        vk::SampleCountFlagBits samples;   ///< Averaged into the picture when the Painter is done
    };

    /** One frame's picture. */
    struct Canvas
    {
        vk::Extent2D extent;        ///< In pixels
        float        pixel_ratio;   ///< Pixels for each of Qt's units (devicePixelRatio)
    };

    /**
     * Whoever draws. The same one works in a Qt Quick item (vkqt::Item) and in
     * a window without QML (vkqt::Window), and never sees Qt.
     *
     * It holds the pipelines, textures and samplers, and is destroyed only
     * after the GPU has finished with them. What changes with each frame
     * goes through cmd.keep(), as in any vkl recording.
     */
    class Painter
    {
    public:
        Painter() = default;
        virtual ~Painter() = default;
        Painter(const Painter&) = delete;
        auto operator=(const Painter&) -> Painter& = delete;

        /**
         * What the frame needs drawn or computed elsewhere first (a picture its
         * shaders read): called before paint(), with no rendering open, so it may
         * open its own with cmd.render(). Nothing, unless overridden.
         */
        [[nodiscard]] virtual auto prepare(vkl::Cmd /*cmd*/, const Canvas& /*canvas*/) -> Result<void> { return {}; }

        /**
         * Records one frame. Rendering is already open and the canvas is transparent: only
         * bind and draw, with Canvas::extent as the viewport. Write the colors as Qt Quick has
         * them: sRGB, multiplied by their alpha (DrawState::premultiplied).
         * An error ends the drawing for good and shows up in the host's driver text.
         */
        [[nodiscard]] virtual auto paint(vkl::Cmd cmd, const Canvas& canvas) -> Result<void> = 0;
    };
}
