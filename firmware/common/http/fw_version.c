#include "fw_version.h"

#include <stddef.h>
#include <stdint.h>

#define VERSION_FIELDS 3
#define DECIMAL_BASE   10U

// Parses "MAJOR.MINOR.PATCH" into out[]; false if the string is not exactly that.
static bool parse_version(const char *s, uint32_t out[VERSION_FIELDS])
{
    if (s == NULL) {
        return false;
    }
    for (int field = 0; field < VERSION_FIELDS; field++) {
        if (*s < '0' || *s > '9') {
            return false;  // Empty field, sign, letter or space.
        }
        uint32_t value = 0;
        while (*s >= '0' && *s <= '9') {
            uint32_t digit = (uint32_t)(*s - '0');
            if (value > (UINT32_MAX - digit) / DECIMAL_BASE) {
                return false;  // Would overflow.
            }
            value = value * DECIMAL_BASE + digit;
            s++;
        }
        out[field] = value;
        char expected = (field < VERSION_FIELDS - 1) ? '.' : '\0';
        if (*s != expected) {
            return false;  // Wrong separator or trailing characters.
        }
        if (expected == '.') {
            s++;
        }
    }
    return true;
}

bool fw_version_is_newer(const char *running, const char *candidate)
{
    uint32_t run[VERSION_FIELDS];
    uint32_t cand[VERSION_FIELDS];

    if (!parse_version(running, run) || !parse_version(candidate, cand)) {
        return false;
    }
    for (int i = 0; i < VERSION_FIELDS; i++) {
        if (cand[i] != run[i]) {
            return cand[i] > run[i];
        }
    }
    return false;  // Equal.
}
