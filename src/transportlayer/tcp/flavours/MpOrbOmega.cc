// SPDX-License-Identifier: LGPL-3.0-or-later
#include "MpOrbOmega.h"
#include "../MpOrbSubflowConnection.h"
#include "../../../common/DeltaShuffle.h"
#include "../../../../../mptcp/src/transportlayer/tcp/MpTcpConnection.h"
#include "inet/transportlayer/tcp/Tcp.h"
#include <algorithm>
#include <cmath>
#include <limits>
namespace inet { namespace tcp {
Register_Class(MpOrbOmega);
Register_Class(MpOrbOmegaNonEdgeDisjoint);

void MpOrbOmegaNonEdgeDisjoint::stampTelemetry(DeltaShuffleTag& tag, IntMetaData& sample)
{
    MpOrbDelta::stampTelemetry(tag, sample);
    sample.setPintUseOutputLinkId(true);
    const auto *subflow = check_and_cast<const MpOrbSubflowConnection *>(conn);
    const int linkId = freshBottleneckId();
    const auto *meta = getMetaConnection();
    if (linkId < 0 || meta == nullptr || !subflow->isTransportActiveForScheduler() || subflow->isSchedulerStale())
        return;

    double sharedRate = nominalRate(state);
    for (auto *sibling : meta->getSubflows()) {
        if (sibling == subflow || !sibling->isTransportActiveForScheduler() || sibling->isSchedulerStale())
            continue;
        const auto *algorithm = dynamic_cast<const MpOrbOmegaNonEdgeDisjoint *>(sibling->getTcpAlgorithm());
        if (algorithm != nullptr && algorithm->freshBottleneckId() == linkId)
            sharedRate += nominalRate(static_cast<const OrbtcpStateVariables *>(sibling->getState()));
    }

    const uint16_t sharedRateCode = delta::encodeRate(sharedRate);
    if (sharedRateCode > tag.subflowRateCode) {
        tag.sharedLinkId = linkId;
        tag.sharedRateCode = std::min(sharedRateCode, tag.connectionRateCode);
    }
}

double MpOrbOmegaNonEdgeDisjoint::measureInflight(const IntDataVec& data)
{
    if (!data.empty() && check_and_cast<MpOrbSubflowConnection *>(conn)->isDeltaGrantEcho()) {
        const auto& sample = data.front();
        const simtime_t time = sample.getTs();
        const uint32_t serial = sample.getPintShuffleSerial();
        if (sample.getPintUseOutputLinkId() && sample.getB() > 0 && sample.getHopId() > 0 &&
                time >= SIMTIME_ZERO && time <= simTime() &&
                (!hasBottleneckSample || (time >= bottleneckSampleTime && delta::isNewerSerial(serial, bottleneckSerial)))) {
            const uint32_t digest = sample.getPathDigest();
            // Wait for another observation after a route change before grouping this subflow.
            bottleneckLinkId = hasBottleneckSample && digest != bottleneckPathDigest ? -1 : sample.getHopId();
            bottleneckSampleTime = time;
            bottleneckPathDigest = digest;
            bottleneckSerial = serial;
            hasBottleneckSample = true;
        }
    }
    return MpOrbOmega::measureInflight(data);
}

int MpOrbOmegaNonEdgeDisjoint::freshBottleneckId() const
{
    if (bottleneckLinkId <= 0 || state->srtt <= SIMTIME_ZERO || simTime() - bottleneckSampleTime > 2 * state->srtt)
        return -1;
    return bottleneckLinkId;
}

void MpOrbOmega::initialize()
{
    MpOrbDelta::initialize();
    boostThreshold = conn->getTcpMain()->par("omegaBoostThreshold").doubleValue();
    if (!std::isfinite(boostThreshold) || boostThreshold < 0 || boostThreshold > 0.95)
        throw cRuntimeError("omegaBoostThreshold must be between 0 and 0.95");
}

uint32_t MpOrbOmega::computeWnd(double u, bool updateWc)
{
    const uint32_t alphaAi = state->additiveIncrease;
    if (windowUpdate && updateWc)
        windowUpdate->omegaProposed = 0;
    // Fast ACKs use Alpha unchanged. B/N is in payload bytes/s;
    // use the same RTT as OrbCC's AI calculation to convert rate to bytes.
    if (updateWc && !firstRTT && !state->initialPhase &&
            std::isfinite(u) && u >= 0 && u < boostThreshold &&
            state->sharingFlows > 0 && rtt > SIMTIME_ZERO) {
        const double fairWindow = (static_cast<double>(state->bottBW) /
                state->sharingFlows) * rtt.dbl();
        const double gain = std::min(0.2 * (0.95 - u), state->additiveIncreasePercent);
        const double fastAi = gain * fairWindow;
        if (windowUpdate)
            windowUpdate->omegaProposed = fastAi;
        state->additiveIncrease = static_cast<uint32_t>(std::min(
                std::max(static_cast<double>(alphaAi), fastAi),
                static_cast<double>(std::numeric_limits<uint32_t>::max())));
    }
    const uint32_t extraAi = state->additiveIncrease - alphaAi;
    // Parent retains the growth gate, local MD, fairness correction and floor.
    const uint32_t window = MpOrbDelta::computeWnd(u, updateWc);
    state->additiveIncrease = alphaAi; // never leak the boost into fast feedback
    if (updateWc) {
        static const simsignal_t signal = cComponent::registerSignal("omegaAdditionalIncrease");
        conn->emit(signal, extraAi);
    }
    return window;
}
} }
