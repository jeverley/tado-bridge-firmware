#!/bin/bash
# setup.sh <folder>: what run.sh needs, for Ubuntu 24.04 on x86-64 as root. About 700 MB, all of it
# downloaded or built, so keep the folder out of the repository. While it builds the kernel it needs 3 GB
# more. Once for a machine; it can be run again, and keeps a kernel that is there.
#
# Each run has a Linux kernel of its own, as a container often has no IPv6. It is built as a normal
# program (user-mode Linux), so the controllers run at full speed without /dev/kvm. It uses the disk of
# the host, read only, so it needs no image.
set -eu
mkdir -p "$1"
W=$(cd "$1" && pwd)
H=$(cd "$(dirname "$0")" && pwd)
command -v node > /dev/null || { echo "needs node 22 or later"; exit 1; }
if [ "${APT:-1}" = 1 ]; then # APT=0: they are there
    apt-get update -q > /dev/null || true
    apt-get install -y -q iproute2 tcpdump python3-venv gcc make flex bison bc libelf-dev \
        libnl-3-200 libnl-route-3-200 > "$W/apt.log" 2>&1 || { tail -5 "$W/apt.log"; exit 1; }
fi
[ -x "$W/vm/linux" ] || ( # the kernel
    # From 6.12 on it has room for programs with the compiler's address checks.
    v=6.17.13 sum=80ef9b1432a805caab866845cdf6818704a89dbef55c6072092e0c6a2b044d98
    rm -rf "$W/vm"
    mkdir -p "$W/vm/src"
    cd "$W/vm"
    curl -sSfL "https://codeload.github.com/gregkh/linux/tar.gz/refs/tags/v$v" | gzip -d > src.tar
    echo "$sum  src.tar" | sha256sum -c --quiet
    tar xf src.tar -C src --strip-components=1
    rm src.tar
    cd src
    # Without io_uring, as node stops the kernel with it.
    { make ARCH=um defconfig
        scripts/config -e EXPERT -e IPV6 -e IP_MULTICAST -e PACKET -e TUN -e HOSTFS -e TMPFS -e DEVTMPFS \
            -e OVERLAY_FS -e HIGH_RES_TIMERS -d IO_URING -d MODULES -d DEBUG_INFO -d WERROR -d SOUND \
            -d INPUT -d HID_SUPPORT -d EXT4_FS -d AUTOFS_FS -d BLK_DEV_UBD -d BLK_DEV_NBD -d PPP -d SLIP
        make ARCH=um olddefconfig
        make ARCH=um -j"$(nproc)" linux; } > ../build.log 2>&1 || { tail -5 ../build.log; exit 1; }
    strip -o ../linux linux
    cd ..
    rm -rf src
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
