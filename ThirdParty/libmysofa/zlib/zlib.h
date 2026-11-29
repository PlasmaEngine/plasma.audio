#pragma once

// libmysofa's gunzip.c needs zlib's inflate. plasma.audio gives it miniz instead, which provides the same names.
#include <miniz.h>
