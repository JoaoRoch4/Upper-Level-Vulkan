#pragma once

#include <string>

/**
 * The cube's GLSL, translated to GLES by vkc into the build folder (only what
 * changed). Empty, or why it failed. Apart from the rest: vkc brings Vulkan's
 * headers, which the drawing never sees; a phone app ships the .gles instead.
 */
[[nodiscard]] auto translate_shaders() -> std::string;
