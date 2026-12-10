#pragma once

// The one way this project includes miniaudio, so that miniaudio_impl.cpp and every user see the same switches. WAV is
// built in and Ogg Vorbis comes from stb_vorbis (miniaudio_impl.cpp); no asset uses MP3 or FLAC.
#define MA_NO_MP3
#define MA_NO_FLAC
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#include <miniaudio.h>
