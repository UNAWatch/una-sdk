/**
 * @file HrBroadcastMessages.hpp
 * @brief Heart-rate broadcast messages (application -> kernel).
 *
 * The kernel can make the watch a standard Bluetooth heart-rate sensor (Heart
 * Rate Service 0x180D), so a gym machine, a bike computer, Zwift or a phone
 * app can show the wearer's heart rate. The app owns the readings:
 *
 *  1. START: the kernel restarts Bluetooth as a heart-rate sensor. The
 *     Bluetooth chip has no room for that service next to the phone link's,
 *     so the phone link pauses while broadcasting and comes back after STOP.
 *     The restart takes a second or two; the state says STARTING until done.
 *  2. UPDATE, once a second, with the latest heart rate (0 = no reading).
 *     Receivers that subscribed get it as a Heart Rate Measurement.
 *  3. STOP: Bluetooth restarts as before and the phone reconnects.
 *
 * If no UPDATE (or START) comes for kStaleMs, because the app stopped or
 * crashed, the kernel stops the broadcast by itself. QUERY only reads the
 * state. One app broadcasts at a time.
 *
 * Shared between kernel and applications.
 */

#pragma once

#include "SDK/Messages/MessageBase.hpp"
#include "SDK/Messages/MessageTypes.hpp"

#include <cstdint>

namespace SDK::HrBroadcast
{

/// What the app asks (Request `command`).
enum class Command : uint8_t {
    QUERY  = 0,  ///< only read the state
    START  = 1,  ///< start broadcasting (restarts Bluetooth)
    UPDATE = 2,  ///< the latest heart rate, in `bpm`; also keeps the broadcast alive
    STOP   = 3,  ///< stop broadcasting (restarts Bluetooth as before)
};

/// What the kernel says (Request `state`).
enum class State : uint8_t {
    UNAVAILABLE = 0,  ///< this firmware cannot broadcast
    OFF         = 1,  ///< not broadcasting; the phone link is as usual
    STARTING    = 2,  ///< Bluetooth is restarting, into the broadcast or back out of it
    WAITING     = 3,  ///< advertising as a heart-rate sensor; no receiver connected
    CONNECTED   = 4,  ///< a receiver connected but has not asked for readings yet
    SENDING     = 5,  ///< a receiver subscribed: each UPDATE reaches it
    FAILED      = 6,  ///< the restart into the broadcast failed; Bluetooth is back as before
    BUSY        = 7,  ///< another app is broadcasting
};

/// The kernel stops a broadcast that got no UPDATE for this long.
inline constexpr uint32_t kStaleMs = 15000;

}  // namespace SDK::HrBroadcast

#pragma pack(push, 4)

namespace SDK::Message::HrBroadcast
{

/**
 * @brief Start, feed, stop or read the heart-rate broadcast.
 *
 * The result is SUCCESS when the command was taken (a QUERY always is);
 * FAIL when another app owns the broadcast, or UPDATE/STOP come from an app
 * that is not broadcasting. `state` and `sent` are filled in either way.
 */
struct Request : public MessageBase {
    Request()
        : MessageBase(MessageType::REQUEST_HR_BROADCAST)
        , command(static_cast<uint8_t>(SDK::HrBroadcast::Command::QUERY))
        , bpm(0)
        , state(static_cast<uint8_t>(SDK::HrBroadcast::State::UNAVAILABLE))
        , reserved(0)
        , sent(0)
    {}

    uint8_t  command;   ///< SDK::HrBroadcast::Command
    uint8_t  bpm;       ///< UPDATE: heart rate in beats per minute; 0 = no reading
    uint8_t  state;     ///< [out] SDK::HrBroadcast::State
    uint8_t  reserved;
    uint32_t sent;      ///< [out] readings that reached a receiver since START
};

// ABI guard: the struct crosses the kernel/app boundary (see AccessoryMessages.hpp).
#if __SIZEOF_POINTER__ == 4
static_assert(sizeof(Request) == 40, "Request size must be 40 bytes");
#endif

}  // namespace SDK::Message::HrBroadcast

#pragma pack(pop)
