// SPDX-License-Identifier: LGPL-3.0-or-later
#ifndef INET_MPORB_OMEGA_H
#define INET_MPORB_OMEGA_H
#include "MpOrbDelta.h"
namespace inet { namespace tcp {
// Delta plus a once-per-RTT underutilisation AI extension.
class MpOrbOmega : public MpOrbDelta {
  protected:
    double boostThreshold = 0.75;
    double boostTarget = 0.95;
    double boostSlope = 0.2;
    bool boostFlat = false;
    virtual double boostGainCap() const { return 0.10; }

  public:
    void initialize() override;
    virtual uint32_t computeWnd(double u, bool updateWc) override;
};

// Retain the registered name used by existing experiment configurations.
class MpOrbOmegaBoost10 : public MpOrbOmega {
  protected:
    double boostGainCap() const override { return 0.20; }
};

// Use Alpha and Delta directly. Omega's fair-window boost never runs here.
class MpOrbOmegaPlus : public MpOrbDelta {
  private:
    bool starting = true;
    bool freshFeedback = false;
    double jumpStart = 0.3, reclaimGain = 0.3, reclaimCap = 0.5;

  protected:
    void processRexmitTimer(TcpEventCode& event) override;
    void rackLossDetected() override;

  public:
    void initialize() override;
    bool getInitialPhase() override { return starting; }
    double measureInflight(const IntDataVec& data) override;
    uint32_t computeWnd(double u, bool updateWc) override;
};

// Advertise startup to PINT without entering OrbCC's independent growth mode.
class MpOrbOmegaStartup : public MpOrbOmega {
  private:
    unsigned remainingRounds = 0;
    double meanRate = 0;
    bool startupSample = false;
    uint32_t lastStartupSerial = 0;
    bool hasStartupSerial = false;

  protected:
    void processRexmitTimer(TcpEventCode& event) override;
    void rackLossDetected() override;

  public:
    void initialize() override;
    bool getInitialPhase() override { return remainingRounds > 0; }
    double measureInflight(const IntDataVec& data) override;
    uint32_t computeWnd(double u, bool updateWc) override;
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
