// SPDX-License-Identifier: LGPL-3.0-or-later
#ifndef INET_DELTA_SHUFFLE_H
#define INET_DELTA_SHUFFLE_H
#include <algorithm>
#include <cmath>
#include <cstdint>
namespace inet { namespace delta {
// Payload bytes/s. Six exponent bits and nine fraction bits encode the
// magnitude. The high bit is the grant sign; zero means no grant and the
// negative-zero code carries a valid grant of zero.
constexpr uint16_t GRANT_SIGN = 0x8000;
constexpr uint16_t MAGNITUDE_MASK = GRANT_SIGN - 1;
constexpr int RATE_FRACTION_BITS = 9;
constexpr int RATE_IMPLICIT_BIT = 1 << RATE_FRACTION_BITS;
constexpr int RATE_MIN_EXPONENT = -24;
constexpr int RATE_MAX_EXPONENT = RATE_MIN_EXPONENT + 62;

inline uint16_t encodeRate(double rate)
{
    if (!(rate > 0))
        return 0;
    if (rate >= std::ldexp(1.0, RATE_MAX_EXPONENT + 1))
        return MAGNITUDE_MASK;

    int exponent;
    const double fraction = std::frexp(rate, &exponent);
    if (exponent - 1 < RATE_MIN_EXPONENT)
        return static_cast<uint16_t>(std::ldexp(rate, RATE_FRACTION_BITS - RATE_MIN_EXPONENT));

    const int exponentCode = exponent - RATE_MIN_EXPONENT;
    const int fractionCode = static_cast<int>(std::ldexp(fraction, RATE_FRACTION_BITS + 1)) - RATE_IMPLICIT_BIT;
    return static_cast<uint16_t>((exponentCode << RATE_FRACTION_BITS) | fractionCode);
}

inline double decodeRate(uint16_t code)
{
    const int exponentCode = code >> RATE_FRACTION_BITS;
    const int fraction = code & (RATE_IMPLICIT_BIT - 1);
    if (exponentCode == 0)
        return std::ldexp(fraction, RATE_MIN_EXPONENT - RATE_FRACTION_BITS);
    return std::ldexp(RATE_IMPLICIT_BIT + fraction,
            RATE_MIN_EXPONENT + exponentCode - 1 - RATE_FRACTION_BITS);
}

inline double decodeGrant(uint16_t code)
{
    const double magnitude = decodeRate(code & MAGNITUDE_MASK);
    return (code & GRANT_SIGN) ? -magnitude : magnitude;
}

constexpr bool isNewerSerial(uint32_t serial, uint32_t previous)
{
    const uint32_t distance = serial - previous;
    return distance != 0 && distance < (uint32_t{1} << 31);
}

// Rates are payload bytes/s. Packet mass L/(x*T) is dimensionless.
struct LinkShuffle {
    int64_t epoch = -1;
    double mass = 0, rateMass = 0;
    double previousMass = 0, previousMeanRate = 0;
    double remainingPositiveRate = 0, remainingNegativeRate = 0;
    uint64_t firstConnectionId = 0;
    bool multipleConnections = false, previousRoundShared = false;

    constexpr void beginRound(int64_t nextEpoch, double rateBudget) {
        if (nextEpoch != epoch) {
            const bool adjacent = nextEpoch == epoch + 1 && mass > 0;
            previousMass = adjacent ? mass : 0;
            previousMeanRate = adjacent ? rateMass / mass : 0;
            previousRoundShared = adjacent && multipleConnections;
            mass = rateMass = 0;
            multipleConnections = false;
            remainingPositiveRate = remainingNegativeRate = rateBudget;
            epoch = nextEpoch;
        }
    }

    constexpr void observe(double packetMass, double connectionRate, uint64_t connectionId) {
        if (mass == 0)
            firstConnectionId = connectionId;
        else if (connectionId != firstConnectionId)
            multipleConnections = true;
        mass += packetMass;
        rateMass += packetMass * connectionRate;
    }

    uint16_t grantCorrection(double requested, bool *clipped = nullptr) {
        const bool negative = requested < 0;
        double& remaining = negative ? remainingNegativeRate : remainingPositiveRate;
        if (clipped != nullptr)
            *clipped = std::abs(requested) > remaining;
        const uint16_t magnitude = encodeRate(std::min(std::abs(requested), remaining));
        remaining -= decodeRate(magnitude);
        return negative || magnitude == 0 ? magnitude | GRANT_SIGN : magnitude;
    }
};

// allowance = beta*B/Mprev. An uninitialised/idle population gives no correction.
constexpr double rateCorrection(double mass, double allowance, double X, double meanX) {
    return meanX > 0 ? mass * allowance * (1 - X / meanX) : 0;
}
} }
#endif
