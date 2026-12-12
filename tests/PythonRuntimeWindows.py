"""The build-tree Python package must load without the SDK's PATH entries."""
import os
from pathlib import Path
import subprocess
import sys

package = Path(sys.argv[1]).resolve(strict=True)
system = Path(os.environ['SystemRoot'])
env = dict(os.environ, PATH=str(system / 'System32'), PYTHONDONTWRITEBYTECODE='1')
code = 'import sys; sys.path.insert(0, sys.argv[1]); import iiColorManager'
subprocess.run([sys.executable, '-I', '-c', code, str(package)], cwd=system,
               env=env, check=True, timeout=30)
