# Omega: Delta with underutilisation AI

`MpOrbOmega` inherits Delta's connection-rate shuffle and adds an
underutilisation boost to Alpha's additive increase.

At a committed RTT window update, the boost requires finite `0 <= U < omegaBoostThreshold`,
a positive bottleneck sharing count `N`, a positive `RTT` and inactive PINT
startup flags. `B/N` is the maximum-path-U bottleneck's fair share in payload
bytes/s. Omega computes the following values.

    gain = min(0.2 * (0.95 - U), boostGainCap)
    fastWindowIncrease = gain * (B/N) * RTT
    appliedAI = max(AlphaAI, fastWindowIncrease)

The default `omegaBoostThreshold` is `0.95`, the OrbCC utilisation target.
The boost tapers to zero as `U` approaches `0.95` and applies only if it exceeds
Alpha's increase. Set `omegaBoostThreshold` to `0.75` to reproduce the earlier gate.
Omega uses `additiveIncreasePercent` as the boost gain cap. Its default of
`0.05` limits the fast candidate to the normal OrbCC additive increase for
the same fair share and RTT. The opt-in `MpOrbOmegaBoost10` controller raises
the boost gain cap to `0.10` and uses the same taper, eligibility checks and
normal OrbCC and Alpha increases.

RTT is the same `rtt` value OrbCC uses to calculate its additive-increase bytes.
During that commit the parent sees max(AlphaAI, fastWindowIncrease). The original
Alpha AI is immediately restored afterward, so fast ACKs never apply the extra.
There is no accumulated boost credit, probing timer or new pacing rule. Integer
byte rounding follows the existing window representation.

The coupled base disables the PINT initial phase. Transport startup, Alpha's
coupling, local MD and cwnd growth gate, Delta's shuffle, loss handling and
ordinary OrbCC pacing are inherited. The growth gate can restrict the resulting
window. `omegaAdditionalIncrease` records the extra AI bytes presented to the
parent at a commit.

## Inherited shuffle feedback

Omega sends the same two 16-bit nominal rate codes as Delta, one for the
subflow and one for the parent connection. The PINT bottleneck record carries
a signed 16-bit shuffle grant and a 32-bit transmission serial. The receiver
echoes that record. The sender checks serial freshness, converts the grant
to window bytes using sRTT and accumulates it for the next RTT commit.

Every new PINT winner clears the earlier grant, including a plain `PintQueue`.
A winner with shuffling enabled can write a new grant when its reported `U`
exceeds `deltaShuffleThreshold` (default `0.90`) and at least two distinct
connections contributed to its previous round. Each queue has separate positive
and negative budgets, each defaulting to 10% of link capacity per round. It rounds
the grant toward zero and debits the encoded amount. Set `deltaShuffleFraction`
to `0.05` to reproduce the earlier shuffle setting. The queue keeps the rate
mean, allowance and packet weight locally. See [Delta's grant calculation](mporb-delta.md#switch-measurement).

The shuffle budgets limit the grants from switches. Omega's separate low-`U`
increase uses the sender-side cap described above. The simulator encodes the
telemetry as metadata and performs the queue arithmetic in C++.

Set `deltaMinAckedBytes = 1000000` to test delaying shuffling participation
until the sender has received cumulative MPTCP DATA_ACKs for 1 MB of payload.
The threshold is shared by all subflows of a connection. Before reaching it,
packets carry ordinary PINT feedback and omit the Delta rate tag, so the queue
excludes these packets from its rate mean and grant calculation. Pacing,
Alpha and Omega's utilisation boost remain active. The default of `0` allows
Delta advertisement from the first data packet.

## Shared bottlenecks in non-edge-disjoint routes

Select `MpOrbOmegaNonEdgeDisjoint` as the TCP algorithm to use shared-link
weighting. For this variant, PINT reports the directed output queue ID in the
existing winning-hop field and uses those IDs in the path digest. The sender
groups active, non-stale sibling subflows whose echoed feedback identifies the
same output link. A sample expires after two smoothed RTTs. A changed path
digest suspends grouping until another observation arrives on that path.

The sender advertises the group rate and its link ID alongside the ordinary
subflow and connection rates. A Delta queue uses the group rate in the
packet-weight denominator when the ID matches its own. Every other queue
uses the subflow rate. Delta still compares the full connection rate with
the local mean. The queue needs no per-connection table, and Omega's low-U
increase still runs per subflow. These fields are simulation metadata.

The grouping covers subflows that report the same PINT bottleneck. A subflow
can traverse the shared link and still report a different bottleneck.

## Validation

Run static regression with `python3 tests/check_omega_policy.py`. It checks the
actual Omega method with a stubbed parent. It covers the default `U = 0.95`
and historical `U = 0.75` boundaries, the gain cap, startup guards, fast ACKs,
Alpha-dominant AI and preservation of parent corrections. Runtime stability
and performance require simulation.
