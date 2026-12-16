//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Lesser General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU Lesser General Public License for more details.
//
// You should have received a copy of the GNU Lesser General Public License
// along with this program.  If not, see http://www.gnu.org/licenses/.
//

package mporb.transportlayer.tcp;

import mptcp.transportlayer.tcp.MpTcp;

simple MpOrb extends MpTcp
{
    parameters:
        @class("inet::tcp::MpOrb");
        int bandwidth = default(18750000);
        double basePropagationRTT @unit(s) = default(0.01s);
        int subFlows = default(1);
        int sharingFlows = default(2);
        double additiveIncreasePercent = default(0.05);
        double omegaBoostThreshold = default(0.95);
        double omegaBoostTarget = default(0.95); // Taper endpoint, independent of historical admission gates
        double omegaBoostSlope = default(0.2);
        bool omegaBoostFlat = default(false); // Use the gain cap throughout the eligible U range
        double omegaJumpStart = default(0.3); // OmegaPlus fraction of spare BDP split among starters
        double omegaReclaimGain = default(0.3);
        double omegaReclaimCap = default(0.5); // Fraction of the last committed window
        int omegaStartupRounds = default(20); // Maximum RTT-paced commits per OmegaStartup subflow
        int deltaMinAckedBytes = default(0); // Meta-level payload bytes required before advertising Delta rates
        double eta = default(0.95);
        double alpha = default(0.03);
        double pintFeedbackProbability = default(1);
        int pintFlowCountBits = default(8);
        int pintMaxFlowCount = default(65535);
        bool pintUseAverageRtt = default(true);
        bool pintUseInitialPhase = default(true);
        bool pintUseInitialPhaseFlowCount = default(true);
        bool pintSeparateQueueingDelay = default(true); // MpORB ACKs echo forward delay and accumulate reverse delay separately
}
