Colour grading LUTs for MMV3

Put 3D LUT images here as PNG files. They appear in F1 > GRAPHICS > COLOUR GRADING under their
file name (or set color_grade = <name without .png> in mmv3.ini). Supported layouts:
- a strip of N tiles of N x N (for example 1024x32 or 4096x64): x = blue * N + red, y = green
- 512x512: 8x8 tiles of 64x64, tile = blue, x/y in the tile = red/green
Start from a neutral LUT, colour it in an image editor together with a screenshot, and save.
