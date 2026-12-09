// SPDX-License-Identifier: LGPL-3.0-or-later
#include "MpOrbUtilizationScheduler.h"
#include "MpOrbSubflowConnection.h"
#include "../../../../mptcp/src/transportlayer/tcp/MpTcpConnection.h"

#include <limits>

namespace inet {
namespace tcp {

MpOrbUtilizationScheduler::MpOrbUtilizationScheduler(MpTcpConnection *connection) :
    MpTcpPacketScheduler(connection)
{
    schedulingMode = MODE;
}

SubflowConnection *MpOrbUtilizationScheduler::redirectCwndBoundedSubflow(SubflowConnection *preferred, uint32_t bytes)
{
    constexpr double utilizationThreshold = 0.95;
    const auto preferredU = check_and_cast<MpOrbSubflowConnection *>(preferred)->getSchedulerUtilization();
    if (!preferredU || *preferredU < utilizationThreshold)
        return preferred;

    SubflowConnection *selected = preferred;
    double bestLingerTime = std::numeric_limits<double>::infinity();
    for (auto *subflow : connection->getSubflows()) {
        if (subflow == nullptr || subflow == preferred || !subflow->isActiveForDefaultScheduler() ||
                getBoundedAssignmentSpace(subflow, bytes) < bytes)
            continue;

        const auto utilization = check_and_cast<MpOrbSubflowConnection *>(subflow)->getSchedulerUtilization();
        if (!utilization || *utilization >= utilizationThreshold)
            continue;

        const double pacingRate = getAveragePacingRate(subflow);
        if (pacingRate > 0) {
            const double lingerTime = static_cast<double>(subflow->getSchedulerQueuedBytes()) / pacingRate;
            if (lingerTime < bestLingerTime) {
                selected = subflow;
                bestLingerTime = lingerTime;
            }
        }
    }
    if (selected != preferred) {
        static const simsignal_t signal = cComponent::registerSignal("mpOrbSchedulerRedirect");
        if (preferred->hasListeners(signal))
            preferred->emit(signal, static_cast<intval_t>(bytes));
    }
    return selected;
}

} // namespace tcp
} // namespace inet
