// Generic string, parsing and file helpers. Nothing here knows about GPUs or Lua.
#ifndef SENTINEL_UTILS_H
#define SENTINEL_UTILS_H

#include <cstdint>

#include "types.h"

namespace sentinel
{
    namespace utils
    {
        char ToLowerAscii(char c);

        // Case-insensitive (ASCII) substring search. False for a null or empty needle.
        bool ContainsNoCase(const char* haystack, const char* needle);

        // Copies `value` into `dst` when it is non-empty; otherwise leaves `dst` as is.
        void SetString(char* dst, uint32_t dst_size, const char* value);

        // SetString, but only while `dst` is still empty.
        void SetStringIfEmpty(char* dst, uint32_t dst_size, const char* value);

        // Copies the first `src_len` bytes of `src`, truncated to fit, and terminates.
        void CopyTruncated(char* dst, uint32_t dst_size, const char* src, uint32_t src_len);

        char* TrimLeft(char* value);
        void TrimRight(char* value);

        // Reads the first line of a text file without the line break.
        // RESULT_UNAVAILABLE when the file can't be opened, RESULT_NO_DATA when the line is empty.
        Result ReadFirstLine(const char* path, char* buffer, uint32_t buffer_size);

        // Parses a hexadecimal number like strtoul(text, &end, 16): skips leading
        // whitespace and accepts a "0x" prefix. `out_end` receives the first
        // unparsed character, or `text` when there were no digits.
        Result ParseHexU32(const char* text, uint32_t* out_value, const char** out_end);

        // Parses a decimal number like strtoull(text, 0, 10): skips leading whitespace.
        Result ParseDecimalU64(const char* text, uint64_t* out_value);

        // Parses a floating-point number like strtod(text, 0). 0 when there is none.
        Result ParseDouble(const char* text, double* out_value);
    } // namespace utils
} // namespace sentinel

#endif // SENTINEL_UTILS_H
