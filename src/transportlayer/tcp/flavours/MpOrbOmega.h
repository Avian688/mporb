// SPDX-License-Identifier: LGPL-3.0-or-later
#ifndef INET_MPORB_OMEGA_H
#define INET_MPORB_OMEGA_H
#include "MpOrbDelta.h"
namespace inet { namespace tcp {
// Delta plus a once-per-RTT underutilisation AI extension.
class MpOrbOmega : public MpOrbDelta {
  private:
    double boostThreshold = 0.75;

  public:
    void initialize() override;
    virtual uint32_t computeWnd(double u, bool updateWc) override;
};

class MpOrbOmegaNonEdgeDisjoint : public MpOrbOmega {
  private:
    bool hasBottleneckSample = false;
    int bottleneckLinkId = -1;
    simtime_t bottleneckSampleTime;
    uint32_t bottleneckPathDigest = 0, bottleneckSerial = 0;

    int freshBottleneckId() const;

  public:
    void stampTelemetry(DeltaShuffleTag& tag, IntMetaData& sample) override;
    double measureInflight(const IntDataVec& data) override;
};
} }
#endif
