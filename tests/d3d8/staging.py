"""Run with a local PE32 d3d8to9 DLL. No download, game, SDK or graphics device required."""
from pathlib import Path
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.build import lib_index, stage_d3d8to9


def rejected(root, source, reason):
    try:
        stage_d3d8to9(root, source)
    except SystemExit as e:
        assert reason in str(e), str(e)
    else:
        raise AssertionError(f'accepted {source}')


bridge = Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory() as tmp:
    dest = Path(tmp) / 'd3d8.dll'
    invalid = Path(tmp) / 'broken.bin'
    invalid.write_bytes(b'MZ')
    rejected(tmp, invalid, 'Cannot stage')
    assert not dest.exists() and not lib_index(tmp)
    stage_d3d8to9(tmp, bridge)
    assert lib_index(tmp)['d3d8.dll'] == str(dest)
    assert dest.read_bytes() == bridge.read_bytes()
    stage_d3d8to9(tmp, bridge)
    dest.write_bytes(b'existing library')
    rejected(tmp, bridge, 'refuses to replace')
    assert dest.read_bytes() == b'existing library'
print('PASS: invalid input, discovery, repeat staging and collision handling')
