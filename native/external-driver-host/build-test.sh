#!/bin/zsh
set -eu
D="${0:A:h}"
cd "$D"
shasum -a 256 -c sdk/sha256.txt
mkdir -p build/mvr_fixture/bin/osxarm64 build/mvr_fixture/resources tests
cp -p source/package/driver.vrdrivermanifest build/mvr_fixture/
cp -p source/package/resources/test.txt build/mvr_fixture/resources/
nice -n 10 clang++ -arch arm64 -std=c++20 -O2 -fvisibility=hidden -dynamiclib -Isdk source/fixture.cpp -o build/mvr_fixture/bin/osxarm64/driver_mvr_fixture.dylib > tests/fixture-build.log 2>&1
codesign --force --sign - build/mvr_fixture/bin/osxarm64/driver_mvr_fixture.dylib >> tests/fixture-build.log 2>&1
nice -n 10 clang++ -arch arm64 -std=c++20 -O2 -Isdk source/host.cpp -o build/host > tests/host-build.log 2>&1
for p in build/host build/mvr_fixture/bin/osxarm64/driver_mvr_fixture.dylib; do
 test "$(lipo -archs "$p")" = arm64
 codesign --verify --strict "$p"
done
python3 tests/test-inspector.py > tests/inspector-test.log
cat tests/inspector-test.log
python3 inspect-package.py build/mvr_fixture > tests/fixture-inspection.json
shasum -a 256 build/host build/mvr_fixture/bin/osxarm64/driver_mvr_fixture.dylib > tests/fixture-binary-sha256.txt
shasum -a 256 -c tests/fixture-binary-sha256.txt
python3 - <<'PY'
from pathlib import Path
import subprocess
with open('tests/final-run.log','w') as f:
 r=subprocess.run(['nice','-n','10','build/host','build/mvr_fixture'],stdout=f,stderr=subprocess.STDOUT,timeout=10)
print(Path('tests/final-run.log').read_text());raise SystemExit(r.returncode)
PY
