// SPDX-License-Identifier: LGPL-3.0-or-later
#include "MpOrbDelta.h"
#include "../MpOrbConnection.h"
#include "../MpOrbSubflowConnection.h"
#include "../../../common/DeltaShuffle.h"
#include <algorithm>
#include <cmath>
#include <limits>
namespace inet { namespace tcp {
Register_Class(MpOrbDelta);
Register_Class(MpOrbDeltaNoAlpha);

void MpOrbDelta::initialize()
{
    MpOrbSemiCoupledAlpha::initialize();
    const auto minimum = conn->getTcpMain()->par("deltaMinAckedBytes").intValue();
    if (minimum < 0 || minimum > std::numeric_limits<int32_t>::max())
        throw cRuntimeError("deltaMinAckedBytes is outside the TCP sequence comparison range");
    minAckedBytes = static_cast<uint32_t>(minimum);
}

bool MpOrbDelta::canAdvertiseShuffle() const
{
    return minAckedBytes == 0 ||
            check_and_cast<MpOrbConnection *>(getMetaConnection())->hasAcknowledgedDeltaPayload(minAckedBytes);
}

void MpOrbDeltaNoAlpha::adjustAdditiveIncrease()
{
    // Keep the per-subflow increase from OrbCC and report it faithfully in traces.
    if (windowUpdate && state) {
        windowUpdate->pintIncrease = state->additiveIncrease;
        windowUpdate->alphaIncrease = state->additiveIncrease;
    }
}

double MpOrbDelta::nominalRate(const OrbtcpStateVariables *subflowState)
{
    // Use a nominal cwnd/RTT rate and bootstrap with 20 ms before the first RTT sample.
    const double srtt = subflowState->srtt > SIMTIME_ZERO ? subflowState->srtt.dbl() : 0.02;
    return subflowState->snd_cwnd / srtt;
}

double MpOrbDelta::aggregateRate(double subflowRate) const
{
    double connectionRate = 0;
    if (auto *meta = check_and_cast<MpOrbSubflowConnection *>(conn)->getMetaConnection()) {
        for (auto *sf : meta->getSubflows()) {
            if (dynamic_cast<MpOrbDelta *>(sf->getTcpAlgorithm()) &&
                    sf->isTransportActiveForScheduler() && !sf->isSchedulerStale())
                connectionRate += nominalRate(static_cast<const OrbtcpStateVariables *>(sf->getState()));
        }
    }
    return std::max(subflowRate, connectionRate);
}

void MpOrbDelta::stampTelemetry(DeltaShuffleTag& tag, IntMetaData& sample)
{
    tag = DeltaShuffleTag();
    sample.setPintShuffleSerial(++nextSerial);
    sample.setPintShuffleGrantCode(0);
    const double subflowRate = nominalRate(state);
    tag.subflowRateCode = delta::encodeRate(subflowRate);
    tag.connectionRateCode = delta::encodeRate(aggregateRate(subflowRate));
    static const simsignal_t xSignal = cComponent::registerSignal("mpOrbDeltaSubflowRate");
    static const simsignal_t totalSignal = cComponent::registerSignal("mpOrbDeltaConnectionRate");
    conn->emit(xSignal, 8 * delta::decodeRate(tag.subflowRateCode));
    conn->emit(totalSignal, 8 * delta::decodeRate(tag.connectionRateCode));
}

double MpOrbDelta::measureInflight(const IntDataVec& data)
{
    const bool echo = !data.empty() && check_and_cast<MpOrbSubflowConnection *>(conn)->isDeltaGrantEcho();
    if (windowUpdate) {
        const bool hasSample = !data.empty() && data.front().getB() > 0;
        windowUpdate->echoedPintHopId = hasSample ? data.front().getHopId() : -1;
        windowUpdate->echoedPintU = hasSample ? data.front().getPintUtilization() : 0;
        if (echo && data.front().getPintShuffleGrantCode() == 0)
            ++windowUpdate->deltaNoGrant;
    }
    if (echo && data.front().getPintShuffleGrantCode() != 0 &&
            (!hasShuffleSerial || delta::isNewerSerial(data.front().getPintShuffleSerial(), lastShuffleSerial))) {
        lastShuffleSerial = data.front().getPintShuffleSerial();
        hasShuffleSerial = true;
        const double correction = delta::decodeGrant(data.front().getPintShuffleGrantCode());
        if (state->srtt > SIMTIME_ZERO)
            pendingShuffleBytes += correction * state->srtt.dbl();
        if (windowUpdate) {
            ++windowUpdate->deltaGrants;
            windowUpdate->deltaZeroGrants += correction == 0;
            windowUpdate->deltaBudgetClipped += data.front().getPintShuffleBudgetClipped();
        }
        static const simsignal_t correctionSignal = cComponent::registerSignal("mpOrbDeltaCorrection");
        conn->emit(correctionSignal, 8 * correction);
    }
    // Preserve Alpha's local telemetry processing and coupled AI/MD.
    return MpOrbSemiCoupledAlpha::measureInflight(data);
}

uint32_t MpOrbDelta::computeWnd(double u, bool updateWc)
{
    const uint32_t orbWindow = MpOrbSemiCoupledAlpha::computeWnd(u, updateWc);
    // Fast Alpha feedback remains unchanged. Its growth gate may return the
    // current cwnd, which already includes an earlier adjustment; adding the
    // pending shuffle on every ACK would then spend it repeatedly.
    if (!updateWc)
        return orbWindow;

    const double wholeBytes = std::trunc(pendingShuffleBytes);
    if (windowUpdate)
        windowUpdate->deltaPendingWholeBytes = wholeBytes;
    uint32_t window = static_cast<uint32_t>(std::clamp(orbWindow + wholeBytes,
            static_cast<double>(state->snd_mss),
            static_cast<double>(std::numeric_limits<uint32_t>::max())));
    if (gateShuffleGrowth && window > state->snd_cwnd)
        window = std::max(state->snd_mss, limitCwndGrowth(window, isCwndLimited()));
    // Apply and consume once at OrbCC's normal RTT-paced commit.
    state->prevWnd = window;
    pendingShuffleBytes -= wholeBytes; // keep sub-byte rounding only
    static const simsignal_t appliedSignal = cComponent::registerSignal("mpOrbDeltaAppliedShuffle");
    if (state->srtt > SIMTIME_ZERO)
        conn->emit(appliedSignal, 8 * (static_cast<double>(window) - orbWindow) / state->srtt.dbl());
    return window;
}
} }
