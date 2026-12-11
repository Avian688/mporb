#!/usr/bin/env python3
"""Test the actual meta payload admission rule at DSN boundaries."""

from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory


root = Path(__file__).resolve().parents[1]
source = (root / 'src/transportlayer/tcp/MpOrbConnection.cc').read_text()
start = source.index('bool MpOrbConnection::hasAcknowledgedDeltaPayload(')
end = source.index('\n}\n', start) + 3
stub = r'''
#include <cstdint>

constexpr bool seqGE(uint32_t lhs, uint32_t rhs)
{
    return static_cast<int32_t>(lhs - rhs) >= 0;
}

struct State { uint32_t iss; };
struct SendQueue {
    uint32_t start;
    constexpr uint32_t getBufferStartSeq() const { return start; }
};
struct MpOrbConnection {
    State *state;
    SendQueue *sendQueue;
    bool deltaAdmissionReached = false;
    constexpr bool hasAcknowledgedDeltaPayload(uint32_t minimumBytes);
};
'''
tests = r'''
constexpr bool admission()
{
    constexpr uint32_t threshold = 1000000;
    State state{UINT32_MAX - 100};
    SendQueue queue{state.iss};
    MpOrbConnection connection{&state, &queue};
    if (connection.hasAcknowledgedDeltaPayload(threshold)) // before the SYN boundary
        return false;
    queue.start = state.iss + threshold; // 999,999 payload bytes, across DSN wrap
    if (connection.hasAcknowledgedDeltaPayload(threshold) || connection.hasAcknowledgedDeltaPayload(threshold))
        return false; // repeated observations without a DATA_ACK do not advance the gate
    ++queue.start;
    if (!connection.hasAcknowledgedDeltaPayload(threshold))
        return false;
    queue.start += uint32_t{1} << 31;
    if (!connection.hasAcknowledgedDeltaPayload(threshold))
        return false; // once eligible, long connections stay eligible even after half a sequence space
    SendQueue otherQueue{state.iss + 1};
    MpOrbConnection other{&state, &otherQueue};
    return !other.hasAcknowledgedDeltaPayload(threshold);
}
static_assert(admission());
'''
with TemporaryDirectory(prefix='delta-admission-check-') as directory:
    path = Path(directory) / 'check.cc'
    path.write_text(stub + 'constexpr ' + source[start:end] + tests)
    subprocess.run(['clang++', '-std=c++17', '-fsyntax-only', str(path)], check=True)
print('Delta admission checks passed, including the exact threshold and sequence wrap.')
