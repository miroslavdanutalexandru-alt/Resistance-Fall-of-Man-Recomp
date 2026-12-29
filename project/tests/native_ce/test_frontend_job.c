/* Benign x64 console fixture: spawn a sibling with inherited streams, then exit first. */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv)
{
    if (argc == 2) {
        Sleep(500);
        fprintf(stderr, "fixture child\n");
        return atoi(argv[1]);
    }
    Sleep(300);
    STARTUPINFOA si = {sizeof(si)};
    PROCESS_INFORMATION pi = {0};
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    char cmd[128];
    if (argc != 3 || sprintf_s(cmd, sizeof(cmd), "%s %s", argv[1], argv[2]) < 0) return 90;
    if (!CreateProcessA(argv[1], cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)) return 91;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
}
