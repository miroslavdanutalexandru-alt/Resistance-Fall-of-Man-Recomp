#include "ps3emu/ps3_ftrace.h"

int r1_trigger_title_trace(double seconds, const char* path)
{
    return ps3_ft_trigger(seconds, path);
}
