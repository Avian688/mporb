package mporb.queueing.queue;
import orbtcp.queueing.queue.PintQueue;
// Base OrbCC telemetry plus aggregate total-connection-rate measurements.
simple MpOrbDeltaQueue extends PintQueue
{
    parameters:
        @class("inet::queueing::MpOrbDeltaQueue");
        @signal[mpOrbDeltaMeanConnectionRate](type=double; unit=bps);
        @statistic[mpOrbDeltaMeanConnectionRate](record=vector; unit=bps; interpolationmode=sample-hold);
        @signal[mpOrbDeltaRateAllowance](type=double; unit=bps);
        @statistic[mpOrbDeltaRateAllowance](record=vector; unit=bps; interpolationmode=sample-hold);
        @signal[mpOrbDeltaRoundInterval](type=simtime_t; unit=s);
        @statistic[mpOrbDeltaRoundInterval](record=vector; unit=s; interpolationmode=sample-hold);
        // 0 selects avgRTT, sampled and frozen at each round boundary.
        double deltaShuffleInterval @unit(s) = default(0s);
        bool deltaGrantStarters = default(false); // Simple startup accepts both signs without mean feedback
        double deltaShuffleFraction = default(0.10); // coefficient scale and per-sign round budget fraction
        double deltaShuffleThreshold = default(0.90); // grant only above this reported U
        double deltaRateFloor @unit(bps) = default(8kbps); // floor for packet mass L/(x*T)
}
