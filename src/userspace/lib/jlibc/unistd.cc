#include "unistd.h"

void exit(int status) {
  __asm__("mov $0x01, %%eax;"
          "mov %0, %%ebx;"
          "int $0x80"
          :
          : "rm"(status));
  __builtin_unreachable();
}

bool exec() {
#if 0
  // NOCOMMIT ACCEPT ARG
#endif
  __asm__("mov $0x02, %%eax;"
          "int $0x80"
          :
          :);
#if 1
  // NOCOMMIT working here
  __builtin_unreachable();
#endif
}
