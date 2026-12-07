#ifndef ATG_ENGINE_SIM_BRAKE_PEDAL_H
#define ATG_ENGINE_SIM_BRAKE_PEDAL_H

#include <algorithm>

// Virtual brake pedal driven by a digital key. The position moves linearly in
// time (never by a fixed amount per frame), so the ramp feels identical at any
// frame rate, and it eases off faster than it applies.
class BrakePedal {
    public:
        static constexpr double ApplyRate = 1.5;   // pedal travel per second
        static constexpr double ReleaseRate = 4.0; // pedal travel per second

        void update(bool pressed, double dt) {
            if (!(dt > 0.0)) return;

            const double target = pressed ? 1.0 : 0.0;
            const double maxStep = (pressed ? ApplyRate : ReleaseRate) * dt;
            m_value += std::clamp(target - m_value, -maxStep, maxStep);
            m_value = std::clamp(m_value, 0.0, 1.0);
        }

        inline void reset() { m_value = 0.0; }
        inline double value() const { return m_value; }

    private:
        double m_value = 0.0;
};

#endif /* ATG_ENGINE_SIM_BRAKE_PEDAL_H */
