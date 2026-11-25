// SPDX-License-Identifier: GPL-3.0-or-later
/* The exits a profile-generating build wraps (cmake/SonarProfile.cmake). _Exit and _exit skip the exit
 * handlers that write a run's counts, so each wrapper writes them first, then exits as asked. Built into sonar_base in
 * those builds alone; every link that takes their flags names the wrappers undefined, so the linker takes them. */

#if defined(__clang__)
int __llvm_profile_write_file(void);
#define SL_PROFILE_WRITE() ((void)__llvm_profile_write_file())
#else
void __gcov_dump(void);
#define SL_PROFILE_WRITE() __gcov_dump()
#endif

_Noreturn void __real__Exit(int code);
_Noreturn void __real__exit(int code);
_Noreturn void __wrap__Exit(int code);
_Noreturn void __wrap__exit(int code);

_Noreturn void __wrap__Exit(int code) {
    SL_PROFILE_WRITE();
    __real__Exit(code);
}

_Noreturn void __wrap__exit(int code) {
    SL_PROFILE_WRITE();
    __real__exit(code);
}
