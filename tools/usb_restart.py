#!/usr/bin/env python3
"""Restarts a camera with our kernel that does not answer any more, if its USB still does: usb_restart.py
Before that the kernel writes what everybody does into the memory of mainline/mach/recorder.c, for tools/recorder.py. The signal is on a serial line, see restart_asked() in
mainline/drivers/f_usb20hdc_udc.c. After it the camera is on with Sony's software."""
import fcntl, os, struct, termios, time
import camsh


def main():
    fd = os.open(camsh.ports()[0], os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    try:
        for _ in range(4):
            for lines in (termios.TIOCM_RTS, 0):
                fcntl.ioctl(fd, termios.TIOCMSET, struct.pack("i", lines))
    except OSError as e:
        print("the line broke off:", e)  # it restarts before it answers to the last one
    end = time.time() + 20
    while time.time() < end:
        if not camsh.ports():
            print("restarted")
            return
        time.sleep(.2)
    raise SystemExit("NOT restarted")


if __name__ == "__main__":
    main()
