"""PlayStation Buzz! controllers on Windows.

Uses Windows' own HID driver through ctypes: no driver, SDK or pip packages.
A "set" is one USB device serving four buzzers (players 0-3), each with a big
red button, four colour buttons and an LED.

    from buzz import BuzzSet, RED

    with BuzzSet() as buzz:
        while True:
            for event in buzz.read():
                if event.pressed and event.button == RED:
                    buzz.set_leds(1 << event.player)

Needs Python 3.8 or later.

SPDX-License-Identifier: Unlicense
"""
import contextlib
import ctypes
import threading
import time
from ctypes import wintypes
from typing import NamedTuple

VENDOR_ID = 0x054C              # Sony
PRODUCT_IDS = (0x0002, 0x1000)  # Buzz! (tested: 0x1000)

PLAYERS = 4
BUTTONS = 5
# Button numbers, in the order the hardware reports them.
RED, YELLOW, GREEN, ORANGE, BLUE = range(BUTTONS)
BUTTON_NAMES = ('red', 'yellow', 'green', 'orange', 'blue')


class Event(NamedTuple):
    """One button going down or up.

    Events from one report have the same time: they can't be put in order.
    """
    player: int    # 0-3
    button: int    # RED, YELLOW, GREEN, ORANGE or BLUE
    pressed: bool  # False when released
    time: float    # time.perf_counter() when read


# Win32 structures and functions used below.
class _GUID(ctypes.Structure):
    _fields_ = [('Data1', wintypes.DWORD), ('Data2', wintypes.WORD),
                ('Data3', wintypes.WORD), ('Data4', ctypes.c_ubyte * 8)]


class _Attributes(ctypes.Structure):
    _fields_ = [('Size', wintypes.ULONG), ('VendorID', wintypes.USHORT),
                ('ProductID', wintypes.USHORT),
                ('VersionNumber', wintypes.USHORT)]


class _Overlapped(ctypes.Structure):
    _fields_ = [('Internal', ctypes.c_size_t),
                ('InternalHigh', ctypes.c_size_t),
                ('Offset', wintypes.DWORD), ('OffsetHigh', wintypes.DWORD),
                ('hEvent', wintypes.HANDLE)]


def _api(dll, name, restype, *argtypes):
    """Look up a DLL function and declare its signature."""
    function = getattr(dll, name)
    function.restype, function.argtypes = restype, argtypes
    return function


_SYSTEM32 = 0x800  # LOAD_LIBRARY_SEARCH_SYSTEM32: never load a planted copy
_kernel32 = ctypes.WinDLL('kernel32', use_last_error=True, winmode=_SYSTEM32)
_hid = ctypes.WinDLL('hid', use_last_error=True, winmode=_SYSTEM32)
_cfgmgr = ctypes.WinDLL('cfgmgr32', winmode=_SYSTEM32)

_HANDLE, _DWORD, _BOOL = wintypes.HANDLE, wintypes.DWORD, wintypes.BOOL
_PTR = ctypes.c_void_p
_CreateFile = _api(_kernel32, 'CreateFileW', _HANDLE, wintypes.LPCWSTR,
                   _DWORD, _DWORD, _PTR, _DWORD, _DWORD, _HANDLE)
_CreateEvent = _api(_kernel32, 'CreateEventW', _HANDLE, _PTR, _BOOL, _BOOL,
                    wintypes.LPCWSTR)
_ResetEvent = _api(_kernel32, 'ResetEvent', _BOOL, _HANDLE)
_CloseHandle = _api(_kernel32, 'CloseHandle', _BOOL, _HANDLE)
_ReadFile = _api(_kernel32, 'ReadFile', _BOOL, _HANDLE, _PTR, _DWORD, _PTR,
                 _PTR)
_WriteFile = _api(_kernel32, 'WriteFile', _BOOL, _HANDLE, _PTR, _DWORD, _PTR,
                  _PTR)
_WaitAny = _api(_kernel32, 'WaitForMultipleObjects', _DWORD, _DWORD, _PTR,
                _BOOL, _DWORD)
_SetEvent = _api(_kernel32, 'SetEvent', _BOOL, _HANDLE)
_GetResult = _api(_kernel32, 'GetOverlappedResult', _BOOL, _HANDLE, _PTR,
                  _PTR, _BOOL)
_CancelIoEx = _api(_kernel32, 'CancelIoEx', _BOOL, _HANDLE, _PTR)
_GetHidGuid = _api(_hid, 'HidD_GetHidGuid', None, _PTR)
_GetAttributes = _api(_hid, 'HidD_GetAttributes', wintypes.BOOLEAN, _HANDLE,
                      _PTR)
_SetInputBuffers = _api(_hid, 'HidD_SetNumInputBuffers', wintypes.BOOLEAN,
                        _HANDLE, wintypes.ULONG)
_ListSize = _api(_cfgmgr, 'CM_Get_Device_Interface_List_SizeW', _DWORD, _PTR,
                 _PTR, wintypes.LPCWSTR, wintypes.ULONG)
_List = _api(_cfgmgr, 'CM_Get_Device_Interface_ListW', _DWORD, _PTR,
             wintypes.LPCWSTR, _PTR, wintypes.ULONG, wintypes.ULONG)

_INVALID_HANDLE = _HANDLE(-1).value
_GENERIC_READ_WRITE = 0xC0000000
_SHARE_READ_WRITE = 3
_OPEN_EXISTING = 3
_FLAG_OVERLAPPED = 0x40000000
_ERROR_IO_PENDING = 997
_ERROR_IO_INCOMPLETE = 996
_ERROR_OPERATION_ABORTED = 995
_WAIT_TIMEOUT = 258
_WAIT_FAILED = 0xFFFFFFFF
_CR_BUFFER_SMALL = 26
_INPUT_LENGTH = 6  # report ID, X, Y, three button bytes


def _error():
    return ctypes.WinError(ctypes.get_last_error())


def _new_event():
    """A manual-reset event, initially unset."""
    event = _CreateEvent(None, True, False, None)
    if not event:
        raise _error()
    return event


def _is_buzz(path):
    """Whether this HID device path belongs to a Buzz! set."""
    # Zero access is enough to read the IDs, and works for any HID device.
    handle = _CreateFile(path, 0, _SHARE_READ_WRITE, None, _OPEN_EXISTING, 0,
                         None)
    if handle == _INVALID_HANDLE:
        return False
    attributes = _Attributes(ctypes.sizeof(_Attributes))
    ok = _GetAttributes(handle, ctypes.byref(attributes))
    _CloseHandle(handle)
    return (bool(ok) and attributes.VendorID == VENDOR_ID
            and attributes.ProductID in PRODUCT_IDS)


def find():
    """Return the device paths of the connected Buzz! sets."""
    guid = _GUID()
    _GetHidGuid(ctypes.byref(guid))
    size = wintypes.ULONG()
    while True:  # the list can grow between sizing and reading it
        if _ListSize(ctypes.byref(size), ctypes.byref(guid), None, 0):
            raise OSError('cannot list HID devices')
        # All present HID device paths, as a double-null-terminated list.
        paths = ctypes.create_unicode_buffer(size.value)
        result = _List(ctypes.byref(guid), None, paths, size, 0)
        if result == 0:
            break
        if result != _CR_BUFFER_SMALL:
            raise OSError('cannot list HID devices')
    return [path for path in paths[:].split('\0') if path and _is_buzz(path)]


class BuzzSet:
    """One set of four buzzers. Use it in a "with" block.

    Thread-safe: any method may be called from any thread, and LEDs can be set
    while another thread waits in read(). If several threads read, each change
    goes to only one of them. close() makes a waiting read() raise OSError.

    state is a mask of the held buttons: bit (player * 5 + button).
    last_report is the latest raw input report, for debugging.
    """

    def __init__(self, index=0):
        """Open the index-th connected set (0 = first) with its LEDs off."""
        paths = find()
        if not 0 <= index < len(paths):
            raise OSError('no Buzz! controllers found')
        self._handle = _CreateFile(
            paths[index], _GENERIC_READ_WRITE, _SHARE_READ_WRITE, None,
            _OPEN_EXISTING, _FLAG_OVERLAPPED, None)
        if self._handle == _INVALID_HANDLE:
            raise _error()
        _SetInputBuffers(self._handle, 64)  # queue presses while busy
        self._buffer = ctypes.create_string_buffer(_INPUT_LENGTH)
        # Separate OVERLAPPED structures, so reads and writes don't clash.
        self._reader = _Overlapped(hEvent=_new_event())
        self._writer = _Overlapped(hEvent=_new_event())
        self._stop = _new_event()  # set by close()
        self._pending = False  # a ReadFile is still in progress
        self._read_lock = threading.Lock()   # guards reads and state
        self._write_lock = threading.Lock()  # guards LED writes
        self._calls = threading.Condition()  # guards _active and _closed
        self._active = 0  # calls using the device, which close() waits for
        self._closed = False
        self.state = 0  # bit (player * 5 + button) is set while held
        self.last_report = b''
        try:
            self.set_leds(0)
        except OSError:
            self.close()
            raise

    def read(self, timeout=None):
        """Wait for buttons to change and return a list of Events.

        timeout is in seconds: None waits forever, 0 only polls. Returns []
        if nothing changed in time. Raises OSError if the set is unplugged or
        closed.
        """
        deadline = None if timeout is None else time.perf_counter() + timeout
        with self._in_use():
            signals = (_HANDLE * 2)(self._stop, self._reader.hEvent)
            while True:
                with self._read_lock:
                    while (report := self._take_report()) is not None:
                        events = self._update(report)
                        if events:
                            return events
                # Wait without the lock, so other threads can use the set, and
                # only briefly, so that Ctrl+C keeps working.
                wait = 0.1
                if deadline is not None:
                    wait = min(wait, max(0.0, deadline - time.perf_counter()))
                result = _WaitAny(2, signals, False, int(wait * 1000))
                if result == 0:  # close() was called
                    raise OSError('Buzz! set is closed')
                if result == _WAIT_FAILED:
                    raise _error()
                if (result == _WAIT_TIMEOUT and deadline is not None
                        and time.perf_counter() >= deadline):
                    return []

    def flush(self):
        """Drop queued presses, e.g. just before showing a new question."""
        with self._in_use(), self._read_lock:
            while (report := self._take_report()) is not None:
                self._update(report)

    def is_pressed(self, player, button):
        """Whether a button was held at the last read."""
        return bool(self.state >> (player * BUTTONS + button) & 1)

    def set_leds(self, mask):
        """Bit n of mask lights player n's LED: 0b0101 lights 0 and 2."""
        with self._in_use(), self._write_lock:
            self._write_leds(mask)

    def close(self):
        """Turn the LEDs off and release the device. Safe from any thread."""
        with self._calls:
            if self._closed:
                return
            self._closed = True  # from now on, other calls raise OSError
            _SetEvent(self._stop)
            self._calls.wait_for(lambda: not self._active)
        try:
            self._write_leds(0)
        except OSError:
            pass  # already unplugged
        if self._pending:
            # The driver must let go of the input buffer before it is freed.
            _CancelIoEx(self._handle, ctypes.byref(self._reader))
            _GetResult(self._handle, ctypes.byref(self._reader),
                       ctypes.byref(_DWORD()), True)
        for handle in (self._stop, self._reader.hEvent, self._writer.hEvent,
                       self._handle):
            _CloseHandle(handle)

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()

    @contextlib.contextmanager
    def _in_use(self):
        """Keep close() from releasing the device during a call."""
        with self._calls:
            if self._closed:
                raise OSError('Buzz! set is closed')
            self._active += 1
        try:
            yield
        finally:
            with self._calls:
                self._active -= 1
                self._calls.notify_all()

    def _take_report(self):
        """Return one input report if there is one, else None, without waiting.

        A read is then left pending, so no report is ever lost. Call with
        _read_lock held.
        """
        while True:
            if not self._pending:
                # ReadFile resets the event before it starts.
                if (not _ReadFile(self._handle, self._buffer, _INPUT_LENGTH,
                                  None, ctypes.byref(self._reader))
                        and ctypes.get_last_error() != _ERROR_IO_PENDING):
                    raise _error()
                self._pending = True
            count = _DWORD()
            if _GetResult(self._handle, ctypes.byref(self._reader),
                          ctypes.byref(count), False):
                self._pending = False
                if count.value < _INPUT_LENGTH:
                    raise OSError('Buzz! sent a short input report')
                return self._buffer.raw
            error = ctypes.get_last_error()
            if error == _ERROR_IO_INCOMPLETE:
                return None
            self._pending = False
            # Windows cancels a read when the thread that started it exits; then
            # just start another.
            if error != _ERROR_OPERATION_ABORTED:
                raise ctypes.WinError(error)

    def _write_leds(self, mask):
        """Call with _write_lock held, or when no other thread can be."""
        leds = (0xFF if mask >> p & 1 else 0 for p in range(PLAYERS))
        report = bytes([0, 0, *leds, 0, 0])  # report ID 0 + 7 bytes
        _ResetEvent(self._writer.hEvent)
        written = _DWORD()
        if (not _WriteFile(self._handle, report, len(report), None,
                           ctypes.byref(self._writer))
                and ctypes.get_last_error() != _ERROR_IO_PENDING):
            raise _error()
        if not _GetResult(self._handle, ctypes.byref(self._writer),
                          ctypes.byref(written), True):
            raise _error()

    def _update(self, report):
        """Turn a raw report into the Events since the previous one."""
        self.last_report = report
        # Bytes 3-5 are a little-endian 20-bit mask; the rest is unused.
        state = int.from_bytes(report[3:6], 'little') & 0xFFFFF
        changed, self.state = state ^ self.state, state
        now = time.perf_counter()
        return [Event(bit // BUTTONS, bit % BUTTONS, bool(state >> bit & 1),
                      now)
                for bit in range(PLAYERS * BUTTONS) if changed >> bit & 1]
