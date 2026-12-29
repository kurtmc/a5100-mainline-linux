/* Certificates of company networks (EAP) are in Android's key store. This build does not reach it, so such networks do not work. Networks with a password do. */
#pragma once
#include <stdint.h>
static inline int keystore_get(const char *alias, size_t length, uint8_t **value) { *value = NULL; return -1; }
