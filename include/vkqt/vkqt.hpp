#pragma once
/**
 * vkqt: the vkl inside Qt (libvkqt.a). The only part of this project that
 * sees Qt; everything below it still doesn't.
 *
 * - Painter: what draws, with vkpipe and any other vkl call.
 * - Item: a Painter in a Qt Quick scene, on the device Quick::start() shares with Qt.
 * - Window: a Painter in a plain QVulkanWindow.
 *
 * Desktop only: on Android Qt Quick stays on OpenGL ES (vkg).
 */
#include "instance.hpp"
#include "painter.hpp"
#include "quick.hpp"
#include "window.hpp"
