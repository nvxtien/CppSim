#pragma once
// ============================================================================
// Minimal Header-Only BCS Gap Equation Solver — Delta(T) / Delta(0)
//   Solves the self-consistent BCS integral equation:
//     1 / lambda = integral_0^{hw_D} (dE / sqrt(E^2 + Delta^2)) * tanh(sqrt(E^2 + Delta^2) / (2 k_B T))
// ============================================================================

#include <algorithm>
#include <cmath>
#include <vector>

namespace physics {

struct BCSData {
    double delta0_meV = 0.0;
    double tc_K       = 0.0;
    std::vector<float> t_rel;     // T / T_c in [0, 1.2]
    std::vector<float> delta_rel; // Delta(T) / Delta(0)
};

inline BCSData compute_bcs(double lambda = 0.35, double hw_D_meV = 30.0) {
    constexpr double kB_meV_per_K = 0.08617333262;
    BCSData out;
    out.delta0_meV = hw_D_meV / std::sinh(1.0 / std::max(0.05, lambda));
    out.tc_K = (out.delta0_meV / 1.763877) / kB_meV_per_K;

    const int N_pts = 80;
    const int N_int = 180;
    out.t_rel.reserve(N_pts + 1);
    out.delta_rel.reserve(N_pts + 1);

    for (int i = 0; i <= N_pts; ++i) {
        double tr = 1.20 * static_cast<double>(i) / N_pts;
        out.t_rel.push_back(static_cast<float>(tr));
        if (tr >= 1.0) {
            out.delta_rel.push_back(0.0f);
            continue;
        }
        if (tr < 1e-3) {
            out.delta_rel.push_back(1.0f);
            continue;
        }
        double kBT = tr * out.tc_K * kB_meV_per_K;
        double delta = out.delta0_meV * std::sqrt(std::max(0.0, 1.0 - tr * tr));

        // Fixed-point iteration of the self-consistent BCS gap equation
        for (int it = 0; it < 28; ++it) {
            double sum = 0.0;
            for (int j = 0; j < N_int; ++j) {
                double u0 = static_cast<double>(j) / N_int;
                double u1 = static_cast<double>(j + 1) / N_int;
                double um = 0.5 * (u0 + u1);
                double e  = hw_D_meV * (um * um);
                double de = hw_D_meV * (u1 * u1 - u0 * u0);
                double E  = std::sqrt(e * e + delta * delta);
                sum += (de / E) * std::tanh(E / (2.0 * kBT));
            }
            double target = 1.0 / lambda;
            double ratio = sum / target;
            delta *= std::clamp(ratio, 0.5, 1.5);
            if (std::fabs(ratio - 1.0) < 1e-5) break;
        }
        out.delta_rel.push_back(static_cast<float>(std::clamp(delta / out.delta0_meV, 0.0, 1.0)));
    }
    return out;
}

} // namespace physics
