// Names Dawn's Metal backend uses that the macOS 13.3 SDK lacks, with Apple's values, so Dawn builds on macOS 13.
// triplets/x64-osx.cmake force-includes it into the dawn port. The macOS 14 SDK and later skip it: drop it when
// macOS 13 is no longer supported.
#pragma once

#if defined(__OBJC__)
#include <Availability.h>
#if __MAC_OS_X_VERSION_MAX_ALLOWED < 140000
// Global scope: Dawn has an MTLGPUFamily of its own.
#define MTLGPUFamilyApple9 ((::MTLGPUFamily) 1009)
#define MTLBindingAccessReadOnly MTLArgumentAccessReadOnly
#define kCVPixelFormatType_Lossless_420YpCbCr10PackedBiPlanarFullRange ((OSType) '&xf0')
#endif
#endif
