/*
 * SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
 * SPDX-License-Identifier: MIT
 *
 * vaio-agent: a Windows service that runs one job from the VAIOJOB partition and restarts.
 * The file "state" on that partition is the whole protocol. Linux writes "new" or "collect", this
 * program writes "running" before the job and "done" after it. Any other state: do nothing.
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GUARD "vaioguard"
#define LABEL "VAIOJOB"

static char drive[4]; /* "D:\" */
static FILE *report;

static const char *path(const char *name)
{
    static char buffer[4][MAX_PATH];
    static unsigned n;
    char *b = buffer[n++ % 4];
    snprintf(b, MAX_PATH, "%s%s", drive, name);
    return b;
}

/* Only a file on the disk survives a blue screen. */
static void flush_disk(void)
{
    const char volume[] = {'\\', '\\', '.', '\\', drive[0], ':', 0};
    HANDLE h = CreateFileA(volume, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, OPEN_EXISTING, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        FlushFileBuffers(h);
        CloseHandle(h);
    }
}

static BOOL write_text(const char *name, const char *text)
{
    DWORD done = 0;
    HANDLE h = CreateFileA(path(name), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                           FILE_FLAG_WRITE_THROUGH, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return FALSE;
    const BOOL ok = WriteFile(h, text, (DWORD)strlen(text), &done, NULL) && done == strlen(text) &&
                    FlushFileBuffers(h);
    CloseHandle(h);
    flush_disk();
    return ok;
}

static void read_word(const char *name, char *word, int size)
{
    FILE *f = fopen(path(name), "r");
    word[0] = 0;
    if (!f)
        return;
    if (!fgets(word, size, f))
        word[0] = 0;
    word[strcspn(word, " \r\n")] = 0;
    fclose(f);
}

static void say(const char *what, DWORD number)
{
    if (!report)
        return;
    fprintf(report, "%s %lu\n", what, (unsigned long)number);
    fflush(report);
    flush_disk();
}

static BOOL find_drive(void)
{
    /* the disk may appear after the service starts */
    for (int wait = 0; wait < 60; wait++, Sleep(1000))
        for (char c = 'C'; c <= 'Z'; c++) {
            char label[MAX_PATH] = "";
            snprintf(drive, sizeof(drive), "%c:\\", c);
            if (GetDriveTypeA(drive) == DRIVE_FIXED &&
                GetVolumeInformationA(drive, label, sizeof(label), NULL, NULL, NULL, NULL, 0) &&
                !strcmp(label, LABEL))
                return TRUE;
        }
    return FALSE;
}

/* The driver restarts the machine by a blue screen after SECONDS, whatever Windows does by then. It
 * can't be called off: a job always ends in a restart. */
static DWORD start_guard(DWORD seconds)
{
    HKEY key;
    DWORD error = (DWORD)RegOpenKeyExA(
        HKEY_LOCAL_MACHINE, "SYSTEM\\CurrentControlSet\\Services\\" GUARD, 0, KEY_SET_VALUE, &key);
    if (error)
        return error;
    error = (DWORD)RegSetValueExA(key, "Seconds", 0, REG_DWORD, (const BYTE *)&seconds,
                                  sizeof(seconds));
    RegCloseKey(key);
    if (error)
        return error;
    SC_HANDLE manager = OpenSCManagerA(NULL, NULL, SC_MANAGER_CONNECT);
    SC_HANDLE service = manager ? OpenServiceA(manager, GUARD, SERVICE_START) : NULL;
    if (!service || !StartServiceA(service, 0, NULL))
        error = GetLastError();
    if (service)
        CloseServiceHandle(service);
    if (manager)
        CloseServiceHandle(manager);
    return error;
}

static void run_job(DWORD seconds)
{
    SECURITY_ATTRIBUTES inherit = {sizeof(inherit), NULL, TRUE};
    STARTUPINFOA start = {.cb = sizeof(start), .dwFlags = STARTF_USESTDHANDLES};
    PROCESS_INFORMATION process;
    char command[] = "cmd.exe /c job.cmd", number[32];
    HANDLE log = CreateFileA(path("result\\log.txt"), GENERIC_WRITE, FILE_SHARE_READ, &inherit,
                             CREATE_ALWAYS, FILE_FLAG_WRITE_THROUGH, NULL);
    HANDLE nothing = CreateFileA("NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit,
                                 OPEN_EXISTING, 0, NULL);
    HANDLE group = CreateJobObjectA(NULL, NULL);
    start.hStdInput = nothing, start.hStdOutput = start.hStdError = log;
    if (!CreateProcessA(NULL, command, NULL, NULL, TRUE, CREATE_SUSPENDED | CREATE_NO_WINDOW, NULL,
                        path("job"), &start, &process)) {
        say("could not start job.cmd, error", GetLastError());
        write_text("result\\exit", "not-started\n");
        return;
    }
    if (!AssignProcessToJobObject(group, process.hProcess))
        say("no job object, error", GetLastError());
    ResumeThread(process.hThread);
    const DWORD begin = GetTickCount();
    DWORD left = WAIT_TIMEOUT;
    while (left == WAIT_TIMEOUT && GetTickCount() - begin < seconds * 1000) {
        left = WaitForSingleObject(process.hProcess, 1000);
        FlushFileBuffers(log);
    }
    if (left == WAIT_OBJECT_0) {
        DWORD code = 0;
        GetExitCodeProcess(process.hProcess, &code);
        snprintf(number, sizeof(number), "%lu\n", (unsigned long)code);
    } else {
        snprintf(number, sizeof(number), "timeout\n");
    }
    /* what the job left running goes too */
    if (!TerminateJobObject(group, 1))
        TerminateProcess(process.hProcess, 1);
    CloseHandle(log);
    write_text("result\\exit", number);
}

/* Copies SOURCE if the crash made it, that is, if it is newer than the job. Windows creates the
 * file empty and fills it later. */
static BOOL take_dump(const char *source, const char *name, const FILETIME *since)
{
    WIN32_FILE_ATTRIBUTE_DATA a;
    char target[MAX_PATH];
    if (!GetFileAttributesExA(source, GetFileExInfoStandard, &a) ||
        CompareFileTime(&a.ftLastWriteTime, since) < 0 || !(a.nFileSizeHigh | a.nFileSizeLow))
        return FALSE;
    snprintf(target, sizeof(target), "result\\%s", name);
    if (CopyFileA(source, path(target), FALSE)) {
        say("dump copied, kilobytes",
            (DWORD)(((ULONGLONG)a.nFileSizeHigh << 32 | a.nFileSizeLow) >> 10));
        return TRUE;
    }
    if (GetLastError() != ERROR_SHARING_VIOLATION) { /* still being written: next time */
        say("dump not copied, error", GetLastError());
        DeleteFileA(path(target));
        return TRUE;
    }
    return FALSE;
}

/* Windows writes the dump out of the page file during the boot after the crash. */
static void collect(void)
{
    WIN32_FILE_ATTRIBUTE_DATA job;
    char windows[MAX_PATH], name[MAX_PATH];
    BOOL big = FALSE, small = FALSE;
    write_text("result\\exit", "crash\n");
    if (!GetFileAttributesExA(path("result\\started"), GetFileExInfoStandard, &job) ||
        !GetWindowsDirectoryA(windows, sizeof(windows)))
        return;
    for (int wait = 0; wait < 120 && !(big && small); wait += 2, Sleep(2000)) {
        WIN32_FIND_DATAA found;
        snprintf(name, sizeof(name), "%s\\MEMORY.DMP", windows);
        big = big || take_dump(name, "MEMORY.DMP", &job.ftLastWriteTime);
        snprintf(name, sizeof(name), "%s\\Minidump\\*.dmp", windows);
        HANDLE h = small ? INVALID_HANDLE_VALUE : FindFirstFileA(name, &found);
        if (h == INVALID_HANDLE_VALUE)
            continue;
        do {
            snprintf(name, sizeof(name), "%s\\Minidump\\%s", windows, found.cFileName);
            small = take_dump(name, found.cFileName, &job.ftLastWriteTime) || small;
        } while (FindNextFileA(h, &found));
        FindClose(h);
    }
    if (!big && !small)
        say("no dump after seconds", 120);
}

static void restart(void)
{
    HANDLE token;
    TOKEN_PRIVILEGES p = {.PrivilegeCount = 1};
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) {
        LookupPrivilegeValueA(NULL, SE_SHUTDOWN_NAME, &p.Privileges[0].Luid);
        p.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        AdjustTokenPrivileges(token, FALSE, &p, 0, NULL, NULL);
        CloseHandle(token);
    }
    if (!InitiateSystemShutdownA(NULL, NULL, 0, TRUE, TRUE))
        ExitWindowsEx(EWX_REBOOT | EWX_FORCE, 0);
}

static void work(void)
{
    char state[32], limit[32];
    if (!find_drive())
        return;
    read_word("state", state, sizeof(state));
    const BOOL first = !strcmp(state, "new");
    if (!first && strcmp(state, "collect"))
        return;
    read_word("job\\timeout", limit, sizeof(limit));
    DWORD seconds = (DWORD)strtoul(limit, NULL, 10);
    if (!seconds || seconds > 86400)
        seconds = 600;
    CreateDirectoryA(path("result"), NULL);
    report = fopen(path("result\\agent.txt"), "a");
    const DWORD error = start_guard(first ? seconds + 180 : 300);
    if (error)
        say("the guard driver did not start, error", error);
    if (!first) {
        collect();
    } else if (error) {
        /* without the guard a hang needs hands */
        write_text("result\\exit", "no-guard\n");
    } else if (write_text("result\\started", "") && write_text("state", "running\n")) {
        run_job(seconds);
    }
    if (report)
        fclose(report);
    report = NULL;
    write_text("state", "done\n");
    restart();
}

static SERVICE_STATUS_HANDLE status_handle;
static SERVICE_STATUS status = {SERVICE_WIN32_OWN_PROCESS, SERVICE_RUNNING, 0, 0, 0, 0, 0};

static void WINAPI control(DWORD code)
{
    (void)code;
    SetServiceStatus(status_handle, &status);
}

static void WINAPI service_main(DWORD argc, char **argv)
{
    (void)argc, (void)argv;
    status_handle = RegisterServiceCtrlHandlerA("vaioagent", control);
    SetServiceStatus(status_handle, &status);
    work();
    status.dwCurrentState = SERVICE_STOPPED;
    SetServiceStatus(status_handle, &status);
}

int main(void)
{
    char name[] = "vaioagent";
    const SERVICE_TABLE_ENTRYA table[] = {{name, service_main}, {NULL, NULL}};
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    return StartServiceCtrlDispatcherA(table) ? 0 : 1;
}
