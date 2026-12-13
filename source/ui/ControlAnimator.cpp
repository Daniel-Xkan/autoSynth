#include "ui/ControlAnimator.h"

#include <algorithm>

#if defined(__APPLE__)
 #include <CoreFoundation/CoreFoundation.h>
#endif

namespace autosynth::ui
{

float ControlAnimator::ease (float t) noexcept
{
    t = std::clamp (t, 0.0f, 1.0f);
    const float u = 1.0f - t;
    return 1.0f - u * u * u;
}

void ControlAnimator::setReduceMotion (bool r) noexcept
{
    reduce = r;
    if (reduce)
        active.clear();
}

void ControlAnimator::start (int index, float from01, float to01, bool discrete, bool trail, double nowMs)
{
    if (reduce || index < 0 || from01 == to01)
    {
        active.erase (index);
        return;
    }
    active[index] = { from01, to01, nowMs, discrete, trail };
}

void ControlAnimator::stop (int index) { active.erase (index); }
void ControlAnimator::stopAll() { active.clear(); }

double ControlAnimator::progress (const Anim& a, double nowMs) const
{
    return std::clamp ((nowMs - a.start) / kDurationMs, 0.0, 1.0);
}

std::optional<float> ControlAnimator::value01 (int index, double nowMs) const
{
    const auto it = active.find (index);
    if (it == active.end())
        return std::nullopt;
    const auto& a = it->second;
    const double t = progress (a, nowMs);
    if (t >= 1.0)
        return std::nullopt;
    if (a.discrete)
        return t < 0.5 ? a.from : a.to;
    return a.from + (a.to - a.from) * ease ((float) t);
}

bool ControlAnimator::trail (int index, double nowMs) const
{
    const auto it = active.find (index);
    if (it == active.end() || ! it->second.trail)
        return false;
    // Discrete controls lose the marker when they switch; knobs when they arrive.
    return progress (it->second, nowMs) < (it->second.discrete ? 0.5 : 1.0);
}

std::optional<float> ControlAnimator::target01 (int index) const
{
    const auto it = active.find (index);
    if (it == active.end())
        return std::nullopt;
    return it->second.to;
}

bool ControlAnimator::prune (double nowMs)
{
    for (auto it = active.begin(); it != active.end();)
        it = progress (it->second, nowMs) >= 1.0 ? active.erase (it) : std::next (it);
    return ! active.empty();
}

bool systemPrefersReducedMotion()
{
#if defined(__APPLE__)
    Boolean valid = false;
    const Boolean on = CFPreferencesGetAppBooleanValue (CFSTR ("reduceMotion"), CFSTR ("com.apple.universalaccess"), &valid);
    return valid && on;
#else
    return false;
#endif
}

} // namespace autosynth::ui
