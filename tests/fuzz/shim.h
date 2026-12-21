/* force-included by build.sh: POSIX names missing from the MSVC CRT */
#ifndef FUZZ_SHIM_H
#define FUZZ_SHIM_H
#include <string.h>
#define strcasecmp _stricmp
#define strncasecmp _strnicmp
#endif
