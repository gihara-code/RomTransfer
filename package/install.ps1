# Instala o ROM Transfer no ROCKNIX via SSH (precisa do OpenSSH do Windows).
# Uso: powershell -ExecutionPolicy Bypass -File install.ps1 -Ip 192.168.0.42 [-User root]
param([Parameter(Mandatory=$true)][string]$Ip, [string]$User = "root")
$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$dest = "/storage/roms/ports"
$bin = Join-Path $here "ports\RomTransfer\romtransfer"
$sh = Join-Path $here "ports\RomTransfer.sh"
foreach ($f in @($bin, $sh)) { if (-not (Test-Path $f)) { throw "arquivo ausente: $f" } }
$sum = (Get-FileHash $bin -Algorithm SHA256).Hash.ToLower()
ssh "$User@$Ip" "mkdir -p $dest/RomTransfer"
scp $bin "${User}@${Ip}:$dest/RomTransfer/romtransfer.new"
scp $sh "${User}@${Ip}:$dest/RomTransfer.sh.new"
$cmd = "set -e; cd $dest; [ `"`$(sha256sum RomTransfer/romtransfer.new | cut -d' ' -f1)`" = '$sum' ] || { echo SHA256-nao-confere; rm -f RomTransfer/romtransfer.new RomTransfer.sh.new; exit 1; }; chmod +x RomTransfer/romtransfer.new RomTransfer.sh.new; mv -f RomTransfer/romtransfer.new RomTransfer/romtransfer; mv -f RomTransfer.sh.new RomTransfer.sh; ls -l RomTransfer.sh RomTransfer/romtransfer"
ssh "$User@$Ip" $cmd
Write-Host "Pronto. No EmulationStation: atualize as listas e abra Ports > RomTransfer."
