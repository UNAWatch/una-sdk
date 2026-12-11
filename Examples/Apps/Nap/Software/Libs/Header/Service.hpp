/**
 ******************************************************************************
 * @file    Service.hpp
 * @brief   Nap background logic: the countdown, quiet mode and the alarm.
 ******************************************************************************
 */

#ifndef SERVICE_HPP
#define SERVICE_HPP

#include "Commands.hpp"
#include "NapSession.hpp"
#include "NapSleepEstimator.hpp"

#include "SDK/HomeWidget/HomeWidget.hpp"
#include "SDK/Kernel/Kernel.hpp"

class Service
{
public:
    explicit Service(SDK::Kernel &kernel);

    virtual ~Service() = default;

    void run();

private:
    void startNap(uint8_t presetIndex);
    void control(CustomMessage::NapAction action);
    void endNap();

    /// Turn the watch's sleep mode on for the nap, remembering what it was.
    void quietOn();
    /// Put sleep mode back the way the nap found it.
    void quietOff();

    void ring();
    void silence();

    /// Keep the home-screen countdown in step; may shorten @p sleepTime.
    void pumpWidget(uint32_t now, uint32_t &sleepTime);

    void sendState();

    SDK::Kernel       &mKernel;
    NapSession         mNap;
    NoSleepEstimator   mNoEstimator;
    INapSleepEstimator *mEstimator;
    SDK::HomeWidget    mWidget;

    uint8_t  mPresetIndex;
    bool     mGUIStarted;
    /// A ring that happened with the GUI closed, to show once it is up.
    bool     mPendingRing;
    uint32_t mNextRingMs;

    CustomMessage::Quiet mQuiet;
    /// True when the nap turned sleep mode on, so it turns it off again.
    /// Also true while a request to put sleep mode back is still to go out.
    bool     mQuietOwned;
    uint8_t  mQuietOffTries;
    /// When the last request to bring the GUI up was sent, ms.
    uint32_t mPendingRingMs;

    bool     mWidgetActive;
    int32_t  mLastWidgetSec;
};

#endif // SERVICE_HPP
