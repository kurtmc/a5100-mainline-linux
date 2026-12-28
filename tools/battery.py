"""Print the camera's battery level in percent, while Sony's software runs. Read only."""
import struct, sys
import usb.core, usb.util
dev = usb.core.find(idVendor=0x054C)
intf = dev and next((i for i in dev.get_active_configuration() if i.bInterfaceClass == 6), None)
if intf is None: sys.exit('no camera in picture transfer mode')
out, back = (usb.util.find_descriptor(intf, custom_match=lambda e, d=d: usb.util.endpoint_direction(e.bEndpointAddress) == d and usb.util.endpoint_type(e.bmAttributes) == usb.util.ENDPOINT_TYPE_BULK) for d in (usb.util.ENDPOINT_OUT, usb.util.ENDPOINT_IN))
def ask(code, number, *args):
    """Returns (response code, data)"""
    out.write(struct.pack('<IHHI%dI' % len(args), 12 + 4 * len(args), 1, code, number, *args), 3000); data = b''
    while True:
        d = bytes(back.read(65536, 3000)); _, kind, answer, _ = struct.unpack_from('<IHHI', d)
        if kind == 3: return answer, data
        data = d[12:]
usb.util.claim_interface(dev, intf)
try:
    ask(0x1002, 0, 1)  # open a session
    code, data = ask(0x1015, 1, 0x5001)
    if code != 0x2001: code, data = ask(0x1014, 2, 0x5001)
    print('%d%%' % data[0] if code == 0x2001 and len(data) == 1 else 'answer %04x, data %s' % (code, data.hex()))
    ask(0x1003, 3)
finally:
    usb.util.release_interface(dev, intf); usb.util.dispose_resources(dev)
