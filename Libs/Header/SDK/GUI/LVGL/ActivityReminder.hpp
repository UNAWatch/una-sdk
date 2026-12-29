#ifndef SDK_LVGL_ACTIVITY_REMINDER_HPP
#define SDK_LVGL_ACTIVITY_REMINDER_HPP

#include "SDK/GUI/LVGL/Draw.hpp"

namespace SDK::LVGL
{

// The menu's root owns the overlay. Create it only if the reminder fires.
class ActivityReminder
{
public:
    void show(lv_obj_t* root, const lv_font_t* body, const lv_font_t* digits, uint8_t seconds)
    {
        if (!mOverlay) {
            mOverlay = Draw::container(root, 0, 0, 240, 240);
            lv_obj_set_style_bg_color(mOverlay, lv_color_black(), 0);
            lv_obj_set_style_bg_opa(mOverlay, LV_OPA_COVER, 0);
            Draw::label(mOverlay, body, "Exiting in", 0, 43, 240);
            mSeconds = Draw::label(mOverlay, digits, "", 0, 72, 240, LV_TEXT_ALIGN_CENTER, 0xFFAA00);
            Draw::label(mOverlay, body, "Any button to stay", 0, 162, 240);
        }
        lv_label_set_text_fmt(mSeconds, "%d", seconds);
    }

    void hide()
    {
        if (mOverlay) {
            Draw::setHidden(mOverlay, true);
        }
    }

private:
    lv_obj_t* mOverlay = nullptr;
    lv_obj_t* mSeconds = nullptr;
};

} // namespace SDK::LVGL
#endif
