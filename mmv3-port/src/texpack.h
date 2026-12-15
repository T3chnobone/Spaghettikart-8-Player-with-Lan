// HD texture packs and texture dumping (texpack.cpp).
#pragma once
#include <stdint.h>
#include <vector>

void TexPackScan();                                     // (re)reads the textures\ folder
bool TexPackHas(uint64_t hash);                         // a replacement file exists for this hash
const uint32_t* TexPackGet(uint64_t hash, int& w, int& h); // decoded RGBA (cached), nullptr if none
void TexPackDump(uint64_t hash, const uint32_t* rgba, int w, int h); // queue textures\dump\<hash>.png
void TexBleedTransparent(uint32_t* rgba, int w, int h); // colour of alpha-0 texels from their neighbours
bool TexLoadPng(const char* path, std::vector<uint32_t>& px, int& w, int& h);
