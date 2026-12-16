#!/usr/bin/env python3
"""Exercise OmegaPlus and PINT counting code against small test doubles, without opp_run."""
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

root = Path(__file__).resolve().parents[1]
flavours = root / 'src/transportlayer/tcp/flavours'
sender = (flavours / 'MpOrbOmega.cc').read_text()
methods = sender[sender.index('void MpOrbOmegaPlus::processRexmitTimer'):sender.index('void MpOrbOmegaStartup::initialize')]
pint = (root.parent / 'orbtcp/src/queueing/queue/PintQueue.cc').read_text()
counts = pint[pint.index('uint64_t starterId ='):pint.index('auto& intData = intTag->getIntDataForUpdate();', pint.index('uint64_t starterId ='))]

stub = r'''
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <limits>
#include <set>
using TcpEventCode = int;
using IntDataVec = double;
using simsignal_t = int;
struct cComponent { static int registerSignal(const char *) { return 1; } };
struct MpOrbSubflowConnection {
    bool echo=true;
    bool isDeltaGrantEcho() const { return echo; }
    void emit(int, uint32_t) {}
};
template<typename T> T check_and_cast(MpOrbSubflowConnection *p) { return p; }
struct Time {
    double seconds;
    double dbl() const { return seconds; }
    operator double() const { return seconds; }
};
constexpr double SIMTIME_ZERO=0;
struct State {
    uint32_t prevWnd=10000, snd_cwnd=12000, additiveIncrease=500, bottBW=4000000;
    int sharingFlows=4, initialPhaseSharingFlows=2;
    bool lossRecovery=false;
    double eta=.95;
    Time srtt{.15};
};
struct Trace { double omegaProposed=0; };
struct MpOrbDelta {
    State s, *state=&s;
    Trace trace, *windowUpdate=&trace;
    MpOrbSubflowConnection c, *conn=&c;
    Time smoothedEstimatedRtt{.1};
    bool pathChanged=false;
    int bottleneckId=1, delta=0;
    void processRexmitTimer(int&) {}
    void rackLossDetected() {}
    double measureInflight(double u) { return u; }
    uint32_t computeWnd(double u, bool commit) {
        auto w=uint32_t(u>s.eta ? s.prevWnd*s.eta/u : s.prevWnd)+s.additiveIncrease;
        if (commit) s.prevWnd=w+=delta;
        return w;
    }
};
struct MpOrbOmegaPlus : MpOrbDelta {
    bool starting=true, freshFeedback=false;
    double jumpStart=.3, reclaimGain=.3, reclaimCap=.5;
    void processRexmitTimer(int&);
    void rackLossDetected();
    double measureInflight(const double&);
    uint32_t computeWnd(double,bool);
    uint32_t ack(double u, bool commit=true) { return computeWnd(measureInflight(u),commit); }
};
struct Packet {
    int port=0;
    int getSrcPort() const { return port; }
    int getDestPort() const { return 50; }
    bool getInitialPhase() const { return true; }
};
using Ids=std::set<uint64_t>;
void markFlow(Ids& ids,uint64_t id) { ids.insert(id); }
void checkCounts(bool pintCountStartingSubflows, bool flowCountSketchEnabled) {
    Ids activeFlowBitmap, initialPhaseFlowBitmap, activeFlowIds, initialPhaseFlowIds;
    for (int port : {40,41,41}) {
        Packet packet{port};
        auto *tcpHeader=&packet, *intTag=&packet;
        uint64_t flowId=10;
'''
checks = r'''
    }
    assert((flowCountSketchEnabled ? activeFlowBitmap : activeFlowIds).size()==1);
    assert((flowCountSketchEnabled ? initialPhaseFlowBitmap : initialPhaseFlowIds).size()==
           (pintCountStartingSubflows ? 2 : 1));
}
int main() {
    for (bool sketch : {false,true}) for (bool plus : {false,true}) checkCounts(plus,sketch);
    MpOrbOmegaPlus a;
    // 400 kB base BDP, four connections, two starters. ACKs between commits only use Alpha.
    assert(a.ack(.45,false)==10500 && a.s.prevWnd==10000);
    auto w=a.ack(.45);
    assert(w>=39999 && w<=40000 && a.s.additiveIncrease==500 && a.starting);
    a.s.initialPhaseSharingFlows=20;
    w=a.ack(.45);
    assert(w>=42998 && w<=43000);
    a.s.prevWnd=94000;
    a.s.initialPhaseSharingFlows=1;
    assert(a.ack(.45)==95000 && !a.starting);
    // Use committed W, independent of N and S, and never compound on fast ACKs.
    a.s.sharingFlows=200;
    a.s.prevWnd=10000;
    assert(a.ack(.1)==15000);
    assert(a.ack(.1,false)==15500 && a.s.prevWnd==15000);
    assert(a.ack(.475)==19500);
    assert(a.ack(.94)==20000 && a.trace.omegaProposed>0);
    assert(a.ack(.95)==20500 && a.trace.omegaProposed==0);
    assert(a.ack(1)==19975 && a.trace.omegaProposed==0);
    MpOrbOmegaPlus b;
    for (int i=0;i<25;++i) b.ack(.95);
    assert(b.starting);
    b.delta=80000;
    assert(b.ack(.95)==103000 && !b.starting);
    MpOrbOmegaPlus d;
    d.c.echo=false;
    assert(d.ack(.1)==10500 && d.starting);
    d.c.echo=true; d.pathChanged=true; d.bottleneckId=-1;
    assert(d.ack(.1)==11000 && !d.starting);
    d.bottleneckId=1;
    assert(d.ack(.1)==16500);
    MpOrbOmegaPlus loss, rack, timeout;
    loss.s.lossRecovery=true;
    loss.measureInflight(.8);
    rack.rackLossDetected();
    int event=0;
    timeout.processRexmitTimer(event);
    assert(!loss.starting && !rack.starting && !timeout.starting);
}
'''
with TemporaryDirectory() as tmp:
    src = Path(tmp) / 'test.cc'
    src.write_text(stub + counts + checks + methods)
    subprocess.run(['clang++', '-std=c++17', str(src), '-o', str(src.with_suffix(''))], check=True)
    subprocess.run([str(src.with_suffix(''))], check=True)
print('OmegaPlus sender and PINT counting checks passed. No simulation ran.')
