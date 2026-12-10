/**
 ******************************************************************************
 * @file    Screen.hpp
 * @brief   Base class of every Track Run screen.
 *
 * A Screen owns one LVGL screen object (lv_obj_create(nullptr)), receives the
 * kernel's button codes through LV_EVENT_KEY on that object, and is the
 * Model's listener while it is on display. This plays the role TouchGFX's
 * View + Presenter pair play in the Run app, collapsed into one class:
 * onShow() is the presenter's activate(), onHide() its deactivate().
 ******************************************************************************
 */

#ifndef SCREEN_HPP
#define SCREEN_HPP

#include <cstdint>

#include "lvgl.h"

#include "gui/model/Model.hpp"
#include "gui/model/ModelListener.hpp"

class Screen : public ModelListener
{
public:
    explicit Screen(Model& model);
    virtual ~Screen();

    Screen(const Screen&)            = delete;
    Screen& operator=(const Screen&) = delete;

    /// Create the LVGL screen object and its widgets (calls build()).
    void create();

    /// Delete the LVGL screen object and everything on it.
    void destroy();

    /// The LVGL screen object, or nullptr before create() / after destroy().
    lv_obj_t* root() const { return mRoot; }

    /// Called after this screen has become the active one and the Model is bound.
    virtual void onShow() {}

    /// Called just before the screen is replaced; store navigation state here.
    virtual void onHide() {}

    /// Called with an SDK::GUI::Button code (click, press or release).
    virtual void onKey(uint8_t code) { (void)code; }
    /// Whatever screen is showing, a track that didn't start gives way to the
    /// "not started" result, which leads back to the main screen.
    void onTrackStartFailed() override;
    /// Likewise, settings that could not be saved give way to the "not
    /// saved" notice, which leads to the main screen.
    void onSettingsSaveFailed() override;

protected:
    /// Populate mRoot with widgets. mRoot exists and is styled as the background.
    virtual void build() = 0;

    Model&    mModel;
    lv_obj_t* mRoot = nullptr;

private:
    static void keyEventCb(lv_event_t* e);
};

#endif // SCREEN_HPP
