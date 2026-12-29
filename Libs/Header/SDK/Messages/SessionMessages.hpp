#ifndef SDK_MESSAGES_SESSION_MESSAGES_HPP
#define SDK_MESSAGES_SESSION_MESSAGES_HPP

#include "SDK/Messages/MessageBase.hpp"

namespace SDK::Session {
// GUI uses only the presence of this file to choose the first screen.
// The service owns validation, restoration, and removal.
inline constexpr char checkpoint[] = "Activity/.suspended";
enum : MessageType::Type { Suspend = 0x70, Stored, Prompt, Failed, Kept };
template<MessageType::Type Id>
struct Signal : MessageBase {
    Signal() : MessageBase(Id) {}
};
static_assert(sizeof(Signal<Suspend>) <= 256);
}

#endif // SDK_MESSAGES_SESSION_MESSAGES_HPP
