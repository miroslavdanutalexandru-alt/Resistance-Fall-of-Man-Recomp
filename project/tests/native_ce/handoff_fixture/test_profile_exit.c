#include <windows.h>

extern int __llvm_profile_dump(void);

int main(void)
{
    ExitProcess(__llvm_profile_dump() == 0 ? 0 : 1);
}
