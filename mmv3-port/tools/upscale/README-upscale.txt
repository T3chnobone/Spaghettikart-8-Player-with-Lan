Texture Upscaler 1.2 (for MMV3 and any other game)
=====================================================

Upscales a folder of textures 2x, 3x or 4x with Real-ESRGAN, on the graphics card, offline.
Needs a GPU with a Vulkan driver (any NVIDIA, AMD or Intel GPU from the last ten years with a
current driver). Reads PNG, JPG, TGA, BMP and DDS (DXT1/DXT3/DXT5 and uncompressed). Each image
keeps its name, subfolder and format; DDS files are saved as PNG.

How to use
----------
1. Unzip anywhere, keeping upscale.exe next to the realesrgan folder.
   For MMV3, unzip into MMV3\textures (next to the dump folder): it then uses
   dump -> upscaled by itself.
2. Double-click upscale.exe. A menu shows:
     I  Input folder    the folder with the textures (subfolders are included)
     O  Output folder   where to save them (A = back to automatic)
     S  Scale           2x, 3x or 4x (or press 2, 3, 4)
     M  Model           which AI model (see below)
     F  Format          same as the input, or always PNG
   I and O open a folder picker. Press Enter to start.
   You can also drop a folder onto upscale.exe to use it as the input.
3. The images are saved in a subfolder named for the scale:
     <output>\2x   <output>\3x   <output>\4x
   The automatic output folder is "upscaled" next to a "dump" folder (MMV3), or
   "<input folder>_upscaled" next to any other folder.
4. If some images are already upscaled at that scale, it asks:
     R = Replace them    S = Skip them (only do the new ones)

Your choices are saved in upscale.ini and used again next time.

For MMV3: start the game with HD TEXTURE PACKS on (F1 > GRAPHICS, on by default). MMV3
0.7.8 loads textures\upscaled\2x, 3x and 4x and uses the largest copy of each texture
(upscaled_scale = 2, 3 or 4 in MMV3.ini picks another).
For other games: copy the upscaled images to wherever that game or emulator loads texture packs
from (for example Dolphin's Load\Textures\<game id>, PCSX2's textures\<serial>\replacements,
or a mod's texture folder), as that game's instructions say.

Models
------
realesrgan-x4plus        best all-round, for photo-like textures (wood, cloth, stone, food)
realesrgan-x4plus-anime  clean flat colours and sharp lines (menus, text, cartoon art)
realesr-animevideov3     much faster, a little softer
The two x4plus models only work at 4x; for 2x and 3x their 4x result is scaled down carefully,
which looks better than upscaling 2x directly.

Command line (optional)
-----------------------
upscale.exe [input folder] [output folder] [--scale 2|3|4] [--model NAME] [--png] [--redo] [--yes]
--yes starts without the menu and skips images that are already done (add --redo to replace them).

Other settings in upscale.ini
-----------------------------
gpu  = -1   which GPU (0, 1, ...) on PCs with two; -1 picks one
tile = 0    set to 200 or 100 if the GPU runs out of memory
wrap = 1    treat images as tiling, so repeated textures stay seamless (harmless for others)
menu = 1    0 = start straight away with the saved settings

Texture atlases (new in 1.2)
----------------------------
Many game textures are atlases: one page holds several separate tiles or pictures (Micro
Machines V3's track and menu pages hold 80x80 floor tiles). Upscaled as one picture, each tile
picked up a thin line of its neighbour in the atlas along its edges, which shows in the game as
lines between tiles. upscale.exe now finds the boundaries between the tiles, upscales each tile
on its own and puts the page back together. cells = 0 in upscale.ini turns this off.
To fix textures made with an older version, run it again and choose R (Replace).

How it treats transparency
--------------------------
Real-ESRGAN on its own only blurs the transparency channel and lets the colour of invisible
pixels leak into edges. upscale.exe fills invisible pixels with the colour of their neighbours
first, upscales the transparency with the AI as a separate image, and keeps hard on/off edges
for textures that only had on/off transparency.

If something goes wrong
-----------------------
"did not produce any images": update the graphics driver; Vulkan support comes with it.
"Model file missing": copy the realesrgan folder from the zip again.
Details of every run are in upscale-log.txt next to upscale.exe.

Credits and licences
--------------------
Real-ESRGAN by Xintao Wang et al. (BSD 3-Clause), https://github.com/xinntao/Real-ESRGAN
realesrgan-ncnn-vulkan (MIT), based on ncnn by Tencent (BSD 3-Clause) and realsr-ncnn-vulkan
by nihui. The licence texts are in the realesrgan folder. vcomp140.dll is the Microsoft
OpenMP runtime, redistributed as part of the Visual C++ runtime.
upscale.exe uses stb_image and stb_image_write by Sean Barrett (public domain).
