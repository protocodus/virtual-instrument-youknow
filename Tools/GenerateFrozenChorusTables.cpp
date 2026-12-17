#include "FrozenTableWriter.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <limits>
#include <memory>
#include <vector>
#if !defined(YOUKNOW_VERIFY_FROZEN_TABLES)
#undef YOUKNOW_EMBEDDED_TARGET
#define YOUKNOW_GENERATE_BBD_TABLES 1
#endif
#define private public
#include "../Source/DSP/YouKnowChorus.cpp"
#undef private

int main(int argc, char** argv)
{
    if (argc != 2) return 2;
    using namespace youknow;
    using namespace frozen_table_writer;
    destination = argv[1];
    std::filesystem::create_directories(destination);
    const auto bbd = [](const char* name, const auto& table) {
        file(name, [&](auto& out) {
            out << "{{\n";
            for (const auto& node : table) {
                out << '{'; value(out, node.value); out << ',';
                value(out, node.slope); out << "},\n";
            }
            out << "}}";
        });
    };
#if defined(YOUKNOW_VERIFY_FROZEN_TABLES)
    bbd("BbdTransfer", bbdTransferHermiteTable);
    bbd("BbdServicedBias", bbdServicedBiasHermiteTable);
    bbd("BbdServicedBiasAsymmetric", bbdServicedBiasAsymmetricHermiteTable);
#else
    const auto buildSymmetric = [](double curvature) {
        std::array<BbdHermiteTable::Sample, bbdTransferHermiteIntervals + 1u> nodes {};
        for (std::size_t index = 0; index < nodes.size(); ++index) {
            const double normalised = bbdTransferHermiteLimit
                * static_cast<double>(index)
                / static_cast<double>(bbdTransferHermiteIntervals);
            nodes[index] = bbdSymmetricSample(normalised, curvature);
        }
        return nodes;
    };
    std::array<BbdAsymmetricHermiteTable::Sample,
               bbdAsymmetricHermiteIntervals + 1u> asymmetricNodes {};
    for (std::size_t index = 0; index < asymmetricNodes.size(); ++index) {
        const double r = -bbdAsymmetricHermiteLimit
            + (2.0 * bbdAsymmetricHermiteLimit)
                  * static_cast<double>(index)
                  / static_cast<double>(bbdAsymmetricHermiteIntervals);
        asymmetricNodes[index] = bbdAsymmetricSample(r);
    }
    bbd("BbdTransfer", buildSymmetric(static_cast<double>(bbdSaturationCurvature)));
    bbd("BbdServicedBias", buildSymmetric(static_cast<double>(bbdServicedBiasCurvature)));
    bbd("BbdServicedBiasAsymmetric", asymmetricNodes);
#endif
    scalar("ChorusIdealNoiseMoment", noiseMomentsFor(ChorusSupportProfile::IdealFollowers));
    scalar("ChorusFiniteNoiseMoment", noiseMomentsFor(ChorusSupportProfile::Nominal2SA1015));
}
