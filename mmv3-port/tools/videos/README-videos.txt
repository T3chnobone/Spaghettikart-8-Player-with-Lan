MMV3 video upscaler 1.0 (upscale-videos.exe)
============================================

Makes the character portrait videos sharp: upscales every frame of them with Real-ESRGAN AI, once,
on your graphics card. MMV3 0.9.4 or later then shows the HD frames while the videos play. Sound,
timing and lip sync stay as they were.

Needs: a GPU with a Vulkan driver (any NVIDIA, AMD or Intel GPU from the last ten years with a
current driver), the game installed with its STREAMS folder and SMACKW32.DLL (the MMV3 setup copies
both), and about 0.5 to 1 GB of free disk space.

How to use
----------
1. Unzip this download into the game's textures folder, e.g. MMV3\textures, so that
   upscale-videos.exe sits next to the realesrgan folder (and upscale.exe).
2. Double-click upscale-videos.exe. It shows what it found; press Enter to start.
   It writes MMV3\videos\streams\<character>\<video>\00000.jpg, 00001.jpg, ...
   Videos that are done already are skipped, so you can close it and run it again later.
3. Start the game. HD TEXTURE PACKS (F1 > GRAPHICS) must be on, and hd_videos = 1 in mmv3.ini
   (both are the default).

Options (command line, optional)
--------------------------------
upscale-videos.exe [streams folder] [--scale 2|3|4] [--model NAME] [--quality 50-100]
                   [--gpu N] [--tile N] [--redo] [--yes]
  streams folder  if the videos are not in MMV3\streams (e.g. D:\STREAMS on the CD)
  --scale         4 (default) suits 1080p and up; 2 or 3 save disk space
  --model         realesrgan-x4plus (default, sharpest), realesrgan-x4plus-anime (flatter, cleaner),
                  realesr-animevideov3 (much faster, a little softer)
  --quality       JPEG quality of the saved frames, default 92
  --redo          make every video again (e.g. after changing the model)
  --tile 100      if the GPU runs out of memory
  --yes           start without asking and close when done

To undo: delete the MMV3\videos folder, or set hd_videos = 0 in mmv3.ini.
Details of every run are in upscale-videos-log.txt.
