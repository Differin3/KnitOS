/* KnitOS configuration for the vendored miniz sources.
   Only the raw deflate/inflate + CRC-32 core is enabled (no stdio, time, or
   miniz ZIP archive APIs).  See README.md in this directory. */
#ifndef KNIT_MINIZ_PORT_H
#define KNIT_MINIZ_PORT_H

#ifndef MINIZ_NO_STDIO
#define MINIZ_NO_STDIO
#endif
#ifndef MINIZ_NO_TIME
#define MINIZ_NO_TIME
#endif
#ifndef MINIZ_NO_ARCHIVE_APIS
#define MINIZ_NO_ARCHIVE_APIS
#endif
#ifndef MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#endif
#ifndef TDEFL_LESS_MEMORY
#define TDEFL_LESS_MEMORY 1
#endif

#include "miniz.h"

#endif
