"""Flashing the LPC865 control processor through its ROM bootloader (UART ISP).

Protocol: UM11607 chapter 4 ("ISP and IAP"). The Pi controls the ISP entry pin
(PIO0_12 = REQ/ISP, Pi GPIO7, open drain, shared with the service request) and
the reset (Pi GPIO12); the ISP UART is USART0 on PIO0_24/PIO0_25, i.e. the
Pi's /dev/ttyAMA0. Uses only the Python standard library.
"""

import ctypes
import fcntl
import os
import struct
import termios
import time
import zlib

FLASH_SIZE = 0x10000        # LPC865: 64 KB
SECTOR = 1024               # erase/prepare unit; 16 pages of 64 bytes
RAM_BUF = 0x10001000        # 1 KB write buffer, clear of the ISP stack (grows down from 0x10000600)
CRP_ADDR = 0x2FC            # code read protection word
CRP_PATTERNS = {0x536AAC95: "NO_ISP", 0x5963A69C: "CRP1", 0x963569CA: "CRP2", 0x63599CA6: "CRP3"}
UNLOCK = 23130
PART_IDS = {0x8651: "LPC865M201JBD64", 0x8652: "LPC865M201JHI48", 0x8654: "LPC865M201JHI33"}
ERRORS = {
    1: "INVALID_COMMAND", 2: "SRC_ADDR_ERROR", 3: "DST_ADDR_ERROR", 4: "SRC_ADDR_NOT_MAPPED",
    5: "DST_ADDR_NOT_MAPPED", 6: "COUNT_ERROR", 7: "INVALID_SECTOR", 8: "SECTOR_NOT_BLANK",
    9: "SECTOR_NOT_PREPARED_FOR_WRITE_OPERATION", 10: "COMPARE_ERROR", 11: "BUSY",
    12: "PARAM_ERROR", 13: "ADDR_ERROR", 14: "ADDR_NOT_MAPPED", 15: "CMD_LOCKED",
    16: "INVALID_CODE", 17: "INVALID_BAUD_RATE", 18: "INVALID_STOP_BIT",
    19: "CODE_READ_PROTECTION_ENABLED",
}


class IspError(Exception):
    pass


# --------------------------------------------------------------------------
# Firmware image from the ELF file

def load_elf(path):
    """Flash image (bytes, from address 0, padded with 0xFF to whole sectors)
    from a 32-bit little endian ELF file. Like J-Link, it takes the allocated
    sections with contents, not the whole segments: gaps between them (such
    as .gap after the vector table, which has no contents) stay 0xFF instead
    of the zeros the segment holds there. A section goes to its load address,
    taken from the PT_LOAD segment that contains it in the file."""
    with open(path, "rb") as f:
        elf = f.read()
    if elf[:4] != b"\x7fELF" or elf[4] != 1 or elf[5] != 1:
        raise IspError(f"{path}: not a 32-bit little endian ELF file")
    phoff, shoff = struct.unpack_from("<II", elf, 28)
    phentsize, phnum, shentsize, shnum = struct.unpack_from("<HHHH", elf, 42)
    segments = []
    for i in range(phnum):
        ptype, offset, _vaddr, paddr, filesz, _memsz, _flags, _align = \
            struct.unpack_from("<8I", elf, phoff + i * phentsize)
        if ptype == 1 and filesz:           # PT_LOAD with file data
            segments.append((offset, filesz, paddr))
    image = bytearray(b"\xff" * FLASH_SIZE)
    end = 0
    for i in range(shnum):
        _name, stype, flags, _addr, offset, size = \
            struct.unpack_from("<6I", elf, shoff + i * shentsize)
        if stype == 8 or not flags & 2 or size == 0:    # SHT_NOBITS, not SHF_ALLOC, empty
            continue
        seg = next((s for s in segments if s[0] <= offset and offset + size <= s[0] + s[1]), None)
        if seg is None:
            raise IspError(f"{path}: section at file offset 0x{offset:X} in no loadable segment")
        lma = seg[2] + offset - seg[0]
        if lma + size > FLASH_SIZE:
            raise IspError(f"{path}: section at 0x{lma:08X} ({size} bytes) outside the flash")
        image[lma:lma + size] = elf[offset:offset + size]
        end = max(end, lma + size)
    if end == 0:
        raise IspError(f"{path}: no loadable data")
    end = (end + SECTOR - 1) // SECTOR * SECTOR
    return image[:end]


def prepare_image(image):
    """Checks the image and enters the vector table checksum: word 7 (0x1C)
    makes the sum of words 0..7 zero, else the boot ROM doesn't start the
    code (UM11607 4.3.4). Refuses to program code read protection or
    NO_ISP (UM11607 4.3.6): either would lock out SWD or ISP."""
    image = bytearray(image)
    if len(image) >= CRP_ADDR + 4:
        crp, = struct.unpack_from("<I", image, CRP_ADDR)
        if crp in CRP_PATTERNS:
            raise IspError(f"image has {CRP_PATTERNS[crp]} (0x{crp:08X}) at 0x{CRP_ADDR:X}, refusing")
    words = struct.unpack_from("<7I", image, 0)
    struct.pack_into("<I", image, 0x1C, (-sum(words)) & 0xFFFFFFFF)
    return bytes(image)


# --------------------------------------------------------------------------
# GPIO character device (uAPI v2)

class _Attr(ctypes.Structure):
    _fields_ = [("id", ctypes.c_uint32), ("padding", ctypes.c_uint32), ("value", ctypes.c_uint64)]


class _ConfigAttr(ctypes.Structure):
    _fields_ = [("attr", _Attr), ("mask", ctypes.c_uint64)]


class _Config(ctypes.Structure):
    _fields_ = [("flags", ctypes.c_uint64), ("num_attrs", ctypes.c_uint32),
                ("padding", ctypes.c_uint32 * 5), ("attrs", _ConfigAttr * 10)]


class _Request(ctypes.Structure):
    _fields_ = [("offsets", ctypes.c_uint32 * 64), ("consumer", ctypes.c_char * 32),
                ("config", _Config), ("num_lines", ctypes.c_uint32),
                ("event_buffer_size", ctypes.c_uint32), ("padding", ctypes.c_uint32 * 5),
                ("fd", ctypes.c_int32)]


class _LineInfo(ctypes.Structure):
    _fields_ = [("name", ctypes.c_char * 32), ("consumer", ctypes.c_char * 32),
                ("offset", ctypes.c_uint32), ("num_attrs", ctypes.c_uint32),
                ("flags", ctypes.c_uint64), ("attrs", _Attr * 10), ("padding", ctypes.c_uint32 * 4)]


class _Values(ctypes.Structure):
    _fields_ = [("bits", ctypes.c_uint64), ("mask", ctypes.c_uint64)]


class _ChipInfo(ctypes.Structure):
    _fields_ = [("name", ctypes.c_char * 32), ("label", ctypes.c_char * 32), ("lines", ctypes.c_uint32)]


def _iowr(nr, size, rw=3):
    return (rw << 30) | (size << 16) | (0xB4 << 8) | nr


GPIO_GET_CHIPINFO = _iowr(0x01, ctypes.sizeof(_ChipInfo), rw=2)
GPIO_V2_GET_LINEINFO = _iowr(0x05, ctypes.sizeof(_LineInfo))
GPIO_V2_GET_LINE = _iowr(0x07, ctypes.sizeof(_Request))
GPIO_V2_SET_VALUES = _iowr(0x0F, ctypes.sizeof(_Values))
FLAG_OUTPUT = 1 << 3
FLAG_OPEN_DRAIN = 1 << 6
ATTR_FLAGS = 1
ATTR_OUTPUT_VALUES = 2


def _find_lines(names):
    """(chip path, offsets) of the GPIO lines with these names, on one chip."""
    for dev in sorted(os.listdir("/dev")):
        if not dev.startswith("gpiochip"):
            continue
        path = "/dev/" + dev
        try:
            fd = os.open(path, os.O_RDWR)
        except OSError:
            continue
        try:
            chip = _ChipInfo()
            fcntl.ioctl(fd, GPIO_GET_CHIPINFO, chip)
            found = {}
            for off in range(chip.lines):
                info = _LineInfo(offset=off)
                fcntl.ioctl(fd, GPIO_V2_GET_LINEINFO, info)
                name = info.name.decode()
                if name in names:
                    found[name] = off
            if len(found) == len(names):
                return path, [found[n] for n in names]
        finally:
            os.close(fd)
    raise IspError(f"GPIO lines {', '.join(names)} not found")


class Pins:
    """The ISP entry pin (open drain) and the reset (push-pull) of the
    controller, held as outputs while the object is open. Values are
    physical levels."""

    def __init__(self, isp="GPIO7", reset="GPIO12"):
        path, offsets = _find_lines([isp, reset])
        req = _Request()
        req.offsets[0], req.offsets[1] = offsets
        req.num_lines = 2
        req.consumer = b"aes42hat-isp"
        req.config.flags = FLAG_OUTPUT
        req.config.num_attrs = 2
        req.config.attrs[0].attr.id = ATTR_FLAGS
        req.config.attrs[0].attr.value = FLAG_OUTPUT | FLAG_OPEN_DRAIN
        req.config.attrs[0].mask = 0b01         # ISP pin open drain
        req.config.attrs[1].attr.id = ATTR_OUTPUT_VALUES
        req.config.attrs[1].attr.value = 0b11   # both high: released, running
        req.config.attrs[1].mask = 0b11
        fd = os.open(path, os.O_RDWR)
        try:
            fcntl.ioctl(fd, GPIO_V2_GET_LINE, req)
        except OSError as e:
            raise IspError(f"cannot request {isp}/{reset} on {path}: {e.strerror} "
                           "(still held by the driver or gpioset?)")
        finally:
            os.close(fd)
        self.fd = req.fd

    def set(self, isp, reset):
        fcntl.ioctl(self.fd, GPIO_V2_SET_VALUES, _Values(bits=(isp and 1) | (reset and 2), mask=3))

    def close(self):
        if self.fd >= 0:
            os.close(self.fd)
            self.fd = -1

    def enter_isp(self):
        """Reset with the ISP pin low: the boot ROM starts the ISP handler."""
        self.set(isp=0, reset=0)
        time.sleep(0.01)
        self.set(isp=0, reset=1)
        time.sleep(0.1)
        self.set(isp=1, reset=1)

    def run(self):
        """Reset with the ISP pin released: the boot ROM starts the firmware."""
        self.set(isp=1, reset=0)
        time.sleep(0.01)
        self.set(isp=1, reset=1)


# --------------------------------------------------------------------------
# UART and ISP protocol

BAUDS = {9600: termios.B9600, 19200: termios.B19200, 38400: termios.B38400,
         57600: termios.B57600, 115200: termios.B115200, 230400: termios.B230400,
         460800: termios.B460800}


class Isp:
    def __init__(self, port="/dev/ttyAMA0", baud=115200, log=None):
        if baud not in BAUDS:
            raise IspError(f"baud rate {baud} not supported (choose from {sorted(BAUDS)})")
        try:
            self.fd = os.open(port, os.O_RDWR | os.O_NOCTTY)
        except OSError as e:
            raise IspError(f"cannot open {port}: {e.strerror}")
        attr = termios.tcgetattr(self.fd)
        attr[0] = 0                                             # iflag: raw
        attr[1] = 0                                             # oflag
        attr[2] = termios.CS8 | termios.CREAD | termios.CLOCAL  # cflag: 8N1
        attr[3] = 0                                             # lflag
        attr[4] = attr[5] = BAUDS[baud]
        attr[6][termios.VMIN] = 0
        attr[6][termios.VTIME] = 1                              # reads return after 0.1 s
        termios.tcsetattr(self.fd, termios.TCSANOW, attr)
        self.buf = b""
        self.log = log

    def close(self):
        os.close(self.fd)

    def flush(self):
        termios.tcflush(self.fd, termios.TCIOFLUSH)
        self.buf = b""

    def write(self, data):
        if isinstance(data, str):
            data = data.encode()
        while data:
            n = os.write(self.fd, data)
            data = data[n:]
        termios.tcdrain(self.fd)

    def read(self, n, timeout=2.0):
        deadline = time.monotonic() + timeout
        while len(self.buf) < n:
            if time.monotonic() > deadline:
                raise IspError(f"timeout: {len(self.buf)} of {n} bytes received")
            self.buf += os.read(self.fd, max(n - len(self.buf), 64))
        data, self.buf = self.buf[:n], self.buf[n:]
        return data

    def line(self, timeout=2.0):
        """Next response line without CR LF; empty lines are skipped."""
        deadline = time.monotonic() + timeout
        while True:
            i = self.buf.find(b"\n")
            if i >= 0:
                text, self.buf = self.buf[:i].strip(b"\r"), self.buf[i + 1:]
                if text:
                    if self.log:
                        self.log(f"< {text.decode(errors='replace')}")
                    return text.decode(errors="replace")
                continue
            if time.monotonic() > deadline:
                raise IspError(f"timeout waiting for a response (got {self.buf!r})")
            self.buf += os.read(self.fd, 256)

    def sync(self, attempts=10):
        """Autobaud handshake, then echo off."""
        for _ in range(attempts):
            self.flush()
            self.write("?")
            try:
                if self.line(timeout=0.5) == "Synchronized":
                    break
            except IspError:
                pass
        else:
            raise IspError("no answer from the ISP handler (is the controller in ISP mode?)")
        self.write("Synchronized\r\n")
        self._expect_after_echo("Synchronized", "OK")
        self.write("12000\r\n")                     # crystal frequency in kHz, ignored
        self._expect_after_echo("12000", "OK")
        self.write("A 0\r\n")
        self._expect_after_echo("A 0", "0")

    def _expect_after_echo(self, echo, answer):
        text = self.line()
        if text == echo:
            text = self.line()
        if text != answer:
            raise IspError(f"handshake: expected {answer!r}, got {text!r}")

    def command(self, cmd, timeout=2.0):
        """Sends a command, checks the return code."""
        if self.log:
            self.log(f"> {cmd}")
        self.write(cmd + "\r\n")
        code = self.line(timeout)
        if code == "OK":                            # late acknowledge of Write to RAM
            code = self.line(timeout)
        try:
            rc = int(code)
        except ValueError:
            raise IspError(f"{cmd}: unexpected response {code!r}")
        if rc != 0:
            raise IspError(f"{cmd}: {ERRORS.get(rc, f'error {rc}')}")

    def part_id(self):
        self.command("J")
        return int(self.line()) & 0xFFFF

    def boot_version(self):
        self.command("K")
        lines = [self.line(), self.line()]
        return ".".join(lines)                      # in the order received

    def unlock(self):
        self.command(f"U {UNLOCK}")

    def write_ram(self, addr, data):
        self.command(f"W {addr} {len(data)}")
        self.write(data)
        # The UM announces an "OK" after the data, but this boot ROM (240.0)
        # sends none; command() skips one should it come.

    def read_mem(self, addr, count):
        self.command(f"R {addr} {count}")
        return self.read(count)

    def prepare(self, first, last):
        self.command(f"P {first} {last}")

    def erase(self, first, last):
        self.prepare(first, last)
        self.command(f"E {first} {last}", timeout=10.0)

    def copy(self, flash, ram, count):
        self.prepare(flash // SECTOR, (flash + count - 1) // SECTOR)
        self.command(f"C {flash} {ram} {count}", timeout=5.0)

    def compare(self, a, b, count):
        self.command(f"M {a} {b} {count}")

    def crc(self, addr, count):
        self.command(f"S {addr} {count}", timeout=5.0)
        return int(self.line())


def program(isp, image, progress=None):
    """Erases the sectors covered by the image and programs it. Sector 0
    (vector table with the checksum) comes last, so that an interrupted
    run leaves no image that the boot ROM would start."""
    sectors = len(image) // SECTOR
    isp.unlock()
    isp.erase(0, sectors - 1)
    blank = b"\xff" * SECTOR
    for s in list(range(1, sectors)) + [0]:
        data = image[s * SECTOR:(s + 1) * SECTOR]
        if data != blank:
            isp.write_ram(RAM_BUF, data)
            isp.copy(s * SECTOR, RAM_BUF, SECTOR)
            isp.compare(s * SECTOR, RAM_BUF, SECTOR)
        if progress:
            progress(s, sectors)


def verify(isp, image):
    """True if the flash holds the image (CRC-32 over its length)."""
    return isp.crc(0, len(image)) == zlib.crc32(image)
