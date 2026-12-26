#!/bin/bash
# setup.sh <folder>: what run.sh needs, for Ubuntu 24.04 as root. About 1 GB, all of it downloaded, so
# keep the folder out of the repository. Once for a machine; it can be run again.
#
# The virtual machine is there because a container often has no IPv6 of its own. It starts the kernel
# of Ubuntu and uses the disk of the host, read only, so it needs no image.
set -eu
mkdir -p "$1"
W=$(cd "$1" && pwd)
H=$(cd "$(dirname "$0")" && pwd)
command -v node > /dev/null || { echo "needs node 22 or later"; exit 1; }
if [ "${APT:-1}" = 1 ]; then # APT=0: they are there
    apt-get update -q > /dev/null || true
    apt-get install -y -q qemu-system-x86 iproute2 tcpdump busybox-static cpio zstd python3-venv \
        libnl-3-200 libnl-route-3-200 > "$W/apt.log" 2>&1 || { tail -5 "$W/apt.log"; exit 1; }
fi
( # the kernel and its first disk
    rm -rf "$W/vm"
    mkdir -p "$W/vm/deb" "$W/vm/root" "$W/vm/first/"{bin,m,proc,sys,dev,lower,up,new}
    cd "$W/vm/deb"
    kernel=$(apt-cache depends linux-image-virtual | awk '/Depends: linux-image-[0-9]/{print $2; exit}')
    apt-get download "$kernel" "${kernel/image/modules}" > /dev/null
    for d in *.deb; do dpkg -x "$d" ../root; done
    cd ..
    cp root/boot/vmlinuz-* vmlinuz
    for m in netfs 9pnet 9pnet_virtio 9p overlay; do
        f=$(find root/lib/modules -name "$m.ko*")
        case $f in *.zst) zstd -dqf "$f" -o "first/m/$m.ko" ;; *) cp "$f" "first/m/$m.ko" ;; esac
    done
    cp "$(command -v busybox)" first/bin/busybox
    cp "$H/init" first/init
    chmod +x first/init
    (cd first && find . | cpio -o -H newc 2> /dev/null | gzip) > initrd.gz
    rm -rf deb root first
)
( # Home Assistant's Matter server
    mkdir -p "$W/ctl"
    cd "$W/ctl"
    [ -e package.json ] || npm init -y > /dev/null
    npm install --silent matter-server@1.6.2
)
( # the controller of the official SDK
    python3 -m venv "$W/py"
    "$W/py/bin/pip" install -q home-assistant-chip-core==2025.7.0 home-assistant-chip-clusters==2025.7.0
)
( # the public test certificates of the official SDK, by which a controller knows a test device
    mkdir -p "$W/paa" "$W/paa2"
    cd "$W/paa"
    for f in FFF1 NoVID; do
        curl -sSfLO "https://raw.githubusercontent.com/project-chip/connectedhomeip/5a205d1eaf707772f440f8c8019725aa6948360f/credentials/development/paa-root-certs/Chip-Test-PAA-$f-Cert.der"
        cp "Chip-Test-PAA-$f-Cert.der" "../paa2/Chip-Test-PAA-$f-Cert.paa.der"
    done
    sha256sum -c --quiet << 'EOF'
369eef40616645e5bd3e1bc9db70815d6cf93e9a611973ac20c9cd14c8d60c37  Chip-Test-PAA-FFF1-Cert.der
178632f8f235c0fa6a820de1d4c9b69568e2d16b7c2912b22f056136df75babc  Chip-Test-PAA-NoVID-Cert.der
EOF
)
NODE_PATH=$(npm root -g) node -e 'require("playwright")' 2> /dev/null \
    || echo "the runs page and schedules need playwright and its Chromium: npm install -g playwright && playwright install chromium"
echo "ready: $H/run.sh $W all"
