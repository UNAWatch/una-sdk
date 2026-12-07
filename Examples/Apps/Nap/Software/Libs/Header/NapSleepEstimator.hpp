/**
 ******************************************************************************
 * @file    NapSleepEstimator.hpp
 * @brief   Where an estimate of how a nap was slept plugs in.
 *
 * The watch does not detect sleep yet. When it does, whatever reads it -- the
 * kernel's own detector, or motion read here from the sensor layer -- goes
 * behind this interface, and the nap's summary starts carrying when sleep
 * began and how long it lasted. Until then NoSleepEstimator answers "unknown",
 * and the screen shows only what is certain: how long the nap lasted.
 *
 * It reports timing only. It is not a measure of rest or of health, and the
 * app does not present it as one.
 ******************************************************************************
 */

#ifndef NAP_SLEEP_ESTIMATOR_HPP
#define NAP_SLEEP_ESTIMATOR_HPP

#include <cstdint>

class INapSleepEstimator
{
public:
    /// Not known: no estimator, or too little data.
    static constexpr int16_t kUnknown = -1;

    virtual ~INapSleepEstimator() = default;

    /// A nap began at @p nowMs. Start collecting.
    virtual void onNapStart(uint32_t nowMs) = 0;

    /// The nap ended at @p nowMs. Stop collecting and settle the estimate.
    virtual void onNapEnd(uint32_t nowMs) = 0;

    /// Minutes from the start of the nap to falling asleep, or kUnknown.
    virtual int16_t sleepOnsetMin() const = 0;

    /// Minutes asleep during the nap, or kUnknown.
    virtual int16_t sleptMin() const = 0;
};

/// The estimator in use until the watch can tell sleep from rest.
class NoSleepEstimator : public INapSleepEstimator
{
public:
    void onNapStart(uint32_t nowMs) override { (void)nowMs; }
    void onNapEnd(uint32_t nowMs) override { (void)nowMs; }
    int16_t sleepOnsetMin() const override { return kUnknown; }
    int16_t sleptMin() const override { return kUnknown; }
};

#endif // NAP_SLEEP_ESTIMATOR_HPP
