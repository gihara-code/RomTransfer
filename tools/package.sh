# Gera dist/RomTransfer-<versao>-aarch64.zip a partir do binario cross (rodar crossbuild.sh antes). WSL.
set -e
cd /mnt/c/DEV/RomTransfer
VER=${1:-0.3.0}
BIN=/tmp/rt-build-arm64/romtransfer
[ -f "$BIN" ] || { echo "rode tools/crossbuild.sh antes"; exit 1; }
S=/tmp/rt-pkg/RomTransfer-$VER; rm -rf /tmp/rt-pkg; mkdir -p $S/ports/RomTransfer
cp $BIN $S/ports/RomTransfer/romtransfer
cp package/RomTransfer.sh $S/ports/RomTransfer.sh
cp package/install.sh package/install.ps1 README.md $S/
chmod +x $S/ports/RomTransfer.sh $S/ports/RomTransfer/romtransfer $S/install.sh
(cd $S && sha256sum ports/RomTransfer/romtransfer ports/RomTransfer.sh > SHA256SUMS)
mkdir -p dist; rm -f dist/RomTransfer-$VER-aarch64.zip
(cd /tmp/rt-pkg && zip -qr -X /mnt/c/DEV/RomTransfer/dist/RomTransfer-$VER-aarch64.zip RomTransfer-$VER)
cp $BIN dist/romtransfer-aarch64
ls -l dist
