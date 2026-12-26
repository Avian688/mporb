// SPDX-License-Identifier: LGPL-3.0-or-later
#include "MpOrbArrivalScheduler.h"
#include "MpOrbSubflowConnection.h"

#include "../../../../mptcp/src/transportlayer/tcp/MpTcpConnection.h"

#include <algorithm>
#include <cmath>

namespace inet {
namespace tcp {

MpOrbArrivalScheduler::MpOrbArrivalScheduler(MpTcpConnection *connection)
    : MpTcpPacketScheduler(connection)
{
    schedulingMode = MODE;
}

simtime_t MpOrbArrivalScheduler::getSilentTime(SubflowConnection *subflow) const
{
    const simtime_t rtt = subflow->getSchedulingRtt();
    if (rtt == SIMTIME_MAX)
        return SIMTIME_MAX;
    // A path without data out may get some now.
    if (subflow->getRexmitQueue()->rexmitMap.empty())
        return simTime() + SILENT_RTTS * rtt;
    const auto& oldest = subflow->getRexmitQueue()->rexmitMap.begin()->second;
    simtime_t last = subflow->getDeliveredTime();
    // Sending it again counts only if the path was not silent by then.
    if (!oldest.everRetransmitted || oldest.m_lastSentTime < last + SILENT_RTTS * rtt)
        last = std::max(last, oldest.m_lastSentTime);
    return last + SILENT_RTTS * rtt;
}

MpOrbArrivalScheduler::Path MpOrbArrivalScheduler::evaluatePath(SubflowConnection *subflow) const
{
    Path path;
    if (subflow == nullptr || !subflow->isActiveForDefaultScheduler() ||
            subflow->getSchedulingRtt() == SIMTIME_MAX || getSilentTime(subflow) <= simTime())
        return path;

    const auto *state = subflow->getState();
    auto *algorithm = check_and_cast<TcpPacedFamily *>(subflow->getTcpAlgorithm());
    auto *scoreboard = subflow->getRexmitQueue();
    const double now = simTime().dbl();
    const double rtt = subflow->getSchedulingRtt().dbl();
    const double mss = state->snd_mss;
    // Only whole segments are sent.
    const double window = mss * std::max(1., std::floor(std::min(algorithm->getCwnd(), state->snd_wnd) / mss));
    // Lost segments are resent before anything new leaves.
    const double lost = static_cast<double>(scoreboard->getLost()) - scoreboard->getTotalRetransmitted();
    const double queued = subflow->getSchedulerUnsentBytes() + std::max(0., lost);
    path.nextAck = rtt + (scoreboard->rexmitMap.empty() ? now : scoreboard->rexmitMap.begin()->second.m_lastSentTime.dbl());
    // A path that has not acknowledged any data yet may be down, so nothing is queued behind its first window.
    if (algorithm->getRtt() <= SIMTIME_ZERO && state->pipe + queued + mss > window)
        return path;

    // A segment leaves once the pacer allows it and the segment one window ahead of it is acknowledged.
    auto windowOpens = [&](double ahead) {
        if (state->pipe + ahead + mss <= window)
            return now;
        const auto previous = scoreboard->rexmitMap.lower_bound(
                state->snd_max - static_cast<uint32_t>(window - mss - ahead));
        return previous == scoreboard->rexmitMap.end() ? now :
                std::max(now, previous->second.m_lastSentTime.dbl() + rtt);
    };
    const double paced = subflow->paceMsg->isScheduled() ? subflow->paceMsg->getArrivalTime().dbl() : now;
    const double ahead = std::min(std::fmod(queued, window), window - mss);

    // INT separates the queueing towards the receiver from the queueing on the way back.
    simtime_t forwardDelay;
    if (!check_and_cast<MpOrbSubflowConnection *>(subflow)->getSchedulerForwardDelay(forwardDelay))
        forwardDelay = subflow->getSchedulingRtt() / 2;

    path.subflow = subflow;
    path.leave = std::floor(queued / window) * rtt + std::max(windowOpens(ahead),
            std::max(paced, windowOpens(0)) + ahead / mss * subflow->intersendingTime.dbl());
    path.arrival = path.leave + forwardDelay.dbl();
    return path;
}

SubflowConnection *MpOrbArrivalScheduler::selectDefaultSubflow(uint32_t bytes)
{
    // Linux only schedules when an ACK or new data arrives. What the paths send until the next ACK must be queued now.
    // Each segment goes to the path that delivers it first, which can be a faster path that is still busy.
    Path first, next; // the earliest arrival, and the earliest times over all paths
    uint32_t paths = 0;
    for (auto *subflow : connection->getSubflows()) {
        const Path path = evaluatePath(subflow);
        next.nextAck = std::min(next.nextAck, path.nextAck);
        next.leave = std::min(next.leave, path.leave);
        if (path.arrival < first.arrival)
            first = path;
        if (path.subflow != nullptr)
            paths++;
    }
    if (next.leave >= std::max(next.nextAck, simTime().dbl() + QUEUE_TIME))
        return nullptr;
    // When the send buffer runs full, the first paths would take all of it. defaultCwnd shares it between the paths.
    const uint32_t room = std::min(connection->getSendBufferRemaining(), connection->getSendWindowRemaining());
    if (room <= paths * bytes && connection->getPendingRecoveryBytes() == 0)
        return selectCwndBoundedSubflow(bytes);
    return first.subflow;
}

uint32_t MpOrbArrivalScheduler::getBoundedAssignmentSpace(SubflowConnection *subflow, uint32_t segmentBytes) const
{
    // Keeps defaultCwnd from using a path that may be down.
    return evaluatePath(subflow).subflow == nullptr ? 0 :
            MpTcpPacketScheduler::getBoundedAssignmentSpace(subflow, segmentBytes);
}

simtime_t MpOrbArrivalScheduler::getNextSilentTime() const
{
    simtime_t next = SIMTIME_MAX;
    for (auto *subflow : connection->getSubflows()) {
        if (subflow != nullptr && subflow->isActiveForDefaultScheduler() && getSilentTime(subflow) > simTime())
            next = std::min(next, getSilentTime(subflow));
    }
    return next;
}

void MpOrbArrivalScheduler::findSilentData(uint32_t& start, uint32_t& end)
{
    const uint32_t una = connection->getState()->snd_una, sent = connection->getState()->snd_max - una;
    std::map<SubflowConnection *, uint32_t> silentPaths;
    for (auto *subflow : connection->getSubflows()) {
        if (subflow != nullptr && getSilentTime(subflow) <= simTime())
            silentPaths[subflow] = resent.count(subflow) > 0 ? seqMax(una, resent[subflow]) : una;
    }
    resent = silentPaths; // forgets the paths that have answered

    // Sort the missing data, so that what the receiver waits for goes first.
    std::map<uint32_t, uint32_t> missing; // bytes by distance from una
    for (const bool silent : {true, false}) {
        for (auto *subflow : connection->getSubflows()) {
            if (subflow == nullptr || (resent.count(subflow) > 0) != silent)
                continue;
            const auto *holder = check_and_cast<MpOrbSubflowConnection *>(subflow);
            for (const auto *mappings : {&holder->getSentDsnMappings(), &holder->getUnsentDsnMappings()}) {
                for (const auto& entry : *mappings) {
                    const uint32_t dsn = seqMax(silent ? resent[subflow] : una, entry.second.dsnStart);
                    // A path that stays down keeps old data, which looks new again once the sequence numbers wrap.
                    if (!seqLess(dsn, entry.second.dsnEnd) || entry.second.dsnEnd - una > sent)
                        continue;
                    if (silent)
                        missing[dsn - una] = entry.second.dsnEnd - dsn;
                    else
                        missing.erase(dsn - una);
                }
            }
        }
        if (missing.empty())
            return;
    }
    start = una + missing.begin()->first;
    end = start + missing.begin()->second;
    for (auto& path : resent)
        path.second = seqMax(path.second, end);
}

} // namespace tcp
} // namespace inet
