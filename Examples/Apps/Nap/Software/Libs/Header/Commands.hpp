/**
 ******************************************************************************
 * @file    Commands.hpp
 * @brief   Messages between the Nap service and its GUI.
 ******************************************************************************
 */

#ifndef COMMANDS_HPP
#define COMMANDS_HPP

#include "NapSession.hpp"

#include "SDK/Messages/MessageBase.hpp"
#include "SDK/Messages/MessageTypes.hpp"

#include <cstdint>

#pragma pack(push, 4)

namespace CustomMessage {

// Service --> GUI
constexpr SDK::MessageType::Type NAP_STATE = 0x00000001;

// GUI --> Service
constexpr SDK::MessageType::Type NAP_START   = 0x00000010;
constexpr SDK::MessageType::Type NAP_CONTROL = 0x00000011;

/// Whether the watch is being kept quiet for the nap.
enum class Quiet : uint8_t {
    Off = 0,        ///< No nap, or the nap has ended.
    On,             ///< Sleep mode is on: alerts are muted.
    Unsupported,    ///< This firmware cannot mute alerts for an app.
};

/// Everything the screen needs to draw.
struct NapState {
    NapSession::State state;
    Quiet    quiet;
    uint8_t  presetIndex;   ///< Length offered next, into NapSession::kPresetsMin
    uint8_t  snoozes;
    uint16_t plannedMin;
    uint16_t nappedMin;     ///< Valid once Done
    int16_t  sleepOnsetMin; ///< INapSleepEstimator::kUnknown when not known
    int16_t  sleptMin;      ///< INapSleepEstimator::kUnknown when not known
    uint32_t startTick;     ///< System tick the nap began, ms
    uint32_t endTick;       ///< System tick the alarm is due, ms
};

/// Service --> GUI: the nap's state.
struct NapStateMsg : public SDK::MessageBase {
    NapState nap;

    NapStateMsg()
        : SDK::MessageBase(NAP_STATE)
        , nap {}
    {}
};

/// GUI --> Service: begin a nap with the preset at @p presetIndex.
struct NapStart : public SDK::MessageBase {
    uint8_t presetIndex;

    explicit NapStart(uint8_t index = NapSession::kDefaultIndex)
        : SDK::MessageBase(NAP_START)
        , presetIndex(index)
    {}
};

enum class NapAction : uint8_t {
    Stop = 0,   ///< End the nap, ringing or not
    Snooze,     ///< Ring again in a few minutes
    Clear,      ///< Leave the summary and choose a new length
};

/// GUI --> Service: act on the nap.
struct NapControl : public SDK::MessageBase {
    NapAction action;

    explicit NapControl(NapAction a = NapAction::Stop)
        : SDK::MessageBase(NAP_CONTROL)
        , action(a)
    {}
};

static_assert(sizeof(NapStateMsg) <= 256, "message larger than the kernel's pool block");
static_assert(sizeof(NapStart)    <= 256, "message larger than the kernel's pool block");
static_assert(sizeof(NapControl)  <= 256, "message larger than the kernel's pool block");

} // namespace CustomMessage

#pragma pack(pop)

#endif // COMMANDS_HPP
