// SPDX-License-Identifier: LGPL-3.0-or-later
#ifndef INET_MPORB_ARRIVAL_SCHEDULER_H
#define INET_MPORB_ARRIVAL_SCHEDULER_H

#include <omnetpp.h>

#include "../../../../mptcp/src/transportlayer/tcp/MpTcpPacketScheduler.h"

#include <limits>
#include <map>

namespace inet {
namespace tcp {

// Reduces head-of-line blocking by giving each segment to the path that delivers it first, so that data arrives in
// order. The prediction uses the window and pacing that OrbCC derives from INT, the round trip time and the queueing
// delay towards the receiver from INT.
class MpOrbArrivalScheduler : public MpTcpPacketScheduler
{
  public:
    static constexpr const char *MODE = "earliestArrival";

    explicit MpOrbArrivalScheduler(MpTcpConnection *connection);
    bool usesCwndBoundedScheduling() const override { return true; }
    uint32_t getBoundedAssignmentSpace(SubflowConnection *subflow, uint32_t segmentBytes) const override;

    // When the next path may be silent. SIMTIME_MAX if every path already is.
    omnetpp::simtime_t getNextSilentTime() const;
    // Finds the next data that only silent paths hold. The other paths send it again, once.
    void findSilentData(uint32_t& start, uint32_t& end);

  protected:
    // A path with data out that delivers nothing for this many round trips may be down.
    static constexpr double SILENT_RTTS = 1.5;
    // Each path keeps queued what it sends within this time, even if an ACK is due sooner. In seconds.
    static constexpr double QUEUE_TIME = 0.005;

    struct Path {
        SubflowConnection *subflow = nullptr;
        double nextAck = std::numeric_limits<double>::infinity(); // when its next ACK is due
        double leave = nextAck; // when it would send one more segment
        double arrival = nextAck; // when that segment would reach the receiver
    };

    std::map<SubflowConnection *, uint32_t> resent; // up to where the data of each silent path was sent again

    SubflowConnection *selectDefaultSubflow(uint32_t bytes) override;
    // When the path counts as silent unless it delivers something first.
    omnetpp::simtime_t getSilentTime(SubflowConnection *subflow) const;
    // Predicts when the path would deliver one more segment. Has no subflow if the path cannot be used.
    Path evaluatePath(SubflowConnection *subflow) const;
};

} // namespace tcp
} // namespace inet
#endif
