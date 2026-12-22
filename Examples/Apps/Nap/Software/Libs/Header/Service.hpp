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

    /// Hold the watch's sleep mode on for the nap.
    void quietOn();
    /// Release the nap's hold; the kernel puts sleep mode back.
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
    /// A nap was started and endNap() has not run for it yet. Kept apart
    /// from mQuiet, which stays Off when the hold was not taken.
    bool     mNapOpen;
    /// When the last request to bring the GUI up was sent, ms.
    uint32_t mPendingRingMs;

    bool     mWidgetActive;
    int32_t  mLastWidgetSec;
};

#endif // SERVICE_HPP
