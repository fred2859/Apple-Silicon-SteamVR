"""Stage the producer in isolation. Never rewrite the vendor tree or deploy."""
import json, shlex, subprocess, tempfile
from pathlib import Path
here=Path(__file__).resolve().parent
root=here.parents[2]/'upstream/MetalVR'
db=json.loads((root/'build/native-patched/compile_commands.json').read_text())
src=root/'daemon/lighthouse_tracking.cpp'
cmd=shlex.split(next(c['command'] for c in db if Path(c['file'])==src))
with tempfile.TemporaryDirectory() as tmp:
    temp=Path(tmp)
    code=src.read_text()
    line='out.position_tracked = seenRecently(object,time);'
    if code.count(line)!=1: raise ValueError('tracking adapter changed')
    staged=temp/src.name
    staged.write_text('#include "PoseTimes.hpp"\n'+code.replace(line,line+'''
    static_assert(kHead==0 && kLeft==1 && kRight==2);
    index_pico_pose::SourceWindow::observe(device,time,out.position_tracked);'''))
    subprocess.run(cmd[:cmd.index('-o')]+['-I',here,'-c',staged,'-o',temp/'tracking.o'],check=True)
    print('ARM64 staged Lighthouse producer compiled')
    for flags in (['-O2'], ['-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all']):
        subprocess.run(['clang++','-std=c++20','-arch','arm64','-I',root/'protocol',*flags,here/'test-times.cpp','-o',temp/'test'],check=True)
        subprocess.run([temp/'test'],check=True)
        print('PASS scoped time fixture',flags)
