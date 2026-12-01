// Platform groups shared by all Sentinel sources. Include first: it must come
// before any system header (WIN32_LEAN_AND_MEAN).
#ifndef SENTINEL_PLATFORM_H
#define SENTINEL_PLATFORM_H

#if defined(DM_PLATFORM_WINDOWS) && !defined(WIN32_LEAN_AND_MEAN)
#define WIN32_LEAN_AND_MEAN
#endif

#if defined(DM_PLATFORM_LINUX) || defined(DM_PLATFORM_ANDROID) || defined(DM_PLATFORM_WINDOWS)
#define SENTINEL_HAS_VULKAN_QUERY 1
#endif
#if defined(DM_PLATFORM_LINUX) || defined(DM_PLATFORM_ANDROID) || defined(DM_PLATFORM_IOS)
#define SENTINEL_HAS_DLSYM_GL 1
#endif
#if defined(DM_PLATFORM_OSX) || defined(DM_PLATFORM_IOS)
#define SENTINEL_HAS_APPLE 1
#endif
#if defined(DM_PLATFORM_LINUX) || defined(DM_PLATFORM_ANDROID)
#define SENTINEL_HAS_PROCFS 1
#endif

#endif // SENTINEL_PLATFORM_H
