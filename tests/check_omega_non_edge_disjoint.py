#!/usr/bin/env python3
"""Exercise the actual non-edge-disjoint Omega feedback and rate stamping."""

from pathlib import Path
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[1]
FLAVOURS = ROOT / 'src/transportlayer/tcp/flavours'


def method(source, name):
    start = source.rfind('\n', 0, source.index(name + '(')) + 1
    end = source.index('{', start) + 1
    depth = 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[start:end].strip()


STUBS = r'''
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>
#include "DeltaShuffle.h"

namespace delta = inet::delta;
struct Time {
    double seconds = 0;
    constexpr operator double() const { return seconds; }
    constexpr double dbl() const { return seconds; }
};
using simtime_t = Time;
constexpr simtime_t SIMTIME_ZERO{0};
constexpr simtime_t SIMTIME_MAX{std::numeric_limits<double>::max()};
simtime_t now{2};
simtime_t simTime() { return now; }

struct IntMetaData {
    int linkId = 31;
    int bandwidth = 1000000;
    simtime_t timestamp{1.9375};
    uint32_t serial = 1;
    uint32_t digest = 11;
    bool outputLinkId = true;
    int getHopId() const { return linkId; }
    int getB() const { return bandwidth; }
    simtime_t getTs() const { return timestamp; }
    uint32_t getPintShuffleSerial() const { return serial; }
    uint32_t getPathDigest() const { return digest; }
    bool getPintUseOutputLinkId() const { return outputLinkId; }
    void setPintUseOutputLinkId(bool value) { outputLinkId = value; }
};
using IntDataVec = std::vector<IntMetaData>;

struct DeltaShuffleTag {
    uint16_t subflowRateCode = 0;
    uint16_t connectionRateCode = 0;
    uint16_t sharedRateCode = 0;
    int sharedLinkId = -1;
    RATE_CODE_FOR_LINK
};

struct OrbtcpStateVariables {
    uint32_t snd_cwnd = 1024;
    simtime_t srtt{0.125};
};

struct MpOrbDelta;
struct MpTcpConnection;
struct MpOrbSubflowConnection {
    MpTcpConnection *meta = nullptr;
    OrbtcpStateVariables state;
    MpOrbDelta *algorithm = nullptr;
    bool active = true;
    bool stale = false;
    bool echo = true;
    bool isTransportActiveForScheduler() const { return active; }
    bool isSchedulerStale() const { return stale; }
    bool isDeltaGrantEcho() const { return echo; }
    const OrbtcpStateVariables *getState() const { return &state; }
    MpOrbDelta *getTcpAlgorithm() const { return algorithm; }
    MpTcpConnection *getMetaConnection() const { return meta; }
};

template<typename T> T check_and_cast(MpOrbSubflowConnection *connection) { return connection; }

struct MpTcpConnection {
    std::vector<MpOrbSubflowConnection *> subflows;
    const auto& getSubflows() const { return subflows; }
};

struct MpOrbDelta {
    OrbtcpStateVariables *state = nullptr;
    MpOrbSubflowConnection *conn = nullptr;
    virtual ~MpOrbDelta() = default;
    static double nominalRate(const OrbtcpStateVariables *state);
    MpTcpConnection *getMetaConnection() const { return conn->getMetaConnection(); }

    virtual double measureInflight(const IntDataVec&) { return 0.8; }
    virtual void stampTelemetry(DeltaShuffleTag& tag, IntMetaData&) {
        tag = {};
        double connectionRate = 0;
        for (const auto *sf : conn->getMetaConnection()->getSubflows()) {
            if (sf->isTransportActiveForScheduler() && !sf->isSchedulerStale())
                connectionRate += nominalRate(sf->getState());
        }
        tag.subflowRateCode = delta::encodeRate(nominalRate(state));
        tag.connectionRateCode = delta::encodeRate(connectionRate);
    }
};

struct MpOrbOmega : MpOrbDelta {};
struct MpOrbOmegaNonEdgeDisjoint : MpOrbOmega {
    bool hasBottleneckSample = false;
    int bottleneckLinkId = -1;
    simtime_t bottleneckSampleTime;
    uint32_t bottleneckPathDigest = 0;
    uint32_t bottleneckSerial = 0;
    int freshBottleneckId() const;
    double measureInflight(const IntDataVec&) override;
    void stampTelemetry(DeltaShuffleTag&, IntMetaData&) override;
};
'''


CHECKS = r'''
int main()
{
    MpOrbOmegaNonEdgeDisjoint a, b, different, stale;
    MpOrbSubflowConnection ca, cb, cc, cd;
    MpTcpConnection meta{{&ca, &cb, &cc, &cd}};
    auto attach = [&](MpOrbOmegaNonEdgeDisjoint& cc, MpOrbSubflowConnection& flow, uint32_t cwnd) {
        flow.meta = &meta;
        flow.algorithm = &cc;
        flow.state.snd_cwnd = cwnd;
        cc.conn = &flow;
        cc.state = &flow.state;
    };
    attach(a, ca, 1024);
    attach(b, cb, 2048);
    attach(different, cc, 4096);
    attach(stale, cd, 8192);
    cd.stale = true;

    IntMetaData feedback;
    IntMetaData outgoing;
    outgoing.outputLinkId = false;
    DeltaShuffleTag ta, tb;
    a.stampTelemetry(ta, outgoing);
    assert(outgoing.getPintUseOutputLinkId());
    assert(ta.sharedLinkId == -1 && ta.rateCodeForLink(31) == ta.subflowRateCode);

    ca.echo = false;
    a.measureInflight({feedback});
    assert(a.freshBottleneckId() == -1);
    ca.echo = true;
    feedback.outputLinkId = false;
    a.measureInflight({feedback});
    assert(a.freshBottleneckId() == -1);
    feedback.outputLinkId = true;
    assert(a.measureInflight({feedback}) == 0.8);
    b.measureInflight({feedback});
    stale.measureInflight({feedback});
    feedback.linkId = 42;
    different.measureInflight({feedback});
    a.measureInflight({feedback}); // repeated serial must not replace A's winner
    assert(a.freshBottleneckId() == 31);
    a.stampTelemetry(ta, outgoing);
    b.stampTelemetry(tb, outgoing);
    assert(ta.sharedLinkId == 31 && tb.sharedLinkId == 31);
    assert(delta::decodeRate(ta.connectionRateCode) == 57344);
    assert(delta::decodeRate(ta.rateCodeForLink(31)) == 24576);
    assert(ta.rateCodeForLink(31) == tb.rateCodeForLink(31));
    assert(ta.rateCodeForLink(42) == ta.subflowRateCode);
    assert(tb.rateCodeForLink(42) == tb.subflowRateCode);
    assert(ta.rateCodeForLink(-1) == ta.subflowRateCode);

    const double massA = delta::decodeRate(ta.subflowRateCode) / delta::decodeRate(ta.rateCodeForLink(31));
    const double massB = delta::decodeRate(tb.subflowRateCode) / delta::decodeRate(tb.rateCodeForLink(31));
    assert(std::abs(massA + massB - 1) < 1e-12);
    cb.active = false;
    a.stampTelemetry(ta, outgoing);
    assert(ta.rateCodeForLink(31) == ta.subflowRateCode);

    feedback.serial = 2;
    feedback.digest = 12;
    a.measureInflight({feedback});
    assert(a.freshBottleneckId() == -1); // first sample on the new path
    feedback.serial = 3;
    feedback.timestamp = {1.9};
    a.measureInflight({feedback});
    assert(a.freshBottleneckId() == -1); // older queue timestamp
    feedback.timestamp = {2.01};
    a.measureInflight({feedback});
    assert(a.freshBottleneckId() == -1); // future queue timestamp
    feedback.timestamp = {2};
    a.measureInflight({feedback});
    assert(a.freshBottleneckId() == 42);
    now = {2.25};
    assert(a.freshBottleneckId() == 42);
    now = {2.251};
    assert(a.freshBottleneckId() == -1);
    a.stampTelemetry(ta, outgoing);
    assert(ta.sharedLinkId == -1 && ta.rateCodeForLink(42) == ta.subflowRateCode);
}
'''


omega = (FLAVOURS / 'MpOrbOmega.cc').read_text()
delta = (FLAVOURS / 'MpOrbDelta.cc').read_text()
tag = (ROOT / 'src/common/DeltaShuffleTag.h').read_text()
source = '\n'.join([
    STUBS.replace('RATE_CODE_FOR_LINK', method(tag, 'rateCodeForLink')),
    method(delta, 'MpOrbDelta::nominalRate'),
    method(omega, 'MpOrbOmegaNonEdgeDisjoint::freshBottleneckId'),
    method(omega, 'MpOrbOmegaNonEdgeDisjoint::measureInflight'),
    method(omega, 'MpOrbOmegaNonEdgeDisjoint::stampTelemetry'),
    CHECKS,
])
with tempfile.TemporaryDirectory(prefix='omega-non-edge-disjoint-check-') as temporary:
    cpp_path = Path(temporary) / 'check.cc'
    cpp_path.write_text(source)
    executable = cpp_path.with_suffix('')
    subprocess.run(['clang++', '-std=c++17', '-I' + str(ROOT / 'src/common'), str(cpp_path),
                    '-o', str(executable)], check=True)
    subprocess.run([str(executable)], check=True)

print('Omega shared-link rates and feedback freshness checks passed. No simulation ran.')
