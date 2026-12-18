/**
 ******************************************************************************
 * @file    Service.hpp
 * @brief   ABC background logic: barometer to altitude and pressure, and
 *          magnetometer to a bearing while the compass face is up.
 ******************************************************************************
 */

#ifndef SERVICE_HPP
#define SERVICE_HPP

#include "AltitudeTracker.hpp"
#include "Commands.hpp"
#include "HeadingFilter.hpp"

#include "SDK/Kernel/KernelProviderService.hpp"
#include "SDK/SensorLayer/SensorConnection.hpp"
#include "SDK/SensorLayer/SensorDataBatch.hpp"

class Service
{
public:
    explicit Service(SDK::Kernel &kernel);

    virtual ~Service() = default;

    void run();

private:
    void readUnits();
    void connectBarometer();
    void disconnectAll();
    void setCompass(bool on);
    void onSdlNewData(uint16_t handle, SDK::Sensor::DataBatch &data);
    void onPressure(SDK::Sensor::DataBatch &data);
    bool onMagneticField(SDK::Sensor::DataBatch &data);
    void sendUpdate();

    SDK::Kernel             &mKernel;
    SDK::Sensor::Connection  mSensorPressure;
    SDK::Sensor::Connection  mSensorMag;
    SDK::Sensor::Connection  mSensorAccel;

    AltitudeTracker mTracker;
    HeadingFilter   mFilter;

    // Barometer
    /// Sea-level reference of the last pressure sample, Pa; 0 before one.
    float mSeaLevelPa;
    /// Altitude before tracking, smoothed as the kernel's own altimeter is.
    float mSmoothedAltM;
    bool  mHasSmoothed;
    float mPressureHpa;
    float mStartPressureHpa;
    bool  mHasPressure;
    bool  mStandardReference;
    bool  mImperial;

    // Compass: latest gravity, in the watch's own axes (only the direction
    // is used), and whether the face is up.
    float mAx;
    float mAy;
    float mAz;
    bool  mHasGravity;
    bool  mCompassOn;
    CustomMessage::HeadingStatus mHeading;

    bool  mGUIStarted;
};

#endif // SERVICE_HPP
