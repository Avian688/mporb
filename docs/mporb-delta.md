# MpOrbDelta

`MpOrbDelta` inherits `MpOrbSemiCoupledAlpha`. It is the consolidated former
Theta controller. Delta adds a connection-rate fairness correction to Alpha's
AI, local utilisation-based MD and pacing. The coupled base retains ordinary
transport startup and disables the PINT initial phase.
`MpOrbOmega` inherits Delta and retains its underutilisation AI boost.

## Sender to switch

Each data packet carries nominal subflow rate x = cwnd / srtt and total
connection rate X (sum over active, non-stale Delta-derived subflows), in
payload bytes/s. Before an RTT sample, rate estimation uses 20 ms. X is at
least the transmitting subflow's rate. Both rates use 16-bit codes and are
carried on data packets only. A 32-bit per-subflow serial increments at each
transmission. The sender uses wrap-aware ordering to identify fresh feedback.

## Switch measurement

Only aggregate state is stored; there is no connection table. In a control
interval of duration T, each packet with payload L contributes:

    m = L / (max(x, rateFloor) * T)
    M += m
    R += m * X

At the boundary, retain previous M, meanX = R / M and whether at least two
distinct connection IDs contributed. Sibling subflows count once. T defaults
to the queue's avgRTT, sampled and frozen at each boundary. The
`deltaShuffleInterval` parameter can override it. An idle interval expires the
previous population. Measurement continues whenever shuffling is enabled.

A selected bottleneck grants shuffling when its reported `U` exceeds
`deltaShuffleThreshold` (default 0.75) and at least two connections contributed
to its previous round. It computes the
request locally.

    rateAllowance = beta * B / previous M
    requested = m * rateAllowance * (1 - X / previous meanX)

`B` is link capacity in bytes/s. `beta` is `deltaShuffleFraction` and defaults to `0.10`.
Each round starts with separate positive and negative feedback budgets of
beta * B, using the link capacity at the round boundary. The queue caps the
request at the remaining budget for that sign, encodes a signed 16-bit grant
toward zero, and debits its decoded magnitude. Unused budget expires at the
round boundary. The mass, mean and allowance stay local to the queue.

Every newly selected PINT winner clears the grant in the shared bottleneck
record. An eligible Delta winner writes its grant into that same record.
An ordinary PINT winner therefore clears earlier Delta feedback as well.
OrbCC's highest-`U` selection and tighter-`B/N` tie break are unchanged.

## Sender correction

An INT ACK echoes the selected record's grant code and serial. Code
`0x0000` means no grant. Code `0x8000` means a valid zero grant and advances
the freshness check. The other codes carry one sign bit, six exponent bits
and nine fraction bits. The two advertised rates use the same magnitude
encoding without the sign. These codes are simulator metadata and do not
change packet lengths.

On fresh echoed feedback the sender accumulates
`pending_window += decoded_grant * srtt`.

Below-average total connection rate gives positive correction; above-average
rate gives negative correction. These are proportional corrections, not a fixed
step. At Alpha's normal RTT commit, Delta adds the accumulated whole bytes to
Alpha's result, clamps the window to [MSS, UINT32_MAX], updates prevWnd, and
consumes the adjustment. Fractional bytes remain for later rounding. Fast ACK
updates still run Alpha, without repeatedly spending the pending correction.

With a stationary interval population, uncapped mass-weighted requests sum
to zero. The signed budgets, encoding, previous-interval feedback, changing
load, feedback loss or reordering, and window clipping can all change the
net correction.
The correction compares nominal cwnd/RTT rates, not measured application goodput.

Signals include mpOrbDeltaSubflowRate, mpOrbDeltaConnectionRate,
mpOrbDeltaCorrection, mpOrbDeltaAppliedShuffle and the queue's
mpOrbDeltaMeanConnectionRate, mpOrbDeltaRateAllowance, mpOrbDeltaRoundInterval.

## Queue placement

Use `MpOrbDeltaQueue` on links that should supply shuffle feedback. The default
`deltaShuffleFraction` is `0.10` for all variants using the queue. Set it to
`0.05` for the historical configuration or to `0` to keep PINT telemetry and
disable shuffling on that queue. The evaluation experiments enable shuffling
on their forward bottlenecks for Delta-derived controllers. ExperimentLeo and ExperimentWorkload configure
Omega's shuffle queues on satellite, ground-station and user-terminal PPP
interfaces, so a terminal access link can also supply feedback.
