/**
 ******************************************************************************
 * @file    Model.hpp
 * @brief   GUI-side state of Nap and its link to the service.
 ******************************************************************************
 */

#ifndef MODEL_HPP
#define MODEL_HPP

#include "SDK/Interfaces/ICustomMessageHandler.hpp"
#include "SDK/Interfaces/IGuiLifeCycleCallback.hpp"
#include "SDK/Kernel/Kernel.hpp"

#include "Commands.hpp"

class ModelListener;

class Model : public SDK::Interface::IGuiLifeCycleCallback,
              public SDK::Interface::ICustomMessageHandler
{
public:
    Model();

    /// The screen that receives model events. Exactly one is bound at a time.
    void bind(ModelListener* listener) { mListener = listener; }

    /// Leave the app. A nap in progress carries on in the service.
    void exitApp();

    void startNap(uint8_t presetIndex);
    void control(CustomMessage::NapAction action);

    /// The system tick, on the same clock as NapState's ticks.
    uint32_t nowMs() const { return mKernel.sys.getTimeMs(); }

    /// The last state from the service, so a screen can draw on first show.
    const CustomMessage::NapState& nap() const { return mNap; }

    /// Whether the service has sent its state yet.
    bool hasState() const { return mHasState; }

protected:
    ModelListener*     mListener;
    const SDK::Kernel& mKernel;
    CustomMessage::NapState mNap {};
    bool mHasState = false;

    // IGuiLifeCycleCallback
    void onStart() override {}
    void onResume() override {}
    void onSuspend() override {}
    void onStop() override {}

    // ICustomMessageHandler: messages from the service
    bool customMessageHandler(SDK::MessageBase* msg) override;
};

#endif // MODEL_HPP
