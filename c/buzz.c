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
    OVERLAPPED reader, writer; /* separate, so reads and writes don't clash */
    BYTE input[INPUT_LENGTH];  /* filled by the pending read */
    int pending;               /* a ReadFile is still in progress */
    uint32_t state;            /* mask of held buttons last reported */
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
    wchar_t *list, *path;

    /* The paths of all present HID devices, as a double-null-terminated
       list of strings. */
    HidD_GetHidGuid(&guid);
    if (CM_Get_Device_Interface_List_SizeW(&length, &guid, NULL,
            CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS)
        return handle;
    list = malloc(length * sizeof *list);
    if (!list)
        return handle;
    if (CM_Get_Device_Interface_ListW(&guid, NULL, list, length,
            CM_GET_DEVICE_INTERFACE_LIST_PRESENT) == CR_SUCCESS) {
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
    buzz *dev = calloc(1, sizeof *dev);

    if (!dev)
        return NULL;
    dev->handle = open_handle(index);
    if (dev->handle == INVALID_HANDLE_VALUE) {
        free(dev);
        return NULL;
    }
    dev->reader.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    dev->writer.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    HidD_SetNumInputBuffers(dev->handle, 64); /* queue presses while busy */
    buzz_set_leds(dev, 0);
    return dev;
}

/* Waits up to timeout_ms for the next input report. Returns 1 if dev->input
   holds a new one, 0 on timeout, -1 on error. A read that times out is left
   pending rather than cancelled, so a later report is never lost. */
static int read_report(buzz *dev, DWORD timeout_ms)
{
    DWORD count;

    if (!dev->pending) {
        ResetEvent(dev->reader.hEvent);
        if (!ReadFile(dev->handle, dev->input, INPUT_LENGTH, NULL,
                      &dev->reader) && GetLastError() != ERROR_IO_PENDING)
            return -1;
        dev->pending = 1;
    }
    if (WaitForSingleObject(dev->reader.hEvent, timeout_ms) == WAIT_TIMEOUT)
        return 0;
    dev->pending = 0;
    if (!GetOverlappedResult(dev->handle, &dev->reader, &count, FALSE) ||
        count < INPUT_LENGTH)
        return -1;
    return 1;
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

    for (;;) {
        DWORD wait = INFINITE;
        uint32_t decoded;
        int result;

        if (timeout_ms >= 0) { /* wait only for the time that is left */
            ULONGLONG elapsed = GetTickCount64() - start;
            wait = elapsed < (ULONGLONG)timeout_ms
                       ? (DWORD)(timeout_ms - elapsed) : 0;
        }
        result = read_report(dev, wait);
        if (result <= 0)
            return result;
        decoded = decode(dev->input);
        if (decoded != dev->state) { /* skip reports that change nothing */
            *state = dev->state = decoded;
            return 1;
        }
    }
}

uint32_t buzz_flush(buzz *dev)
{
    while (read_report(dev, 0) == 1)
        dev->state = decode(dev->input);
    return dev->state;
}

int buzz_set_leds(buzz *dev, unsigned mask)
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

void buzz_close(buzz *dev)
{
    DWORD count;

    if (!dev)
        return;
    buzz_set_leds(dev, 0);
    if (dev->pending) { /* the driver must let go of dev->input first */
        CancelIoEx(dev->handle, &dev->reader);
        GetOverlappedResult(dev->handle, &dev->reader, &count, TRUE);
    }
    CloseHandle(dev->reader.hEvent);
    CloseHandle(dev->writer.hEvent);
    CloseHandle(dev->handle);
    free(dev);
}
