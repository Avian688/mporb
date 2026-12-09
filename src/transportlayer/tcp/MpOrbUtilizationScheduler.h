// SPDX-License-Identifier: LGPL-3.0-or-later
#ifndef INET_MPORB_UTILIZATION_SCHEDULER_H
#define INET_MPORB_UTILIZATION_SCHEDULER_H

#include "../../../../mptcp/src/transportlayer/tcp/MpTcpPacketScheduler.h"

namespace inet {
namespace tcp {

class MpOrbUtilizationScheduler : public MpTcpPacketScheduler
{
  public:
    static constexpr const char *MODE = "utilizationAware";

    explicit MpOrbUtilizationScheduler(MpTcpConnection *connection);
    bool usesCwndBoundedScheduling() const override { return true; }

  protected:
    SubflowConnection *redirectCwndBoundedSubflow(SubflowConnection *preferred, uint32_t bytes) override;
};

} // namespace tcp
} // namespace inet
#endif
