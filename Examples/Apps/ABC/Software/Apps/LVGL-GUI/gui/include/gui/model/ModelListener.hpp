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

    /// A new state arrived from the service.
    virtual void onState(const CustomMessage::AbcState& state) { (void)state; }
};

#endif // MODEL_LISTENER_HPP
