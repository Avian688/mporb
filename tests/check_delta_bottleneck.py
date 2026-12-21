#!/usr/bin/env python3
"""Compile the actual bottleneck selection and feedback assignment blocks."""
from pathlib import Path
import re
import subprocess
import tempfile
root=Path(__file__).resolve().parents[1]
base=(root.parent/'orbtcp/src/queueing/queue/PintQueue.cc').read_text()
queue=(root/'src/queueing/queue/MpOrbDeltaQueue.cc').read_text()
ned=(root/'src/queueing/queue/MpOrbDeltaQueue.ned').read_text()
default_threshold=re.search(r'deltaShuffleThreshold\s*=\s*default\(([\d.]+)\)',ned).group(1)
def body_at(s,start):
 opening=s.index('{',start);i=opening+1;depth=1
 while depth:
  depth+=(s[i]=='{')-(s[i]=='}');i+=1
 return s[opening+1:i-1]
start=base.index('if (!hasBottleneckRecord ||')
condition=base[start+3:base.index('{',start)].strip()
clear='\n'.join(line.strip() for line in body_at(base,start).splitlines()
                if 'setPintShuffleGrantCode' in line or 'setPintMeanConnectionRate' in line)
relay_start=queue.index('if (selectedBottleneck &&',queue.index('deltaShuffle.observe('))
start=queue.index('if (selectedBottleneck && deltaShuffle.previousRoundShared',relay_start)
relay=queue[relay_start:start]
grant_condition=queue[start+3:queue.index('{',start)].strip()
assign=body_at(queue,start)
assign=assign[:assign.index('const double effectiveAllowance')]
source=r'''
#include <cmath>
#include <stdexcept>
#include "DeltaShuffle.h"
using cRuntimeError = std::runtime_error;
namespace delta = inet::delta;
using simsignal_t = int;
constexpr simsignal_t registerSignal(const char *) { return 0; }
constexpr bool mayHaveListeners(simsignal_t) { return false; }
struct Record {
    double u=0;
    uint16_t grant=0;
    double mean=0;
    bool startup=false;
    bool getInitialPhase()const{return startup;}
    void setPintMeanConnectionRate(double value){mean=value;}
    constexpr double getPintUtilization()const{return u;}
    void setPintShuffleGrantCode(uint16_t code){grant=code;}
    void setPintShuffleBudgetClipped(bool) {}
};
'''
source+='constexpr bool selected(bool hasBottleneckRecord,double decodedUtilization,double localFairShare,double currentFairShare,Record intData){return '+condition+';}\n'
source+=f'''
void apply(Record& sample, delta::LinkShuffle& deltaShuffle, bool selectedBottleneck, bool enabled,
           double mass, double u = .8, double connectionRate = 20, double deltaShuffleThreshold = .75) {{
    sample.u=u;
    auto& intData=sample;
    auto& intTag=sample;
    const double deltaShuffleFraction = .05, bandwidthBytesPerSecond = 100;
    if (selectedBottleneck) {{{clear}}}
    if (enabled) {{{relay}}}
    if (enabled && {grant_condition}) {{{assign}}}
}}
'''
source+=r'''
bool checks(){
 Record t;
 delta::LinkShuffle link;
 link.beginRound(0,5);
 link.observe(1,30,7);
 link.observe(1,50,7);
 link.beginRound(1,5);
 apply(t,link,true,true,1,.99);
 if(t.grant!=0 || link.remainingPositiveRate!=5)return false;
 link.observe(1,30,7);
 link.observe(1,50,8);
 link.beginRound(2,5);
 t.startup=true;
 apply(t,link,true,true,1,.5);
 if(t.mean!=40 || t.grant!=0)return false;
 // Starters take part in Delta like any other subflow: both signs, from the shared budget.
 auto starter=link;
 apply(t,starter,true,true,1,.98);
 if(t.mean!=40 || delta::decodeGrant(t.grant)!=1.25 || starter.remainingPositiveRate!=3.75)return false;
 apply(t,link,false,true,1,.99);
 if(t.mean!=40)return false;
 apply(t,link,true,true,1,.98,80);
 if(t.mean!=40 || delta::decodeGrant(t.grant)!=-2.5)return false;
 apply(t,link,true,false,1);
 if(t.mean!=0 || t.grant!=0)return false;
 // At the OmegaPlus gate a starter gets a grant of either sign only above U = 0.90.
 auto plus=link;
 apply(t,plus,true,true,1,.90,20,.90);
 if(t.mean!=40 || t.grant!=0)return false;
 apply(t,plus,true,true,1,.91,20,.90);
 if(t.mean!=40 || delta::decodeGrant(t.grant)!=1.25 || plus.remainingPositiveRate!=3.75)return false;
 apply(t,plus,true,true,1,.99,80,.90);
 if(t.mean!=40 || delta::decodeGrant(t.grant)!=-2.5)return false;
 t.startup=false;
 apply(t,link,true,true,1,.75);
 if(t.grant!=0 || link.remainingPositiveRate!=5)return false;
 apply(t,link,true,true,1,.90,20,DEFAULT_SHUFFLE_THRESHOLD);
 if(t.grant!=0 || link.remainingPositiveRate!=5)return false;
 apply(t,link,true,true,1,.91,20,DEFAULT_SHUFFLE_THRESHOLD);
 if(delta::decodeGrant(t.grant)!=1.25 || link.remainingPositiveRate!=3.75)return false;
 link.observe(1,30,7);
 link.observe(1,50,8);
 link.beginRound(3,5);
 if(!selected(false,.2,100,0,{0}))return false;
 apply(t,link,true,true,1);
 if(delta::decodeGrant(t.grant)!=1.25 || link.remainingPositiveRate!=3.75)return false;
 if(selected(true,.1,10,100,{.2}))return false;
 apply(t,link,false,true,2);
 if(delta::decodeGrant(t.grant)!=1.25)return false;
 if(!selected(true,.8,100,100,{.2}))return false;
 apply(t,link,true,true,6);
 if(delta::decodeGrant(t.grant)!=3.75)return false;
 if(!selected(true,.8,50,100,{.8}) || selected(true,.8,200,100,{.8}))return false;
 apply(t,link,true,true,1);
 if(t.grant!=delta::GRANT_SIGN)return false;
 apply(t,link,true,true,4,.8,80);
 if(delta::decodeGrant(t.grant)!=-5)return false;
 apply(t,link,true,true,1,.8,80);
 if(t.grant!=delta::GRANT_SIGN)return false;
 // A plain PINT winner clears even a valid zero grant from an earlier winner.
 apply(t,link,true,false,4);
 if(t.grant!=0)return false;
 link.observe(2,30,8);
 link.beginRound(4,5);
 return !link.previousRoundShared && link.previousMeanRate==30;
}
int main(){return checks() ? 0 : 1;}
'''
# The shared winner record now binds the grant to the final PINT winner.
sender=(root/'src/transportlayer/tcp/flavours/MpOrbDelta.cc').read_text()
assert 'isDeltaGrantEcho()' in sender
assert 'delta::isNewerSerial(data.front().getPintShuffleSerial(), lastShuffleSerial)' in sender
with tempfile.TemporaryDirectory(prefix='delta-bottleneck-check-') as tmp:
 p=Path(tmp)/'check.cc';p.write_text(source.replace('DEFAULT_SHUFFLE_THRESHOLD',default_threshold))
 executable=p.with_suffix('')
 subprocess.run(['clang++','-std=c++17','-I'+str(root/'src/common'),str(p),'-o',str(executable)],check=True)
 subprocess.run([str(executable)],check=True)
print('Actual bottleneck selection/assignment checks passed; no simulation.')
