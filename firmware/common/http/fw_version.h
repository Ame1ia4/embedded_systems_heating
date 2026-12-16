#pragma once

#include <stdbool.h>

// Versions are "MAJOR.MINOR.PATCH", e.g. "1.2.10": three decimal numbers.
// True only if candidate is strictly newer than running. False if equal,
// older, or if either string is not a valid version: when in doubt, refuse.
bool fw_version_is_newer(const char *running, const char *candidate);
