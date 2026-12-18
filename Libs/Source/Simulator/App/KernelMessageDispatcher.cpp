/**
 * @file   KernelMessageDispatcher.cpp
 * @date   30-December-2025
 * @author Oleksandr Tymoshenko <oleksandr.tymoshenko@droid-technologies.com>
 * @brief  Kernel-bound message dispatcher
 */

#include "SDK/Simulator/App/KernelMessageDispatcher.hpp"
#include "SDK/Messages/CommandMessages.hpp"
#include "SDK/Simulator/Components/SensorManager.hpp"
#include "SDK/Messages/SensorLayerMessages.hpp"
#include "SDK/Messages/RemoteMessages.hpp"
#include "SDK/Messages/HrBroadcastMessages.hpp"
#include <cstdlib>
#include <string>
#include "SDK/Simulator/Components/InstanceSensorLayer.hpp"

#include <cstring>
#include <memory>

#define LOG_MODULE_PRX      "KMsgDispatcher"
#define LOG_MODULE_LEVEL    LOG_LEVEL_INFO
#include "SDK/UnaLogger/Logger.h"
#include <SDK/Simulator/Kernel/Mock/System.hpp>

#define ARRAY_SIZE(A)           (sizeof(A) / sizeof(A[0]))

namespace SDK::App
{

KernelMessageDispatcher::KernelMessageDispatcher(SDK::App::DualAppComm& appComm,
                                                ::App::MessageManager& messageManager,
                                                SDK::Interface::IVibro& vibro,
                                                SDK::Interface::IBacklight& backlight,
                                                SDK::Interface::IBuzzer& buzzer)
    : mMessageMgr(messageManager)
    , mAppComm(appComm)
    , mVibro(vibro)
	, mBacklight(backlight)
	, mBuzzer(buzzer)
    , mLocalSettings{}
    , mSrvSensorListener(mAppComm, true)
{
    // Construct the sensor layer here, on the main thread before any other
    // thread starts: it registers the wrist handler a script's first steps
    // may already need. run() registers its drivers on the dispatcher thread.
    Instance::SensorLayer::getInstance();
}

/**
 * @brief Initialize mock sensors and dispatch queued requests until shutdown is requested.
 * @details Completes unsupported requests with failure and releases each processed message.
 * An idle queue is polled every 500 ms so stop() can terminate the dispatcher.
 */
void KernelMessageDispatcher::run()
{
    Instance::SensorLayer::getInstance().init();

    while (mRunning) {
        // Wait for message (blocks until available)
        SDK::MessageBase* msg = nullptr;
        mAppComm.receiveFromApp(msg, 500);

        if (!SDK::Simulator::Mock::SystemGUI::isAppRunning()) {
            return;
        }

        if (msg == nullptr) {
            LOG_DEBUG("msg == nullptr\n");
            continue;
        }

        LOG_DEBUG("Message 0x%08X received \n", msg->getType());

        // Dispatch
        appLifeCycleHandler(msg);
        appMsgHandler(msg);
        slMsgHandler(msg);

        // Default handler
        if (msg->getResult() == SDK::MessageResult::PENDING) {
            msg->setResult(SDK::MessageResult::FAIL);
            mMessageMgr.signalCompletion(msg);
        }

        // Release message
        mMessageMgr.releaseMessage(msg);
        LOG_DEBUG("Message 0x%08X released \n", msg->getType());
    }
}

void KernelMessageDispatcher::appLifeCycleHandler(SDK::MessageBase* msg)
{
    if (!msg) {
        return;
    }

    switch (msg->getType()) {
        case SDK::MessageType::REQUEST_APP_TERMINATE: {
            mMessageMgr.signalCompletion(msg, SDK::MessageResult::SUCCESS);
        } break;

        case SDK::MessageType::REQUEST_APP_RUN_GUI: {
            LOG_DEBUG("Service requests GUI launch\n");
            bool status = true;
            msg->setResult(status ? SDK::MessageResult::SUCCESS : SDK::MessageResult::FAIL);
            mMessageMgr.signalCompletion(msg);
        } break;

        case SDK::MessageType::REQUEST_SET_CAPABILITIES: {
            LOG_DEBUG("Sets capabilities\n");
            mMessageMgr.signalCompletion(msg, SDK::MessageResult::SUCCESS);

        } break;

        case SDK::MessageType::REQUEST_APP_NEW_ACTIVITY: {
            LOG_DEBUG("Sets new activity\n");
        } break;

        default:
            break;
    }
}

/**
 * @brief Handle mock settings, display, feedback, glance and widget requests.
 * @param msg Pending request, or null to do nothing.
 * @details A configured glance hook snapshots the update before completion; rejecting
 * the snapshot reports failure. Without a hook, glance updates retain success-only behavior.
 */
void KernelMessageDispatcher::appMsgHandler(SDK::MessageBase* msg)
{
    if (!msg) {
        return;
    }

    switch (msg->getType()) {
        case SDK::MessageType::REQUEST_SYSTEM_SETTINGS: {
            LOG_DEBUG("Requests system settings\n");
            auto* settings = static_cast<SDK::Message::RequestSystemSettings*>(msg);

            settings->imperialUnits = mSettings.unitsImperial;

            const uint32_t limit = std::min(
                SDK::Message::RequestSystemSettings::skMaxHearRateTh,
                static_cast<uint32_t>(HeartRateZones::kMaxThreshold)
            );

            for (uint32_t i = 0; i < limit; i++) {
                settings->heartRateTh[i] = mSettings.heartRateZones.thresholds[i];
            }

            settings->heartRateCount = limit;

            settings->activityMin = mSettings.dailyGoals.activityMinutes;
            settings->steps = mSettings.dailyGoals.steps;
            settings->floors = mSettings.dailyGoals.floors;

            mMessageMgr.signalCompletion(msg, SDK::MessageResult::SUCCESS);
        } break;

        case SDK::MessageType::REQUEST_DISPLAY_CONFIG: {
            LOG_DEBUG("Requests system settings\n");
            auto* displayCfgMsg = static_cast<SDK::Message::RequestDisplayConfig*>(msg);
            displayCfgMsg->width = 240;
            displayCfgMsg->height = 240;
            displayCfgMsg->colorDepth = 6;
            mMessageMgr.signalCompletion(msg, SDK::MessageResult::SUCCESS);
        } break;

        case SDK::MessageType::REQUEST_DISPLAY_UPDATE: {
            LOG_DEBUG("Requests display update\n");

            mMessageMgr.signalCompletion(msg, SDK::MessageResult::SUCCESS);
        } break;

        case SDK::MessageType::REQUEST_BACKLIGHT_SET: {
            LOG_DEBUG("Requests backlight\n");
            auto* blMsg = static_cast<SDK::Message::RequestBacklightSet*>(msg);

            if (blMsg->brightness > 0) {
                mBacklight.on(blMsg->autoOffTimeoutMs);
            }
            else {
                mBacklight.off();
            }

            mMessageMgr.signalCompletion(msg, SDK::MessageResult::SUCCESS);
        } break;

        // Not gated on alertMutedFlag: muting covers alerts the watch raises at
        // the user (phone notifications, calls, low battery), not feedback an
        // app produces during a session the user started -- interval phase cues
        // in Running/Treadmill being the motivating case. Mirrors the kernel.
        case SDK::MessageType::REQUEST_BUZZER_PLAY: {
            LOG_DEBUG("Requests buzzer\n");

            auto* buzzMsg = static_cast<SDK::Message::RequestBuzzerPlay*>(msg);

            // notesCount arrives from the app unchecked; the message only
            // carries skMaxNotes entries. Bounded as the kernel does.
            // Not std::min: skMaxNotes is static const, so binding it to a
            // const& odr-uses it and there is no definition to link against.
            uint32_t count = buzzMsg->notesCount;
            if (count > SDK::Message::RequestBuzzerPlay::skMaxNotes) {
                LOG_WARNING("buzzer notesCount %lu > %lu, clamped\n",
                            static_cast<unsigned long>(count),
                            static_cast<unsigned long>(SDK::Message::RequestBuzzerPlay::skMaxNotes));
                count = SDK::Message::RequestBuzzerPlay::skMaxNotes;
            }

            // An empty melody is passed straight through, as on device. It used
            // to fall back to mBuzzer.play(), i.e. a default beep -- but apps
            // send an empty melody to STOP (Alarm's stopRinging()), so the
            // simulator made a noise where the watch makes none.
            auto melody = std::make_unique<Interface::IBuzzer::Note[]>(count);
            for (uint32_t i = 0; i < count; i++) {
                melody[i].level = (buzzMsg->notes[i].volume / 33);
                melody[i].time = buzzMsg->notes[i].time;
                melody[i].frequency = buzzMsg->notes[i].frequency;
            }
            mBuzzer.play(melody.get(), count);

            mMessageMgr.signalCompletion(msg, SDK::MessageResult::SUCCESS);
        } break;

        case SDK::MessageType::REQUEST_VIBRO_PLAY: {
            LOG_DEBUG("Requests vibro\n");

            auto* vibroMsg = static_cast<SDK::Message::RequestVibroPlay*>(msg);

            // Bounded like the buzzer above.
            uint32_t count = vibroMsg->notesCount;
            if (count > SDK::Message::RequestVibroPlay::skMaxNotes) {
                LOG_WARNING("vibro notesCount %lu > %lu, clamped\n",
                            static_cast<unsigned long>(count),
                            static_cast<unsigned long>(SDK::Message::RequestVibroPlay::skMaxNotes));
                count = SDK::Message::RequestVibroPlay::skMaxNotes;
            }

            auto melody = std::make_unique<Interface::IVibro::Note[]>(count);
            for (uint32_t i = 0; i < count; i++) {
                melody[i].effect = vibroMsg->notes[i].effect;
                melody[i].loop = 0;
                melody[i].pause = vibroMsg->notes[i].pause;
            }
            mVibro.play(melody.get(), count);

            mMessageMgr.signalCompletion(msg, SDK::MessageResult::SUCCESS);
        } break;

        case SDK::MessageType::REQUEST_REMOTE_KEY: {
            // No phone here: report the state from UNA_SIM_REMOTE (unavailable,
            // disconnected, connected, ready; default ready) and log the keys.
            auto* req = static_cast<SDK::Message::Remote::RequestKey*>(msg);
            SDK::Remote::State st = SDK::Remote::State::READY;
            if (const char* env = std::getenv("UNA_SIM_REMOTE")) {
                if (std::strcmp(env, "unavailable") == 0) {
                    st = SDK::Remote::State::UNAVAILABLE;
                } else if (std::strcmp(env, "disconnected") == 0) {
                    st = SDK::Remote::State::DISCONNECTED;
                } else if (std::strcmp(env, "connected") == 0) {
                    st = SDK::Remote::State::CONNECTED;
                }
            }
            req->state = static_cast<uint8_t>(st);
            bool ok = true;
            if (req->keys != 0) {
                ok = (st == SDK::Remote::State::CONNECTED || st == SDK::Remote::State::READY);
                LOG_INFO("Remote keys 0x%02X %s (hold %lu ms)\n",
                         static_cast<unsigned>(req->keys), ok ? "pressed" : "not sent",
                         static_cast<unsigned long>(req->holdMs));
            }
            mMessageMgr.signalCompletion(msg, ok ? SDK::MessageResult::SUCCESS
                                                 : SDK::MessageResult::FAIL);
        } break;

        case SDK::MessageType::REQUEST_HR_BROADCAST: {
            // No Bluetooth here. UNA_SIM_HRB picks how it goes: default, two
            // STARTs or UPDATEs STARTING, two WAITING, then SENDING (a QUERY
            // only reads the state); "waiting" never gets
            // a receiver; "failed" answers START with STARTING and then FAILED,
            // as the firmware does when the restart fails; "busy" belongs to
            // another app; "unavailable" is firmware without it. Like the
            // firmware, a broadcast with no START or UPDATE for kStaleMs stops.
            // Readings are logged.
            using SDK::HrBroadcast::Command;
            using SDK::HrBroadcast::State;
            auto* req = static_cast<SDK::Message::HrBroadcast::Request*>(msg);
            static bool     sOn     = false;
            static bool     sFailed = false;    // the last START failed (mode "failed")
            static uint32_t sSteps  = 0;
            static uint32_t sSent   = 0;
            static uint32_t sFeedMs = 0;        // last START or UPDATE taken
            const char* env = std::getenv("UNA_SIM_HRB");
            const std::string mode = env ? env : "";
            const auto cmd = static_cast<Command>(req->command);
            const bool known = (cmd == Command::QUERY || cmd == Command::START
                                || cmd == Command::UPDATE || cmd == Command::STOP);
            const uint32_t nowMs = SDK::Simulator::Mock::System::GetTimeMs();
            bool ok = true;
            State st = State::OFF;

            if (sOn && nowMs - sFeedMs >= SDK::HrBroadcast::kStaleMs) {
                LOG_INFO("HR broadcast stopped: no reading for %lu s\n",
                         static_cast<unsigned long>(SDK::HrBroadcast::kStaleMs / 1000));
                sOn = false;
            }

            if (mode == "unavailable") {
                st = State::UNAVAILABLE;
                ok = (cmd == Command::QUERY);
            } else if (mode == "busy") {
                // Another app's broadcast: a QUERY is answered, the rest refused.
                st = State::BUSY;
                ok = (cmd == Command::QUERY);
            } else {
                if (!known) {
                    ok = false;     // not a command: nothing changes
                } else if (cmd == Command::START) {
                    sFeedMs = nowMs;
                    if (mode == "failed") {
                        // The restart is still going: STARTING now, FAILED after.
                        LOG_INFO("HR broadcast start failed\n");
                        sOn = false;
                        sFailed = true;
                        st = State::STARTING;
                    } else {
                        if (!sOn) {
                            LOG_INFO("HR broadcast started\n");
                            sSteps = 0;
                            sSent  = 0;
                        }
                        sOn = true;
                        sFailed = false;
                    }
                } else if (cmd == Command::STOP) {
                    if (sOn) LOG_INFO("HR broadcast stopped (%lu readings sent)\n",
                                      static_cast<unsigned long>(sSent));
                    ok  = sOn;
                    sOn = false;
                } else if (cmd == Command::UPDATE) {
                    if (sOn) {
                        sFeedMs = nowMs;
                    } else {
                        ok = false;
                    }
                }

                if (sOn) {
                    // START and UPDATE move it along; QUERY only reads.
                    if (cmd == Command::START || cmd == Command::UPDATE) {
                        ++sSteps;
                    }
                    st = sSteps <= 2 ? State::STARTING
                       : (sSteps <= 4 || mode == "waiting") ? State::WAITING
                       : State::SENDING;
                    if (cmd == Command::UPDATE && st == State::SENDING && req->bpm != 0) {
                        ++sSent;
                        LOG_INFO("HR broadcast %u bpm sent\n", static_cast<unsigned>(req->bpm));
                    }
                } else if (st != State::STARTING) {
                    st = sFailed ? State::FAILED : State::OFF;
                }
            }
            req->state = static_cast<uint8_t>(st);
            req->sent  = sSent;
            mMessageMgr.signalCompletion(msg, ok ? SDK::MessageResult::SUCCESS
                                                 : SDK::MessageResult::FAIL);
        } break;

        case SDK::MessageType::REQUEST_GLANCE_CONFIG: {
            LOG_DEBUG("Requests glance config\n");
            auto* gl = static_cast<SDK::Message::RequestGlanceConfig*>(msg);

            gl->width       = GLANCE_WIDTH;
            gl->height      = GLANCE_HEIGHT;
            gl->maxControls = GLANCE_MAX_CONTROLS;

            mMessageMgr.signalCompletion(msg, SDK::MessageResult::SUCCESS);
        } break;

        case SDK::MessageType::REQUEST_GLANCE_UPDATE: {
            LOG_DEBUG("Requests glance update\n");

            const auto& update = *static_cast<SDK::Message::RequestGlanceUpdate*>(msg);
            const bool accepted = !mGlanceUpdateHandler || mGlanceUpdateHandler(update);
            mMessageMgr.signalCompletion(msg, accepted ? SDK::MessageResult::SUCCESS : SDK::MessageResult::FAIL);
        } break;

        case SDK::MessageType::REQUEST_WIDGET_START: {
            LOG_DEBUG("Widget start\n");
            // No home screen to render in the simulator; just accept it.
            mMessageMgr.signalCompletion(msg, SDK::MessageResult::SUCCESS);
        } break;

        case SDK::MessageType::REQUEST_WIDGET_UPDATE: {
            LOG_DEBUG("Widget update\n");
            // No home screen to render in the simulator; just accept it.
            mMessageMgr.signalCompletion(msg, SDK::MessageResult::SUCCESS);
        } break;

        case SDK::MessageType::REQUEST_WIDGET_STOP: {
            LOG_DEBUG("Widget stop\n");
            mMessageMgr.signalCompletion(msg, SDK::MessageResult::SUCCESS);
        } break;

        default:
            break;
    }
}

void KernelMessageDispatcher::slMsgHandler(SDK::MessageBase* msg)
{
    if (!msg) {
        return;
    }

    switch (msg->getType()) {

    case SDK::MessageType::REQUEST_SENSOR_LAYER_GET_DEFAULT: {
        LOG_DEBUG("Requests get default sensor\n");
        auto* req = static_cast<SDK::Message::Sensor::RequestDefault*>(msg);
        auto* driver = ::Sensor::Manager::getInstance().getDefaultSensor(req->id);
        if (driver) {
            req->handle = driver->getHandle();
            mMessageMgr.signalCompletion(msg, SDK::MessageResult::SUCCESS);
        }
        else {
            mMessageMgr.signalCompletion(msg, SDK::MessageResult::FAIL);
        }
    } break;

    case SDK::MessageType::REQUEST_SENSOR_LAYER_GET_LIST: {
        LOG_DEBUG("Requests get sensor list\n");
        auto* req = static_cast<SDK::Message::Sensor::RequestList*>(msg);
        auto  list = ::Sensor::Manager::getInstance().getHandleList(req->id);
        if (list.size() <= ARRAY_SIZE(req->handles)) {
            req->handlesCount = list.size();
            for (uint8_t idx = 0; idx < list.size(); ++idx) {
                req->handles[idx] = list[idx];
            }
            mMessageMgr.signalCompletion(msg, SDK::MessageResult::SUCCESS);
        }
        else {
            mMessageMgr.signalCompletion(msg, SDK::MessageResult::FAIL);
        }
    } break;

    case SDK::MessageType::REQUEST_SENSOR_LAYER_GET_DESCRIPTOR: {
        LOG_DEBUG("Requests get sensor description\n");
        auto* req = static_cast<SDK::Message::Sensor::RequestGetDesc*>(msg);
        auto* driver = ::Sensor::Manager::getInstance().getDriverByHandle(req->handle);
        if (driver) {
            strncpy(req->desc, driver->getDescription(), sizeof(req->desc));
            mMessageMgr.signalCompletion(msg, SDK::MessageResult::SUCCESS);
        }
        else {
            mMessageMgr.signalCompletion(msg, SDK::MessageResult::FAIL);
        }
    } break;

    case SDK::MessageType::REQUEST_SENSOR_LAYER_CONNECT: {
        LOG_DEBUG("Requests connect to sensor\n");
        auto* req = static_cast<SDK::Message::Sensor::RequestConnect*>(msg);
        auto* driver = ::Sensor::Manager::getInstance().getDriverByHandle(req->handle);

        SDK::Interface::ISensorDataListener* listener;
        listener = &mSrvSensorListener;

        if (driver && listener && driver->connect(listener, req->period, req->latency)) {
            mMessageMgr.signalCompletion(msg, SDK::MessageResult::SUCCESS);
        }
        else {
            mMessageMgr.signalCompletion(msg, SDK::MessageResult::FAIL);
        }
    } break;

    case SDK::MessageType::REQUEST_SENSOR_LAYER_DISCONNECT: {
        LOG_DEBUG("Requests disconnect from sensor\n");
        auto* req = static_cast<SDK::Message::Sensor::RequestDisconnect*>(msg);
        auto* driver = ::Sensor::Manager::getInstance().getDriverByHandle(req->handle);

        SDK::Interface::ISensorDataListener* listener;
        listener = &mSrvSensorListener;

        if (driver && listener) {
            driver->disconnect(listener);
            mMessageMgr.signalCompletion(msg, SDK::MessageResult::SUCCESS);
        }
        else {
            mMessageMgr.signalCompletion(msg, SDK::MessageResult::FAIL);
        }
    } break;

    default:
        break;
    }


}

} // namespace SDK::App

