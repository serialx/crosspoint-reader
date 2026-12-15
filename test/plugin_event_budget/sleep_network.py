"""Compile the shipping sleep join with a fake radio, battery and monotonic clock."""
from pathlib import Path
import os
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
main = (root / 'src/main.cpp').read_text()
join = main[main.index('struct SleepNetworks'):main.index('constexpr pluginevents::DrainLimits')]
sync = main[main.index('[[gnu::noinline]] static void syncBookOnSleep'):main.index('// Charge strip')]
sync = sync[:sync.rindex('#if FREEINK_DEVICE_PICCO')]
order = ['deliverSleepPluginEvents(network)', 'activityManager.goToSleep(fromTimeout)', 'endReaderSleepPage()',
         'syncBookOnSleep(network)', 'WiFi.mode(WIFI_OFF)']
entry = main[main.index('void enterDeepSleep('):]
assert [entry.index(op) for op in order] == sorted(entry.index(op) for op in order)
assert 'SLEEP_DRAIN_LIMITS{4, 15000}' in main
assert 'bleturner::beforeSleep(2000)' in main
assert 'pluginevents::drain(&renderer, 4, SLEEP_DRAIN_LIMITS)' in main
assert 'LOG_' not in '\n'.join(line for line in (root / 'src/WifiCredentialStore.cpp').read_text().splitlines()
                              if 'ssid' in line.lower())
with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp)
    (path / 'join.inc').write_text(join)
    (path / 'sync.inc').write_text(sync)
    subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++20', '-I', str(path),
                    str(Path(__file__).with_name('SleepNetwork.cpp')), '-o', str(path / 'network')], check=True)
    subprocess.run([str(path / 'network')], check=True)
