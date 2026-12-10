/* Driverless static-library regression. Build from the repository root with
 * x86_64-w64-mingw32-gcc -DWINDIVERT_STATIC -Iinclude test/static_event.c -o static_event.exe -ladvapi32
 * Run static_event.exe on Windows.
 */
#ifndef WINDIVERT_STATIC
#error This test requires WINDIVERT_STATIC
#endif
#define UNICODE
#include <winsock2.h>
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

static void Fail(const char *expr, int line, DWORD error)
{
    fprintf(stderr, "line %d: %s (Win32 error %lu)\n", line, expr, error);
    exit(EXIT_FAILURE);
}

#define CHECK(expr) ((expr) ? (void)0 : Fail(#expr, __LINE__, GetLastError()))

static BOOL fail_alloc, fail_store;
static HANDLE rejected_event, io_events[2];
static unsigned int io_calls;

static DWORD WINAPI TestFlsAlloc(PFLS_CALLBACK_FUNCTION callback)
{
    if (fail_alloc)
    {
        SetLastError(ERROR_ACCESS_DENIED);
        return FLS_OUT_OF_INDEXES;
    }
    return FlsAlloc(callback);
}

static BOOL WINAPI TestFlsSetValue(DWORD slot, PVOID value)
{
    if (fail_store)
    {
        rejected_event = (HANDLE)value;
        CHECK(SetEvent(rejected_event));
        SetLastError(ERROR_WRITE_FAULT);
        return FALSE;
    }
    return FlsSetValue(slot, value);
}

static BOOL WINAPI TestCloseHandle(HANDLE handle)
{
    BOOL closed = CloseHandle(handle);
    if (closed && fail_store && handle == rejected_event)
    {
        /* Successful cleanup is allowed to change the thread's last error. */
        SetLastError(ERROR_SUCCESS);
    }
    return closed;
}

static BOOL TestDeviceIoControl(DWORD *bytes, OVERLAPPED *overlapped)
{
    CHECK(io_calls < 2 && overlapped != NULL);
    io_events[io_calls++] = overlapped->hEvent;
    *bytes = 0;
    return TRUE;
}

#define FlsAlloc TestFlsAlloc
#define FlsSetValue TestFlsSetValue
#define CloseHandle TestCloseHandle
#define DeviceIoControl(h, code, in, insz, out, outsz, bytes, ov) \
    TestDeviceIoControl(bytes, ov)
#include "../dll/windivert.c"
#undef DeviceIoControl
#undef CloseHandle
#undef FlsSetValue
#undef FlsAlloc

static void CheckClosed(HANDLE event)
{
    DWORD flags;
    CHECK(event != NULL);
    CHECK(!GetHandleInformation(event, &flags));
    CHECK(GetLastError() == ERROR_INVALID_HANDLE);
}

static DWORD WINAPI RunIo(LPVOID param)
{
    DWORD before, after;
    HANDLE duplicate;
    char packet[1] = {0};
    WINDIVERT_ADDRESS addr = {0};
    (void)param;

    fail_alloc = TRUE;
    CHECK(GetProcessHandleCount(GetCurrentProcess(), &before));
    CHECK(!WinDivertRecv(NULL, packet, sizeof(packet), NULL, &addr));
    CHECK(GetLastError() == ERROR_ACCESS_DENIED);
    CHECK(GetProcessHandleCount(GetCurrentProcess(), &after));
    CHECK(after == before && io_calls == 0);
    fail_alloc = FALSE;

    fail_store = TRUE;
    CHECK(!WinDivertRecv(NULL, packet, sizeof(packet), NULL, &addr));
    CHECK(GetLastError() == ERROR_WRITE_FAULT);
    CheckClosed(rejected_event);
    CHECK(io_calls == 0);
    fail_store = FALSE;

    CHECK(WinDivertRecv(NULL, packet, sizeof(packet), NULL, &addr));
    CHECK(io_calls == 1);
    CHECK(DuplicateHandle(GetCurrentProcess(), io_events[0], GetCurrentProcess(),
        &duplicate, 0, FALSE, DUPLICATE_SAME_ACCESS));
    CHECK(WinDivertSend(NULL, packet, sizeof(packet), NULL, &addr));
    CHECK(io_calls == 2 && io_events[0] == io_events[1]);
    CHECK(SetEvent(io_events[1]));
    CHECK(WaitForSingleObject(duplicate, 0) == WAIT_OBJECT_0);
    CHECK(CloseHandle(duplicate));
    return 0;
}

int main(void)
{
    HANDLE thread = CreateThread(NULL, 0, RunIo, NULL, 0, NULL);
    CHECK(thread != NULL);
    CHECK(WaitForSingleObject(thread, 30000) == WAIT_OBJECT_0);
    CheckClosed(io_events[0]);
    CHECK(CloseHandle(thread));
    puts("PASS: FLS errors preserved, failed calls leaked no Event, "
         "Recv and Send reused a live Event, thread exit closed it");
    return 0;
}
