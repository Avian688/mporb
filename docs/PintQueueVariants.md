# PINT queue variants

`orbtcp.queueing.queue.PintQueue` provides base OrbCC telemetry: RTT and flow
measurements, utilisation/encoding, highest-U bottleneck selection and queueing
delay. It contains no Delta counters, timer, parameters or signals.

`mporb.queueing.queue.MpOrbDeltaQueue` extends the normal telemetry hook with
aggregate packet-mass and connection-rate measurements. The current PINT winner
can grant a correction when its reported `U` exceeds 0.90 by default and at least two
distinct connections contributed to the previous shuffle round. It computes the
correction from that round's mean rate and caps it against its remaining budget
for that sign.
The queue writes a signed 16-bit grant into the PINT bottleneck record and
debits the decoded amount from the budget. `MpOrbDelta` and `MpOrbOmega`
accumulate fresh echoed grants and apply them at the normal RTT window update.
See [Delta's equations and queue placement](mporb-delta.md) for details.

Every new PINT winner clears the previous grant. A Delta queue can then write
a new grant if it is eligible. An ordinary `PintQueue` leaves the grant clear.
Queue placement varies by experiment. Alpha and
uncoupled OrbCC use `PintQueue` wherever those experiments request OrbCC
telemetry. Both queue variants use the same base RTT estimation and EWMA.
