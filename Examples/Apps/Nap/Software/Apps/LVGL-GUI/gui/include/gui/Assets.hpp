/**
 ******************************************************************************
 * @file    Assets.hpp
 * @brief   Fonts generated into assets/fonts (see assets/assets.json).
 ******************************************************************************
 */

#ifndef ASSETS_HPP
#define ASSETS_HPP

#include "lvgl.h"

// The generated definitions are C, so the names must not be mangled. GCC
// leaves global variables unmangled anyway; MSVC (the PC simulator) does not.
#ifdef __cplusplus
extern "C" {
#endif

LV_FONT_DECLARE(poppins_italic_18);
LV_FONT_DECLARE(poppins_regular_18);
LV_FONT_DECLARE(poppins_semibold_30);
LV_FONT_DECLARE(poppins_semibold_60); // numbers and the colon

#ifdef __cplusplus
} // extern "C"
#endif

#endif // ASSETS_HPP
