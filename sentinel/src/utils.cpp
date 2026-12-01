#include "platform.h"
#include "utils.h"

#include <cstdio>
#include <cstring>

namespace sentinel
{
    namespace utils
    {
        namespace
        {
            bool IsSpace(char c)
            {
                return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
            }

            bool HexDigitValue(char c, uint32_t* out_value)
            {
                if (c >= '0' && c <= '9')
                {
                    *out_value = (uint32_t)(c - '0');
                    return true;
                }
                if (c >= 'a' && c <= 'f')
                {
                    *out_value = (uint32_t)(c - 'a' + 10);
                    return true;
                }
                if (c >= 'A' && c <= 'F')
                {
                    *out_value = (uint32_t)(c - 'A' + 10);
                    return true;
                }
                return false;
            }
        } // namespace

        char ToLowerAscii(char c)
        {
            return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
        }

        bool ContainsNoCase(const char* haystack, const char* needle)
        {
            if (!haystack || !needle || needle[0] == '\0')
            {
                return false;
            }

            for (const char* h = haystack; *h != '\0'; ++h)
            {
                const char* a = h;
                const char* b = needle;
                while (*a != '\0' && *b != '\0' && ToLowerAscii(*a) == ToLowerAscii(*b))
                {
                    ++a;
                    ++b;
                }
                if (*b == '\0')
                {
                    return true;
                }
            }
            return false;
        }

        void SetString(char* dst, uint32_t dst_size, const char* value)
        {
            if (value && value[0] != '\0' && dst != value)
            {
                snprintf(dst, dst_size, "%s", value);
            }
        }

        void SetStringIfEmpty(char* dst, uint32_t dst_size, const char* value)
        {
            if (dst[0] == '\0')
            {
                SetString(dst, dst_size, value);
            }
        }

        void CopyTruncated(char* dst, uint32_t dst_size, const char* src, uint32_t src_len)
        {
            uint32_t n = src_len < dst_size - 1 ? src_len : dst_size - 1;
            memcpy(dst, src, n);
            dst[n] = '\0';
        }

        char* TrimLeft(char* value)
        {
            while (value && (*value == ' ' || *value == '\t'))
            {
                ++value;
            }
            return value;
        }

        void TrimRight(char* value)
        {
            if (!value)
            {
                return;
            }

            uint32_t length = (uint32_t)strlen(value);
            while (length > 0 && (value[length - 1] == '\n' || value[length - 1] == '\r' || value[length - 1] == ' ' || value[length - 1] == '\t'))
            {
                value[--length] = '\0';
            }
        }

        Result ReadFirstLine(const char* path, char* buffer, uint32_t buffer_size)
        {
            FILE* file = fopen(path, "r");
            if (!file)
            {
                return RESULT_UNAVAILABLE;
            }

            bool ok = fgets(buffer, (int32_t)buffer_size, file) != 0;
            fclose(file);
            if (!ok)
            {
                return RESULT_NO_DATA;
            }

            uint32_t length = (uint32_t)strlen(buffer);
            while (length > 0 && (buffer[length - 1] == '\n' || buffer[length - 1] == '\r'))
            {
                buffer[--length] = '\0';
            }
            return length > 0 ? RESULT_OK : RESULT_NO_DATA;
        }

        Result ParseHexU32(const char* text, uint32_t* out_value, const char** out_end)
        {
            *out_value = 0;
            *out_end   = text;

            const char* cursor = text;
            while (IsSpace(*cursor))
            {
                ++cursor;
            }

            uint32_t digit = 0;
            if (cursor[0] == '0' && (cursor[1] == 'x' || cursor[1] == 'X') && HexDigitValue(cursor[2], &digit))
            {
                cursor += 2;
            }

            uint32_t value    = 0;
            const char* start = cursor;
            while (HexDigitValue(*cursor, &digit))
            {
                value = (value << 4) | digit;
                ++cursor;
            }

            if (cursor == start)
            {
                return RESULT_NO_DATA;
            }

            *out_value = value;
            *out_end   = cursor;
            return RESULT_OK;
        }

        Result ParseDecimalU64(const char* text, uint64_t* out_value)
        {
            *out_value = 0;

            const char* cursor = text;
            while (IsSpace(*cursor))
            {
                ++cursor;
            }

            uint64_t value    = 0;
            const char* start = cursor;
            while (*cursor >= '0' && *cursor <= '9')
            {
                value = value * 10 + (uint64_t)(*cursor - '0');
                ++cursor;
            }

            if (cursor == start)
            {
                return RESULT_NO_DATA;
            }

            *out_value = value;
            return RESULT_OK;
        }

        Result ParseDouble(const char* text, double* out_value)
        {
            *out_value = 0;
            if (!text || sscanf(text, "%lf", out_value) != 1)
            {
                *out_value = 0;
                return RESULT_NO_DATA;
            }
            return RESULT_OK;
        }
    } // namespace utils
} // namespace sentinel
