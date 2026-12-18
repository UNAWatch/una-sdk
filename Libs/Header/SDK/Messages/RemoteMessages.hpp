/**
 * @file RemoteMessages.hpp
 * @brief Remote-control messages (application -> kernel).
 *
 * The kernel publishes a HID-over-GATT service (consumer control) on the link
 * to the paired phone. The phone's operating system subscribes to it like any
 * Bluetooth media remote, so a key sent here reaches the phone as if a button
 * on a remote were pressed:
 *
 *  - VOLUME_UP takes a photo in the iPhone Camera app and in most Android
 *    camera apps (this is how selfie-stick remotes work).
 *  - The other keys control media playback and volume.
 *
 * Send RequestKey with keys = 0 to ask for the state without pressing
 * anything. A key is pressed and released in one request.
 *
 * Shared between kernel and applications.
 */

#pragma once

#include "SDK/Messages/MessageBase.hpp"
#include "SDK/Messages/MessageTypes.hpp"

#include <cstdint>

namespace SDK::Remote
{

/**
 * @brief Keys (RequestKey `keys` bitmask). Each bit is one HID consumer usage.
 */
enum Key : uint32_t {
    VOLUME_UP   = 1u << 0,   ///< Consumer 0xE9 Volume Increment (camera shutter)
    VOLUME_DOWN = 1u << 1,   ///< Consumer 0xEA Volume Decrement
    PLAY_PAUSE  = 1u << 2,   ///< Consumer 0xCD Play/Pause
    NEXT        = 1u << 3,   ///< Consumer 0xB5 Scan Next Track
    PREVIOUS    = 1u << 4,   ///< Consumer 0xB6 Scan Previous Track
    MUTE        = 1u << 5,   ///< Consumer 0xE2 Mute
};

/**
 * @brief What the kernel knows about the remote link (RequestKey `state`).
 */
enum class State : uint8_t {
    UNAVAILABLE  = 0,  ///< this firmware has no remote, or the Bluetooth chip had no room for it
    DISCONNECTED = 1,  ///< no phone connected
    CONNECTED    = 2,  ///< phone connected, but it has not subscribed to the remote on this connection
    READY        = 3,  ///< phone connected and subscribed: keys reach it
};

} // namespace SDK::Remote

#pragma pack(push, 4)

namespace SDK::Message::Remote
{

/**
 * @brief Press and release keys on the phone, or (keys == 0) only read the state.
 *
 * The result is SUCCESS when the key report was handed to the Bluetooth chip
 * (or, for a query, always). `state` is filled in by the kernel either way.
 */
struct RequestKey : public MessageBase {
    RequestKey()
        : MessageBase(MessageType::REQUEST_REMOTE_KEY)
        , keys(0)
        , holdMs(0)
        , state(static_cast<uint8_t>(SDK::Remote::State::UNAVAILABLE))
        , reserved{}
    {}

    uint32_t keys;       ///< bitmask of SDK::Remote::Key; 0 = query only
    uint32_t holdMs;     ///< how long the keys stay down; 0 = kernel default (60 ms)
    uint8_t  state;      ///< [out] SDK::Remote::State
    uint8_t  reserved[3];
};

// ABI guard: the struct crosses the kernel/app boundary (see AccessoryMessages.hpp).
#if __SIZEOF_POINTER__ == 4
static_assert(sizeof(RequestKey) == 44, "RequestKey size must be 44 bytes");
#endif

} // namespace SDK::Message::Remote

#pragma pack(pop)
