/*******************************************************************************
 * @file   TickLog.cpp
 * @brief  Run: the altitude and climb of recent seconds (TickLog.hpp).
 ******************************************************************************/

#include "Run/TickLog.hpp"

#include <cmath>

namespace Run {

namespace {

int32_t diff(uint32_t later, uint32_t earlier)
{
    return static_cast<int32_t>(later - earlier);
}

uint16_t toDm(float m)
{
    const double dm = std::floor(static_cast<double>(m) * 10.0 + 0.5);
    return static_cast<uint16_t>(static_cast<int64_t>(dm) & 0xFFFF);
}

float dmSpan(uint16_t from, uint16_t to)
{
    return 0.1f * static_cast<float>(static_cast<uint16_t>(to - from));
}

} // namespace

void TickLog::add(uint32_t tMs, float altM, float ascentM, float descentM) noexcept
{
    if (mCount > 0 && diff(tMs, back(0).tMs) <= 0) {
        return;
    }
    Entry& e = mE[mHead];
    e.tMs    = tMs;
    e.ascDm  = toDm(ascentM);
    e.descDm = toDm(descentM);
    e.altM   = altM;
    mHead    = static_cast<uint16_t>((mHead + 1u) % kSize);
    if (mCount < kSize) {
        ++mCount;
    }
}

uint16_t TickLog::atOrBefore(uint32_t tMs) const noexcept
{
    for (uint16_t b = 0; b < mCount; ++b) {
        if (diff(back(b).tMs, tMs) <= 0) {
            return b;
        }
    }
    return static_cast<uint16_t>(mCount - 1u);
}

bool TickLog::since(uint32_t tMs, float& ascentM, float& descentM, float& altM) const noexcept
{
    if (mCount == 0) {
        return false;
    }
    const Entry& e = back(atOrBefore(tMs));
    ascentM  = dmSpan(e.ascDm, back(0).ascDm);
    descentM = dmSpan(e.descDm, back(0).descDm);
    altM     = e.altM;
    return true;
}

void TickLog::flattenFrom(uint32_t tMs, float altM) noexcept
{
    if (mCount == 0) {
        return;
    }
    // The tick at or before tMs (else the oldest) sets the level; later ones
    // take it.
    const uint16_t pick = atOrBefore(tMs);
    const uint16_t asc  = back(pick).ascDm;
    const uint16_t desc = back(pick).descDm;
    for (uint16_t b = 0; b < pick; ++b) {
        Entry& e = back(b);
        e.ascDm  = asc;
        e.descDm = desc;
        e.altM   = altM;
    }
    if (diff(back(pick).tMs, tMs) > 0) {
        back(pick).altM = altM; // the oldest kept, after tMs
    }
}

} // namespace Run
