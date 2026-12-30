#pragma once
#include <stdint.h>
#include <utils/Errors.h>
namespace android { struct Res_png_9patch { int8_t wasDeserialized; uint8_t numXDivs, numYDivs, numColors; uint32_t xDivsOffset, yDivsOffset; int32_t paddingLeft, paddingRight, paddingTop, paddingBottom; uint32_t colorsOffset; }; }
