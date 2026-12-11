/**
 ******************************************************************************
 * @file    Model.hpp
 * @brief   GUI-side state of ABC and its link to the service.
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

    /// Exit the application: the kernel stops both processes.
    void exitApp();

    /// Ask the service to zero the climb and descent totals.
    void resetSession();

    /// Tell the service whether the compass face is up.
    void setCompass(bool on);

    /// The last state from the service, so a screen can draw on first show.
    const CustomMessage::AbcState& state() const { return mState; }

protected:
    ModelListener*     mListener;
    const SDK::Kernel& mKernel;
    CustomMessage::AbcState mState {};

    // IGuiLifeCycleCallback
    void onStart() override {}
    void onResume() override {}
    void onSuspend() override {}
    void onStop() override {}

    // ICustomMessageHandler: messages from the service
    bool customMessageHandler(SDK::MessageBase* msg) override;
};

#endif // MODEL_HPP
