# Cross ARM64 (WSL). Saida: /tmp/rt-build-arm64/romtransfer
set -e
cd /mnt/c/DEV/RomTransfer
cmake -S . -B /tmp/rt-build-arm64 -DCMAKE_TOOLCHAIN_FILE=cmake/aarch64-rocknix.cmake -DCMAKE_BUILD_TYPE=Release -DRT_BUILD_TESTS=OFF 2>&1 | tail -5
cmake --build /tmp/rt-build-arm64 -j 2>&1 | grep -E "error|warning|undefined|Linking" -A3 | head -40
file /tmp/rt-build-arm64/romtransfer
readelf -d /tmp/rt-build-arm64/romtransfer | grep NEEDED
echo "GLIBC max:"; readelf -V /tmp/rt-build-arm64/romtransfer | grep -o 'GLIBC_[0-9.]*' | sort -uV | tail -1
