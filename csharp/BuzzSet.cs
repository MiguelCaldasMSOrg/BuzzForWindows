// BuzzSet.cs - PlayStation Buzz! controllers on Windows.
//
// Talks to Windows' own HID driver through P/Invoke, so no driver, SDK or
// NuGet package is needed: copy this file into your project. It compiles for
// .NET Framework, .NET Standard 2.0 (Unity) and modern .NET.
//
// SPDX-License-Identifier: Unlicense
using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
using System.Threading;
using Microsoft.Win32.SafeHandles;

namespace BuzzControllers
{
    /// <summary>A buzzer's buttons, in the order the hardware reports them.</summary>
    public enum BuzzButton
    {
        /// <summary>The big red button.</summary>
        Red,
        /// <summary>The yellow answer button.</summary>
        Yellow,
        /// <summary>The green answer button.</summary>
        Green,
        /// <summary>The orange answer button.</summary>
        Orange,
        /// <summary>The blue answer button.</summary>
        Blue
    }

    /// <summary>One button going down or up.</summary>
    public readonly struct BuzzEvent
    {
        /// <summary>Creates an event, e.g. to simulate a button press in a test.</summary>
        public BuzzEvent(int player, BuzzButton button, bool pressed, long timestamp)
        {
            Player = player;
            Button = button;
            Pressed = pressed;
            Timestamp = timestamp;
        }

        /// <summary>Buzzer number, 0-3.</summary>
        public int Player { get; }
        /// <summary>The button that changed.</summary>
        public BuzzButton Button { get; }
        /// <summary>True when pressed, false when released.</summary>
        public bool Pressed { get; }
        /// <summary>
        /// When the report was read, as Stopwatch.GetTimestamp(). Events from one
        /// report share it: they can't be put in order.
        /// </summary>
        public long Timestamp { get; }

        /// <summary>For logging, e.g. "player 1 Red down".</summary>
        public override string ToString() =>
            $"player {Player + 1} {Button} {(Pressed ? "down" : "up")}";
    }

    /// <summary>
    /// One set of four buzzers. Dispose it to turn the LEDs off and release the
    /// device.
    /// </summary>
    /// <remarks>
    /// Thread-safe: any member may be used from any thread, and LEDs can be set
    /// while another thread waits in Read. If several threads read, each change
    /// goes to only one of them. Dispose makes a waiting Read throw
    /// ObjectDisposedException.
    /// </remarks>
    public sealed class BuzzSet : IDisposable
    {
        /// <summary>Buzzers in a set.</summary>
        public const int Players = 4;
        /// <summary>Buttons on each buzzer.</summary>
        public const int Buttons = 5;
        private const int InputLength = 6;  // report ID, X, Y, three button bytes
        private const int OutputLength = 8; // report ID, 0, four LEDs, 0, 0

        private readonly SafeFileHandle _handle;
        // Events and unmanaged memory for one overlapped read and one write.
        private readonly IntPtr _readEvent, _writeEvent, _reader, _writer, _input, _output;
        private readonly IntPtr _disposeEvent; // set by Dispose to wake waiting reads
        private readonly IntPtr[] _readSignals;
        private readonly object _readLock = new object();  // guards _reader, _input, _pending, _state
        private readonly object _writeLock = new object(); // guards _writer and _output
        private readonly object _callLock = new object();  // guards _calls and _disposed
        private int _calls;          // calls using the device, which Dispose waits for
        private bool _disposed;
        private bool _pending;       // a ReadFile is still in progress
        private volatile int _state; // also read without a lock, by State

        private BuzzSet(SafeFileHandle handle)
        {
            _handle = handle;
            _readEvent = CreateEventW(IntPtr.Zero, true, false, IntPtr.Zero);
            _writeEvent = CreateEventW(IntPtr.Zero, true, false, IntPtr.Zero);
            _disposeEvent = CreateEventW(IntPtr.Zero, true, false, IntPtr.Zero);
            _readSignals = new[] { _disposeEvent, _readEvent };
            // Unmanaged memory never moves while an overlapped transfer is running.
            _reader = Marshal.AllocHGlobal(Marshal.SizeOf<Overlapped>());
            _writer = Marshal.AllocHGlobal(Marshal.SizeOf<Overlapped>());
            _input = Marshal.AllocHGlobal(InputLength);
            _output = Marshal.AllocHGlobal(OutputLength);
            HidD_SetNumInputBuffers(_handle, 64); // queue presses while busy
            try
            {
                if (_readEvent == IntPtr.Zero || _writeEvent == IntPtr.Zero || _disposeEvent == IntPtr.Zero)
                    throw new IOException("Buzz!: cannot create events");
                SetLeds(0);
            }
            catch
            {
                Dispose();
                throw;
            }
        }

        /// <summary>Mask of held buttons: bit (player * 5 + button).</summary>
        public int State => _state;

        /// <summary>Opens the index-th connected set (0 = first) with its LEDs off.</summary>
        /// <exception cref="IOException">No such set, or it cannot be opened.</exception>
        public static BuzzSet Open(int index = 0)
        {
            var paths = Find();
            if (index >= paths.Count)
                throw new IOException("No Buzz! controllers found");
            // GENERIC_READ | GENERIC_WRITE, shared, OPEN_EXISTING, FILE_FLAG_OVERLAPPED.
            var handle = CreateFileW(paths[index], 0xC0000000, 3, IntPtr.Zero, 3, 0x40000000, IntPtr.Zero);
            if (handle.IsInvalid)
                throw Error();
            return new BuzzSet(handle);
        }

        /// <summary>Device paths of the connected Buzz! sets.</summary>
        public static IReadOnlyList<string> Find()
        {
            HidD_GetHidGuid(out Guid guid);
            char[] buffer;
            int result;
            do // the list can grow between sizing and reading it
            {
                if (CM_Get_Device_Interface_List_SizeW(out int length, ref guid, IntPtr.Zero, 0) != 0)
                    throw new IOException("Cannot list HID devices");
                buffer = new char[length];
                result = CM_Get_Device_Interface_ListW(ref guid, IntPtr.Zero, buffer, length, 0);
            }
            while (result == 26); // CR_BUFFER_SMALL
            if (result != 0)
                throw new IOException("Cannot list HID devices");

            var found = new List<string>();
            foreach (var path in new string(buffer).Split(new[] { '\0' }, StringSplitOptions.RemoveEmptyEntries))
            {
                // Zero access is enough to read the IDs, and works for any HID device.
                using (var handle = CreateFileW(path, 0, 3, IntPtr.Zero, 3, 0, IntPtr.Zero))
                {
                    var a = new Attributes { Size = Marshal.SizeOf<Attributes>() };
                    // Sony, with either of the Buzz! product IDs.
                    if (!handle.IsInvalid && HidD_GetAttributes(handle, ref a)
                        && a.VendorId == 0x054C && (a.ProductId == 0x0002 || a.ProductId == 0x1000))
                        found.Add(path);
                }
            }
            return found;
        }

        /// <summary>Whether a button was held at the last read.</summary>
        public bool IsPressed(int player, BuzzButton button) =>
            (State >> (player * Buttons + (int)button) & 1) != 0;

        /// <summary>
        /// Waits for buttons to change and returns what changed, or an empty list
        /// on timeout.
        /// </summary>
        /// <param name="timeoutMs">
        /// Timeout.Infinite (-1) waits forever; 0 only polls, e.g. once per frame.
        /// </param>
        /// <exception cref="ArgumentOutOfRangeException">timeoutMs is below -1.</exception>
        /// <exception cref="IOException">The set failed or was unplugged.</exception>
        /// <exception cref="ObjectDisposedException">The set was disposed.</exception>
        public IReadOnlyList<BuzzEvent> Read(int timeoutMs = Timeout.Infinite)
        {
            if (timeoutMs < Timeout.Infinite)
                throw new ArgumentOutOfRangeException(nameof(timeoutMs));
            Enter();
            try
            {
                long start = Stopwatch.GetTimestamp(); // no allocation when polling
                while (true)
                {
                    lock (_readLock)
                        while (TryReadReport())
                        {
                            var events = Update();
                            if (events.Count > 0)
                                return events;
                        }
                    // Wait without the lock, so other threads can use the set.
                    int wait = Timeout.Infinite;
                    if (timeoutMs >= 0)
                    {
                        long elapsed = (Stopwatch.GetTimestamp() - start) * 1000 / Stopwatch.Frequency;
                        wait = (int)Math.Max(0, timeoutMs - elapsed);
                    }
                    switch (WaitForMultipleObjects(2, _readSignals, false, unchecked((uint)wait)))
                    {
                        case 0: // Dispose was called
                            throw new ObjectDisposedException(nameof(BuzzSet));
                        case 258: // WAIT_TIMEOUT
                            return Array.Empty<BuzzEvent>();
                        case 0xFFFFFFFF: // WAIT_FAILED
                            throw Error();
                    }
                }
            }
            finally
            {
                Leave();
            }
        }

        /// <summary>
        /// Discards queued changes, e.g. presses made before a new question was
        /// shown. State is still brought up to date.
        /// </summary>
        public void Flush()
        {
            Enter();
            try
            {
                lock (_readLock)
                    while (TryReadReport())
                        Update();
            }
            finally
            {
                Leave();
            }
        }

        /// <summary>Sets all four LEDs: bit n of mask lights player n's LED.</summary>
        /// <exception cref="IOException">The set failed or was unplugged.</exception>
        /// <exception cref="ObjectDisposedException">The set was disposed.</exception>
        public void SetLeds(int mask)
        {
            Enter();
            try
            {
                lock (_writeLock)
                    WriteLeds(mask);
            }
            finally
            {
                Leave();
            }
        }

        /// <summary>
        /// Turns the LEDs off and releases the set. Safe from any thread; waiting
        /// reads are woken first.
        /// </summary>
        public void Dispose()
        {
            lock (_callLock)
            {
                if (_disposed)
                    return;
                _disposed = true; // from now on, Enter throws
                SetEvent(_disposeEvent);
                while (_calls > 0)
                    Monitor.Wait(_callLock);
            }
            // No other thread is using the device any more.
            try { WriteLeds(0); }
            catch (IOException) { } // already unplugged
            if (_pending)
            {
                // The driver must let go of the input buffer before it is freed.
                CancelIoEx(_handle, _reader);
                GetOverlappedResult(_handle, _reader, out _, true);
            }
            _handle.Dispose();
            CloseHandle(_disposeEvent);
            CloseHandle(_readEvent);
            CloseHandle(_writeEvent);
            Marshal.FreeHGlobal(_reader);
            Marshal.FreeHGlobal(_writer);
            Marshal.FreeHGlobal(_input);
            Marshal.FreeHGlobal(_output);
        }

        // Calls that use the device run between Enter and Leave, so Dispose never
        // frees anything while they do.
        private void Enter()
        {
            lock (_callLock)
            {
                if (_disposed)
                    throw new ObjectDisposedException(nameof(BuzzSet));
                _calls++;
            }
        }

        private void Leave()
        {
            lock (_callLock)
                if (--_calls == 0)
                    Monitor.PulseAll(_callLock);
        }

        // Takes one report if there is one, without waiting: true when _input
        // holds it. Otherwise a read is left pending, so no report is ever lost.
        // Call under _readLock.
        private bool TryReadReport()
        {
            while (true)
            {
                if (!_pending)
                {
                    Prepare(_reader, _readEvent);
                    if (!ReadFile(_handle, _input, InputLength, IntPtr.Zero, _reader) && Marshal.GetLastWin32Error() != 997)
                        throw Error(); // 997 = ERROR_IO_PENDING
                    _pending = true;
                }
                if (GetOverlappedResult(_handle, _reader, out int count, false))
                {
                    _pending = false;
                    if (count < InputLength)
                        throw new IOException("Buzz!: short input report");
                    return true;
                }
                int error = Marshal.GetLastWin32Error();
                if (error == 996) // ERROR_IO_INCOMPLETE: nothing yet
                    return false;
                _pending = false;
                // 995 = ERROR_OPERATION_ABORTED: Windows cancels a read when the
                // thread that started it exits, so just start another.
                if (error != 995)
                    throw Error();
            }
        }

        // Turns the differences between State and the new report into events.
        private List<BuzzEvent> Update()
        {
            // Bytes 3-5 are a little-endian 20-bit mask; the rest of byte 5 is unused.
            int state = Marshal.ReadByte(_input, 3) | Marshal.ReadByte(_input, 4) << 8
                | (Marshal.ReadByte(_input, 5) & 0x0F) << 16;
            int changed = state ^ _state;
            _state = state;
            long now = Stopwatch.GetTimestamp();
            var events = new List<BuzzEvent>();
            for (int bit = 0; bit < Players * Buttons; bit++)
                if ((changed >> bit & 1) != 0)
                    events.Add(new BuzzEvent(bit / Buttons, (BuzzButton)(bit % Buttons), (state >> bit & 1) != 0, now));
            return events;
        }

        // Call under _writeLock, or when no other thread can be using the set.
        private void WriteLeds(int mask)
        {
            // Report ID 0, then seven data bytes: 0, one per LED, 0, 0.
            var report = new byte[OutputLength];
            for (int player = 0; player < Players; player++)
                report[2 + player] = (mask >> player & 1) != 0 ? (byte)0xFF : (byte)0;
            Marshal.Copy(report, 0, _output, OutputLength);
            Prepare(_writer, _writeEvent);
            if (!WriteFile(_handle, _output, OutputLength, IntPtr.Zero, _writer) && Marshal.GetLastWin32Error() != 997)
                throw Error();
            if (!GetOverlappedResult(_handle, _writer, out _, true))
                throw Error();
        }

        // Clears the event and OVERLAPPED structure before a new transfer.
        private static void Prepare(IntPtr overlapped, IntPtr signal)
        {
            ResetEvent(signal);
            Marshal.StructureToPtr(new Overlapped { Event = signal }, overlapped, false);
        }

        private static IOException Error() =>
            new IOException("Buzz!: " + new Win32Exception(Marshal.GetLastWin32Error()).Message);

        // Win32 OVERLAPPED and HIDD_ATTRIBUTES, then the functions used above. The
        // DLLs load only from System32, never from the program's own folder.
        [StructLayout(LayoutKind.Sequential)]
        private struct Overlapped
        {
            public IntPtr Internal, InternalHigh;
            public int Offset, OffsetHigh;
            public IntPtr Event;
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct Attributes
        {
            public int Size;
            public ushort VendorId, ProductId, VersionNumber;
        }

        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
        private static extern SafeFileHandle CreateFileW(string name, uint access, int share, IntPtr security, int disposition, int flags, IntPtr template);
        [DllImport("kernel32.dll"), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
        private static extern IntPtr CreateEventW(IntPtr security, bool manualReset, bool initialState, IntPtr name);
        [DllImport("kernel32.dll"), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
        private static extern bool ResetEvent(IntPtr handle);
        [DllImport("kernel32.dll"), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
        private static extern bool CloseHandle(IntPtr handle);
        [DllImport("kernel32.dll", SetLastError = true), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
        private static extern bool ReadFile(SafeFileHandle file, IntPtr buffer, int length, IntPtr read, IntPtr overlapped);
        [DllImport("kernel32.dll", SetLastError = true), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
        private static extern bool WriteFile(SafeFileHandle file, IntPtr buffer, int length, IntPtr written, IntPtr overlapped);
        [DllImport("kernel32.dll", SetLastError = true), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
        private static extern uint WaitForMultipleObjects(int count, IntPtr[] handles, bool waitAll, uint milliseconds);
        [DllImport("kernel32.dll"), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
        private static extern bool SetEvent(IntPtr handle);
        [DllImport("kernel32.dll", SetLastError = true), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
        private static extern bool GetOverlappedResult(SafeFileHandle file, IntPtr overlapped, out int transferred, bool wait);
        [DllImport("kernel32.dll"), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
        private static extern bool CancelIoEx(SafeFileHandle file, IntPtr overlapped);
        [DllImport("hid.dll"), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
        private static extern void HidD_GetHidGuid(out Guid guid);
        [DllImport("hid.dll"), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
        [return: MarshalAs(UnmanagedType.U1)]
        private static extern bool HidD_GetAttributes(SafeFileHandle device, ref Attributes attributes);
        [DllImport("hid.dll"), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
        [return: MarshalAs(UnmanagedType.U1)]
        private static extern bool HidD_SetNumInputBuffers(SafeFileHandle device, int count);
        [DllImport("cfgmgr32.dll", CharSet = CharSet.Unicode), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
        private static extern int CM_Get_Device_Interface_List_SizeW(out int length, ref Guid guid, IntPtr deviceId, int flags);
        [DllImport("cfgmgr32.dll", CharSet = CharSet.Unicode), DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
        private static extern int CM_Get_Device_Interface_ListW(ref Guid guid, IntPtr deviceId, [Out] char[] buffer, int length, int flags);
    }
}
