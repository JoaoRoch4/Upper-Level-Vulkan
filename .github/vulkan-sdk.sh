#!/usr/bin/env bash
# The Vulkan SDK's validation layer and slangc, from LunarG, checked: Ubuntu's
# layer is of Vulkan 1.3, and the vkl is of 1.4 (the user, 2026-12-26: "E
# usa vulkan 1.4"). Only those: the whole SDK is over 1 GB.
#
#   vulkan-sdk.sh <folder>      what it is used by, to add to the environment
set -euo pipefail

version=1.4.370.0
sha256=bb620dd5874ca198e07aebaff9a5824af6dc15074927dc93c43dc525bf42fdc4
file=vulkansdk-linux-x86_64-$version.tar.xz

folder=$(mkdir -p "$1" && cd "$1" && pwd)
if [ ! -f "$folder/$version" ]; then
  curl -fsSL --retry 5 -o "$folder/$file" \
    "https://sdk.lunarg.com/sdk/download/$version/linux/$file"
  echo "$sha256  $folder/$file" | sha256sum -c --quiet - >&2
  tar -xJf "$folder/$file" -C "$folder" --strip-components=2 --wildcards \
    "$version/x86_64/lib/libVkLayer_khronos_validation.so" \
    "$version/x86_64/lib/libslang*" \
    "$version/x86_64/share/vulkan/explicit_layer.d/VkLayer_khronos_validation.json" \
    "$version/x86_64/bin/slangc"
  rm "$folder/$file"
  touch "$folder/$version"
fi
echo "VK_LAYER_PATH=$folder/share/vulkan/explicit_layer.d"
echo "LD_LIBRARY_PATH=$folder/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
echo "PATH=$folder/bin:$PATH"
