/**
 ******************************************************************************
 * @file    Model.cpp
 * @brief   GUI-side state of ABC and its link to the service.
 ******************************************************************************
 */

#include "gui/model/Model.hpp"
#include "gui/model/ModelListener.hpp"

#include "SDK/Kernel/KernelProviderGUI.hpp"
#include "SDK/Messages/MessageGuard.hpp"
#include "SDK/Port/LVGL/LvglPort.hpp"

#define LOG_MODULE_PRX      "Model"
#define LOG_MODULE_LEVEL    LOG_LEVEL_INFO
#include "SDK/UnaLogger/Logger.h"

Model::Model()
    : mListener(nullptr)
    , mKernel(SDK::KernelProviderGUI::GetInstance().getKernel())
{
    // The port owns the kernel's callback slots and forwards to these.
    SDK::LVGL::Port::GetInstance().setAppLifeCycleCallback(this);
    SDK::LVGL::Port::GetInstance().setCustomMessageHandler(this);
    mState.heading = CustomMessage::HeadingStatus::Off;

#if defined(SIMULATOR)
    LOG_INFO("Keys: 1 = L1 (previous face), 2 = L2 (next face), 3 = R1 (reset), 4 = R2 (exit)\n");
#endif
}

void Model::exitApp()
{
    SDK::LVGL::Port::GetInstance().setAppLifeCycleCallback(nullptr);
    SDK::LVGL::Port::GetInstance().setCustomMessageHandler(nullptr);
    mKernel.sys.exit();
}

void Model::resetSession()
{
    SDK::send_msg<CustomMessage::ResetSession>(mKernel);
}

void Model::setCompass(bool on)
{
    SDK::send_msg<CustomMessage::SetCompass>(mKernel, on);
}

bool Model::customMessageHandler(SDK::MessageBase* msg)
{
    switch (msg->getType()) {
        case CustomMessage::ABC_UPDATE: {
            auto* m = static_cast<CustomMessage::AbcUpdate*>(msg);
            mState  = m->state;
            if (mListener) {
                mListener->onState(mState);
            }
        } break;
        default:
            break;
    }
    return true;
}
