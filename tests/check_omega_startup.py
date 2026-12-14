#!/usr/bin/env python3
"""Exercise the sender's startup decision without an OMNeT++ runtime."""
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory


checks = r'''
#include "OmegaStartup.h"
#include <cassert>
using inet::omega::startupDecision;

int main()
{
    // 1 MB/s, 100 ms, four flows, two starters. Budget = 2500 B per starter.
    auto decide = [](double rate, double mean = 100, double u = 1, int starters = 2,
                     uint32_t window = 7300, int flows = 4) {
        return startupDecision(rate, mean, u, .95, 1e6, .1, flows, starters, .95, .05, window);
    };
    const auto below = decide(50);
    assert(below.weight == .5 && below.increase == 1250 && !below.finished);
    assert(decide(50, 100, 1, 1).increase == 2500);
    assert(decide(50, 100, 1, 4).increase == 625);
    assert(decide(100).finished && decide(120).increase == 0);
    assert(decide(120, 100, .5).increase == 2500);
    assert(decide(120, 100, .925).increase < 2500);
    assert(decide(120, 100, .95).increase == 0);
    assert(decide(50, 0).increase == 0 && !decide(50, 0).finished);
    assert(decide(50, 0, .5).increase == 0);
    assert(decide(50, 0, .5, 1, 7300, 1).increase == 5000);
    assert(decide(50, 100, 1, 2, 23700).increase == 50);
    assert(decide(50, 100, 1, 2, 23750).finished);
    assert(decide(50, 100, 1, 2, 24000).increase == 0);
}
'''
with TemporaryDirectory(prefix='omega-startup-check-') as directory:
    path = Path(directory) / 'check.cc'
    path.write_text(checks)
    include = Path(__file__).resolve().parents[1] / 'src/common'
    binary = path.with_suffix('')
    subprocess.run(['clang++', '-std=c++17', '-I', str(include), str(path), '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
print('Omega startup policy checks passed.')
