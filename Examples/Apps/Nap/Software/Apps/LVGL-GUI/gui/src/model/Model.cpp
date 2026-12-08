/**
 ******************************************************************************
 * @file    Model.cpp
 * @brief   GUI-side state of Nap and its link to the service.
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
    mNap.presetIndex = NapSession::kDefaultIndex;

    // The port owns the kernel's callback slots and forwards to these.
    SDK::LVGL::Port::GetInstance().setAppLifeCycleCallback(this);
    SDK::LVGL::Port::GetInstance().setCustomMessageHandler(this);

#if defined(SIMULATOR)
    LOG_INFO("Keys: 1 = L1 (longer / snooze), 2 = L2 (shorter), 3 = R1 (start / stop), 4 = R2 (back), Esc = close\n");
#endif
}

void Model::exitApp()
{
    SDK::LVGL::Port::GetInstance().setAppLifeCycleCallback(nullptr);
    SDK::LVGL::Port::GetInstance().setCustomMessageHandler(nullptr);
    mKernel.sys.exit();
}

void Model::startNap(uint8_t presetIndex)
{
    SDK::send_msg<CustomMessage::NapStart>(mKernel, presetIndex);
}

void Model::control(CustomMessage::NapAction action)
{
    SDK::send_msg<CustomMessage::NapControl>(mKernel, action);
}

void Model::onSuspend()
{
    // Leaving the screen closes the app; a nap carries on in the service.
    // A suspended GUI stays loaded and its service is not told, so it would
    // keep the home-screen countdown hidden and could not be brought back up
    // when the alarm rings. Closing it sends COMMAND_APP_NOTIF_GUI_STOP, and
    // the alarm opens the app again (Docs/service-lifecycle.md, section 6).
    exitApp();
}

bool Model::customMessageHandler(SDK::MessageBase* msg)
{
    switch (msg->getType()) {
        case CustomMessage::NAP_STATE: {
            auto* m   = static_cast<CustomMessage::NapStateMsg*>(msg);
            mNap      = m->nap;
            mHasState = true;
            if (mListener) {
                mListener->onNapState(mNap);
            }
        } break;
        default:
            break;
    }
    return true;
}
