# Dark Rock 02

By Amal Kumar, from Poly Haven (https://polyhaven.com/a/dark_rock_02), CC0. The 1K maps:

- `diff`: the color (sRGB), as it came in the user's `dark_rock_02_1k.blend.zip`.
- `nor_gl`: the normals, from the zip's EXR, saved as JPEG (quality 95, 4:4:4). Read it with OpenEXR: ffmpeg 6.1 reads the roughness of the same zip as zeros.
- `arm`: ambient occlusion (red), roughness (green) and metalness (blue) in one picture, Poly Haven's own file. Its green matches the zip's roughness.

The zip's displacement map isn't used: the cube's faces stay flat.
