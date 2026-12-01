#include "platform.h"
#include "log_capture.h"

#include <cstring>

#include <dmsdk/dlib/log.h>
#include <dmsdk/dlib/mutex.h>
#include <dmsdk/dlib/time.h>

#include "const.h"
#include "utils.h"

namespace sentinel
{
    namespace log_capture
    {
        namespace
        {
            LogCapture* g_Capture = 0;

            // Skips the "SEVERITY:DOMAIN: " prefix the engine adds to every line.
            const char* SkipLogPrefix(const char* text, const char* domain)
            {
                const char* colon = strchr(text, ':');
                if (!colon)
                {
                    return text;
                }
                size_t domain_len = strlen(domain);
                const char* after = colon + 1;
                if (strncmp(after, domain, domain_len) == 0 && after[domain_len] == ':' && after[domain_len + 1] == ' ')
                {
                    return after + domain_len + 2;
                }
                return text;
            }

            void OnLogLine(LogSeverity severity, const char* domain, const char* formatted_string)
            {
                if (severity < LOG_SEVERITY_WARNING || !formatted_string)
                {
                    return;
                }
                if (!domain)
                {
                    domain = "";
                }

                const char* message  = SkipLogPrefix(formatted_string, domain);
                uint32_t message_len = (uint32_t)strlen(message);
                while (message_len > 0 && (message[message_len - 1] == '\n' || message[message_len - 1] == '\r'))
                {
                    --message_len;
                }
                double timestamp = (double)dmTime::GetTime() / 1000000.0;

                LogCapture* capture = g_Capture;
                dmMutex::Lock(capture->m_Mutex);
                LogEntry* entry    = &capture->m_Entries[capture->m_Next];
                entry->m_Timestamp = timestamp;
                entry->m_Severity  = (uint32_t)severity;
                utils::CopyTruncated(entry->m_Domain, constants::LOG_DOMAIN_SIZE, domain, (uint32_t)strlen(domain));
                utils::CopyTruncated(entry->m_Message, constants::LOG_MESSAGE_SIZE, message, message_len);
                capture->m_Next = (capture->m_Next + 1) % constants::LOG_CAPACITY;
                if (capture->m_Count < constants::LOG_CAPACITY)
                {
                    ++capture->m_Count;
                }
                dmMutex::Unlock(capture->m_Mutex);
            }
        } // namespace

        Result Init(LogCapture* capture)
        {
            memset(capture, 0, sizeof(*capture));
            capture->m_Mutex = dmMutex::New();
            g_Capture        = capture;
            return capture->m_Mutex ? RESULT_OK : RESULT_UNAVAILABLE;
        }

        void Shutdown()
        {
            if (!g_Capture)
            {
                return;
            }

            // Unregistering waits for a listener call in progress, so the mutex can go after it.
            Stop();
            if (g_Capture->m_Mutex)
            {
                dmMutex::Delete(g_Capture->m_Mutex);
                g_Capture->m_Mutex = 0;
            }
            g_Capture = 0;
        }

        Result Start(bool raise_level)
        {
            LogCapture* capture = g_Capture;
            if (!capture || !capture->m_Mutex)
            {
                return RESULT_UNAVAILABLE;
            }

            dmMutex::Lock(capture->m_Mutex);
            capture->m_Next  = 0;
            capture->m_Count = 0;
            dmMutex::Unlock(capture->m_Mutex);

            if (raise_level && !capture->m_LevelRaised)
            {
                LogSeverity level = dmLogGetLevel();
                if (level < LOG_SEVERITY_WARNING)
                {
                    capture->m_SavedLevel  = level;
                    capture->m_LevelRaised = true;
                    dmLogSetLevel(LOG_SEVERITY_WARNING);
                }
            }

            if (!capture->m_Registered)
            {
                dmLogRegisterListener(OnLogLine);
                capture->m_Registered = true;
            }
            return RESULT_OK;
        }

        void Stop()
        {
            LogCapture* capture = g_Capture;
            if (!capture)
            {
                return;
            }

            if (capture->m_Registered)
            {
                dmLogUnregisterListener(OnLogLine);
                capture->m_Registered = false;
            }
            if (capture->m_LevelRaised)
            {
                dmLogSetLevel(capture->m_SavedLevel);
                capture->m_LevelRaised = false;
            }
        }

        Result Lock()
        {
            if (!g_Capture || !g_Capture->m_Mutex)
            {
                return RESULT_UNAVAILABLE;
            }
            dmMutex::Lock(g_Capture->m_Mutex);
            return RESULT_OK;
        }

        void Unlock()
        {
            dmMutex::Unlock(g_Capture->m_Mutex);
        }

        uint32_t GetCount()
        {
            return g_Capture->m_Count;
        }

        const LogEntry* GetEntry(uint32_t index)
        {
            uint32_t first = (g_Capture->m_Next + constants::LOG_CAPACITY - g_Capture->m_Count) % constants::LOG_CAPACITY;
            return &g_Capture->m_Entries[(first + index) % constants::LOG_CAPACITY];
        }

        const char* SeverityName(uint32_t severity)
        {
            switch (severity)
            {
                case LOG_SEVERITY_WARNING:
                    return "warning";
                case LOG_SEVERITY_ERROR:
                    return "error";
                case LOG_SEVERITY_FATAL:
                    return "fatal";
                default:
                    return "info";
            }
        }
    } // namespace log_capture
} // namespace sentinel
