// Engine log breadcrumbs.
//
// A dmLog listener keeps the last warnings and errors in a fixed ring buffer.
// Lua reads the buffer only when an event is captured. The listener runs on
// the log thread (desktop, mobile) or synchronously (HTML5), so it never
// touches Lua and only copies into the buffer under a mutex.
//
// A registered listener makes the engine format every line that passes the
// global log level, even in release. Release builds therefore raise the level
// to warnings, so print() and info lines still stop at one comparison.
#ifndef SENTINEL_LOG_CAPTURE_H
#define SENTINEL_LOG_CAPTURE_H

#include <cstdint>

#include "types.h"

namespace sentinel
{
    namespace log_capture
    {
        // Clears `capture` and creates its mutex. The listener has no user data,
        // so this module keeps the pointer until Shutdown.
        Result Init(LogCapture* capture);

        // Stops the capture and deletes the mutex.
        void Shutdown();

        // Clears the buffer and registers the listener once. `raise_level`
        // (release builds) lifts the global log level to warnings.
        // RESULT_UNAVAILABLE when Init failed.
        Result Start(bool raise_level);

        // Unregisters the listener and restores the log level.
        void Stop();

        // Entries are read under the lock, oldest first.
        // RESULT_UNAVAILABLE (and nothing locked) when Init failed.
        Result Lock();
        void Unlock();
        uint32_t GetCount();
        const LogEntry* GetEntry(uint32_t index);

        // Sentry breadcrumb level: "warning", "error", "fatal" or "info".
        const char* SeverityName(uint32_t severity);
    } // namespace log_capture
} // namespace sentinel

#endif // SENTINEL_LOG_CAPTURE_H
