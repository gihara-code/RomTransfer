# Testes do nucleo com ASan+UBSan e TSan (WSL).
set -e
cd /mnt/c/DEV/RomTransfer
for san in "address,undefined" "thread"; do
  d=/tmp/rt-san-${san%%,*}
  cmake -S . -B $d -DRT_BUILD_APP=OFF -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_FLAGS="-fsanitize=$san -fno-omit-frame-pointer" >/dev/null
  cmake --build $d -j 2>&1 | grep -E "error" -A3 || true
  echo "== $san"; $d/rt_tests 2>&1 | grep -vE "^[a-zA-Z/ >-]+$" | tail -8
done
