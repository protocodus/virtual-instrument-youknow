#pragma once

#include "ProtocodusDSP/Effects/BbdLine.h"

namespace youknow
{
// Thornber1974, pp1236-1237/1244 & Reticon1977, p5/Fig6 effective BBD
// output-packet covariance family, delegated to ProtocodusDSP::effects::BbdBucketNoise.
struct ChorusBucketNoise
{
    using Coefficients = protocodus::dsp::effects::BbdBucketNoise::Coefficients;

    [[nodiscard]] static Coefficients coefficients(double fraction,
                                                    double correlation) noexcept
    {
        return protocodus::dsp::effects::BbdBucketNoise::Design(fraction, correlation);
    }

    static void normalize(Coefficients& c, double weightedCosineMoment) noexcept
    {
        protocodus::dsp::effects::BbdBucketNoise::Normalize(c, weightedCosineMoment);
    }

    [[nodiscard]] static float step(float storage, float transfer,
                                    float previousTransfer,
                                    const Coefficients& c) noexcept
    {
        return static_cast<float>(protocodus::dsp::effects::BbdBucketNoise::Step(
            storage, transfer, previousTransfer, c));
    }
};
} // namespace youknow
