// Compiled as a separate third-party unit so stb's C-style code doesn't hit our strict warnings
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG   // drops the other decoders: smaller binary
#include <stb_image.h>
