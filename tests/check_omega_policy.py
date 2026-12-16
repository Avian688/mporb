#!/usr/bin/env python3
"""Constant-evaluate the actual Omega computeWnd with a minimal Delta stub.
No executable or OMNeT++ simulation. Tests the boost cap, boundary and parent contract.
"""
from pathlib import Path
import re
import subprocess
import tempfile
root=Path(__file__).resolve().parents[1]
s=(root/'src/transportlayer/tcp/flavours/MpOrbOmega.cc').read_text()
a=s.index('uint32_t MpOrbOmega::computeWnd');b=s.index('\n}\n',a)+2
body='constexpr '+s[a:b]
body=body.replace('static const simsignal_t signal = cComponent::registerSignal("omegaAdditionalIncrease");','constexpr int signal = 0;')
body=body.replace('std::isfinite(u)','(u == u && u < 1e300 && u > -1e300)')
ned=(root/'src/transportlayer/tcp/MpOrb.ned').read_text()
boost_default=re.search(r'omegaBoostThreshold\s*=\s*default\(([\d.]+)\)',ned).group(1)
header=(root/'src/transportlayer/tcp/flavours/MpOrbOmega.h').read_text()
cap=re.search(r'virtual double boostGainCap\(\) const \{ return ([\d.]+); \}',header).group(1)
variant=re.search(r'class MpOrbOmegaBoost10 : public MpOrbOmega \{.*?\n\};',header,re.S).group()
variant=variant.replace('double boostGainCap()', 'constexpr double boostGainCap()')
stub=r'''
#include <algorithm>
#include <cstdint>
#include <limits>
constexpr double SIMTIME_ZERO=0;
struct Time {double value=.04; constexpr double dbl()const{return value;} constexpr operator double()const{return value;}};
struct State {
 uint32_t additiveIncrease=500,bottBW=1000000;
 double additiveIncreasePercent=.05;
 int sharingFlows=2;
 bool initialPhase=false;
};
struct Connection {uint32_t lastExtra=0;constexpr void emit(int,uint32_t x){lastExtra=x;}};
struct WindowUpdate {double omegaProposed=0;};
struct MpOrbDelta {
 State *state=nullptr;Connection *conn=nullptr;Time rtt;bool firstRTT=false;int calls=0;int fairness=400;
 WindowUpdate *windowUpdate=nullptr;
 uint32_t parentAi=0;
 constexpr uint32_t computeWnd(double u,bool commit){
  ++calls;
  // Parent stub exposes which AI Omega presents, including fairness at commit.
  parentAi=state->additiveIncrease;
  if(!commit)return 8000;
  const double base=u>=.95 ? 10000*.95/u : 10000;
  return static_cast<uint32_t>(base)+state->additiveIncrease+fairness;
 }
};
struct MpOrbOmega:MpOrbDelta {
 double boostThreshold=OMEGA_BOOST_DEFAULT;
 double boostTarget=.95;
 double boostSlope=.2;
 bool boostFlat=false;
 virtual constexpr double boostGainCap() const {return OMEGA_CAP;}
 constexpr uint32_t computeWnd(double,bool);
};
'''
checks=r'''
constexpr bool boostAblation(){
 State s;Connection c;WindowUpdate trace;MpOrbOmega a;
 a.state=&s;a.conn=&c;a.windowUpdate=&trace;
 a.boostTarget=a.boostThreshold=.90;
 a.computeWnd(.8,true);
 if(trace.omegaProposed<399.99 || trace.omegaProposed>400.01 || c.lastExtra!=0)return false;
 a.boostSlope=.4;
 a.computeWnd(.8,true);
 if(trace.omegaProposed<799.99 || trace.omegaProposed>800.01 || c.lastExtra<299)return false;
 a.computeWnd(.90,true);
 if(trace.omegaProposed!=0 || c.lastExtra!=0)return false;
 a.computeWnd(.5,true);
 if(trace.omegaProposed!=2000)return false;
 a.boostFlat=true;a.boostThreshold=.90;
 for(double u:{.20,.80,.899999})
  if(a.computeWnd(u,true)!=12400 || trace.omegaProposed!=2000 || c.lastExtra!=1500)return false;
 for(double u:{.90,.92,.95})
  if(a.computeWnd(u,true)!=10900 || trace.omegaProposed!=0 || c.lastExtra!=0)return false;
 return s.additiveIncrease==500;
}
static_assert(boostAblation(),"Steeper taper keeps cap and flat gain stops strictly at the gate");
constexpr bool boostAndRestore(){
 State s;Connection c;MpOrbOmega a; a.state=&s;a.conn=&c;
 // The boost is capped at 10% of the 20,000-byte fair window.
 if(a.computeWnd(.25,true)!=12400 || c.lastExtra!=1500 || s.additiveIncrease!=500)return false;
 for(int i=0;i<100;++i) {
  if(a.computeWnd(.25,false)!=8000 || a.parentAi!=500 || s.additiveIncrease!=500 || c.lastExtra!=1500)
   return false;
 }
 return a.calls==101 && a.fairness==400;
}
static_assert(boostAndRestore(),"Extra AI at commit only, no leak to fast ACKs, fairness preserved");
constexpr bool independentCap(){
 State s;Connection c;MpOrbOmega a; a.state=&s;a.conn=&c;
 s.additiveIncreasePercent=.03125;
 return a.computeWnd(.25,true)==12400 && c.lastExtra==1500 && s.additiveIncrease==500;
}
static_assert(independentCap(),"Omega's boost cap is independent of the normal OrbCC AI gain");
constexpr bool higherCap(){
 State s;Connection c;WindowUpdate trace;MpOrbOmegaBoost10 a;
 a.state=&s;a.conn=&c;a.windowUpdate=&trace;
 // The higher cap allows the full tapered gain of 0.19 at U=0.
 if(a.computeWnd(0,true)!=14200 || trace.omegaProposed!=3800 || c.lastExtra!=3300)return false;
 if(a.computeWnd(.25,false)!=8000 || a.parentAi!=500 || s.additiveIncreasePercent!=.05)return false;
 if(a.computeWnd(.749999,true)!=11200 || c.lastExtra!=300)return false;
 return a.computeWnd(.95,true)==10900 && c.lastExtra==0 && s.additiveIncrease==500;
}
static_assert(higherCap(),"The variant changes the cap while preserving the taper, gate and normal AI");
constexpr bool boundaryAndStartup(){
 State s;Connection c;MpOrbOmega a; a.state=&s;a.conn=&c;
 a.boostThreshold=.75;
 for(double u:{.75,.750001,.8,.85,.9,.95,1.2}) {
  auto expected=static_cast<uint32_t>(u>=.95 ? 10000*.95/u : 10000)+900;
  if(a.computeWnd(u,true)!=expected || c.lastExtra!=0)return false;
 }
 a.firstRTT=true;if(a.computeWnd(.2,true)!=10900 || c.lastExtra!=0)return false;
 a.firstRTT=false;s.initialPhase=true;if(a.computeWnd(.2,true)!=10900)return false;
 s.initialPhase=false;s.additiveIncrease=3000;
 return a.computeWnd(.5,true)==13400 && c.lastExtra==0 && s.additiveIncrease==3000;
}
static_assert(boundaryAndStartup(),"Strict U threshold, startup guards, parent MD and max AI");
constexpr bool fluctuatingFeedback(){
 State s;Connection c;MpOrbOmega a; a.state=&s;a.conn=&c;
 a.boostThreshold=.75;
 for(double u:{.84,.79,.88,.76,.9}) {
  if(a.computeWnd(u,true)!=10900 || c.lastExtra!=0 || s.additiveIncrease!=500)return false;
 }
 // Just below the gate, the uncapped gain is about .0400002, giving 800 AI bytes.
 if(a.computeWnd(.749999,true)!=11200 || c.lastExtra!=300 || s.additiveIncrease!=500)return false;
 for(double u:{.75,.750001,.82}) {
  if(a.computeWnd(u,true)!=10900 || c.lastExtra!=0 || s.additiveIncrease!=500)return false;
 }
 return true;
}
static_assert(fluctuatingFeedback(),"Only U strictly below 0.75 admits the boost; no boost persists across feedback");
constexpr bool defaultThreshold(){
 State s;Connection c;WindowUpdate trace;MpOrbOmega a;
 a.state=&s;a.conn=&c;a.windowUpdate=&trace;
 s.additiveIncrease=50;
 a.boostThreshold=.75;
 if(a.computeWnd(.92,true)!=10450 || c.lastExtra!=0 || trace.omegaProposed!=0)return false;
 a.boostThreshold=MpOrbOmega{}.boostThreshold;
 a.computeWnd(.92,true);
 // At .92 the tapered gain proposes 120 bytes, subject to byte rounding.
 if(c.lastExtra<69 || c.lastExtra>70 || s.additiveIncrease!=50)return false;
 if(a.computeWnd(.94,true)!=10450 || c.lastExtra!=0 || trace.omegaProposed<=0)return false;
 return a.computeWnd(.95,true)==10450 && c.lastExtra==0 && trace.omegaProposed==0;
}
static_assert(MpOrbOmega{}.boostThreshold==.95 && defaultThreshold(),
              "The default 0.95 gate admits .92 with the existing taper and keeps the strict target boundary");
constexpr bool traceCandidate() {
 State s;Connection c;WindowUpdate trace;MpOrbOmega a;
 a.state=&s;a.conn=&c;a.windowUpdate=&trace;
 a.boostThreshold=.75;
 if(a.computeWnd(.25,true)!=12400 || trace.omegaProposed!=2000)return false;
 if(a.computeWnd(.25,false)!=8000 || trace.omegaProposed!=2000)return false;
 return a.computeWnd(.75,true)==10900 && trace.omegaProposed==0;
}
static_assert(traceCandidate(),"Only commits replace the traced boost candidate");
constexpr bool rttScaling() {
 State s;Connection c;MpOrbOmega a; a.state=&s;a.conn=&c;
 const double shortIncrease=a.computeWnd(.5,true)-10000-a.fairness;
 a.rtt.value=.08;s.additiveIncrease=1000; // Alpha AI also scales with its RTT.
 const double longIncrease=a.computeWnd(.5,true)-10000-a.fairness;
 const double error=longIncrease-2*shortIncrease;
 return error>=-1 && error<=1 && s.additiveIncrease==1000;
}
static_assert(rttScaling(),"Double RTT doubles fast AI bytes: the same nominal rate increment per RTT");

'''
with tempfile.TemporaryDirectory(prefix='omega-check-') as temp:
 p=Path(temp)/'check.cc'
 p.write_text(stub.replace('OMEGA_BOOST_DEFAULT',boost_default).replace('OMEGA_CAP',cap)+variant+'\n'+body+checks)
 subprocess.run(['clang++','-std=c++20','-fsyntax-only',str(p)],check=True)
print('Omega actual-method checks passed; parent stub only, no simulation.')
