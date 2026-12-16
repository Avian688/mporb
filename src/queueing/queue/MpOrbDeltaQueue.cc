// SPDX-License-Identifier: LGPL-3.0-or-later
#include "MpOrbDeltaQueue.h"
#include "../../common/DeltaShuffleTag.h"
#include "../../../../orbtcp/src/common/IntTag_m.h"
#include <algorithm>
#include <cmath>
namespace inet {
Register_Class(DeltaShuffleTag);
namespace queueing {
Define_Module(MpOrbDeltaQueue);
MpOrbDeltaQueue::~MpOrbDeltaQueue()
{
    if (deltaShuffleTimer != nullptr)
        cancelAndDelete(deltaShuffleTimer);
}
void MpOrbDeltaQueue::initialize(int stage)
{
    PintQueue::initialize(stage);
    if (stage != INITSTAGE_LOCAL)
        return;
    deltaIntervalOverride = par("deltaShuffleInterval");
    deltaShuffleFraction = par("deltaShuffleFraction");
    deltaGrantStarters = par("deltaGrantStarters");
    deltaShuffleThreshold = par("deltaShuffleThreshold");
    deltaRateFloor = par("deltaRateFloor").doubleValue() / 8;
    if (deltaIntervalOverride < SIMTIME_ZERO || !std::isfinite(deltaShuffleFraction) ||
            deltaShuffleFraction < 0 || deltaShuffleFraction > 1 ||
            !std::isfinite(deltaShuffleThreshold) || deltaShuffleThreshold < 0 || deltaShuffleThreshold > 1 ||
            !std::isfinite(deltaRateFloor) || deltaRateFloor <= 0)
        throw cRuntimeError("Invalid Delta shuffle parameters");
    if (deltaShuffleFraction > 0)
        deltaShuffleTimer = new cMessage("Delta shuffle round");

}
void MpOrbDeltaQueue::startDeltaShuffleRound()
{
    // Sample the latest queue estimate once. Mid-round RTT updates never move
    // this deadline or change the normalisation of packets in the current round.
    deltaInterval = deltaIntervalOverride > SIMTIME_ZERO ? deltaIntervalOverride :
            (avgRtt > SIMTIME_ZERO ? avgRtt :
             (fixedAvgRtt > SIMTIME_ZERO ? fixedAvgRtt : pintInitialRtt));
    const double rateBudget = deltaShuffleFraction * getLinkBandwidthBytesPerSecond();
    deltaShuffle.beginRound(deltaShuffle.epoch + 1, rateBudget);
    scheduleAt(simTime() + deltaInterval, deltaShuffleTimer);
    static const simsignal_t intervalSignal = registerSignal("mpOrbDeltaRoundInterval");
    cSimpleModule::emit(intervalSignal, deltaInterval);
}

void MpOrbDeltaQueue::handleMessage(cMessage *message)
{
    if (message == deltaShuffleTimer) {
        if (deltaShuffle.mass > 0)
            startDeltaShuffleRound();
        else
            // One complete idle round: expire old averages and stop the timer.
            // The next Delta data packet starts a fresh observation round.
            deltaShuffle.beginRound(deltaShuffle.epoch + 1, 0);
    }

    else
        PintQueue::handleMessage(message);
}
void MpOrbDeltaQueue::processTelemetryExtension(const Ptr<tcp::TcpHeader>& tcpHeader,
        IntTag& intTag, uint64_t tcpPayloadBytes, double bandwidthBytesPerSecond, bool selectedBottleneck)
{
    if (deltaShuffleFraction <= 0)
        return;
    const auto rates = tcpHeader->findTag<DeltaShuffleTag>();
    if (!rates)
        return;
    if (!deltaShuffleTimer->isScheduled())
        startDeltaShuffleRound();
    if (rates->connectionRateCode < rates->subflowRateCode ||
            rates->connectionRateCode > delta::MAGNITUDE_MASK ||
            (rates->sharedLinkId > 0 && (rates->sharedRateCode < rates->subflowRateCode ||
                                        rates->sharedRateCode > rates->connectionRateCode)))
        throw cRuntimeError("Invalid Delta sender rate telemetry");

    // Only the advertised output link uses the combined rate of matching siblings.
    const double connectionRate = delta::decodeRate(rates->connectionRateCode);
    const double nominalRate = delta::decodeRate(rates->rateCodeForLink(getId()));
    const double mass = tcpPayloadBytes /
            (std::max(nominalRate, deltaRateFloor) * deltaInterval.dbl());
    deltaShuffle.observe(mass, connectionRate, intTag.getConnId());
    // The PINT winner just wrote its local U and cleared the old grant.
    auto& sample = intTag.getIntDataForUpdate().front();
    // OmegaStartup advertises immediately. Relay the last shared round even
    // when utilisation is too low for a grant. A lone sender is not a peer.
    if (selectedBottleneck && !deltaGrantStarters && intTag.getInitialPhase() && deltaShuffle.previousRoundShared)
        sample.setPintMeanConnectionRate(deltaShuffle.previousMeanRate);
    if (selectedBottleneck && deltaShuffle.previousRoundShared &&
            sample.getPintUtilization() > deltaShuffleThreshold) {
        const double meanRate = deltaShuffle.previousMeanRate;
        const double allowance = deltaShuffle.previousMass > 0 ?
                deltaShuffleFraction * bandwidthBytesPerSecond / deltaShuffle.previousMass : 0;
        const double correction = delta::rateCorrection(mass, allowance, connectionRate, meanRate);
        // Weighted OmegaStartup already rewards a rate deficit. Leave the positive budget
        // available to other connections, but still issue negative grants.
        if (!deltaGrantStarters && intTag.getInitialPhase() && correction > 0)
            return;
        if (!std::isfinite(correction))
            throw cRuntimeError("Invalid Delta fairness feedback");
        static const simsignal_t windowTrace = registerSignal("mpOrbWindowUpdate");
        bool clipped = false;
        const uint16_t grant = deltaShuffle.grantCorrection(correction, mayHaveListeners(windowTrace) ? &clipped : nullptr);
        sample.setPintShuffleGrantCode(grant);
        if (clipped)
            sample.setPintShuffleBudgetClipped(true);
        const double effectiveAllowance = correction != 0 ?
                allowance * (delta::decodeGrant(grant) / correction) : allowance;
        static const simsignal_t meanSignal = registerSignal("mpOrbDeltaMeanConnectionRate");
        static const simsignal_t allowanceSignal = registerSignal("mpOrbDeltaRateAllowance");
        cSimpleModule::emit(meanSignal, 8 * meanRate);
        cSimpleModule::emit(allowanceSignal, 8 * effectiveAllowance);
    }
}
} }
