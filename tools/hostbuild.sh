set -e
cd /mnt/c/DEV/RomTransfer
cmake -S . -B /tmp/rt-build-host -DCMAKE_BUILD_TYPE=Debug >/dev/null
cmake --build /tmp/rt-build-host -j 2>&1 | grep -E "error|warning|Error|undefined" -A3 | head -60 || true
/tmp/rt-build-host/rt_tests 2>&1 | tail -${1:-6}
