/* The NDK has the ordinary log, but not the security log, where wpa_supplicant puts a refused certificate. */
#pragma once
#include <android/log.h>
#define android_errorWriteLog(tag, text) ((void)(tag), (void)(text))
