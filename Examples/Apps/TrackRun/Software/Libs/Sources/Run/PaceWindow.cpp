/*******************************************************************************
 * @file   PaceWindow.cpp
 * @brief  Run: live speed from the total over a rolling window (PaceWindow.hpp).
 ******************************************************************************/

#include "Run/PaceWindow.hpp"

namespace Run {

namespace {

int32_t diff(uint32_t later, uint32_t earlier)
{
    return static_cast<int32_t>(later - earlier);
}

} // namespace

const PaceWindow::Entry& PaceWindow::at(uint8_t back) const noexcept
{
    return mE[(mHead + kSize - 1u - back) % kSize];
}

void PaceWindow::add(uint32_t tMs, float totalM) noexcept
{
    if (mCount > 0 && diff(tMs, at(0).tMs) <= 0) {
        return;
    }
    mE[mHead] = Entry{tMs, totalM};
    mHead     = static_cast<uint8_t>((mHead + 1u) % kSize);
    if (mCount < kSize) {
        ++mCount;
    }
}

void PaceWindow::rebase(float jumpM) noexcept
{
    if (!(jumpM > 0.0f) || mCount < 2) {
        return;
    }
    // Every entry but the newest (which already holds the jump).
    for (uint8_t b = 1; b < mCount; ++b) {
        mE[(mHead + kSize - 1u - b) % kSize].totalM += jumpM;
    }
}

bool PaceWindow::span(uint8_t& oldest, int32_t& spanMs) const noexcept
{
    if (mCount < 2u) {
        return false;
    }
    const Entry& n = at(0);
    // The oldest entry still inside the window.
    uint8_t o = 0;
    for (uint8_t b = 1; b < mCount; ++b) {
        if (diff(n.tMs, at(b).tMs) > static_cast<int32_t>(kWindowMs)) {
            break;
        }
        o = b;
    }
    oldest = o;
    spanMs = diff(n.tMs, at(o).tMs);
    return spanMs >= static_cast<int32_t>(kMinSpanMs);
}

float PaceWindow::speedMps() const noexcept
{
    uint8_t o      = 0;
    int32_t spanMs = 0;
    if (!span(o, spanMs)) {
        return 0.0f;
    }
    const float d = at(0).totalM - at(o).totalM;
    return d > 0.0f ? d * 1000.0f / static_cast<float>(spanMs) : 0.0f;
}

bool PaceWindow::ready() const noexcept
{
    uint8_t o      = 0;
    int32_t spanMs = 0;
    return span(o, spanMs);
}

float correctionJumpM(float riseM, uint32_t dtMs, float recentMps, bool forced) noexcept
{
    if (!(riseM > 0.0f)) {
        return 0.0f;
    }
    const float dt        = static_cast<float>(dtMs) * 0.001f;
    const float plausible = PaceWindow::kMaxRunMps * dt;
    if (!forced && riseM <= plausible) {
        return 0.0f;
    }
    const float explained = recentMps > 0.0f ? recentMps * dt * 1.25f + 2.0f : plausible;
    const float jump      = riseM - explained;
    return jump > 0.0f ? jump : 0.0f;
}

} // namespace Run
