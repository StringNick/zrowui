// Linux and Windows compile HarfBuzz from here. Android takes the `Link` of Linux too, and links the archive of `lib/<target>`.
#if (defined(__linux__) && !defined(__ANDROID__)) || defined(_WIN32)
#ifndef _WIN32
#define HAVE_PTHREAD 1
#endif
#include "harfbuzz/harfbuzz.cc"
#endif
