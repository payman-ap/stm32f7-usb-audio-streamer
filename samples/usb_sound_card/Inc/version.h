/* Shown on the Settings page. Raise it for each version that goes to the main branch. */
#ifndef VERSION_H
#define VERSION_H

#define FIRMWARE_VERSION "1.1"

/* build.ps1 writes the Git commit into build_id.h; "+" means with changes not committed */
#if __has_include("build_id.h")
#include "build_id.h"
#else
#define BUILD_ID "unknown build"
#endif

#endif
