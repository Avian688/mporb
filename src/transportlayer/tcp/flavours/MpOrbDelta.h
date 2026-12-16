// SPDX-License-Identifier: LGPL-3.0-or-later
#ifndef INET_MPORB_DELTA_H
#define INET_MPORB_DELTA_H
#include "MpOrbSemiCoupledAlpha.h"
#include "../../../common/DeltaShuffleTag.h"
namespace inet { namespace tcp {
// Alpha AI/MD plus a total-connection-rate fairness correction.
class MpOrbDelta : public MpOrbSemiCoupledAlpha {
  private:
    uint32_t minAckedBytes = 0;

  protected:
    uint32_t nextSerial = 0, lastShuffleSerial = 0;
    bool hasShuffleSerial = false;
    bool gateShuffleGrowth = false; // OmegaPlus also gates the final corrected window
    double pendingShuffleBytes = 0; // accumulated since the last committed window
    static double nominalRate(const OrbtcpStateVariables *subflowState);
    double aggregateRate(double subflowRate) const;
  public:
    void initialize() override;
    bool canAdvertiseShuffle() const;
    virtual void stampTelemetry(DeltaShuffleTag& tag, IntMetaData& sample);
    virtual double measureInflight(const IntDataVec& data) override;
    virtual uint32_t computeWnd(double u, bool updateWc) override;
};

// Independent OrbCC additive increase with Delta's connection-level shuffling.
class MpOrbDeltaNoAlpha : public MpOrbDelta {
  protected:
    void adjustAdditiveIncrease() override;
};
} }
#endif
