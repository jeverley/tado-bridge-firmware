# bridge.sh <record>: starts the bridge program again. Its storage stays, and it is told its home anew.
TAP_STORE=/dev/shm/store TAP_STEP_MS=$STEP "$W/bin/tap" tap0 "$1" < /dev/shm/home >> /out/node.txt 2>&1 &
echo $! > /dev/shm/bridge.pid
