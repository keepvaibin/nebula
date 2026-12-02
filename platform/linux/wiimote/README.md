# A real Wii Remote on Linux

Nebula reads the remote through its `/dev/hidrawN` node (`platform/sdl/wiimote_link_linux.cpp`). This needs a
one-time system setup, because the kernel's own driver, `hid-wiimote`, binds to the remote and talks to it at the same
time as Nebula. With that driver bound, the kernel:

- resets the reporting mode after every status report,
- reads and writes the MotionPlus registers every 4 s on a remote without a built-in MotionPlus,
- turns off a MotionPlus it did not turn on itself.

Nebula skips a remote that is bound to `hid-wiimote` and logs the reason.

The setup blacklists `hid-wiimote` and binds the remote to `hid-generic`, which only exposes the hidraw node. It also
lets the logged-in user open that node.

## Install (once)

```sh
cd platform/linux/wiimote    # in a checkout of the repository
sudo install -D -m 755 nebula-wiimote-bind /usr/local/libexec/nebula-wiimote-bind
sudo install -m 644 60-nebula-wiimote.rules /etc/udev/rules.d/
sudo install -m 644 nebula-wiimote.conf /etc/modprobe.d/
sudo modprobe -r hid_wiimote 2>/dev/null; sudo udevadm control --reload-rules
```

If a remote is already connected, disconnect it (hold its power button) and connect it again.

## Pair (once per remote)

Use the red SYNC button under the battery cover, not 1+2. BlueZ answers a Nintendo remote with the PIN that SYNC
pairing expects (the adapter's own address). If `pair` asks you to type a PIN, this `bluetoothd` lacks that handling.

```text
bluetoothctl
power on
agent on
default-agent
scan on          # now press SYNC; wait for "Nintendo RVL-CNT-01" (or "-TR") and note its address
scan off
pair XX:XX:XX:XX:XX:XX
trust XX:XX:XX:XX:XX:XX
connect XX:XX:XX:XX:XX:XX
```

Once paired, pressing any button on the remote reconnects it. Its four LEDs keep blinking until Nebula takes it: no
driver sets them now.

## Check

```sh
for d in /sys/class/hidraw/hidraw*; do echo "$d: $(grep HID_NAME $d/device/uevent) -> $(basename $(readlink $d/device/driver))"; done
```

The remote's line must end in `hid-generic`. Then, with `N` from that line:

```sh
printf '\x11\x10' > /dev/hidrawN    # LED 1 lights: writing works, without sudo
xxd -c 3 /dev/hidrawN               # press A: a line "3000 08"; Ctrl+C to stop
```

## Undo

```sh
sudo rm /etc/udev/rules.d/60-nebula-wiimote.rules /etc/modprobe.d/nebula-wiimote.conf /usr/local/libexec/nebula-wiimote-bind
sudo udevadm control --reload-rules
```
