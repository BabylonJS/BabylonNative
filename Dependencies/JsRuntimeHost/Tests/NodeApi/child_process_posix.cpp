#include "child_process.h"

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#include <algorithm>
#include <cassert>
#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#if defined(__ANDROID__)
#include <android/api-level.h>
#endif

#if !defined(__ANDROID__)
#include <spawn.h>
#elif (__ANDROID_API__ >= 29)
#include <spawn.h>
#endif

#ifndef VerifyElseExit
#define VerifyElseExit(condition)                                              \
  do {                                                                         \
    if (!(condition)) {                                                        \
      ExitOnError(#condition, nullptr);                                        \
    }                                                                          \
  } while (false)
#endif

#ifndef VerifyElseExitWithCleanup
#define VerifyElseExitWithCleanup(condition, actions_ptr)                      \
  do {                                                                         \
    if (!(condition)) {                                                        \
      ExitOnError(#condition, actions_ptr);                                    \
    }                                                                          \
  } while (false)
#endif

#if defined(__ANDROID__) && (__ANDROID_API__ < 29)

namespace node_api_tests {

ProcessResult SpawnSync(std::string_view /*command*/,
                        std::vector<std::string> /*args*/,
                        std::optional<std::chrono::milliseconds> /*timeout*/) {
  ProcessResult result{};
  result.status = -1;
  result.std_error =
      "child_process.spawnSync is not supported on this platform.";
  result.std_output.clear();
  return result;
}

}  // namespace node_api_tests

#else

extern char** environ;

namespace node_api_tests {

namespace {

using Deadline = std::optional<std::chrono::steady_clock::time_point>;

bool DrainPipes(int out_fd,
                int err_fd,
                std::string* out,
                std::string* err,
                Deadline deadline);
void ExitOnError(const char* message, posix_spawn_file_actions_t* actions);

}  // namespace

ProcessResult SpawnSync(std::string_view command,
                        std::vector<std::string> args,
                        std::optional<std::chrono::milliseconds> timeout) {
  ProcessResult result{};

  // These int arrays each comprise two file descriptors: { readEnd, writeEnd }.
  int stdout_pipe[2], stderr_pipe[2];
  VerifyElseExit(pipe(stdout_pipe) == 0);
  VerifyElseExit(pipe(stderr_pipe) == 0);

  posix_spawn_file_actions_t actions;
  VerifyElseExit(posix_spawn_file_actions_init(&actions) == 0);

  VerifyElseExitWithCleanup(posix_spawn_file_actions_adddup2(
                                &actions, stdout_pipe[1], STDOUT_FILENO) == 0,
                            &actions);
  VerifyElseExitWithCleanup(posix_spawn_file_actions_adddup2(
                                &actions, stderr_pipe[1], STDERR_FILENO) == 0,
                            &actions);

  VerifyElseExitWithCleanup(
      posix_spawn_file_actions_addclose(&actions, stdout_pipe[0]) == 0,
      &actions);
  VerifyElseExitWithCleanup(
      posix_spawn_file_actions_addclose(&actions, stderr_pipe[0]) == 0,
      &actions);

  std::vector<char*> argv;
  argv.push_back(strdup(std::string(command).c_str()));
  for (const std::string& arg : args) {
    argv.push_back(strdup(arg.c_str()));
  }
  argv.push_back(nullptr);

  // Descendants inherit the pipe write ends, so a timeout has to end the whole
  // process tree or DrainPipes never sees EOF. A process group of its own lets
  // one kill() reach all of them.
  posix_spawnattr_t attr;
  VerifyElseExitWithCleanup(posix_spawnattr_init(&attr) == 0, &actions);
  if (timeout) {
    VerifyElseExitWithCleanup(
        posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETPGROUP) == 0, &actions);
    VerifyElseExitWithCleanup(posix_spawnattr_setpgroup(&attr, 0) == 0,
                              &actions);
  }

  pid_t pid;
  VerifyElseExitWithCleanup(
      posix_spawnp(&pid, argv[0], &actions, &attr, argv.data(), environ) == 0,
      &actions);

  posix_spawnattr_destroy(&attr);
  posix_spawn_file_actions_destroy(&actions);

  // Close the write ends of the pipes, then drain both read ends concurrently
  // while the child runs. Waiting first deadlocks as soon as the child writes
  // more than a pipe buffer (16 KiB on macOS, 64 KiB on Linux): it blocks on
  // write while the parent blocks in waitpid.
  close(stdout_pipe[1]);
  close(stderr_pipe[1]);
  Deadline deadline;
  if (timeout) {
    deadline = std::chrono::steady_clock::now() + *timeout;
  }
  const bool timed_out = !DrainPipes(stdout_pipe[0],
                                     stderr_pipe[0],
                                     &result.std_output,
                                     &result.std_error,
                                     deadline);
  if (timed_out) {
    kill(-pid, SIGKILL);
    DrainPipes(stdout_pipe[0],
               stderr_pipe[0],
               &result.std_output,
               &result.std_error,
               {});
  }

  int wait_status;
  pid_t waited_pid;
  do {
    waited_pid = waitpid(pid, &wait_status, 0);
  } while (waited_pid == -1 && errno == EINTR);

  VerifyElseExit(waited_pid == pid);

  if (WIFEXITED(wait_status)) {
    result.status = WEXITSTATUS(wait_status);
  } else if (WIFSIGNALED(wait_status)) {
    result.status = 128 + WTERMSIG(wait_status);
  } else {
    result.status = 1;
  }
  if (timed_out) {
    if (result.status == 0) {
      result.status = 1;
    }
    if (!result.std_error.empty() && result.std_error.back() != '\n') {
      result.std_error += '\n';
    }
    result.std_error += "Timed out after " + std::to_string(timeout->count()) +
                        " ms; the process tree was killed.\n";
  }
  // Close the read ends of the pipes.
  close(stdout_pipe[0]);
  close(stderr_pipe[0]);

  for (char* arg : argv) {
    free(arg);
  }

  return result;
}

namespace {

// Reads out_fd and err_fd to EOF, servicing whichever has data, so neither side
// can fill its pipe buffer and stall the child while the other is idle. Returns
// false if `deadline` passes first.
bool DrainPipes(int out_fd,
                int err_fd,
                std::string* out,
                std::string* err,
                Deadline deadline) {
  struct Sink {
    int fd;
    std::string* target;
    bool open;
  };
  Sink sinks[2] = {{out_fd, out, true}, {err_fd, err, true}};
  char buffer[4096];
  while (sinks[0].open || sinks[1].open) {
    pollfd fds[2];
    Sink* owners[2];
    nfds_t count = 0;
    for (Sink& sink : sinks) {
      if (sink.open) {
        fds[count] = pollfd{sink.fd, POLLIN, 0};
        owners[count] = &sink;
        ++count;
      }
    }
    int poll_timeout = -1;
    if (deadline) {
      const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(
          *deadline - std::chrono::steady_clock::now());
      if (remaining.count() <= 0) {
        return false;
      }
      poll_timeout =
          static_cast<int>(std::min<long long>(remaining.count(), INT_MAX));
    }
    if (poll(fds, count, poll_timeout) < 0) {
      if (errno == EINTR) continue;
      ExitOnError("poll", nullptr);
    }
    for (nfds_t i = 0; i < count; ++i) {
      if (fds[i].revents == 0)
        continue;  // POLLIN, POLLHUP and POLLERR all mean "read now"
      ssize_t bytesRead = read(fds[i].fd, buffer, sizeof(buffer));
      if (bytesRead > 0) {
        owners[i]->target->append(buffer, static_cast<size_t>(bytesRead));
      } else if (bytesRead == 0) {
        owners[i]->open = false;
      } else if (errno != EINTR && errno != EAGAIN) {
        ExitOnError("read", nullptr);
      }
    }
  }
  return true;
}

// Format a readable error message, print it to console, and exit from the
// application.
void ExitOnError(const char* message, posix_spawn_file_actions_t* actions) {
  int err = errno;
  const char* err_msg = strerror(err);

  fprintf(stderr, "%s failed with error %d: %s\n", message, err, err_msg);

  if (actions != nullptr) {
    posix_spawn_file_actions_destroy(actions);
  }

  exit(1);
}

}  // namespace

}  // namespace node_api_tests

#endif  // __ANDROID__
