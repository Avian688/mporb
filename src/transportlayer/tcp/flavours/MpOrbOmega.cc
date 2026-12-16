// SPDX-License-Identifier: LGPL-3.0-or-later
#include "MpOrbOmega.h"
#include "../MpOrbSubflowConnection.h"
#include "../../../common/DeltaShuffle.h"
#include "../../../common/OmegaStartup.h"
#include "../../../../../mptcp/src/transportlayer/tcp/MpTcpConnection.h"
#include "inet/transportlayer/tcp/Tcp.h"
#include <algorithm>
#include <cmath>
#include <limits>
namespace inet { namespace tcp {
Register_Class(MpOrbOmega);
Register_Class(MpOrbOmegaBoost10);
Register_Class(MpOrbOmegaPlus);
Register_Class(MpOrbOmegaStartup);
Register_Class(MpOrbOmegaNonEdgeDisjoint);

void MpOrbOmegaPlus::initialize()
{
    MpOrbDelta::initialize();
    gateShuffleGrowth = true;
    auto *tcp = conn->getTcpMain();
    jumpStart = tcp->par("omegaJumpStart").doubleValue();
    reclaimGain = tcp->par("omegaReclaimGain").doubleValue();
    reclaimCap = tcp->par("omegaReclaimCap").doubleValue();
    for (double fraction : {jumpStart, reclaimGain, reclaimCap})
        if (!std::isfinite(fraction) || fraction < 0 || fraction > 1)
            throw cRuntimeError("OmegaPlus growth fractions must be in [0, 1]");
}

void MpOrbOmegaPlus::processRexmitTimer(TcpEventCode& event)
{
    starting = false;
    MpOrbDelta::processRexmitTimer(event);
}

void MpOrbOmegaPlus::rackLossDetected()
{
    starting = false;
    MpOrbDelta::rackLossDetected();
}

double MpOrbOmegaPlus::measureInflight(const IntDataVec& data)
{
    const double u = MpOrbDelta::measureInflight(data);
    if (pathChanged || state->lossRecovery)
        starting = false;
    // PINT returns the old U and invalidates bottleneckId on a digest change.
    // Resume reclaim on the next valid echo, without a handover cooldown.
    freshFeedback = u > 0 && bottleneckId >= 0 &&
            check_and_cast<MpOrbSubflowConnection *>(conn)->isDeltaGrantEcho();
    return u;
}

uint32_t MpOrbOmegaPlus::computeWnd(double u, bool updateWc)
{
    // The inherited reaction timer permits one commit per RTT. Fast ACKs
    // keep Alpha and local congestion response, without spending Delta.
    if (!updateWc)
        return MpOrbDelta::computeWnd(u, false);

    const uint32_t committed = state->prevWnd ? state->prevWnd : state->snd_cwnd;
    const double target = state->eta;
    double proposal = 0;
    double ceiling = 0;
    if (freshFeedback && std::isfinite(u) && u > 0) {
        if (starting) {
            const double seconds = (smoothedEstimatedRtt > SIMTIME_ZERO ? smoothedEstimatedRtt : state->srtt).dbl();
            const double bdp = state->bottBW * seconds;
            if (bdp > 0 && state->sharingFlows > 0) {
                ceiling = target * bdp / state->sharingFlows;
                if (u < target && state->initialPhaseSharingFlows > 0)
                    proposal = std::min(std::max(0.0, ceiling - committed),
                            jumpStart * (target - u) * bdp / state->initialPhaseSharingFlows);
            }
        }
        else if (u < target)
            proposal = committed * std::min(reclaimGain * (target / u - 1), reclaimCap);
    }
    if (windowUpdate)
        windowUpdate->omegaProposed = proposal;
    const uint32_t alpha = state->additiveIncrease;
    const uint32_t increase = std::max(alpha, static_cast<uint32_t>(std::min(proposal,
            static_cast<double>(std::numeric_limits<uint32_t>::max()))));
    state->additiveIncrease = increase;
    const uint32_t window = MpOrbDelta::computeWnd(u, true);
    state->additiveIncrease = alpha;
    // Delta can take a starter over the limit even on a fully used link.
    if (ceiling > 0 && std::max(committed, window) >= std::floor(ceiling))
        starting = false;
    static const simsignal_t signal = cComponent::registerSignal("omegaAdditionalIncrease");
    conn->emit(signal, increase - alpha);
    return window;
}

void MpOrbOmegaStartup::initialize()
{
    MpOrbOmega::initialize();
    const auto rounds = conn->getTcpMain()->par("omegaStartupRounds").intValue();
    if (rounds < 0 || rounds > std::numeric_limits<unsigned>::max())
        throw cRuntimeError("omegaStartupRounds must be a nonnegative unsigned integer");
    remainingRounds = static_cast<unsigned>(rounds);
}

void MpOrbOmegaStartup::processRexmitTimer(TcpEventCode& event)
{
    remainingRounds = 0;
    MpOrbOmega::processRexmitTimer(event);
}

void MpOrbOmegaStartup::rackLossDetected()
{
    remainingRounds = 0;
    MpOrbOmega::rackLossDetected();
}

double MpOrbOmegaStartup::measureInflight(const IntDataVec& data)
{
    startupSample = false;
    const double u = MpOrbOmega::measureInflight(data);
    if (!remainingRounds || data.empty() || u <= 0)
        return u;
    if (pathChanged || state->lossRecovery) {
        remainingRounds = 0;
        return u;
    }
    // Only use the mean on the ACK that supplied this PINT observation.
    // The Delta grant serial alone would miss samples without a grant.
    const auto& sample = data.front();
    const uint32_t serial = sample.getPintShuffleSerial();
    if (check_and_cast<MpOrbSubflowConnection *>(conn)->isDeltaGrantEcho() &&
            sample.getPintInitialFlowCountCode() != 0 && canAdvertiseShuffle() &&
            (!hasStartupSerial || delta::isNewerSerial(serial, lastStartupSerial))) {
        lastStartupSerial = serial;
        hasStartupSerial = true;
        startupSample = true;
        meanRate = sample.getPintMeanConnectionRate();
    }
    return u;
}

uint32_t MpOrbOmegaStartup::computeWnd(double u, bool updateWc)
{
    if (!updateWc || !remainingRounds)
        return MpOrbOmega::computeWnd(u, updateWc);
    --remainingRounds;
    if (!startupSample || state->srtt <= SIMTIME_ZERO)
        return MpOrbOmega::computeWnd(u, updateWc);

    const double seconds = (smoothedEstimatedRtt > SIMTIME_ZERO ? smoothedEstimatedRtt : state->srtt).dbl();
    const auto decision = omega::startupDecision(aggregateRate(nominalRate(state)), meanRate,
            u, boostThreshold, state->bottBW, seconds, state->sharingFlows, state->initialPhaseSharingFlows,
            state->eta, state->additiveIncreasePercent, state->prevWnd ? state->prevWnd : state->snd_cwnd);
    if (decision.finished)
        remainingRounds = 0;
    const uint32_t ordinary = state->additiveIncrease;
    state->additiveIncrease = std::max(ordinary, decision.increase);
    const uint32_t window = MpOrbOmega::computeWnd(u, true);
    state->additiveIncrease = ordinary;
    if (window >= state->eta * state->bottBW * seconds / state->sharingFlows)
        remainingRounds = 0;

    static const auto meanSignal = cComponent::registerSignal("omegaStartupMeanRate");
    static const auto weightSignal = cComponent::registerSignal("omegaStartupWeight");
    static const auto increaseSignal = cComponent::registerSignal("omegaStartupIncrease");
    conn->emit(meanSignal, 8 * meanRate);
    conn->emit(weightSignal, decision.weight);
    conn->emit(increaseSignal, static_cast<double>(decision.increase));
    return window;
}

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
    boostTarget = conn->getTcpMain()->par("omegaBoostTarget").doubleValue();
    if (!std::isfinite(boostTarget) || boostTarget < boostThreshold || boostTarget > 0.95)
        throw cRuntimeError("omegaBoostTarget must be between omegaBoostThreshold and 0.95");
    boostSlope = conn->getTcpMain()->par("omegaBoostSlope").doubleValue();
    boostFlat = conn->getTcpMain()->par("omegaBoostFlat").boolValue();
    if (!std::isfinite(boostSlope) || boostSlope < 0)
        throw cRuntimeError("omegaBoostSlope must be finite and nonnegative");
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
        const double gain = boostFlat ? boostGainCap() : std::min(boostSlope * (boostTarget - u), boostGainCap());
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
