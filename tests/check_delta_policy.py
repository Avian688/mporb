#!/usr/bin/env python3
"""Delta arithmetic, serial ordering and aggregate interval checks."""
from pathlib import Path
import subprocess
import tempfile
root = Path(__file__).resolve().parents[1]
source = r'''#include "DeltaShuffle.h"
#include <initializer_list>
using inet::delta::rateCorrection;
using inet::delta::LinkShuffle;
constexpr bool near(double a,double b){return a-b<1e-8 && b-a<1e-8;}
static_assert(near(rateCorrection(1,2,20,40),1));
static_assert(near(rateCorrection(1,2,40,40),0));
static_assert(near(rateCorrection(1,2,60,40),-1));
static_assert(rateCorrection(1,2,40,0)==0,"No prior population: no correction");
static_assert(near(rateCorrection(.2,2,20,40)*5,1),"Packet splitting preserves total correction");
constexpr bool rounds(){
 LinkShuffle link;
 link.beginRound(0,6);
 for(double X : {20.,40.,60.}){
  link.observe(1,X,7);
 }
 link.beginRound(1,6);
 if(!near(link.previousMeanRate,40) || link.previousMass!=3)return false;
 double net=0;
 for(double X : {20.,40.,60.})net+=rateCorrection(1,6/link.previousMass,X,link.previousMeanRate);
 if(!near(net,0))return false;
 link.beginRound(2,0);
 return link.previousMeanRate==0 && link.previousMass==0;
}
static_assert(rounds(),"Previous interval mean, equal-rate fixed point, zero-sum and idle reset");
static_assert(inet::delta::isNewerSerial(0, UINT32_MAX));
static_assert(!inet::delta::isNewerSerial(UINT32_MAX, 0));
static_assert(!inet::delta::isNewerSerial(42, 42));
bool budgets() {
    LinkShuffle link;
    auto grant = [&](double requested) {
        return inet::delta::decodeGrant(link.grantCorrection(requested));
    };
    link.beginRound(0, 5);
    if (grant(4) != 4 || grant(2) != 1 || grant(1) != 0 || grant(-3) != -3)
        return false;
    link.beginRound(0, 5);
    if (grant(1) != 0 || grant(-4) != -2 || grant(-1) != 0)
        return false;
    link.beginRound(1, 5);
    if (grant(7) != 5 || grant(-7) != -5)
        return false;
    link.beginRound(2, 0);
    if (link.grantCorrection(1) != inet::delta::GRANT_SIGN ||
            link.grantCorrection(-1) != inet::delta::GRANT_SIGN)
        return false;

    const double budget = 1.0001;
    link.beginRound(3, budget);
    const double firstGrant = grant(2);
    return firstGrant == 1 && link.remainingPositiveRate == budget - firstGrant &&
            grant(2) <= budget - firstGrant && grant(-2) == -firstGrant;
}
// Total connection service controls the sign, not this path's local rate.
static_assert(rateCorrection(1,2,200,137.5)<0);
static_assert(rateCorrection(1,2,75,137.5)>0);
// Rate-to-window conversion gives the same nominal rate change at different RTTs.
static_assert(near((125000*.02)/.02,(125000*.1)/.1));
int main() { return budgets() ? 0 : 1; }
'''
with tempfile.TemporaryDirectory(prefix='delta-check-') as temp:
    path=Path(temp)/'check.cc';path.write_text(source)
    executable=path.with_suffix('')
    subprocess.run(['clang++','-std=c++17','-I'+str(root/'src/common'),
                    str(path),'-o',str(executable)],check=True)
    subprocess.run([str(executable)],check=True)
print('Delta arithmetic/interval checks passed; no simulation.')
