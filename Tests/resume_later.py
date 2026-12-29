"""Check separate simulator launches, including repeat suspension and discard."""
from pathlib import Path
import os
import subprocess
import sys
import tempfile
import json
import struct

def exercise(app):
    exe = Path(__file__).resolve().parents[1] / (f'Examples/Apps/{app}/Software/Apps/LVGL-GUI/simulator/build/bin/{app}Simulator')
    base = Path(tempfile.mkdtemp(prefix='resume-'))
    fs = base / 'fs'
    fs.mkdir()
    root = fs / 'Activity'
    checkpoint = root / '.suspended'
    print(app, base, flush=True)

    def launch(name, commands):
        out = base / name
        out.mkdir()
        script = out / 'buttons.txt'
        script.write_text('0 gps fix on\n0 hr 145\n' + commands + '\n+2200 exit\n')
        with (out / 'output.log').open('w') as log:
            subprocess.run([exe, '--headless', '--script', script.absolute(), '--out',
                            out.absolute(), '--fs-root', fs.absolute()], timeout=40,
                           env=dict(os.environ, SDL_AUDIODRIVER='dummy'),
                           stdout=log, stderr=subprocess.STDOUT, check=True)

        if name in ('first', 'second', 'discard-start', 'back', 'keep'):
            target = 'launcher' if name in ('back', 'keep') else 'Home'
            assert f'Activity exit to {target}' in (out / 'sim.log').read_text(), name

    def files(suffix):
        return list(root.rglob('*.' + suffix))

    def store(name):
        launch(name, '''2000 click R1
+4900 click R1
+900 click L2
+650 screenshot later
+350 click R1
+550 screenshot confirm
+300 click R1
+550 screenshot cancelled
+300 click R1
+500 click R2
+500 click R1
+550 click L2
+600 screenshot yes
+300 click R1''')
        assert checkpoint.exists() and len(files('rsm')) == 1

    store('first')
    assert not files('fit')
    stage, = files('rsm')
    original = stage.read_bytes()
    launch('back', '''80 screenshot initial
+150 screenshot early
+1550 screenshot offer
+500 click R2
+1400 screenshot unexpected''')
    assert not (base / 'back/unexpected.png').exists()
    assert checkpoint.exists() and original == stage.read_bytes()
    launch('keep', '''2000 screenshot offer
+500 click L2
+750 click R1''')
    assert checkpoint.exists() and original == stage.read_bytes()
    store('second')
    assert stage.read_bytes().startswith(original) and stage.stat().st_size > len(original)
    assert not files('fit')
    # A paused free run includes Lap. Track Run also offers Lane.
    steps = 5 if app == 'TrackRun' else 4
    launch('finish', '''2000 click R1
+4200 screenshot resumed
+500 click R1
+950 screenshot paused
''' + '+650 click L2\n' * steps + '''+650 screenshot save
+350 hold R1 3800
+4800 screenshot done''')
    assert not checkpoint.exists() and not files('rsm')
    fit, = files('fit')
    raw = fit.read_bytes()
    assert len(raw) == struct.unpack_from('<I', raw, 4)[0] + 16
    assert raw[14:len(original)] == original[14:]
    crc = 0
    for byte in raw:
        crc ^= byte
        for _ in range(8):
            crc = (crc >> 1) ^ (0xA001 if crc & 1 else 0)
    assert crc == 0
    summary = json.loads(fit.with_suffix('.json').read_text())
    assert 8 <= summary['duration'] <= 18, summary
    print('Saved one valid recording', summary, flush=True)
    store('discard-start')
    launch('discard', '2000 screenshot offer\n' + '+650 click L2\n' * steps +
           '+650 screenshot discard\n+350 hold R1 3800\n+4800 screenshot end')
    assert not checkpoint.exists() and not files('rsm')
    assert files('fit') == [fit] and fit.read_bytes() == raw
    print('Discard preserved the earlier recording', flush=True)

    store('corrupt-start')
    staged, = files('rsm')
    before = staged.read_bytes()
    damaged = bytearray(checkpoint.read_bytes())
    damaged[-1] ^= 1
    checkpoint.write_bytes(damaged)
    launch('reject', '1500 screenshot rejected')
    assert not checkpoint.exists() and staged.read_bytes() == before
    launch('recover', '2000 screenshot recovered')
    assert not files('rsm') and len(files('fit')) == 2
    recovered, = [f for f in files('fit') if f != fit]
    assert recovered.read_bytes()[14:len(before)] == before[14:]
    assert fit.read_bytes() == raw
    print('Recovered the staged recording after checkpoint corruption', flush=True)

if __name__ == '__main__':
    exercise(sys.argv[1] if len(sys.argv) > 1 else 'RunLVGL')
