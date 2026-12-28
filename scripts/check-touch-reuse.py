#!/usr/bin/env python3
"""Exercise TouchFile while forcing filename-sized allocation before DirNew."""
from pathlib import Path
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parent.parent
source = (root / 'upstream/bootstrap/System/BlkDev/Touch.ZC').read_text()
needle = '\t\t\tDirNew(drive, cur_dir, &de, FALSE);'
if source.count(needle) != 1:
    raise SystemExit('TouchFile DirNew call changed; review allocator-pressure hook')
instrumented = source.replace(
    needle, '\t\t\tTouchReusePressure(de.full_name);\n' + needle, 1)

with tempfile.TemporaryDirectory(prefix='zeal-touch-reuse-') as tmp:
    overlay = Path(tmp) / 'Touch.ZC'
    overlay.write_text(instrumented)
    subprocess.run([
        sys.executable, str(root / 'scripts/check-compat.py'),
        '--pci', '--quick', '--probe-source-fast',
        '--probe-source-module', str(root / 'tests/compat/TouchReuseHelper.ZC'),
        '--probe-source-module', str(overlay),
        '--probe-source', str(root / 'tests/compat/TouchReuse.ZC'),
        '--probe-source-call', 'TouchReuseChecks',
    ], cwd=root, check=True)
