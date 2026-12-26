#!/usr/bin/env python3
"""Run the production earliestArrival path choice with transport stubs.

No simulator is built. This checks which path gets data and which data goes out again, not packet timing.
"""
from pathlib import Path
import re
import subprocess
import tempfile

base = Path(__file__).resolve().parents[1] / "src/transportlayer/tcp"
source = "".join(re.sub(r"^#.*\n", "", (base / name).read_text(), flags=re.M)
                 for name in ("MpOrbArrivalScheduler.h", "MpOrbArrivalScheduler.cc"))
stubs = r"""
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <map>
#include <string>
#include <vector>
namespace omnetpp {
struct simtime_t {
    double value;
    simtime_t(double value = 0) : value(value) {}
    operator double() const { return value; }
    double dbl() const { return value; }
};
}
namespace inet {
namespace tcp {
using omnetpp::simtime_t;
const simtime_t SIMTIME_ZERO = 0, SIMTIME_MAX = 1e9;
simtime_t clock_ = 10;
simtime_t simTime() { return clock_; }
bool seqLess(uint32_t a, uint32_t b) { return a != b && b - a < 1u << 31; }
uint32_t seqMax(uint32_t a, uint32_t b) { return a - b < 1u << 31 ? a : b; }
template<class T, class U> T check_and_cast(U *p) { return static_cast<T>(p); }
struct DsnMapping { uint32_t dsnStart, dsnEnd; };
struct TcpPacedFamily {
    uint32_t cwnd = 10900; // ten whole segments
    simtime_t rtt = 0;
    uint32_t getCwnd() { return cwnd; }
    simtime_t getRtt() { return rtt; }
};
struct SubflowConnection {
    struct State { uint32_t snd_mss = 1000, snd_wnd = 1000000, snd_max = 0, pipe = 0; } state;
    struct Region { simtime_t m_lastSentTime; bool everRetransmitted = false; };
    struct Scoreboard {
        std::map<uint32_t, Region> rexmitMap;
        uint32_t lost = 0, retransmitted = 0;
        uint32_t getLost() { return lost; }
        uint32_t getTotalRetransmitted() { return retransmitted; }
    } scoreboard;
    struct Timer {
        bool scheduled = false;
        simtime_t at;
        bool isScheduled() { return scheduled; }
        simtime_t getArrivalTime() { return at; }
    } timer, *paceMsg = &timer;
    TcpPacedFamily algorithm;
    std::map<uint32_t, DsnMapping> sent, unsent;
    simtime_t handshakeRtt, intersendingTime, delivered = 10, forward;
    uint32_t queued = 0;

    // A path with this round trip time and a window that was filled this long ago, or an idle one.
    SubflowConnection(double rtt, double filled = -1, bool answered = true) : handshakeRtt(rtt), intersendingTime(rtt / 12) {
        algorithm.rtt = answered ? rtt : 0;
        for (uint32_t i = 1; filled >= 0 && i <= 10; i++) {
            scoreboard.rexmitMap[i * 1000] = {clock_ - filled};
            state.snd_max = state.pipe = i * 1000;
        }
    }
    bool isActiveForDefaultScheduler() { return true; }
    simtime_t getSchedulingRtt() const { return handshakeRtt; }
    simtime_t getDeliveredTime() { return delivered; }
    Scoreboard *getRexmitQueue() { return &scoreboard; }
    const State *getState() const { return &state; }
    TcpPacedFamily *getTcpAlgorithm() { return &algorithm; }
    uint32_t getSchedulerUnsentBytes() const { return queued; }
    bool getSchedulerForwardDelay(simtime_t& delay) const { delay = forward; return forward > 0; }
    const std::map<uint32_t, DsnMapping>& getSentDsnMappings() const { return sent; }
    const std::map<uint32_t, DsnMapping>& getUnsentDsnMappings() const { return unsent; }
};
using MpOrbSubflowConnection = SubflowConnection;
struct MpTcpConnection {
    struct State { uint32_t snd_una = 0, snd_max = 9000; } state;
    uint32_t buffer = 1000000, window = 1000000, recovery = 0;
    std::vector<SubflowConnection *> subflows;
    const State *getState() { return &state; }
    uint32_t getSendBufferRemaining() { return buffer; }
    uint32_t getSendWindowRemaining() { return window; }
    uint32_t getPendingRecoveryBytes() { return recovery; }
    const std::vector<SubflowConnection *>& getSubflows() { return subflows; }
};
struct MpTcpPacketScheduler {
    explicit MpTcpPacketScheduler(MpTcpConnection *connection) : connection(connection) {}
    virtual ~MpTcpPacketScheduler() = default;
    virtual bool usesCwndBoundedScheduling() const { return false; }
    virtual SubflowConnection *selectDefaultSubflow(uint32_t) = 0;
    virtual uint32_t getBoundedAssignmentSpace(SubflowConnection *path, uint32_t) const { return path->queued ? 0 : 1000000; }
    // Stands for defaultCwnd. Takes the last path with space for the segment.
    SubflowConnection *selectCwndBoundedSubflow(uint32_t bytes) {
        SubflowConnection *last = nullptr;
        for (auto *subflow : connection->getSubflows())
            if (getBoundedAssignmentSpace(subflow, bytes) >= bytes)
                last = subflow;
        return last;
    }
    MpTcpConnection *connection;
    std::string schedulingMode;
};
}
}
"""
checks = r"""
using namespace inet::tcp;
struct Scheduler : MpOrbArrivalScheduler {
    using MpOrbArrivalScheduler::MpOrbArrivalScheduler;
    using MpOrbArrivalScheduler::selectDefaultSubflow;
};
int main() {
    // The idle path with the lower delay goes first.
    SubflowConnection near(0.02), far(0.098);
    MpTcpConnection connection;
    Scheduler scheduler(&connection);
    auto choose = [&](std::vector<SubflowConnection *> paths) {
        connection.subflows = paths;
        return scheduler.selectDefaultSubflow(1000);
    };
    assert(choose({&far, &near}) == &near && choose({&near, &far}) == &near);
    assert(scheduler.schedulingMode == "earliestArrival" && scheduler.usesCwndBoundedScheduling());

    // INT forward delay replaces half the round trip time.
    SubflowConnection congested(0.04), lower(0.05), higher(0.07);
    congested.forward = 0.03;
    assert(choose({&congested, &lower}) == &lower && choose({&higher, &congested}) == &congested);

    // A busy near path first queues what it delivers before the far path's segment. Its window of ten segments
    // opens now and 20 ms later. It opens again after 40 ms, too late to beat the far path.
    SubflowConnection busy(0.02, 0.02);
    while (busy.queued < 50000 && choose({&far, &busy}) == &busy)
        busy.queued += 1000;
    assert(busy.queued == 20000 && choose({&far, &busy}) == &far);

    busy.queued = 1000;
    assert(choose({&busy, &far}) == &busy && choose({&far, nullptr, &busy}) == &busy);

    // Queued segments leave one pacing interval apart, and only once their own part of the window is acknowledged.
    SubflowConnection paced(0.02), burst(0.02, 0), spread(0.02, 0.02);
    for (auto& region : spread.scoreboard.rexmitMap)
        if (region.first > 5000)
            region.second.m_lastSentTime = clock_;
    paced.queued = burst.queued = spread.queued = 5000;
    SubflowConnection beatsPaced(0.032), beatsBurst(0.068), beatsSpread(0.05);
    assert(choose({&paced, &beatsPaced}) == &beatsPaced);
    assert(choose({&burst, &beatsBurst}) == &beatsBurst);
    assert(choose({&spread, &beatsSpread}) == &beatsSpread);

    // Each path keeps what it sends within 5 ms queued, or until the next ACK if that comes later.
    auto fill = [&](SubflowConnection& path) {
        path.queued = 0;
        while (path.queued < 50000 && choose({&path}) == &path)
            path.queued += 1000;
        return path.queued;
    };
    SubflowConnection idle(0.024), full(0.024, 0.004), acked(0.024, 0.024), mixed(0.024, 0.024);
    for (auto& region : mixed.scoreboard.rexmitMap)
        if (region.first > 5000)
            region.second.m_lastSentTime = clock_;
    assert(fill(idle) == 10000); // the first ACK is due when a whole window has left
    assert(fill(full) == 0); // nothing can leave before the next ACK, which is 20 ms away
    assert(fill(acked) == 3000 && fill(mixed) == 3000); // the window is open, and 5 ms last for three segments
    // The next ACK can come from any path, even from one that has not acknowledged any data yet.
    SubflowConnection joined(0.024, 0.02, false);
    idle.queued = 3000;
    assert(choose({&idle}) == &idle);
    for (auto *path : {&acked, &joined})
        assert(choose({&idle, path}) == nullptr && choose({path, &idle}) == nullptr);
    SubflowConnection partly(0.024, 0);
    partly.algorithm.cwnd = 12000;
    assert(fill(partly) == 2000); // the window has room for two more segments

    // Lost segments, the pacer, a small window and the receive window all delay the next segment.
    SubflowConnection waiting(0.024, 0.024), small(0.024), limited(0.024);
    small.algorithm.cwnd = 500; // a window always holds one segment
    limited.algorithm.cwnd = 20000;
    limited.state.snd_wnd = 4000;
    assert(fill(small) == 1000 && fill(limited) == 4000);
    waiting.scoreboard.lost = 3000;
    assert(choose({&waiting}) == nullptr);
    waiting.scoreboard.retransmitted = 1000;
    assert(choose({&waiting}) == &waiting);
    waiting.scoreboard.lost = 1000;
    waiting.timer = {true, clock_ + 0.006};
    assert(choose({&waiting}) == nullptr);

    // A path that has not acknowledged any data yet gets its first window, but nothing is queued behind it.
    SubflowConnection unanswered(0.02, -1, false);
    unanswered.timer = {true, clock_ + 0.000001};
    while (unanswered.queued < 50000 && choose({&far, &unanswered}) == &unanswered)
        unanswered.queued += 1000;
    SubflowConnection sentFirst(0.02, 0, false);
    assert(unanswered.queued == 10000 && choose({&sentFirst, &far}) == &far);

    // Data sent just now after a pause, or a recent delivery, is not silence.
    SubflowConnection resumed(0.02, 0), delivering(0.02, 0.04);
    resumed.delivered = clock_ - 1;
    delivering.delivered = clock_ - 0.01;
    assert(choose({&far, &resumed}) == &resumed && choose({&far, &delivering}) == &delivering);
    // The timer waits until the first of them would be silent. A path without data out counts from now.
    connection.subflows = {&far, &near};
    assert(std::abs(scheduler.getNextSilentTime().dbl() - clock_ - 0.03) < 1e-9);
    connection.subflows = {&delivering, &resumed};
    assert(std::abs(scheduler.getNextSilentTime().dbl() - clock_ - 0.02) < 1e-9);

    // A path that sends its oldest segment again gets another 1.5 round trips.
    SubflowConnection recovering(0.02, 0.05);
    recovering.delivered = clock_ - 0.04;
    recovering.scoreboard.rexmitMap.begin()->second = {clock_ - 0.025, true};
    assert(choose({&far, &recovering}) == &recovering);
    assert(std::abs(scheduler.getNextSilentTime().dbl() - clock_ - 0.005) < 1e-9);

    // A path is silent after exactly 1.5 round trips. Sending its oldest segment again then does not end the silence.
    SubflowConnection silent(0.02, 0.03), other(0.04, 0.07);
    silent.delivered = clock_ - 0.03;
    other.delivered = clock_ - 0.07;
    other.scoreboard.rexmitMap.begin()->second = {clock_, true};
    assert(choose({&far, &silent, &other}) == &far);
    assert(std::abs(scheduler.getNextSilentTime().dbl() - clock_ - 0.147) < 1e-9);

    connection.subflows = {&silent, &other};
    assert(scheduler.getNextSilentTime().dbl() == SIMTIME_MAX.dbl());

    // With no more room than one segment per working path, defaultCwnd chooses among them, but only if one needs data.
    // Data that goes out again has its room already.
    for (auto *room : {&connection.buffer, &connection.window}) {
        *room = 2001;
        assert(choose({&near, &far, &silent, &sentFirst}) == &near);
        *room = 2000;
        assert(choose({&near, &far, &silent, &sentFirst}) == &far);
        assert(choose({&near, &busy}) == &near && choose({&full, &full}) == nullptr);
        connection.recovery = 1;
        assert(choose({&near, &far}) == &near);
        connection.recovery = 0;
        *room = 1000000;
    }

    // Its undelivered data goes out again in order, and only if no working path holds it.
    connection.subflows = {&silent, &other, &far};
    silent.sent = {{0, {2000, 3000}}, {1000, {3000, 4000}}, {2000, {6000, 7000}}};
    silent.unsent = {{3000, {8000, 9000}}};
    other.sent = {{0, {5000, 6000}}, {1000, {6000, 7000}}, {2000, {7000, 8000}}};
    far.sent = {{0, {2500, 3500}}, {1000, {7000, 8000}}, {2000, {4000, 5000}}};
    // What the receiver has got in part goes out from there on.
    uint32_t first = 0, last = 0;
    connection.state.snd_una = 2200;
    scheduler.findSilentData(first, last);
    assert(first == 2200 && last == 3000);
    connection.state.snd_una = 3500;
    auto sendAgain = [&](std::vector<uint32_t> expected) {
        for (uint32_t i = 0; i <= expected.size(); i++) {
            uint32_t start = 0, end = 0;
            scheduler.findSilentData(start, end);
            assert(i < expected.size() ? start == expected[i] && end - start == (start == 3500 ? 500 : 1000) : start == end);
        }
    };
    // It goes out only once, even if the path that took it no longer holds it.
    sendAgain({3500, 5000, 6000, 8000});
    // If that path turns silent as well, the remaining paths send it once more.
    SubflowConnection taker(0.02, 0.03);
    taker.delivered = clock_ - 0.03;
    taker.sent = {{0, {5000, 6000}}};
    connection.subflows.push_back(&taker);
    sendAgain({5000});
    // A path that answers and turns silent again starts over.
    silent.delivered = clock_;
    sendAgain({});
    silent.delivered = clock_ - 0.03;
    sendAgain({3500, 6000, 8000});
    // What it still holds after 3 GB more does not look new, although the sequence numbers wrapped.
    silent.delivered = clock_;
    sendAgain({});
    silent.delivered = clock_ - 0.03;
    connection.state.snd_una = 3000000000;
    connection.state.snd_max = 3000010000;
    sendAgain({});
}
"""
with tempfile.TemporaryDirectory(prefix="arrival-scheduler-check-") as temp:
    path = Path(temp) / "scheduler.cc"
    path.write_text(stubs + source + checks)
    subprocess.run(["clang++", "-std=c++17", str(path), "-o", str(path.with_suffix(""))], check=True)
    subprocess.run([str(path.with_suffix(""))], check=True)
print("Arrival scheduler checks passed (no simulator build or run).")
