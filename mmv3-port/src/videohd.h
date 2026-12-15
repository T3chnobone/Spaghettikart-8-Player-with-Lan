// HD character videos (videohd.cpp): AI-upscaled frames for the Smacker videos the game plays into a
// texture page (the character portraits). tools/videos (upscale-videos.exe) makes the frames.
#pragma once
#include <stdint.h>

// From the Smacker hooks in dllmain.cpp.
void VideoHDOpen(void* smk, const char* name);   // SmackOpen succeeded
void VideoHDToBuffer(void* smk, int left, int top, int pitch, int height, const uint8_t* buf);
void VideoHDDoFrame(void* smk, int frame);        // frame index just decoded into the buffer
void VideoHDClose(void* smk);

// For ddraw_impl.cpp: the video playing into a texture page, if it has HD frames.
struct VideoHDInfo {
    int left, top, w, h;      // the video's place in the page (texels)
    int pitch;                // the page buffer's pitch (bytes, 8 bits per texel)
    const uint8_t* buf;       // the page buffer Smacker decodes into
    int frame;                // the frame now in the buffer
};
bool VideoHDGet(VideoHDInfo& v);
// RGBA of HD frame n (loaded ahead on a worker thread; loaded now if it is not ready yet).
// Stays valid until the next VideoHDFrame call.
const uint32_t* VideoHDFrame(int n, int& w, int& h);
