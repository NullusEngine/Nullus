#pragma once
#include <cstdint>

namespace NLS::Editor
{
// Sample the presentation counter against wall time; editor updates may run
// several times without a presented frame, or use a fixed simulation delta.
class PresentedFrameRate
{
public:
    float Update(double nowSeconds, uint64_t presentedFrames)
    {
        if (!m_initialized || nowSeconds < m_sampleTime || presentedFrames < m_sampleFrames)
        {
            m_initialized = true;
            m_sampleTime = nowSeconds;
            m_sampleFrames = presentedFrames;
            m_rate = 0.0f;
            return m_rate;
        }
        const double elapsed = nowSeconds - m_sampleTime;
        if (elapsed >= 0.5)
        {
            m_rate = static_cast<float>(static_cast<double>(presentedFrames - m_sampleFrames) / elapsed);
            m_sampleTime = nowSeconds;
            m_sampleFrames = presentedFrames;
        }
        return m_rate;
    }
private:
    bool m_initialized = false;
    double m_sampleTime = 0.0;
    uint64_t m_sampleFrames = 0;
    float m_rate = 0.0f;
};
}
