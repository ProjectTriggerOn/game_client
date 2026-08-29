// The only TU that may define MINIAUDIO_IMPLEMENTATION, so the header's
// implementation compiles once and its warnings stay out of other TUs.
// Vendored version: 0.11.25
//
// Windows-only and WAV-only, so every other backend and decoder is cut.
#define MA_ENABLE_ONLY_SPECIFIC_BACKENDS
#define MA_ENABLE_WASAPI

#define MA_NO_MP3
#define MA_NO_FLAC
#define MA_NO_ENCODING
#define MA_NO_GENERATION

#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"
