/**
 ******************************************************************************
 * @file    Service.cpp
 * @brief   ABC background logic: barometer to altitude and pressure, and
 *          magnetometer to a bearing while the compass face is up.
 *
 * The altitude is worked out here from the PRESSURE channel, against the
 * sea-level reference (P0) that comes with each sample. The watch sets P0 from
 * the reference location the phone app sends; until one has arrived it is the
 * standard atmosphere, and the screen says so. The kernel's ALTIMETER channel
 * is not used: it is the standard-atmosphere pressure altitude and does not
 * take P0. Because the altitude and its reference come from the same sample,
 * a new reference is known the moment it applies, and the tracker is moved by
 * exactly the change instead of counting it as a climb.
 *
 * The bearing is worked out by the SDK's own MagneticField parser, tilt-
 * compensated with the accelerometer. Calibration belongs to the watch
 * (Settings > Sensors > Compass): an uncalibrated magnetometer gives no
 * direction, and the screen says so instead of pointing somewhere wrong.
 * The magnetometer and accelerometer run only while the compass face is up.
 ******************************************************************************
 */

#include "Service.hpp"

#include "SDK/Messages/CommandMessages.hpp"
#include "SDK/Messages/MessageGuard.hpp"
#include "SDK/Messages/SensorLayerMessages.hpp"
#include "SDK/SensorLayer/DataParsers/SensorDataParserAccelerometer.hpp"
#include "SDK/SensorLayer/DataParsers/SensorDataParserMagneticField.hpp"
#include "SDK/SensorLayer/DataParsers/SensorDataParserPressure.hpp"

#define LOG_MODULE_PRX      "Service"
#define LOG_MODULE_LEVEL    LOG_LEVEL_INFO
#include "SDK/UnaLogger/Logger.h"

#include <cmath>

namespace {

/// One altitude a second: enough for a walker, and the barometer's own pace.
constexpr float kBaroPeriodMs = 1000.0f;

/// Ten bearings a second is smooth on a 240 px face and cheap for the parts.
constexpr float kCompassPeriodMs = 100.0f;

/// The standard atmosphere's sea-level pressure, Pa.
constexpr float kStandardSeaLevelPa = AltitudeTracker::kStandardSeaLevelPa;

/// A change of P0 smaller than this is not a new reference, Pa.
constexpr float kP0ChangePa = 0.5f;

/// Smoothing of the altitude, the same as the kernel's own altimeter: the new
/// value weighs 1 - kAltAlpha.
constexpr float kAltAlpha = 0.3f;

} // namespace

Service::Service(SDK::Kernel &kernel)
    : mKernel(SDK::KernelProviderService::GetInstance().getKernel())
    , mSensorPressure(SDK::Sensor::Type::PRESSURE, kBaroPeriodMs, 0)
    , mSensorMag(SDK::Sensor::Type::MAGNETIC_FIELD, kCompassPeriodMs, 0)
    , mSensorAccel(SDK::Sensor::Type::ACCELEROMETER, kCompassPeriodMs, 0)
    , mSeaLevelPa(0.0f)
    , mSmoothedAltM(0.0f)
    , mHasSmoothed(false)
    , mPressureHpa(0.0f)
    , mStartPressureHpa(0.0f)
    , mHasPressure(false)
    // Until a pressure sample shows a reference from the phone, the altitude
    // is the standard atmosphere's and is shown as not calibrated.
    , mStandardReference(true)
    , mImperial(false)
    , mAx(0.0f)
    , mAy(0.0f)
    , mAz(1.0f)
    , mHasGravity(false)
    , mCompassOn(false)
    , mHeading(CustomMessage::HeadingStatus::Off)
    , mGUIStarted(false)
{
    (void)kernel;
}

void Service::run()
{
    LOG_INFO("thread started\n");

    while (true) {
        SDK::MessageBase *msg;
        if (mKernel.comm.getMessage(msg, 1000)) {
            switch (msg->getType()) {
            case SDK::MessageType::COMMAND_APP_STOP:
                LOG_INFO("Force exit from the application\n");
                disconnectAll();
                mKernel.comm.releaseMessage(msg);
                return;

            case SDK::MessageType::COMMAND_APP_NOTIF_GUI_RUN:
                LOG_INFO("GUI is now running\n");
                mGUIStarted = true;
                readUnits();
                connectBarometer();
                sendUpdate();
                break;

            case SDK::MessageType::COMMAND_APP_NOTIF_GUI_STOP:
                // Everything here belongs to the open screen: release the
                // sensors and end, so nothing is left powered behind the user.
                LOG_INFO("GUI has stopped, exiting service\n");
                mGUIStarted = false;
                disconnectAll();
                mKernel.comm.releaseMessage(msg);
                return;

            case SDK::MessageType::EVENT_SENSOR_LAYER_DATA: {
                auto event = static_cast<SDK::Message::Sensor::EventData *>(msg);
                SDK::Sensor::DataBatch data(event->data, event->count,
                                            event->stride);
                onSdlNewData(event->handle, data);
            } break;

            case CustomMessage::RESET_SESSION:
                // Climb and descent only: the barometer's change still counts
                // from when the app opened, as its face says.
                mTracker.resetTotals();
                sendUpdate();
                break;

            case CustomMessage::SET_COMPASS:
                setCompass(static_cast<CustomMessage::SetCompass *>(msg)->on);
                sendUpdate();
                break;

            default:
                break;
            }

            mKernel.comm.releaseMessage(msg);
        }
    }
}

void Service::readUnits()
{
    if (auto msg = SDK::make_msg<SDK::Message::RequestSystemSettings>(mKernel)) {
        if (msg.send(100) && msg.ok()) {
            mImperial = msg->imperialUnits;
        }
    }
}

void Service::connectBarometer()
{
    mTracker.reset();
    mHasPressure = false;
    mHasSmoothed = false;
    mSeaLevelPa = 0.0f;
    mSensorPressure.connect();
}

void Service::disconnectAll()
{
    setCompass(false);
    mSensorPressure.disconnect();
}

void Service::setCompass(bool on)
{
    if (on == mCompassOn) {
        return;
    }
    mCompassOn = on;
    if (on) {
        mFilter.reset();
        mHasGravity = false;
        mHeading = CustomMessage::HeadingStatus::Waiting;
        mSensorAccel.connect();
        mSensorMag.connect();
    } else {
        mSensorMag.disconnect();
        mSensorAccel.disconnect();
        mHeading = CustomMessage::HeadingStatus::Off;
    }
}

void Service::onSdlNewData(uint16_t handle, SDK::Sensor::DataBatch &data)
{
    if (data.size() == 0) {
        return;
    }

    if (mSensorPressure.matchesDriver(handle)) {
        onPressure(data);
        sendUpdate();
        return;
    }

    if (mSensorAccel.matchesDriver(handle)) {
        // The newest sample: gravity from a moment ago is the attitude of a
        // moment ago.
        SDK::SensorDataParser::Accelerometer parser(data[data.size() - 1]);
        float x, y, z;
        if (parser.getXYZ(x, y, z)) {
            mAx = x;
            mAy = y;
            mAz = z;
            mHasGravity = true;
        }
        return;
    }

    if (mSensorMag.matchesDriver(handle) && onMagneticField(data)) {
        sendUpdate();
    }
}

void Service::onPressure(SDK::Sensor::DataBatch &data)
{
    for (size_t i = 0; i < data.size(); ++i) {
        SDK::SensorDataParser::Pressure parser(data[i]);
        const float pa = parser.getPressure();
        if (!std::isfinite(pa) || pa <= 0.0f) {
            continue;
        }
        mPressureHpa = pa / 100.0f;
        if (!mHasPressure) {
            mStartPressureHpa = mPressureHpa;
        }
        mHasPressure = true;

        float p0 = parser.getP0();
        if (!std::isfinite(p0) || p0 <= 0.0f) {
            p0 = kStandardSeaLevelPa;
        }
        mStandardReference = std::fabs(p0 - kStandardSeaLevelPa) < kP0ChangePa;

        // A new reference: the same air now reads at another altitude. Move
        // what is kept by exactly that, at this pressure, so it is not
        // counted as climbing (or as vertical speed).
        if (mSeaLevelPa > 0.0f && std::fabs(p0 - mSeaLevelPa) >= kP0ChangePa) {
            const float deltaM = AltitudeTracker::altitudeM(pa, p0)
                               - AltitudeTracker::altitudeM(pa, mSeaLevelPa);
            if (std::isfinite(deltaM)) {
                mTracker.shift(deltaM);
                mSmoothedAltM += deltaM;
                LOG_INFO("new sea-level reference, altitude moved %.1f m\n",
                         static_cast<double>(deltaM));
            }
        }
        mSeaLevelPa = p0;

        const float altM = AltitudeTracker::altitudeM(pa, p0);
        if (!std::isfinite(altM)) {
            continue;
        }
        mSmoothedAltM = mHasSmoothed ? mSmoothedAltM * kAltAlpha + altM * (1.0f - kAltAlpha)
                                     : altM;
        mHasSmoothed = true;
        mTracker.add(mSmoothedAltM, parser.getTimestamp());
    }

#if defined(ABC_SIM_COMPASS)
    // The PC simulator has no magnetometer. For screenshots it builds with
    // this switch, and the compass shows a fixed bearing instead, or the
    // uncalibrated state with ABC_SIM_COMPASS_UNCALIBRATED.
    if (mCompassOn) {
#if defined(ABC_SIM_COMPASS_UNCALIBRATED)
        mHeading = CustomMessage::HeadingStatus::NotCalibrated;
#else
        mFilter.add(245.0f);
        mHeading = CustomMessage::HeadingStatus::Ok;
#endif
    }
#endif
}

bool Service::onMagneticField(SDK::Sensor::DataBatch &data)
{
    bool moved = false;
    bool anyValid = false;
    bool anyBearing = false;
    bool anyCalibrated = false;

    for (size_t i = 0; i < data.size(); ++i) {
        SDK::SensorDataParser::MagneticField parser(data[i]);
        if (!parser.isDataValid()) {
            continue;
        }
        anyValid = true;
        if (!parser.isCalibrated()) {
            continue;
        }
        anyCalibrated = true;

        float bearing = 0.0f;
        bool ok;
        if (mHasGravity) {
            ok = parser.getAzimuthDegTilted(mAx, mAy, mAz, bearing);
        } else {
            ok = parser.isAzimuthValid();
            bearing = parser.getAzimuthDeg();
        }
        if (!ok) {
            continue;
        }

        anyBearing = true;
        moved = mFilter.add(bearing) || moved;
    }

    // A batch with no valid sample says nothing about calibration: keep what
    // the screen shows rather than send the user to the calibration menu.
    if (!anyValid) {
        return false;
    }

    const CustomMessage::HeadingStatus status =
            anyBearing ? CustomMessage::HeadingStatus::Ok
          : anyCalibrated ? CustomMessage::HeadingStatus::NoBearing
                          : CustomMessage::HeadingStatus::NotCalibrated;

    if (status != mHeading) {
        mHeading = status;
        return true;
    }
    return moved;
}

void Service::sendUpdate()
{
    if (!mGUIStarted) {
        return;
    }

    auto update = SDK::make_msg<CustomMessage::AbcUpdate>(mKernel);
    if (!update) {
        return;
    }

    CustomMessage::AbcState &s = update->state;
    s.hasAltitude = mTracker.hasValue();
    s.altitudeM = mTracker.current();
    s.ascentM = mTracker.ascent();
    s.descentM = mTracker.descent();
    s.hasSpeed = mTracker.verticalSpeed(s.verticalSpeedMpm);
    s.hasPressure = mHasPressure;
    s.pressureHpa = mPressureHpa;
    s.startPressureHpa = mStartPressureHpa;
    s.standardReference = mStandardReference;
    s.imperial = mImperial;
    s.headingDeg = mFilter.reported();
    s.heading = mHeading;
    update.send();
}
