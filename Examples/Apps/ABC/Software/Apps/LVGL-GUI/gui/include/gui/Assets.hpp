/**
 ******************************************************************************
 * @file    Assets.hpp
 * @brief   Fonts generated into assets/fonts (see assets/assets.json).
 *
 * The faces and sizes are the UNA activity apps' (Poppins): italic 18 for
 * titles and labels, SemiBold for values.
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
LV_FONT_DECLARE(poppins_italic_20);   // N, E, S, W only
LV_FONT_DECLARE(poppins_regular_18);
LV_FONT_DECLARE(poppins_semibold_20);
LV_FONT_DECLARE(poppins_semibold_30); // numbers, hPa and inHg
LV_FONT_DECLARE(poppins_semibold_40); // numbers and the degree sign
LV_FONT_DECLARE(poppins_semibold_60); // numbers

#ifdef __cplusplus
} // extern "C"
#endif

#endif // ASSETS_HPP
