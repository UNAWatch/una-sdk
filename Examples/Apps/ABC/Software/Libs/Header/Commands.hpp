/**
 ******************************************************************************
 * @file    Commands.hpp
 * @brief   Messages between the ABC service and its GUI.
 *
 * ABC is the watch's altimeter, barometer and compass in one app. The service
 * reads the sensors and sends one state; the GUI shows it on three faces and
 * tells the service which face is up, so the magnetometer only runs while the
 * compass is on screen.
 ******************************************************************************
 */

#ifndef COMMANDS_HPP
#define COMMANDS_HPP

#include "SDK/Messages/MessageBase.hpp"
#include "SDK/Messages/MessageTypes.hpp"

#include <cstdint>

#pragma pack(push, 4)

namespace CustomMessage {

// Service --> GUI
constexpr SDK::MessageType::Type ABC_UPDATE    = 0x00000001;

// GUI --> Service
constexpr SDK::MessageType::Type RESET_SESSION = 0x00000010;
constexpr SDK::MessageType::Type SET_COMPASS   = 0x00000011;

/// Why there is, or is not, a bearing to show.
enum class HeadingStatus : uint8_t {
    Ok = 0,         ///< headingDeg is a bearing from magnetic north.
    Waiting,        ///< No sample from the magnetometer yet.
    NotCalibrated,  ///< The watch has never been calibrated: no direction to trust.
    NoBearing,      ///< Calibrated, but held too steeply or near something magnetic.
    Off,            ///< The compass face is not up, so the magnetometer is off.
};

/// Everything the three faces need to draw one frame.
struct AbcState {
    // Altimeter
    float altitudeM;        ///< Barometric altitude.
    float ascentM;          ///< Climbed since the app opened or was reset.
    float descentM;         ///< Descended since then.
    float verticalSpeedMpm; ///< Metres per minute; valid with hasSpeed.

    // Barometer
    float pressureHpa;      ///< Station pressure; valid with hasPressure.
    float startPressureHpa; ///< First reading since the app opened.

    // Compass
    float headingDeg;       ///< Smoothed, clockwise from magnetic north.

    bool  hasAltitude;
    bool  hasSpeed;
    bool  hasPressure;
    /// True when no reference altitude has reached the watch yet, so the
    /// altitude assumes standard sea-level pressure and can be far out.
    bool  standardReference;
    bool  imperial;         ///< Show feet instead of metres.
    HeadingStatus heading;
    uint8_t reserved[2];
};

/// Service --> GUI: a new state.
struct AbcUpdate : public SDK::MessageBase {
    AbcState state;

    AbcUpdate()
        : SDK::MessageBase(ABC_UPDATE)
        , state {}
    {}
};

/// GUI --> Service: zero the climb and descent totals.
struct ResetSession : public SDK::MessageBase {
    ResetSession()
        : SDK::MessageBase(RESET_SESSION)
    {}
};

/// GUI --> Service: the compass face came up (on) or went away (off).
struct SetCompass : public SDK::MessageBase {
    bool on;
    uint8_t reserved[3];

    explicit SetCompass(bool on_ = false)
        : SDK::MessageBase(SET_COMPASS)
        , on(on_)
        , reserved {}
    {}
};

static_assert(sizeof(AbcUpdate)    <= 256, "message larger than the kernel's pool block");
static_assert(sizeof(ResetSession) <= 256, "message larger than the kernel's pool block");
static_assert(sizeof(SetCompass)   <= 256, "message larger than the kernel's pool block");

} // namespace CustomMessage

#pragma pack(pop)

#endif // COMMANDS_HPP
