// SPDX-License-Identifier: LGPL-3.0-or-later
#ifndef INET_MPORB_OMEGA_STARTUP_H
#define INET_MPORB_OMEGA_STARTUP_H

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace inet { namespace omega {

struct StartupDecision {
    double weight;
    uint32_t increase;
    bool finished;
};

// All rates are in payload bytes/s. The fair window limits only accelerated
// growth. Ordinary Omega still handles congestion and the cwnd-limited gate.
inline StartupDecision startupDecision(double rate, double mean, double u, double boostThreshold,
        double bandwidth, double rtt, int flows, int starters, double eta, double gain, uint32_t window)
{
    if (!(bandwidth > 0 && rtt > 0 && flows > 0 && gain > 0 && std::isfinite(u) && u >= 0))
        return {0, 0, false};
    const double bdp = bandwidth * rtt;
    const double room = eta * bdp / flows - window;
    if (room < 1)
        return {0, 0, true};

    const bool shared = mean > 0 && std::isfinite(mean);
    if (!shared && flows > 1)
        return {0, 0, false}; // wait for a complete shared round
    const double deficit = shared ? std::clamp(1 - rate / mean, 0.0, 1.0) : 0;
    // Spare capacity can accelerate even an above-average connection. Taper
    // that allowance near the boost threshold, without adding two budgets.
    const double spare = std::clamp((boostThreshold - u) / gain, 0.0, 1.0);
    const double weight = std::max(deficit, spare);
    const double budget = gain * bdp / std::max(1, starters);
    const double increase = std::min({room, budget * weight, double(std::numeric_limits<uint32_t>::max())});
    return {weight, static_cast<uint32_t>(increase), weight == 0 && shared};
}

} }
#endif
