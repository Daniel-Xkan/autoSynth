#pragma once

// Display-only motion for controls when many values move at once (AI Apply, Undo / Redo, A/B).
// The parameters are written once, by whoever changed them; this only decides what the controls
// show while they travel from the old value to the new one. Continuous values ease out over
// kDurationMs in normalised space (so log-scaled knobs turn evenly); discrete ones (menus,
// toggles, on-squares) switch at the midpoint. A user gesture on a control stops its animation,
// and a value that moves again (host automation, MIDI) cancels it: the real value always wins.
// Message thread only; time is passed in, in milliseconds, so tests can step it.

#include <map>
#include <optional>

namespace autosynth::ui
{

class ControlAnimator
{
public:
    // Close to the time the audio's parameter smoothing takes to settle (30 ms time constant, so
    // ~99% after 150 ms), long enough for the eye to follow.
    static constexpr double kDurationMs = 220.0;

    // Ease-out cubic: fast start, gentle arrival.
    static float ease (float t) noexcept;

    // When set, start() does nothing: controls jump as before.
    void setReduceMotion (bool r) noexcept;
    bool reduceMotion() const noexcept { return reduce; }

    // Animates `index` from `from01` to `to01` (normalised), starting `nowMs`. `trail` keeps the
    // red proposal marker until the control arrives (Apply), so it shrinks with the motion.
    void start (int index, float from01, float to01, bool discrete, bool trail, double nowMs);
    void stop (int index);
    void stopAll();

    bool animating (int index) const { return active.count (index) > 0; }
    bool any() const noexcept { return ! active.empty(); }
    int count() const noexcept { return (int) active.size(); }

    // Normalised value to show at `nowMs`, or nothing when `index` is not animating or has
    // arrived (then the control shows the real value, exactly).
    std::optional<float> value01 (int index, double nowMs) const;
    // True while the red proposal marker should still show for `index`.
    bool trail (int index, double nowMs) const;
    // The normalised target `index` is heading to.
    std::optional<float> target01 (int index) const;

    // Drops animations that have arrived. Returns true if any remain.
    bool prune (double nowMs);

private:
    struct Anim
    {
        float from = 0.0f, to = 0.0f;
        double start = 0.0;
        bool discrete = false, trail = false;
    };
    double progress (const Anim& a, double nowMs) const;

    std::map<int, Anim> active;
    bool reduce = false;
};

// macOS System Settings > Accessibility > Display > Reduce motion (false elsewhere).
bool systemPrefersReducedMotion();

} // namespace autosynth::ui
