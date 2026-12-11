/*
   BAREOS® - Backup Archiving REcovery Open Sourced

   Copyright (C) 2024-2026 Bareos GmbH & Co. KG

   This program is Free Software; you can redistribute it and/or
   modify it under the terms of version three of the GNU Affero General Public
   License as published by the Free Software Foundation and included
   in the file LICENSE.

   This program is distributed in the hope that it will be useful, but
   WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
   Affero General Public License for more details.

   You should have received a copy of the GNU Affero General Public License
   along with this program; if not, write to the Free Software
   Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA
   02110-1301, USA.
*/
#include "command_runner.h"

#include "command_runner_internal.h"
#include "executable_path.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <exception>
#include <sstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>
#include <utility>

#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

CommandOutputError::CommandOutputError(int command_exit_status,
                                       std::exception_ptr callback_error)
    : std::runtime_error("command output callback failed")
    , command_exit_status_(command_exit_status)
    , callback_error_(std::move(callback_error))
{
}

int CommandOutputError::command_exit_status() const noexcept
{
  return command_exit_status_;
}

const std::exception_ptr& CommandOutputError::callback_error() const noexcept
{
  return callback_error_;
}

namespace {

constexpr int kExecFailureExitCode = 127;
constexpr char kNoninteractiveFrontend[] = "DEBIAN_FRONTEND=noninteractive";

enum class ToolRequirement
{
  Startup,
  PackageManager,
  PostInstall,
  Optional
};

constexpr std::uint8_t PackageManagerBit(PackageManager package_manager)
{
  return static_cast<std::uint8_t>(1U
                                   << static_cast<unsigned>(package_manager));
}

constexpr std::uint8_t kAptAndZypper
    = PackageManagerBit(PackageManager::Apt)
      | PackageManagerBit(PackageManager::Zypper);

struct ToolDefinition {
  SetupTool tool;
  std::string_view name;
  ToolRequirement requirement;
  PackageManager package_manager = PackageManager::Unknown;
  uint8_t post_install_package_managers = 0;
};

constexpr std::array<ToolDefinition, static_cast<size_t>(SetupTool::Count)>
    kToolDefinitions{{
        {SetupTool::Bash, "bash", ToolRequirement::Startup},
        {SetupTool::Curl, "curl", ToolRequirement::Startup},
        {SetupTool::Install, "install", ToolRequirement::Startup},
        {SetupTool::Chown, "chown", ToolRequirement::Startup},
        {SetupTool::Systemctl, "systemctl", ToolRequirement::Startup},
        {SetupTool::Su, "su", ToolRequirement::Startup},
        {SetupTool::Sh, "sh", ToolRequirement::Startup},
        {SetupTool::AptGet, "apt-get", ToolRequirement::PackageManager,
         PackageManager::Apt},
        {SetupTool::Dnf, "dnf", ToolRequirement::PackageManager,
         PackageManager::Dnf},
        {SetupTool::Yum, "yum", ToolRequirement::PackageManager,
         PackageManager::Yum},
        {SetupTool::Zypper, "zypper", ToolRequirement::PackageManager,
         PackageManager::Zypper},
        {SetupTool::Rm, "rm", ToolRequirement::Startup},
        {SetupTool::PostgresqlSetup, "postgresql-setup",
         ToolRequirement::Optional},
        {SetupTool::BareosDir, "bareos-dir", ToolRequirement::Optional},
        {SetupTool::A2enmod, "a2enmod", ToolRequirement::PostInstall,
         PackageManager::Unknown, kAptAndZypper},
        {SetupTool::A2ensite, "a2ensite", ToolRequirement::PostInstall,
         PackageManager::Unknown, PackageManagerBit(PackageManager::Apt)},
        {SetupTool::A2enflag, "a2enflag", ToolRequirement::PostInstall,
         PackageManager::Unknown, PackageManagerBit(PackageManager::Zypper)},
        {SetupTool::Echo, "echo", ToolRequirement::Optional},
        {SetupTool::OpenSSL, "openssl", ToolRequirement::PostInstall,
         PackageManager::Unknown, PackageManagerBit(PackageManager::Zypper)},
        {SetupTool::Chmod, "chmod", ToolRequirement::PostInstall,
         PackageManager::Unknown, PackageManagerBit(PackageManager::Zypper)},
        {SetupTool::Cat, "cat", ToolRequirement::PostInstall,
         PackageManager::Unknown, PackageManagerBit(PackageManager::Zypper)},
        {SetupTool::Getenforce, "getenforce", ToolRequirement::Optional},
        {SetupTool::Setsebool, "setsebool", ToolRequirement::Optional},
        {SetupTool::XdgOpen, "xdg-open", ToolRequirement::Optional},
        {SetupTool::Open, "open", ToolRequirement::Optional},
        {SetupTool::SensibleBrowser, "sensible-browser",
         ToolRequirement::Optional},
        {SetupTool::Rpm, "rpm", ToolRequirement::Optional},
        {SetupTool::SubscriptionManager, "subscription-manager",
         ToolRequirement::Optional},
        {SetupTool::SuseConnect, "SUSEConnect", ToolRequirement::Optional},
        {SetupTool::Mkdir, "mkdir", ToolRequirement::Optional},
        {SetupTool::Mktemp, "mktemp", ToolRequirement::Optional},
        {SetupTool::Setfacl, "setfacl", ToolRequirement::Optional},
        {SetupTool::Ln, "ln", ToolRequirement::Optional},
        {SetupTool::Id, "id", ToolRequirement::Optional},
    }};

static_assert([] {
  for (size_t i = 0; i < kToolDefinitions.size(); ++i) {
    if (static_cast<size_t>(kToolDefinitions[i].tool) != i) { return false; }
  }
  return true;
}());

const ToolDefinition& Definition(SetupTool tool)
{
  const auto index = static_cast<size_t>(tool);
  if (index >= kToolDefinitions.size()) {
    throw std::invalid_argument("Invalid bareos-setup command tool");
  }
  return kToolDefinitions[index];
}

SetupCommand MakeCommand(SetupTool tool, std::vector<std::string> arguments)
{
  (void)Definition(tool);
  return {tool, std::move(arguments)};
}

}  // namespace

std::vector<std::string> SetupCommand::Argv() const
{
  std::vector<std::string> argv;
  argv.reserve(arguments.size() + shell_tools.size() + 1);
  argv.emplace_back(Definition(tool).name);
  argv.insert(argv.end(), arguments.begin(), arguments.end());
  for (const auto shell_tool : shell_tools) {
    argv.emplace_back(Definition(shell_tool).name);
  }
  return argv;
}

#define DEFINE_SETUP_TOOL_WRAPPER(wrapper, tool)               \
  SetupCommand wrapper(std::vector<std::string> arguments)     \
  {                                                            \
    return MakeCommand(SetupTool::tool, std::move(arguments)); \
  }

DEFINE_SETUP_TOOL_WRAPPER(Bash, Bash)
DEFINE_SETUP_TOOL_WRAPPER(Curl, Curl)
DEFINE_SETUP_TOOL_WRAPPER(Install, Install)
DEFINE_SETUP_TOOL_WRAPPER(Chown, Chown)
DEFINE_SETUP_TOOL_WRAPPER(Systemctl, Systemctl)
DEFINE_SETUP_TOOL_WRAPPER(Su, Su)
DEFINE_SETUP_TOOL_WRAPPER(Sh, Sh)
DEFINE_SETUP_TOOL_WRAPPER(AptGet, AptGet)
DEFINE_SETUP_TOOL_WRAPPER(Dnf, Dnf)
DEFINE_SETUP_TOOL_WRAPPER(Yum, Yum)
DEFINE_SETUP_TOOL_WRAPPER(Zypper, Zypper)
DEFINE_SETUP_TOOL_WRAPPER(Rm, Rm)
DEFINE_SETUP_TOOL_WRAPPER(PostgresqlSetup, PostgresqlSetup)
DEFINE_SETUP_TOOL_WRAPPER(A2enmod, A2enmod)
DEFINE_SETUP_TOOL_WRAPPER(A2ensite, A2ensite)
DEFINE_SETUP_TOOL_WRAPPER(A2enflag, A2enflag)
DEFINE_SETUP_TOOL_WRAPPER(Echo, Echo)
DEFINE_SETUP_TOOL_WRAPPER(XdgOpen, XdgOpen)
DEFINE_SETUP_TOOL_WRAPPER(Open, Open)
DEFINE_SETUP_TOOL_WRAPPER(SensibleBrowser, SensibleBrowser)

#undef DEFINE_SETUP_TOOL_WRAPPER

bool IsRoot() { return geteuid() == 0; }

int command_runner_internal::WriteInput(int fd, std::string_view input)
{
  sigset_t signals;
  sigemptyset(&signals);
  sigaddset(&signals, SIGPIPE);
  sigset_t previous_mask;
  int signal_error = pthread_sigmask(SIG_BLOCK, &signals, &previous_mask);
  if (signal_error != 0) {
    throw std::system_error(signal_error, std::generic_category(),
                            "block SIGPIPE");
  }

  sigset_t pending;
  int pending_error = 0;
  if (sigpending(&pending) != 0) pending_error = errno;
  const bool was_pending
      = pending_error == 0 && sigismember(&pending, SIGPIPE) == 1;
  int write_error = 0;
  if (pending_error == 0) {
    size_t written = 0;
    while (written < input.size()) {
      const ssize_t count
          = write(fd, input.data() + written, input.size() - written);
      if (count > 0) {
        written += static_cast<size_t>(count);
      } else if (count < 0 && errno == EINTR) {
        continue;
      } else {
        write_error = count < 0 ? errno : EIO;
        break;
      }
    }
    if (write_error == EPIPE && !was_pending) {
      /* Do not consume a SIGPIPE that was pending before this write. */
      const timespec no_wait{};
      int result;
      do {
        result = sigtimedwait(&signals, nullptr, &no_wait);
      } while (result < 0 && errno == EINTR);
      if (result < 0 && errno != EAGAIN) signal_error = errno;
    }
  }
  const int restore_error
      = pthread_sigmask(SIG_SETMASK, &previous_mask, nullptr);
  if (restore_error != 0) {
    throw std::system_error(restore_error, std::generic_category(),
                            "restore signal mask");
  }
  if (pending_error != 0) {
    throw std::system_error(pending_error, std::generic_category(),
                            "inspect pending signals");
  }
  if (signal_error != 0) {
    throw std::system_error(signal_error, std::generic_category(),
                            "consume SIGPIPE");
  }
  return write_error;
}

[[noreturn]] static void ChildSetupFailure(int fd, const char* operation)
{
  constexpr char prefix[] = "bareos-setup: failed to ";
  constexpr char newline[] = "\n";
  [[maybe_unused]] auto prefix_write = write(fd, prefix, sizeof(prefix) - 1);
  [[maybe_unused]] auto operation_write
      = write(fd, operation, strlen(operation));
  [[maybe_unused]] auto newline_write = write(fd, newline, sizeof(newline) - 1);
  _exit(kExecFailureExitCode);
}

// Drain available bytes from fd into line buffer, calling cb on complete lines.
static bool DrainFd(int fd,
                    std::string& buf,
                    std::string_view stream,
                    OutputCallback& cb,
                    int& read_error)
{
  std::array<char, 4096> tmp{};
  // Read until the pipe is drained. A single read() would truncate output
  // whenever more than one buffer's worth is pending -- most importantly on
  // POLLHUP, after which the loop in RunCommandImpl() stops polling this fd
  // and the remaining bytes would be lost.
  bool open = true;
  for (;;) {
    const ssize_t n = read(fd, tmp.data(), tmp.size());
    if (n > 0) {
      buf.append(tmp.data(), static_cast<size_t>(n));
      continue;
    }
    if (n < 0 && errno == EINTR) continue;
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
    if (n < 0) read_error = errno;
    open = false;
    break;
  }
  // Emit complete lines
  size_t pos;
  while ((pos = buf.find('\n')) != std::string::npos) {
    std::string_view line(buf.data(), pos);
    // Strip trailing \r
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    cb(line, stream);
    buf.erase(0, pos + 1);
  }
  return open;
}

struct CommandProcess {
  int out[2] = {-1, -1};
  int err[2] = {-1, -1};
  int in[2] = {-1, -1};
  pid_t pid = -1;

  static void Close(int& fd)
  {
    if (fd >= 0) close(fd);
    fd = -1;
  }

  int Wait()
  {
    int status = 0;
    pid_t result;
    do {
      result = waitpid(pid, &status, 0);
    } while (result < 0 && errno == EINTR);
    pid = -1;
    if (result < 0) {
      throw std::runtime_error(std::string("waitpid: ") + strerror(errno));
    }
    return status;
  }

  ~CommandProcess()
  {
    for (auto* pipe : {out, err, in}) {
      Close(pipe[0]);
      Close(pipe[1]);
    }
    if (pid > 0) {
      try {
        Wait();
      } catch (const std::exception& error) {
        std::fprintf(stderr, "bareos-setup: %s\n", error.what());
      }
    }
  }
};

static int RunCommandImpl(
    const SetupCommand& command,
    const std::string* input,
    OutputCallback cb,
    const std::function<std::optional<std::string>(SetupTool)>&
        resolve_tool_path)
{
  const auto command_path = resolve_tool_path(command.tool);
  if (!command_path) {
    throw std::runtime_error("Command is not available in PATH: "
                             + std::string(Definition(command.tool).name));
  }

  auto exec_argv = command.Argv();
  const auto first_shell_tool = exec_argv.size() - command.shell_tools.size();
  for (size_t i = 0; i < command.shell_tools.size(); ++i) {
    // Let conditional shell branches decide whether a missing tool is needed.
    exec_argv[first_shell_tool + i]
        = resolve_tool_path(command.shell_tools[i]).value_or("");
  }

  // Build C-style argv
  std::vector<const char*> cargv;
  cargv.reserve(exec_argv.size() + 1);
  for (const auto& s : exec_argv) cargv.push_back(s.c_str());
  // execve() requires argv to end with a null pointer.
  cargv.push_back(nullptr);

  // Prepare the APT environment before fork without changing the wizard's
  // process-wide environment or allocating memory in the child.
  std::vector<std::string> environment;
  std::vector<char*> envp;
  char** child_environment = environ;
  if (command.tool == SetupTool::AptGet) {
    for (char** entry = environ; *entry != nullptr; ++entry) {
      if (!std::string_view(*entry).starts_with("DEBIAN_FRONTEND=")) {
        environment.emplace_back(*entry);
      }
    }
    environment.emplace_back(kNoninteractiveFrontend);
    for (auto& entry : environment) { envp.push_back(entry.data()); }
    envp.push_back(nullptr);
    child_environment = envp.data();
  }

  // Create stdout, stderr, and (when requested) stdin pipes.
  CommandProcess process;
  auto& pipe_out = process.out;
  auto& pipe_err = process.err;
  auto& pipe_in = process.in;
  // Input is written before output is drained; larger data could deadlock
  // if the child fills stdout or stderr before reading stdin.
  if (input != nullptr && input->size() > PIPE_BUF) {
    throw std::invalid_argument("command stdin exceeds PIPE_BUF");
  }
  if (pipe(pipe_out) != 0 || pipe(pipe_err) != 0
      || (input != nullptr && pipe(pipe_in) != 0))
    throw std::runtime_error(std::string("pipe: ") + strerror(errno));

  process.pid = fork();
  if (process.pid < 0)
    throw std::runtime_error(std::string("fork: ") + strerror(errno));

  if (process.pid == 0) {
    // Child
    close(pipe_out[0]);
    close(pipe_err[0]);
    if (dup2(pipe_out[1], STDOUT_FILENO) < 0) {
      ChildSetupFailure(pipe_err[1], "redirect stdout");
    }
    if (dup2(pipe_err[1], STDERR_FILENO) < 0) {
      ChildSetupFailure(pipe_err[1], "redirect stderr");
    }
    close(pipe_out[1]);
    close(pipe_err[1]);
    if (input != nullptr) {
      close(pipe_in[1]);
      if (dup2(pipe_in[0], STDIN_FILENO) < 0) {
        ChildSetupFailure(STDERR_FILENO, "redirect stdin");
      }
      close(pipe_in[0]);
    }
    if (input == nullptr) {
      // The child inherits the current environment and can block on stdin
      // when a command asks for interactive input, so /dev/null keeps the
      // child non-interactive even if the parent is attached to a terminal.
      int devnull = open("/dev/null", O_RDONLY);
      if (devnull < 0) { ChildSetupFailure(STDERR_FILENO, "open /dev/null"); }
      if (dup2(devnull, STDIN_FILENO) < 0) {
        close(devnull);
        ChildSetupFailure(STDERR_FILENO, "redirect stdin from /dev/null");
      }
      close(devnull);
    }
    execve(command_path->c_str(), const_cast<char* const*>(cargv.data()),
           child_environment);
    // execve failed — write error to stderr and exit
    const char* msg = strerror(errno);
    [[maybe_unused]] auto _ = write(STDERR_FILENO, msg, strlen(msg));
    _exit(kExecFailureExitCode);
  }

  // Parent
  process.Close(pipe_out[1]);
  process.Close(pipe_err[1]);
  int write_error = 0;
  if (input != nullptr) {
    process.Close(pipe_in[0]);
    write_error = command_runner_internal::WriteInput(pipe_in[1], *input);
    process.Close(pipe_in[1]);
  }

  // Make pipes non-blocking for poll loop
  fcntl(pipe_out[0], F_SETFL, O_NONBLOCK);
  fcntl(pipe_err[0], F_SETFL, O_NONBLOCK);

  std::string buf_out, buf_err;
  bool out_open = true, err_open = true;
  int output_error = 0;
  std::exception_ptr callback_error;
  OutputCallback deliver = [&](std::string_view line, std::string_view stream) {
    if (callback_error) return;
    try {
      cb(line, stream);
    } catch (...) {
      callback_error = std::current_exception();
    }
  };

  while (out_open || err_open) {
    struct pollfd fds[2] = {
        {out_open ? pipe_out[0] : -1, POLLIN, 0},
        {err_open ? pipe_err[0] : -1, POLLIN, 0},
    };
    int nfds = poll(fds, 2, 500);
    if (nfds < 0) {
      if (errno == EINTR) continue;
      output_error = errno;
      break;
    }
    if (out_open && (fds[0].revents & (POLLIN | POLLHUP))) {
      if (!DrainFd(pipe_out[0], buf_out, "stdout", deliver, output_error)) {
        process.Close(pipe_out[0]);
        out_open = false;
      }
    }
    if (err_open && (fds[1].revents & (POLLIN | POLLHUP))) {
      if (!DrainFd(pipe_err[0], buf_err, "stderr", deliver, output_error)) {
        process.Close(pipe_err[0]);
        err_open = false;
      }
    }
    if (out_open && (fds[0].revents & (POLLERR | POLLNVAL))) {
      if (output_error == 0)
        output_error = (fds[0].revents & POLLNVAL) ? EBADF : EIO;
      process.Close(pipe_out[0]);
      out_open = false;
    }
    if (err_open && (fds[1].revents & (POLLERR | POLLNVAL))) {
      if (output_error == 0)
        output_error = (fds[1].revents & POLLNVAL) ? EBADF : EIO;
      process.Close(pipe_err[0]);
      err_open = false;
    }
  }

  // Flush any remaining partial lines
  if (!buf_out.empty()) deliver(buf_out, "stdout");
  if (!buf_err.empty()) deliver(buf_err, "stderr");

  if (out_open) process.Close(pipe_out[0]);
  if (err_open) process.Close(pipe_err[0]);

  const int status = process.Wait();
  if (callback_error) {
    const int exit_status = WIFEXITED(status) ? WEXITSTATUS(status) : 1;
    throw CommandOutputError(exit_status, std::move(callback_error));
  }
  if (write_error != 0) {
    std::string message = std::string("write stdin: ") + strerror(write_error);
    if (WIFEXITED(status)) {
      message += " (command exit status " + std::to_string(WEXITSTATUS(status))
                 + ")";
    } else if (WIFSIGNALED(status)) {
      message += " (command terminated by signal "
                 + std::to_string(WTERMSIG(status)) + ")";
    }
    if (output_error != 0) {
      message += "; failed to read command output: "
                 + std::string(strerror(output_error));
    }
    throw std::runtime_error(message);
  }
  if (output_error != 0) {
    throw std::runtime_error("Failed to read command output: "
                             + std::string(strerror(output_error)));
  }
  return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}

SetupContext::SetupContext(bool dry_run) : dry_run_(dry_run) {}

bool SetupContext::dry_run() const { return dry_run_; }

std::optional<std::string> SetupContext::ToolPath(SetupTool tool) const
{
  const auto index = static_cast<size_t>(tool);
  if (index >= tool_paths_.size()) {
    throw std::invalid_argument("Invalid bareos-setup command tool");
  }
  std::lock_guard lock(tool_paths_mutex_);
  auto& path = tool_paths_[index];
  if (path && access(path->c_str(), X_OK) == 0) return path;
  path = FindExecutableInPath(Definition(tool).name);
  return path;
}

bool SetupContext::IsToolAvailable(SetupTool tool) const
{
  return ToolPath(tool).has_value();
}

std::vector<std::string> SetupContext::MissingRequiredTools(
    PackageManager pkg_mgr) const
{
  std::vector<std::string> missing;
  for (const auto& definition : kToolDefinitions) {
    const bool required
        = definition.requirement == ToolRequirement::Startup
          || (definition.requirement == ToolRequirement::PackageManager
              && definition.package_manager == pkg_mgr);
    if (required && !IsToolAvailable(definition.tool)) {
      missing.emplace_back(definition.name);
    }
  }
  return missing;
}

std::vector<std::string> SetupContext::MissingPostInstallTools(
    PackageManager pkg_mgr) const
{
  std::vector<std::string> missing;
  const auto package_manager_bit = PackageManagerBit(pkg_mgr);
  for (const auto& definition : kToolDefinitions) {
    const bool required
        = definition.requirement == ToolRequirement::PostInstall
          && (definition.post_install_package_managers & package_manager_bit);
    if (required && !IsToolAvailable(definition.tool)) {
      missing.emplace_back(definition.name);
    }
  }
  return missing;
}

int SetupContext::RunImpl(const SetupCommand& command,
                          const std::string* input,
                          OutputCallback output,
                          CommandLogCallback log_command,
                          PreviewCallback preview) const
{
  if (log_command) log_command(command, dry_run_, input != nullptr);
  if (dry_run_) {
    if (preview) preview(input != nullptr);
    return 0;
  }
  return RunCommandImpl(command, input, std::move(output),
                        [this](SetupTool tool) { return ToolPath(tool); });
}

int SetupContext::Run(const SetupCommand& command,
                      OutputCallback output,
                      CommandLogCallback log_command,
                      PreviewCallback preview) const
{
  return RunImpl(command, nullptr, std::move(output), std::move(log_command),
                 std::move(preview));
}

int SetupContext::RunWithInput(const SetupCommand& command,
                               const std::string& input,
                               OutputCallback output,
                               CommandLogCallback log_command,
                               PreviewCallback preview) const
{
  return RunImpl(command, &input, std::move(output), std::move(log_command),
                 std::move(preview));
}

std::filesystem::path SetupContext::CreateTemporaryFile(
    std::string_view prefix) const
{
  if (dry_run_) {
    throw std::logic_error("Cannot create a temporary file in dry-run mode");
  }
  if (prefix.empty()
      || !std::all_of(prefix.begin(), prefix.end(), [](unsigned char c) {
           return std::isalnum(c) || c == '-' || c == '_';
         })) {
    throw std::invalid_argument("Invalid temporary file prefix");
  }

  struct stat directory_status{};
  if (stat("/tmp", &directory_status) != 0 || !S_ISDIR(directory_status.st_mode)
      || directory_status.st_uid != 0
      || (directory_status.st_mode & S_ISVTX) == 0) {
    throw std::runtime_error(
        "Temporary files require a root-owned sticky /tmp directory");
  }

  std::string directory_pattern = "/tmp/" + std::string(prefix) + "-XXXXXX";
  std::vector<char> directory_name(directory_pattern.begin(),
                                   directory_pattern.end());
  directory_name.push_back('\0');
  if (mkdtemp(directory_name.data()) == nullptr) {
    throw std::runtime_error("Unable to create a private setup directory: "
                             + std::string(strerror(errno)));
  }

  std::string file_pattern
      = std::string(directory_name.data()) + "/script-XXXXXX";
  std::vector<char> file_name(file_pattern.begin(), file_pattern.end());
  file_name.push_back('\0');
  const int fd = mkstemp(file_name.data());
  if (fd < 0) {
    const int error = errno;
    rmdir(directory_name.data());
    throw std::runtime_error("Unable to create a private setup file: "
                             + std::string(strerror(error)));
  }
  if (close(fd) != 0) {
    const int error = errno;
    unlink(file_name.data());
    rmdir(directory_name.data());
    throw std::runtime_error("Unable to close a private setup file: "
                             + std::string(strerror(error)));
  }
  const std::filesystem::path path{file_name.data()};
  {
    std::lock_guard lock(temporary_files_mutex_);
    temporary_file_directories_.emplace(path, directory_name.data());
  }
  return path;
}

void SetupContext::Remove(const std::filesystem::path& path) const
{
  if (dry_run_) return;
  std::filesystem::remove(path);
  std::lock_guard lock(temporary_files_mutex_);
  const auto directory = temporary_file_directories_.find(path);
  if (directory != temporary_file_directories_.end()) {
    std::filesystem::remove(directory->second);
    temporary_file_directories_.erase(directory);
  }
}
