import os, time
from evdev import UInput, AbsInfo, ecodes as e
cap = {
    e.EV_KEY: [e.BTN_A, e.BTN_B, e.BTN_X, e.BTN_Y, e.BTN_START, e.BTN_SELECT,
               e.BTN_MODE, e.BTN_TL, e.BTN_TR, e.BTN_THUMBL, e.BTN_THUMBR,
               e.BTN_DPAD_UP, e.BTN_DPAD_DOWN, e.BTN_DPAD_LEFT, e.BTN_DPAD_RIGHT],
    e.EV_ABS: [
        (e.ABS_X, AbsInfo(0, -32768, 32767, 16, 128, 0)),
        (e.ABS_Y, AbsInfo(0, -32768, 32767, 16, 128, 0)),
        (e.ABS_RX, AbsInfo(0, -32768, 32767, 16, 128, 0)),
        (e.ABS_RY, AbsInfo(0, -32768, 32767, 16, 128, 0)),
        (e.ABS_Z, AbsInfo(0, 0, 255, 0, 0, 0)),
        (e.ABS_RZ, AbsInfo(0, 0, 255, 0, 0, 0)),
    ],
}
ui = UInput(cap, name='Microsoft X-Box 360 pad', vendor=0x045e, product=0x028e,
            version=0x0114, bustype=e.BUS_USB)
print('READY', flush=True)
fifo = '/tmp/opencode/pad.fifo'
try: os.unlink(fifo)
except FileNotFoundError: pass
os.mkfifo(fifo, 0o600)
while True:
    with open(fifo, 'r') as f:
        cmd = f.readline().strip()
    if not cmd:
        continue
    if cmd == 'quit':
        break
    code = {'start': e.BTN_START, 'a': e.BTN_A, 'b': e.BTN_B,
            'x': e.BTN_X, 'y': e.BTN_Y}.get(cmd)
    if code:
        ui.write(e.EV_KEY, code, 1); ui.syn(); time.sleep(0.18)
        ui.write(e.EV_KEY, code, 0); ui.syn()
        print('sent', cmd, flush=True)
ui.close()
