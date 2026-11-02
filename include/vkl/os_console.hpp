#pragma once
#include <cstdio>
#include <string_view>

namespace vkl::os
{
    /** True when 'stream' is an interactive terminal (isatty / a Windows console). */
    [[nodiscard]] auto is_terminal(std::FILE* stream) noexcept -> bool;

    /**
     * Makes ANSI escapes (colors, OSC 8 links) work on 'stream'. POSIX
     * terminals always understand them; a Windows console needs
     * ENABLE_VIRTUAL_TERMINAL_PROCESSING (Windows 10+). False = don't style.
     */
    [[nodiscard]] auto enable_ansi(std::FILE* stream) noexcept -> bool;

    /**
     * Writes UTF-8 text. A Windows console gets it as UTF-16 (WriteConsoleW):
     * its code page is rarely UTF-8, and box-drawing characters would come
     * out as garbage through fputs. Everything else gets the bytes as they are.
     */
    void write_text(std::FILE* stream, std::string_view utf8) noexcept;
}
