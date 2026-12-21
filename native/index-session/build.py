"""Build against the project's prebuilt native MetalVR and Lighthouse dependencies."""
import json
from pathlib import Path
import subprocess
import sys

source = Path(__file__).resolve().parent
output = Path(sys.argv[1]).resolve()
output.mkdir(parents=True, exist_ok=True)
def expand(arg):
    return (arg.replace('$PROJECT', str(source.parent.parent))
               .replace('$SOURCE', str(source)).replace('$OUTPUT', str(output)))

recipe = json.loads((source / 'build-command.json').read_text())
for command in recipe['commands']:
    args = list(map(expand, command))
    if Path(args[args.index('-o') + 1]).resolve().parent != output:
        raise ValueError('unexpected build destination')
    subprocess.run(args, cwd=expand(recipe['cwd']), check=True)
