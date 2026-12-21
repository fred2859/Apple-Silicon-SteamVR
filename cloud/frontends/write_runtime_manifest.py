"""Write a relocatable development manifest next to its runtime library."""

import json
import sys
from pathlib import Path


library_path, output = sys.argv[1:]
manifest = {
    "file_format_version": "1.0.0",
    "runtime": {"library_path": library_path},
}
Path(output).write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
