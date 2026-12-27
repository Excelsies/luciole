#pragma once

#include "test_check.h"

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <fcntl.h>
#include <functional>
#include <linux/filter.h>
#include <linux/openat2.h>
#include <linux/seccomp.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

namespace luciole::test {
  // Every answer this process gets of openat2() is this error, as on a kernel without it or in a sandbox.
  inline void forbidOpenat2(int error) {
    std::array<sock_filter, 4> rules{
        sock_filter BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, nr)),
        sock_filter BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_openat2, 0, 1),
        sock_filter BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | static_cast<unsigned>(error)),
        sock_filter BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
    };
    const sock_fprog filter{.len = rules.size(), .filter = rules.data()};
    TEST_CHECK(::prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0);
    TEST_CHECK(::prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &filter) == 0);
    struct open_how how{};
    how.flags = O_RDONLY;
    errno = 0;
    TEST_CHECK(::syscall(SYS_openat2, AT_FDCWD, "/", &how, sizeof(how)) == -1 && errno == error);
  }

  // Runs it in a process of its own for each way in which openat2() can be missing.
  inline void withoutOpenat2(const std::function<void()>& run) {
    for (const int error : {ENOSYS, EPERM}) {
      const auto child = ::fork();
      TEST_CHECK(child >= 0);
      if (child == 0) {
        forbidOpenat2(error);
        run();
        std::fflush(nullptr);
        ::_exit(0);
      }
      int status = -1;
      TEST_CHECK(::waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0);
    }
  }
} // namespace luciole::test
