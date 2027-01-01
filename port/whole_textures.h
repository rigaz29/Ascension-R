/*
 * The whole versions of the textures the game first draws small (graphics.whole_textures). A level's WAD holds most
 * textures from level 2 down, a quarter as wide and high; levels 0 and 1 are in the .TS beside it, which the game
 * loads one texture at a time (docs/notes/2027-01-01-level-of-detail.md). Here they are read from the player's own
 * archives as soon as a small one is drawn, for the textures layer (textures.cpp), which hands them to the D3D12
 * backend: beside the game's memory, which is left as it is.
 */
#ifndef GOWA_WHOLE_TEXTURES_H
#define GOWA_WHOLE_TEXTURES_H

#include <stdint.h>
#include <functional>
#include <string>
#include <vector>

struct WholeTex {
    uint64_t part, whole;     /* the ids of the small version (part) and of the whole one (rsx_tex_replace.h) */
    uint16_t file;            /* k_stream_files' */
    uint8_t fmt;              /* 0x86, 0x87, 0x88: DXT1, DXT3, DXT5 */
    uint16_t w, h;            /* the whole one's */
    uint8_t top, levels;      /* levels the stream holds, and in all */
    uint32_t stream, rest;    /* where the stream's start in the .TS, and the others in the file */
};

/* Each small version the table knows. */
void whole_textures_each(const std::function<void(int i, const WholeTex& t)>& one);

/* What the whole versions take on the GPU, about: two levels' worth, the one played and the next. */
uint64_t whole_textures_bytes(void);

/* The USRDIR to read from. Nothing is opened before the first read. */
void whole_textures_from(const std::wstring& usrdir);

/* Texture i's chain, from any thread: its form (RSX_TEXPIC_BC*), its levels and their blocks. False, with the reason,
 * when the archives do not hold what the table says: another release's, or a changed file. */
bool whole_texture_read(int i, uint32_t* form, uint32_t* levels, std::vector<uint8_t>* chain, std::string* why);
bool whole_texture_read(const WholeTex& t, const std::string& file, uint32_t* form, uint32_t* levels,
                        std::vector<uint8_t>* chain, std::string* why);

const WholeTex& whole_texture(int i);

#endif
