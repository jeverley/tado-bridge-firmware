"""For test_emulator.sh: updates the emulated board as the config page does (docs/config-page.md).
emulator_update.py PORT FILE [wrong]. "wrong" first sends files that the board has to refuse."""
import http.client
import json
import sys
import time

BLOCK = 1024
BOARD_AT = 24 + 8 + 256 + 8  # the board's name (main/update.c)


def ask(method, path, key, body=None):
    for tries in range(20):
        c = http.client.HTTPConnection("127.0.0.1", port, timeout=60)
        try:
            c.request(method, "/api/" + path, body, {"X-Config-Key": key})
            r = c.getresponse()
            return r.status, r.read().decode()
        except OSError:
            if tries == 19:
                raise
            time.sleep(0.2)
        finally:
            c.close()


def send(image, key, skip=None):
    last = (len(image) - 1) // BLOCK
    for i in range(last + 1):
        if i != skip:
            code, text = ask("POST", f"update/{i}/{last}", key, image[i * BLOCK:(i + 1) * BLOCK])
            if code != 204:
                return f"block {i} of {last}: {code} {text.strip()}"
    return "sent"


def changed(image, at):
    return image[:at] + bytes([image[at] ^ 1]) + image[at + 1:]


port = int(sys.argv[1])
image = open(sys.argv[2], "rb").read()
print("locked:", send(image, "0" * 32))
key = json.loads(ask("POST", "unlock", "none")[1])["key"]
for _ in range(100):  # the made-up button (main/config_button.c)
    if json.loads(ask("GET", "unlock", key)[1])["state"] == "unlocked":
        break
    time.sleep(0.2)
if len(sys.argv) > 3:
    print("no image:", send(b"\0" * 5000, key))
    print("other board:", send(changed(image, BOARD_AT), key))
    print("with a gap:", send(image, key, 5))
    print("damaged:", send(changed(image, len(image) // 2), key))
start = time.time()
print("good:", send(image, key))
print(f"{len(image)} bytes in {time.time() - start:.0f} s")
