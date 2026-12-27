"""Read-only PTP GetDeviceInfo probe for the Sony camera. Writes nothing to it."""
import struct
import sys

import usb.core
import usb.util

SONY_VENDOR = 0x054C
GET_DEVICE_INFO = 0x1001
INSTALLER_OPS = {0x9280: 'SonyDiExtCmd_write', 0x9281: 'SonyDiExtCmd_read', 0x9282: 'SonyReqReconnect'}
REMOTE_OPS = {0x9201: 'SDIOConnect', 0x9202: 'SDIOGetExtDeviceInfo', 0x9207: 'SDIOControlDevice'}


class Reader:
    def __init__(self, data):
        self.data, self.pos = data, 0

    def num(self, fmt):
        value, = struct.unpack_from('<' + fmt, self.data, self.pos)
        self.pos += struct.calcsize(fmt)
        return value

    def string(self):
        n = self.num('B')
        raw = self.data[self.pos:self.pos + 2 * n]
        self.pos += 2 * n
        return raw.decode('utf-16-le').rstrip('\0')

    def codes(self):
        return [self.num('H') for _ in range(self.num('I'))]


dev = next((d for d in usb.core.find(find_all=True, idVendor=SONY_VENDOR)), None)
if dev is None:
    sys.exit('no Sony USB device found')
print('usb id        %04x:%04x' % (dev.idVendor, dev.idProduct))
intf = next((i for i in dev.get_active_configuration() if i.bInterfaceClass == 6), None)
if intf is None:
    sys.exit('no PTP/MTP interface in this mode')


def bulk(direction):
    return usb.util.find_descriptor(intf, custom_match=lambda e: (
        usb.util.endpoint_direction(e.bEndpointAddress) == direction
        and usb.util.endpoint_type(e.bmAttributes) == usb.util.ENDPOINT_TYPE_BULK))


usb.util.claim_interface(dev, intf)
try:
    bulk(usb.util.ENDPOINT_OUT).write(struct.pack('<IHHI', 12, 1, GET_DEVICE_INFO, 0), 5000)
    ep_in = bulk(usb.util.ENDPOINT_IN)
    data = bytes(ep_in.read(65536, 5000))
    total, kind, code, _ = struct.unpack_from('<IHHI', data)
    if kind == 2:
        while len(data) < total:
            data += bytes(ep_in.read(65536, 5000))
        ep_in.read(512, 5000)
finally:
    usb.util.release_interface(dev, intf)
    usb.util.dispose_resources(dev)
if kind != 2:
    sys.exit('camera answered without data, response code 0x%04x' % code)

r = Reader(data[12:])
r.num('H'), r.num('I'), r.num('H')
extension = r.string()
r.num('H')
operations = r.codes()
r.codes(), r.codes(), r.codes(), r.codes()
manufacturer, model, version, _serial = r.string(), r.string(), r.string(), r.string()
print('manufacturer  %r\nmodel         %r\nversion       %r\nextension     %r' % (manufacturer, model, version, extension))
print('operations    ' + ' '.join('%04x' % o for o in operations))
for title, wanted in (('installer', INSTALLER_OPS), ('pc remote', REMOTE_OPS)):
    print('%-13s ' % title + ', '.join('%s=%s' % (n, 'yes' if o in operations else 'NO') for o, n in wanted.items()))
