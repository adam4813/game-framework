// The program's one copy of miniaudio and stb_vorbis. miniaudio decodes Ogg Vorbis only when it sees stb_vorbis's
// declarations first. stb_vorbis's body comes last, because the short macros it defines (L, C, R) would leak into
// miniaudio.
#define STB_VORBIS_HEADER_ONLY
#include <stb_vorbis.c>

#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio_config.hpp"

#undef STB_VORBIS_HEADER_ONLY
#include <stb_vorbis.c>
