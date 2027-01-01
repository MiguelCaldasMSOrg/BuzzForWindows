/* buzz.c - implementation of buzz.h with plain Win32 HID calls.

   Sets are found with cfgmgr32, opened for overlapped (asynchronous) I/O,
   read with ReadFile (button reports) and lit with WriteFile (LED reports).

   SPDX-License-Identifier: Unlicense */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cfgmgr32.h>
#include <hidsdi.h>
#include <stdlib.h>
#include <wchar.h>
#include "buzz.h"

#ifdef _MSC_VER
#pragma comment(lib, "cfgmgr32.lib")
#pragma comment(lib, "hid.lib")
#endif

#define INPUT_LENGTH 6  /* report ID, X, Y, three button bytes */
#define OUTPUT_LENGTH 8 /* report ID, 0, four LEDs, 0, 0 */

struct buzz {
    HANDLE handle;
    HANDLE cancelled;          /* set by buzz_cancel to stop reads */
    OVERLAPPED reader, writer; /* separate, so reads and writes don't clash */
    BYTE input[INPUT_LENGTH];  /* filled by the pending read */
    int pending;               /* a ReadFile is still in progress */
    uint32_t state;            /* mask of held buttons last reported */
    SRWLOCK open_lock;         /* held shared by calls that use the set, so
                                  buzz_close can wait until none is running */
    SRWLOCK read_lock;         /* guards reader, input, pending and state */
    SRWLOCK write_lock;        /* guards writer */
};

/* Whether this HID device path belongs to a Buzz! set. */
static int is_buzz(const wchar_t *path)
{
    /* Zero access is enough to read the IDs, and works for any HID device. */
    HANDLE handle = CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                NULL, OPEN_EXISTING, 0, NULL);
    HIDD_ATTRIBUTES a = {0};
    int match;

    if (handle == INVALID_HANDLE_VALUE)
        return 0;
    a.Size = sizeof a;
    match = HidD_GetAttributes(handle, &a) &&
            a.VendorID == 0x054C && /* Sony */
            (a.ProductID == 0x0002 || a.ProductID == 0x1000);
    CloseHandle(handle);
    return match;
}

/* Opens the index-th Buzz! set, or returns INVALID_HANDLE_VALUE. */
static HANDLE open_handle(int index)
{
    HANDLE handle = INVALID_HANDLE_VALUE;
    GUID guid;
    ULONG length;
    CONFIGRET result;
    wchar_t *list = NULL, *path;

    /* The paths of all present HID devices, as a double-null-terminated list
       of strings. It can grow between sizing and reading it, so retry. */
    HidD_GetHidGuid(&guid);
    do {
        free(list);
        list = NULL;
        if (CM_Get_Device_Interface_List_SizeW(&length, &guid, NULL,
                CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS ||
            !(list = malloc(length * sizeof *list)))
            return handle;
        result = CM_Get_Device_Interface_ListW(&guid, NULL, list, length,
                     CM_GET_DEVICE_INTERFACE_LIST_PRESENT);
    } while (result == CR_BUFFER_SMALL);
    if (result == CR_SUCCESS) {
        for (path = list; *path; path += wcslen(path) + 1) {
            if (is_buzz(path) && index-- == 0) {
                handle = CreateFileW(path, GENERIC_READ | GENERIC_WRITE,
                                     FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                     OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
                break;
            }
        }
    }
    free(list);
    return handle;
}

buzz *buzz_open(int index)
{
    buzz *dev = calloc(1, sizeof *dev); /* zeroed SRW locks are ready */

    if (!dev)
        return NULL;
    dev->handle = open_handle(index);
    if (dev->handle == INVALID_HANDLE_VALUE) {
        free(dev);
        return NULL;
    }
    dev->cancelled = CreateEventW(NULL, TRUE, FALSE, NULL);
    dev->reader.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    dev->writer.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    /* Queue presses while the program is busy (the default is 32). */
    (void)HidD_SetNumInputBuffers(dev->handle, 64);
    if (!dev->cancelled || !dev->reader.hEvent || !dev->writer.hEvent ||
        buzz_set_leds(dev, 0) != 0) {
        buzz_close(dev);
        return NULL;
    }
    return dev;
}

/* Takes one input report if there is one, without waiting: returns 1 if
   dev->input holds it, 0 if none has arrived yet, or -1 on error. A read is
   left pending, so no report is ever lost. Call with read_lock held. */
static int read_report(buzz *dev)
{
    DWORD count;

    for (;;) {
        if (!dev->pending) {
            /* ReadFile resets the event before it starts. */
            if (!ReadFile(dev->handle, dev->input, INPUT_LENGTH, NULL,
                          &dev->reader) && GetLastError() != ERROR_IO_PENDING)
                return -1;
            dev->pending = 1;
        }
        if (GetOverlappedResult(dev->handle, &dev->reader, &count, FALSE)) {
            dev->pending = 0;
            return count < INPUT_LENGTH ? -1 : 1;
        }
        if (GetLastError() == ERROR_IO_INCOMPLETE)
            return 0;
        dev->pending = 0;
        /* Windows cancels a read when the thread that started it exits;
           then just start another. */
        if (GetLastError() != ERROR_OPERATION_ABORTED)
            return -1;
    }
}

/* Bytes 3-5 are a little-endian mask, 5 buttons x 4 players = 20 bits;
   the top four bits of byte 5 are unused. */
static uint32_t decode(const BYTE *report)
{
    return (report[3] | report[4] << 8 | report[5] << 16) & 0xFFFFF;
}

int buzz_read(buzz *dev, uint32_t *state, int timeout_ms)
{
    ULONGLONG start = GetTickCount64();
    HANDLE events[2];
    int result = -1;

    AcquireSRWLockShared(&dev->open_lock);
    events[0] = dev->cancelled;
    events[1] = dev->reader.hEvent;
    while (WaitForSingleObject(dev->cancelled, 0) == WAIT_TIMEOUT) {
        DWORD wait = INFINITE, waited;
        int report;

        /* Take queued reports until one changes a button. */
        AcquireSRWLockExclusive(&dev->read_lock);
        while ((report = read_report(dev)) == 1) {
            uint32_t decoded = decode(dev->input);

            if (decoded != dev->state) {
                *state = dev->state = decoded;
                break;
            }
        }
        ReleaseSRWLockExclusive(&dev->read_lock);
        if (report != 0) {
            result = report;
            break;
        }

        /* Wait without read_lock, so other threads can use the set. */
        if (timeout_ms >= 0) { /* only for the time that is left */
            ULONGLONG elapsed = GetTickCount64() - start;
            wait = elapsed < (ULONGLONG)timeout_ms
                       ? (DWORD)((ULONGLONG)timeout_ms - elapsed) : 0;
        }
        waited = WaitForMultipleObjects(2, events, FALSE, wait);
        if (waited == WAIT_TIMEOUT) {
            result = 0;
            break;
        }
        if (waited == WAIT_FAILED)
            break;
    }
    ReleaseSRWLockShared(&dev->open_lock);
    return result;
}

uint32_t buzz_flush(buzz *dev)
{
    uint32_t held;

    AcquireSRWLockShared(&dev->open_lock);
    AcquireSRWLockExclusive(&dev->read_lock);
    while (read_report(dev) == 1)
        dev->state = decode(dev->input);
    held = dev->state;
    ReleaseSRWLockExclusive(&dev->read_lock);
    ReleaseSRWLockShared(&dev->open_lock);
    return held;
}

/* Call with write_lock held, or when no other thread can be using dev. */
static int write_leds(buzz *dev, unsigned mask)
{
    BYTE report[OUTPUT_LENGTH] = {0};
    DWORD written;
    int player;

    /* Report ID 0, then seven data bytes: 0, one per LED, 0, 0. */
    for (player = 0; player < BUZZ_PLAYERS; player++)
        report[2 + player] = (mask >> player & 1) ? 0xFF : 0x00;
    ResetEvent(dev->writer.hEvent);
    if (!WriteFile(dev->handle, report, OUTPUT_LENGTH, NULL, &dev->writer) &&
        GetLastError() != ERROR_IO_PENDING)
        return -1;
    return GetOverlappedResult(dev->handle, &dev->writer, &written, TRUE)
               ? 0 : -1;
}

int buzz_set_leds(buzz *dev, unsigned mask)
{
    int result;

    AcquireSRWLockShared(&dev->open_lock);
    AcquireSRWLockExclusive(&dev->write_lock);
    result = write_leds(dev, mask);
    ReleaseSRWLockExclusive(&dev->write_lock);
    ReleaseSRWLockShared(&dev->open_lock);
    return result;
}

void buzz_cancel(buzz *dev)
{
    SetEvent(dev->cancelled);
}

void buzz_close(buzz *dev)
{
    DWORD count;

    if (!dev)
        return;
    buzz_cancel(dev);                         /* wake waiting reads, then */
    AcquireSRWLockExclusive(&dev->open_lock); /* wait for calls to finish */
    write_leds(dev, 0);
    if (dev->pending) { /* the driver must let go of dev->input first */
        CancelIoEx(dev->handle, &dev->reader);
        GetOverlappedResult(dev->handle, &dev->reader, &count, TRUE);
    }
    ReleaseSRWLockExclusive(&dev->open_lock);
    CloseHandle(dev->cancelled);
    CloseHandle(dev->reader.hEvent);
    CloseHandle(dev->writer.hEvent);
    CloseHandle(dev->handle);
    free(dev);
}
