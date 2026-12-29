# guest.sh <run>: one run, inside its own Linux. run.sh starts it, with W (the folder of
# setup.sh) and H (this folder). STEP is what each step of the bridge that has more to do takes longer.
export HOME=/dev/shm NODE_COMPILE_CACHE=/out/cc
mkdir -p /data /tmp
ip link set lo up
ip tuntap add tap0 mode tap
ip link set tap0 up
mkfifo /dev/shm/home
exec 5<> /dev/shm/home
tcpdump -i tap0 -U -w /out/net.pcap 2> /dev/null &

# The homes. All names and serial numbers are made up.
two_zones='zone 1 Lounge\ntemp 1 1950\nhumidity 1 4510\nplan 1 1800\nzone 2 Kitchen\ntemp 2 2040\nhumidity 2 5230\n'
devices='zone 1 Lounge\nwall 1 1\nserial 1 RU0123456789\ntemp 1 1950\nhumidity 1 4510\nplan 1 1800\nvalve 20 1\nserial 20 VA0123456789\ntemp 20 2110\nbattery 20 2800\nzone 2 Kitchen\nvalve 2 2\nserial 2 VA1123456789\ntemp 2 2040\nhumidity 2 5230\nwater off\n'
zones16() {
    for i in $(seq 16); do printf 'zone %d Zone %d\ntemp %d %d\n' "$i" "$i" "$i" $((1900 + i)); done
}
full() {
    for i in $(seq 16); do printf 'zone %d Zone number %d\n' "$i" "$i"; done
    for i in $(seq 63); do
        kind=wall name=RU battery=4200
        [ "$i" -gt 16 ] && kind=valve name=VA battery=2800
        printf '%s %d %d\nserial %d %s%010d\ntemp %d %d\nhumidity %d 4500\nbattery %d %d\n' $kind "$i" \
            $(((i - 1) % 16 + 1)) "$i" $name $((i * 7919)) "$i" $((1800 + i)) "$i" "$i" $battery
    done
    echo 'water off'
}

bridge() { # <ms a step>
    TAP_STEP_MS=$1 "$W/bin/tap" tap0 /out/record < /dev/shm/home > /out/node.txt 2>&1 &
}
page() { # the config page with the framework and Matter; a line on its input is the button
    TAP_STEP_MS=350 "$W/bin/config_serve" 8080 tap0 < /dev/shm/button > /out/node.txt 2>&1 &
}
code() { # the setup code, once the bridge has printed it
    until grep -q '^code ' /out/node.txt; do sleep 0.2; done
    CODE=$(sed -n 's/^code \([0-9-]*\)$/\1/p' /out/node.txt | tr -d -)
}
server() { # <options>: Home Assistant's Matter server
    mkdir -p /dev/shm/ms
    "$W/ctl/node_modules/.bin/matter-server" --storage-path /dev/shm/ms --primary-interface tap0 \
        --enable-test-net-dcl --dcl-offline --certificates-dir "$W/paa2" --disable-ota "$@" > /out/server.txt 2>&1 &
    echo $! > /dev/shm/server.pid
}
python() { "$W/py/bin/python" "$@"; }

case $1 in
    devices_sdk | groups)
        printf "$devices" >&5
        bridge 350
        sleep 3
        code
        [ "$1" = groups ] && driver=groups.py || driver=devices.py
        python "$H/$driver" "$CODE" > /out/pair.txt 2>&1
        ;;
    devices_ha | full_home)
        if [ "$1" = full_home ]; then full >&5; bridge 20; driver=full.mjs
        else printf "$devices" >&5; bridge 350; driver=devices.mjs; fi
        sleep 3
        code
        server --disable-dashboard --log-level debug
        node "$H/$driver" "$CODE" > /out/pair.txt 2>&1
        ;;
    five_apps | five_weeks)
        if [ "$1" = five_weeks ]; then zones16 >&5; export STEP=40; driver=weeks.py
        else printf "$two_zones" >&5; export STEP=100; driver=five.py; fi
        bash "$H/bridge.sh" /out/record
        sleep 4
        code
        server --disable-dashboard --log-level info
        node "$H/server.mjs" > /out/five.txt 2>&1 &
        python "$H/$driver" "$CODE" > /out/pair.txt 2>&1
        sleep 1
        kill "$(cat /dev/shm/bridge.pid)"
        ;;
    page)
        mkfifo /dev/shm/button /dev/shm/do
        exec 6<> /dev/shm/button 7<> /dev/shm/do
        page
        python "$H/page_apps.py" < /dev/shm/do > /out/ctl.txt 2>&1 &
        sleep 3
        node "$H/page.cjs" > /out/pair.txt 2>&1
        ;;
    pairing)
        mkfifo /dev/shm/button /dev/shm/do
        exec 6<> /dev/shm/button 7<> /dev/shm/do
        page
        server --disable-dashboard --log-level debug
        python "$H/page_apps.py" < /dev/shm/do > /out/ctl.txt 2>&1 &
        sleep 3
        node "$H/pairing.cjs" > /out/pair.txt 2>&1
        ;;
    schedules)
        mkfifo /dev/shm/button
        exec 6<> /dev/shm/button
        page
        server --production-mode --log-level debug
        sleep 3
        node "$H/schedules.cjs" > /out/pair.txt 2>&1
        ;;
esac
[ -e /dev/shm/server.pid ] && kill -INT "$(cat /dev/shm/server.pid)" && sleep 3
kill $(jobs -p) 2> /dev/null
sleep 0.5
sync
