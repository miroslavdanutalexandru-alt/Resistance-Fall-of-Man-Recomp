#pragma once
#include <windows.h>

BOOL r1_spawn_detached(SIZE_T stack, LPTHREAD_START_ROUTINE entry, void* arg, DWORD flags);
BOOL r1_close_detached(void);
BOOL r1_join_detached(DWORD budget);
