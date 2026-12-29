#ifndef SDK_GUI_ACTIVITY_IDLE_HPP
#define SDK_GUI_ACTIVITY_IDLE_HPP

#include "SDK/GUI/Button.hpp"
#include "SDK/Kernel/Kernel.hpp"
#include "SDK/Messages/CommandMessages.hpp"

namespace SDK::GUI
{

// Owned by the GUI model, so returning from Settings cannot re-arm a reminder.
class ActivityIdle
{
public:
    enum class Screen { Other, Start, Summary };
    // UNAWatch/una-kernel-public#55 honors this GUI status without changing
    // the message ABI. Older launchers still return to the activity picker.
    static constexpr int kExitHome = 0x484F4D45; // "HOME" in RequestAppTerminate::code

    // Called only on the pre-start menu. The kernel sends press, click, release.
    // Swallow the click belonging to a dismissing press, including a Start click.
    bool consume(uint8_t key, const Kernel& kernel)
    {
        if (!Button::isButtonCode(key)) {
            return false;
        }
        const bool press = key == Button::L1_PRESS || key == Button::L2_PRESS ||
                           key == Button::R1_PRESS || key == Button::R2_PRESS;
        if (mSwallow && !press) {
            mSwallow = false;
            return true;
        }
        mSwallow = false;
        if (!mSeconds) {
            if (!mShown) {
                mScreen = Screen::Other;
            }
            return false;
        }
        // Start the grace period on dismissal, not on the following release.
        mSince = kernel.sys.getTimeMs();
        mSeconds = 0;
        mSwallow = press;
        return true;
    }

private:
    static constexpr uint32_t kReadyMs = 120000;
    static constexpr uint32_t kDismissedMs = 180000;
    static constexpr uint32_t kSummaryMs = 300000;
    static constexpr uint8_t kCountdownSeconds = 30;

    // Return true only when the GUI should close. Unsigned elapsed time also
    // works across a wrap of the watch's millisecond clock.
    template<class Display>
    bool tick(uint32_t now, Screen screen, bool fixed, Display display)
    {
        if (screen == Screen::Start && !mShown && !fixed) {
            screen = Screen::Other;
        }
        if (screen != mScreen) {
            mScreen = screen;
            mSince = now;
            mSeconds = 0;
        }
        const uint32_t elapsed = now - mSince;
        if (screen == Screen::Summary) {
            return elapsed >= kSummaryMs;
        }
        if (screen != Screen::Start) {
            return false;
        }
        if (mShown && !mSeconds) {
            return elapsed >= kDismissedMs;
        }
        if (!mShown) {
            if (elapsed < kReadyMs) {
                return false;
            }
            mShown = true;
            mSince = now; // Always give a full 30 seconds, even after a late frame.
        }
        const uint32_t age = now - mSince;
        if (age >= kCountdownSeconds * 1000u) {
            return true;
        }
        const uint8_t left = kCountdownSeconds - age / 1000;
        if (left != mSeconds) {
            mSeconds = left;
            display(left);
        }
        return false;
    }

public:
    template<class Listener>
    bool update(const Kernel& kernel, Listener& listener, bool inactive, bool fixed)
    {
        const Screen screen = inactive ? listener.idleScreen() : Screen::Other;
        if (screen == Screen::Other && mScreen == Screen::Other) {
            return false;
        }
        return tick(kernel.sys.getTimeMs(), screen, fixed, [&](uint8_t seconds) {
            // One short note at a time so dismissing leaves no queued pattern.
            if (seconds <= 10 || seconds % 3 == 0) {
                auto* beep = kernel.comm.allocateMessage<Message::RequestBuzzerPlay>();
                if (beep) {
                    beep->notesCount = 1;
                    beep->notes[0] = {250, 100};
                    kernel.comm.sendMessage(beep);
                    kernel.comm.releaseMessage(beep);
                }
            }
            listener.showReminder(seconds);
        });
    }

private:
    Screen mScreen = Screen::Other;
    uint32_t mSince = 0;
    uint8_t mSeconds = 0;
    bool mShown = false;
    bool mSwallow = false;
};

} // namespace SDK::GUI
#endif
