#include "shaders.hpp"

#include <vkc/vkc.hpp>

#include <filesystem>

auto translate_shaders() -> std::string
{
    const auto built = vkc::build(std::filesystem::path{ VKL_CUBE_SOURCES },
                                  { .output = std::filesystem::path{ VKL_CUBE_GLES }, .gles = true });
    return built ? std::string{} : built.error().report();
}
