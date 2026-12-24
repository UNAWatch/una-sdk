/**
 ******************************************************************************
 * @file    Service.cpp
 * @brief   Nap background logic: the countdown, quiet mode and the alarm.
 *
 * A nap runs in the service, so it carries on with the app closed: the home
 * screen shows the countdown, and the alarm brings the app back up.
 *
 * For the length of the nap the app holds the watch's sleep mode on, as the
 * Sleep entry of the top menu would, so phone notifications do not wake the
 * user. The nap's own alarm is not muted by it. At the end the app releases
 * its hold and the kernel puts sleep mode back to what the user or the
 * schedule wants; the kernel also releases it if the app stops early.
 ******************************************************************************
 */

#include "Service.hpp"

#include "SDK/Kernel/KernelProviderService.hpp"
#include "SDK/Messages/CommandMessages.hpp"
#include "SDK/Messages/MessageGuard.hpp"

#include <cstdio>

#define LOG_MODULE_PRX      "Service"
#define LOG_MODULE_LEVEL    LOG_LEVEL_INFO
#include "SDK/UnaLogger/Logger.h"

namespace {

/// How long the service waits for the GUI to come up after launch.
constexpr uint32_t kStartupGraceMs = 5000;

/// How long to wait for the kernel to take the sleep mode hold, ms. It answers
/// at once; this only bounds a kernel too busy to.
constexpr uint32_t kQuietAnswerMs = 1000;

/// The alarm repeats this often until it is answered, ms.
constexpr uint32_t kRingRepeatMs = 10000;

constexpr uint32_t kIdlePollMs = 1000;

} // namespace

Service::Service(SDK::Kernel &kernel)
    : mKernel(SDK::KernelProviderService::GetInstance().getKernel())
    , mEstimator(&mNoEstimator)
    , mWidget(mKernel)
    , mPresetIndex(NapSession::kDefaultIndex)
    , mGUIStarted(false)
    , mPendingRing(false)
    , mNextRingMs(0)
    , mQuiet(CustomMessage::Quiet::Off)
    , mNapOpen(false)
    , mPendingRingMs(0)
    , mWidgetActive(false)
    , mLastWidgetSec(-1)
{
    (void)kernel;
}

void Service::run()
{
    LOG_INFO("thread started\n");

    const uint32_t startTime = mKernel.sys.getTimeMs();

    while (true) {
        const uint32_t now = mKernel.sys.getTimeMs();
        uint32_t sleepTime = kIdlePollMs;

        if (mNap.tick(now)) {
            ring();
        }
        if (mNap.state() == NapSession::State::Ringing) {
            if (static_cast<int32_t>(now - mNextRingMs) >= 0) {
                ring();
            }
        } else if (mNap.state() == NapSession::State::Done && mNapOpen) {
            // The alarm rang out unanswered: the nap is over all the same.
            endNap();
            sendState();
        }

        if (mNap.state() == NapSession::State::Napping) {
            const uint32_t left = mNap.remainingMs(now);
            if (left < sleepTime) {
                sleepTime = left;
            }
        }

        // Nothing to keep the service alive: no screen and no nap. Exit after
        // the grace period that lets a just-launched GUI come up. Stopping
        // also releases any sleep mode hold left behind.
        if (!mGUIStarted && !mNap.isActive() && !mPendingRing &&
            now - startTime > kStartupGraceMs) {
            LOG_INFO("Idle and GUI closed, exiting service\n");
            break;
        }

        pumpWidget(now, sleepTime);

        SDK::MessageBase *msg;
        if (!mKernel.comm.getMessage(msg, sleepTime)) {
            continue;
        }

        switch (msg->getType()) {
        case SDK::MessageType::COMMAND_APP_STOP:
            LOG_INFO("Force exit from the application\n");
            silence();
            quietOff();
            mWidget.stop();
            mKernel.comm.releaseMessage(msg);
            return;

        case SDK::MessageType::COMMAND_APP_NOTIF_GUI_RUN:
            LOG_INFO("GUI is now running\n");
            mGUIStarted = true;
            mPendingRing = false;
            sendState();
            break;

        case SDK::MessageType::COMMAND_APP_NOTIF_GUI_STOP:
            // A nap carries on with the screen closed; the loop above ends
            // the service once there is no nap left to keep.
            LOG_INFO("GUI has stopped\n");
            mGUIStarted = false;
            if (mNap.state() == NapSession::State::Done) {
                mNap.clear();
            }
            break;

        case CustomMessage::NAP_START:
            startNap(static_cast<CustomMessage::NapStart *>(msg)->presetIndex);
            break;

        case CustomMessage::NAP_CONTROL:
            control(static_cast<CustomMessage::NapControl *>(msg)->action);
            break;

        default:
            break;
        }
        mKernel.comm.releaseMessage(msg);
    }

    mWidget.stop();
}

void Service::startNap(uint8_t presetIndex)
{
    if (presetIndex >= NapSession::kPresetCount) {
        presetIndex = NapSession::kDefaultIndex;
    }
    mPresetIndex = presetIndex;

    const uint32_t now = mKernel.sys.getTimeMs();
    if (!mNap.start(now, NapSession::kPresetsMin[presetIndex])) {
        return;
    }
    LOG_INFO("nap of %u min\n", static_cast<unsigned>(mNap.plannedMin()));

    mNapOpen = true;
    mEstimator->onNapStart(now);
    quietOn();
    sendState();
}

void Service::control(CustomMessage::NapAction action)
{
    const uint32_t now = mKernel.sys.getTimeMs();

    switch (action) {
    case CustomMessage::NapAction::Snooze:
        if (mNap.snooze(now)) {
            silence();
        }
        break;

    case CustomMessage::NapAction::Stop:
        if (mNap.stop(now)) {
            endNap();
        }
        break;

    case CustomMessage::NapAction::Clear:
        if (mNap.state() == NapSession::State::Done) {
            mNap.clear();
        }
        break;
    }
    sendState();
}

void Service::endNap()
{
    mNapOpen = false;
    mPendingRing = false;
    silence();
    quietOff();
    mEstimator->onNapEnd(mKernel.sys.getTimeMs());
    LOG_INFO("nap ended after %u min\n", static_cast<unsigned>(mNap.nappedMin()));
}

void Service::quietOn()
{
    auto request = SDK::make_msg<SDK::Message::RequestSleepModeSet>(mKernel, true);
    if (request && request.send(kQuietAnswerMs) && request.ok()) {
        mQuiet = CustomMessage::Quiet::On;
    } else {
        LOG_WARNING("sleep mode request not taken\n");
        mQuiet = CustomMessage::Quiet::Off;
    }
}

void Service::quietOff()
{
    // Release the hold even if the request to take it looked lost: releasing
    // one the app does not have changes nothing. If this release does not go
    // out, the kernel still releases the hold when the service stops.
    mQuiet = CustomMessage::Quiet::Off;
    auto request = SDK::make_msg<SDK::Message::RequestSleepModeSet>(mKernel, false);
    if (!request || !request.send()) {
        LOG_WARNING("sleep mode release not sent\n");
    }
}

void Service::ring()
{
    const uint32_t now = mKernel.sys.getTimeMs();
    mNextRingMs = now + kRingRepeatMs;

    if (auto bl = SDK::make_msg<SDK::Message::RequestBacklightSet>(mKernel)) {
        bl->brightness = 100;
        bl->autoOffTimeoutMs = 4000;
        bl.send();
    }

    if (auto vibro = SDK::make_msg<SDK::Message::RequestVibroPlay>(mKernel)) {
        vibro->notes[0].effect = SDK::Message::RequestVibroPlay::Effect::ALERT_750MS_100;
        vibro->notes[1].pause  = 250;
        vibro->notes[2].effect = SDK::Message::RequestVibroPlay::Effect::ALERT_750MS_100;
        vibro->notes[3].pause  = 250;
        vibro->notes[4].effect = SDK::Message::RequestVibroPlay::Effect::ALERT_750MS_100;
        vibro->notesCount = 5;
        vibro.send();
    }

    if (auto buzzer = SDK::make_msg<SDK::Message::RequestBuzzerPlay>(mKernel)) {
        for (uint32_t i = 0; i < 5; ++i) {
            buzzer->notes[i].volume = (i % 2 == 0) ? 100 : 0;
            buzzer->notes[i].time   = (i % 2 == 0) ? 750 : 250;
        }
        buzzer->notesCount = 5;
        buzzer.send();
    }

    if (mGUIStarted) {
        sendState();
    } else if (!mPendingRing || now - mPendingRingMs >= kRingRepeatMs) {
        // Bring the app up so the alarm can be answered. Ask again on a later
        // ring if this request failed or the GUI never said it was running.
        auto run = SDK::make_msg<SDK::Message::RequestAppRunGui>(mKernel);
        mPendingRing = run && run.send();
        mPendingRingMs = now;
    }
}

void Service::silence()
{
    // Empty play messages stop the buzzer and the vibration.
    if (auto buzzer = SDK::make_msg<SDK::Message::RequestBuzzerPlay>(mKernel)) {
        buzzer.send();
    }
    if (auto vibro = SDK::make_msg<SDK::Message::RequestVibroPlay>(mKernel)) {
        vibro.send();
    }
}

void Service::pumpWidget(uint32_t now, uint32_t &sleepTime)
{
    // Only with the app closed: with it open the countdown is on its screen.
    const bool active = !mGUIStarted && mNap.state() == NapSession::State::Napping;

    if (!active) {
        if (mWidgetActive) {
            mWidget.stop();
            mWidgetActive = false;
            mLastWidgetSec = -1;
        }
        return;
    }

    if (!mWidgetActive) {
        // The kernel shows the countdown only after START; try again on the
        // next pass if it did not go out.
        if (!mWidget.start()) {
            return;
        }
        mWidgetActive = true;
        mLastWidgetSec = -1;
    }

    const uint32_t remMs = mNap.remainingMs(now);
    uint32_t toNextSec = remMs % 1000u;
    if (toNextSec == 0u) {
        toNextSec = 1000u;
    }
    if (toNextSec < sleepTime) {
        sleepTime = toNextSec;
    }

    const int32_t secs = static_cast<int32_t>((remMs + 999u) / 1000u);
    if (secs == mLastWidgetSec) {
        return;
    }
    mLastWidgetSec = secs;

    // The current countdown, not the planned nap: after a snooze the bar runs
    // over the snooze, from full.
    const uint32_t totalMs = mNap.legMs();
    float percent = 0.0f;
    if (totalMs > 0u) {
        const uint32_t rem = (remMs < totalMs) ? remMs : totalMs;
        percent = 100.0f * static_cast<float>(rem) / static_cast<float>(totalMs);
    }

    char buf[12];
    std::snprintf(buf, sizeof(buf), "%02u:%02u",
                  static_cast<unsigned>(secs / 60) % 100u, static_cast<unsigned>(secs % 60));
    mWidget.update(SDK::Message::WIDGET_SHOW_TEXT | SDK::Message::WIDGET_SHOW_PERCENT |
                       SDK::Message::WIDGET_PROGRESS_FROM_END,
                   percent, buf);
}

void Service::sendState()
{
    if (!mGUIStarted) {
        return;
    }

    auto msg = SDK::make_msg<CustomMessage::NapStateMsg>(mKernel);
    if (!msg) {
        return;
    }

    CustomMessage::NapState &s = msg->nap;
    s.state         = mNap.state();
    s.quiet         = mQuiet;
    s.presetIndex   = mPresetIndex;
    s.snoozes       = mNap.snoozes();
    s.plannedMin    = mNap.plannedMin();
    s.nappedMin     = mNap.nappedMin();
    s.sleepOnsetMin = mEstimator->sleepOnsetMin();
    s.sleptMin      = mEstimator->sleptMin();
    s.startTick     = mNap.startMs();
    s.endTick       = mNap.endMs();
    msg.send();
}
