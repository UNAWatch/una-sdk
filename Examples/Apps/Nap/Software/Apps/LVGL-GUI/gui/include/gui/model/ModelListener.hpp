/**
 ******************************************************************************
 * @file    ModelListener.hpp
 * @brief   Events the Model raises towards the active screen.
 ******************************************************************************
 */

#ifndef MODEL_LISTENER_HPP
#define MODEL_LISTENER_HPP

#include "Commands.hpp"

class ModelListener
{
public:
    virtual ~ModelListener() = default;

    /// The nap's state changed in the service.
    virtual void onNapState(const CustomMessage::NapState& state) { (void)state; }
};

#endif // MODEL_LISTENER_HPP
