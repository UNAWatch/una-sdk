#ifndef FRONTENDAPPLICATION_HPP
#define FRONTENDAPPLICATION_HPP

#include <gui_generated/common/FrontendApplicationBase.hpp>
#include "SDK/Port/TouchGFX/TouchGFXCommandProcessor.hpp"

class FrontendHeap;

#if defined(SIMULATOR)
#include "SDK/Simulator/Kernel/Kernel.hpp"
#include "SDK/Simulator/Components/InstanceSensorLayer.hpp"
#endif

using namespace touchgfx;

class FrontendApplication : public FrontendApplicationBase
{
public:
    FrontendApplication(Model& m, FrontendHeap& heap);
    virtual ~FrontendApplication() { }

    virtual void handleTickEvent()
    {
#if defined(SIMULATOR)
        SDK::Simulator::KernelHolder::Get().tick();
#endif
        SDK::TouchGFXCommandProcessor::GetInstance().callCustomMessageHandler();
        model.tick();
        FrontendApplicationBase::handleTickEvent();
    }

    // Get keys event in Model to simulate backend actions 
    void handleKeyEvent(uint8_t key)
    {
#if defined(SIMULATOR)
        Instance::SensorLayer::getInstance().handlerButtons(key);
        if (SDK::Simulator::KernelHolder::Get().keyFilter(key)) {
            model.handleKeyEvent(key);
            FrontendApplicationBase::handleKeyEvent(key);
        }
#else
        model.handleKeyEvent(key);
        FrontendApplicationBase::handleKeyEvent(key);
#endif
    }

    /// The Track screen, or first a pop-up that is waiting (gotoWaitingPopup()):
    /// the Track screen would otherwise draw for a frame before it, and a new
    /// step show on the faces before its card.
    void gotoTrackScreenNoTransition();

    /// Open the step card if a step started while another screen showed, else
    /// the first pop-up waiting (Model::waitingPopup()). False if none is.
    bool gotoWaitingPopup();

    /// Lap or Pause pressed on a pop-up over the Track screen: the pop-up
    /// closes and the button does what it does on the Track screen
    /// (TrackView::handleKeyEvent()). Pause (R1) opens the pause menu, which
    /// pauses the run. Lap (R2) takes a lap in a free run, and moves to the
    /// next phase or step in Intervals or a workout. Not on the lap pop-up of
    /// a lap taken in the pause menu, where the run is paused. True if @p key
    /// was one of the two.
    bool popupKey(uint8_t key);

private:
};

#endif // FRONTENDAPPLICATION_HPP
