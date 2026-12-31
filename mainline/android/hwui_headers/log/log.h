#pragma once
#include <android/log.h>
#include <stdarg.h>
#ifndef LOG_TAG
#define LOG_TAG "hwui"
#endif
#define ALOG_(p, ...) ((void)__android_log_print(p, LOG_TAG, __VA_ARGS__))
#define ALOGE(...) ALOG_(ANDROID_LOG_ERROR, __VA_ARGS__)
#define ALOGW(...) ALOG_(ANDROID_LOG_WARN, __VA_ARGS__)
#define ALOGI(...) ALOG_(ANDROID_LOG_INFO, __VA_ARGS__)
#define ALOGD(...) ((void)0)
#define ALOGV(...) ((void)0)
#define ALOGE_IF(c, ...) ((void)0)
#define ALOGW_IF(c, ...) ((void)0)
#define LOG_ALWAYS_FATAL(...) __builtin_trap()
#define LOG_ALWAYS_FATAL_IF(c, ...) ((void)((c) && (__builtin_trap(), 0)))
#define LOG_FATAL_IF(c, ...) ((void)0)
#define LOG_FATAL(...) ((void)0)
#define ALOG_ASSERT(...) ((void)0)
#define android_errorWriteLog(...) ((void)0)
