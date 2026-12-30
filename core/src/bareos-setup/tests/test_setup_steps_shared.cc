/*
   BAREOS® - Backup Archiving REcovery Open Sourced

   Copyright (C) 2026-2026 Bareos GmbH & Co. KG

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
#include "setup_steps.h"

#include <algorithm>
#include <array>
#include <barrier>
#include <cerrno>
#include <chrono>
#include <climits>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <gtest/gtest.h>
#include <iostream>
#include <jansson.h>
#include <optional>
#include <fcntl.h>
#include <signal.h>
#include <sstream>
#include <stdexcept>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <termios.h>
#include <thread>
#include <unistd.h>

#include "command_runner.h"
#include "command_runner_internal.h"
#include "browser_launcher.h"
#include "executable_path.h"
#include "http_server.h"
#include "os_detector.h"
#include "setup_session.h"
#include "tui_wizard.h"
#include "ws_codec.h"

TEST(BareosSetupStepsShared, ValidatesCustomRepositoryUrls)
{
  EXPECT_TRUE(IsValidSetupRepositoryUrl("https://ci.example:8443/pr/42/EL_9"));
  for (const auto* url :
       {"", "http://ci.example/build/xUbuntu_24.04", "file:///tmp/repo",
        "https://", "https://user:password@example/repo",
        "https://example/repo?token=secret", "https://example/repo\nURL=bad",
        "https://example/$(touch_bad)", "https://example/repo';exit 0"}) {
    EXPECT_FALSE(IsValidSetupRepositoryUrl(url)) << url;
  }
}

TEST(BareosSetupStepsShared, RewritesOnlyRepositoryUrlAssignment)
{
  const std::string script
      = "#!/bin/sh\nDOWNLOADSERVER=\"download.bareos.org\"\n"
        "URL=\"https://download.bareos.org/current/EL_9\"\n"
        "echo \"$URL\"\n";
  EXPECT_EQ(
      RewriteSetupRepositoryScript(script, "https://ci.example/pr/42/EL_9"),
      "#!/bin/sh\nDOWNLOADSERVER=\"download.bareos.org\"\n"
      "URL='https://ci.example/pr/42/EL_9'\necho \"$URL\"\n");
  EXPECT_THROW(
      RewriteSetupRepositoryScript("echo no_url\n", "https://ci.example/EL_9"),
      std::runtime_error);
  EXPECT_THROW(RewriteSetupRepositoryScript(script, "file:///tmp/repo"),
               std::invalid_argument);
}

TEST(BareosSetupStepsShared, RejectsFifoAdminConfigWithoutBlocking)
{
  SetupContext context;
  const auto temporary = context.CreateTemporaryFile("admin-config-fifo");
  const auto config_path = temporary.parent_path() / "admin.conf";
  ASSERT_EQ(mkfifo(config_path.c_str(), 0600), 0);
  EXPECT_THROW(ReadAdminConfig(config_path), std::runtime_error);
  std::filesystem::remove(config_path);
  context.Remove(temporary);
}

TEST(BareosSetupStepsShared, BuildsDefaultPackageListForDnf)
{
  EXPECT_EQ(BuildDefaultPackageList(PackageManager::Dnf),
            (std::vector<std::string>{
                "bareos-filedaemon", "bareos-director", "bareos-storage",
                "bareos-storage-tape", "bareos-storage-dedupable",
                "bareos-database-tools", "bareos-tools", "bareos-bconsole",
                "bareos-webui-new", "bareos-webui-proxy", "policycoreutils",
                "acl", "mod_ssl", "postgresql-server"}));
}

TEST(BareosSetupStepsShared, BuildsDefaultPackageListForApt)
{
  EXPECT_EQ(BuildDefaultPackageList(PackageManager::Apt),
            (std::vector<std::string>{
                "bareos-filedaemon", "bareos-director", "bareos-storage",
                "bareos-storage-tape", "bareos-storage-dedupable",
                "bareos-database-tools", "bareos-tools", "bareos-bconsole",
                "bareos-webui-new", "bareos-webui-proxy", "policycoreutils",
                "acl", "postgresql"}));
}

TEST(BareosSetupStepsShared, BuildsDefaultPackageListForZypper)
{
  EXPECT_EQ(BuildDefaultPackageList(PackageManager::Zypper),
            (std::vector<std::string>{
                "bareos-filedaemon", "bareos-director", "bareos-storage",
                "bareos-storage-tape", "bareos-storage-dedupable",
                "bareos-database-tools", "bareos-tools", "bareos-bconsole",
                "bareos-webui-new", "bareos-webui-proxy", "policycoreutils",
                "acl", "postgresql-server"}));
}

TEST(BareosSetupStepsShared, BuildsPackageListWithoutPostgresServer)
{
  EXPECT_EQ(
      BuildPackageListWithoutPostgresServer(PackageManager::Apt),
      (std::vector<std::string>{
          "bareos-filedaemon", "bareos-director", "bareos-storage",
          "bareos-storage-tape", "bareos-storage-dedupable",
          "bareos-database-tools", "bareos-tools", "bareos-bconsole",
          "bareos-webui-new", "bareos-webui-proxy", "policycoreutils", "acl"}));
  EXPECT_EQ(BuildPackageListWithoutPostgresServer(PackageManager::Dnf),
            (std::vector<std::string>{
                "bareos-filedaemon", "bareos-director", "bareos-storage",
                "bareos-storage-tape", "bareos-storage-dedupable",
                "bareos-database-tools", "bareos-tools", "bareos-bconsole",
                "bareos-webui-new", "bareos-webui-proxy", "policycoreutils",
                "acl", "mod_ssl"}));
  EXPECT_EQ(
      BuildPackageListWithoutPostgresServer(PackageManager::Zypper),
      (std::vector<std::string>{
          "bareos-filedaemon", "bareos-director", "bareos-storage",
          "bareos-storage-tape", "bareos-storage-dedupable",
          "bareos-database-tools", "bareos-tools", "bareos-bconsole",
          "bareos-webui-new", "bareos-webui-proxy", "policycoreutils", "acl"}));
}

TEST(BareosSetupStepsShared, BuildsCatalogInitScriptsOnlyWhenNeeded)
{
  EXPECT_TRUE(BuildCatalogInitScripts(PackageManager::Apt).empty());
  EXPECT_EQ(BuildCatalogInitScripts(PackageManager::Dnf),
            (std::vector<std::string>{
                "/usr/lib/bareos/scripts/create_bareos_database",
                "/usr/lib/bareos/scripts/make_bareos_tables",
                "/usr/lib/bareos/scripts/grant_bareos_privileges"}));
  EXPECT_EQ(BuildCatalogInitScripts(PackageManager::Yum),
            BuildCatalogInitScripts(PackageManager::Dnf));
  EXPECT_EQ(BuildCatalogInitScripts(PackageManager::Zypper),
            BuildCatalogInitScripts(PackageManager::Dnf));
}

namespace {

// Prepends a temp directory of no-op shim executables (named after the
// given tools) to PATH, so RunStep()'s real orchestration logic (which
// commands to run, and in what order) can be exercised without touching
// the real system. Each shim just appends its own invocation to a shared
// log file and exits 0.
class FakeToolPath {
 public:
  explicit FakeToolPath(const std::vector<std::string>& tools,
                        bool include_system_path = true)
  {
    std::string pattern
        = (std::filesystem::temp_directory_path() / "bareos-setup-test-XXXXXX")
              .string();
    std::vector<char> buffer(pattern.begin(), pattern.end());
    buffer.push_back('\0');
    if (mkdtemp(buffer.data()) == nullptr) {
      throw std::runtime_error("mkdtemp failed");
    }
    dir_ = buffer.data();
    log_path_ = dir_ / "log.txt";
    for (const auto& tool : tools) {
      const std::filesystem::path shim = dir_ / tool;
      std::ofstream out(shim);
      out << "#!/bin/sh\necho \"" << tool << " $*\" >> '" << log_path_.string()
          << "'\nexit 0\n";
      out.close();
      std::filesystem::permissions(shim,
                                   std::filesystem::perms::owner_all
                                       | std::filesystem::perms::group_read
                                       | std::filesystem::perms::group_exec
                                       | std::filesystem::perms::others_read
                                       | std::filesystem::perms::others_exec);
    }
    const char* current = getenv("PATH");
    if (current != nullptr) old_path_ = current;
    const std::string path = include_system_path && old_path_
                                 ? dir_.string() + ":" + *old_path_
                                 : dir_.string();
    setenv("PATH", path.c_str(), 1);
  }

  ~FakeToolPath()
  {
    if (old_path_) {
      setenv("PATH", old_path_->c_str(), 1);
    } else {
      unsetenv("PATH");
    }
    std::error_code ec;
    std::filesystem::remove_all(dir_, ec);
  }

  FakeToolPath(const FakeToolPath&) = delete;
  FakeToolPath& operator=(const FakeToolPath&) = delete;

  void SetToolScript(const std::string& tool, const std::string& script)
  {
    std::ofstream out(dir_ / tool);
    out << "#!/bin/sh\n" << script;
    if (!out) throw std::runtime_error("Writing fake tool failed");
  }

  std::vector<std::string> LoggedCommands() const
  {
    std::vector<std::string> lines;
    std::ifstream in(log_path_);
    std::string line;
    while (std::getline(in, line)) lines.push_back(line);
    return lines;
  }

  const std::filesystem::path& directory() const { return dir_; }

 private:
  std::filesystem::path dir_;
  std::filesystem::path log_path_;
  std::optional<std::string> old_path_;
};

OsInfo TestOs(PackageManager manager = PackageManager::Dnf)
{
  OsInfo os;
  switch (manager) {
    case PackageManager::Apt:
      os.distro = "debian";
      os.version = "12";
      break;
    case PackageManager::Zypper:
      os.distro = "opensuse-leap";
      os.version = "15.6";
      break;
    default:
      os.distro = "rocky";
      os.version = "9";
      break;
  }
  os.arch = "x86_64";
  os.pkg_mgr = manager;
  return os;
}

int RunFixtureUnattendedWithPaths(SetupContext& context,
                                  const UnattendedSetupOptions& options,
                                  const std::string& catalog_marker,
                                  const std::string& admin_config_path,
                                  const OsInfo& os = TestOs())
{
  return RunUnattendedSetupForTests(context, options, catalog_marker,
                                    admin_config_path, os);
}

int RunFixtureUnattended(SetupContext& context,
                         const UnattendedSetupOptions& options,
                         const OsInfo& os = TestOs())
{
  SetupContext temporary_context;
  const auto temporary = temporary_context.CreateTemporaryFile("setup-test");
  const auto marker = temporary.parent_path() / "catalog-marker";
  const auto admin_config = temporary.parent_path() / "admin.conf";
  const int result = RunFixtureUnattendedWithPaths(
      context, options, marker.string(), admin_config.string(), os);
  std::filesystem::remove(marker);
  std::filesystem::remove(admin_config);
  temporary_context.Remove(temporary);
  return result;
}

}  // namespace

TEST(BareosSetupStepsShared, AptInstallDoesNotPromptForDatabaseConfiguration)
{
  FakeToolPath tools({"apt-get"}, false);
  tools.SetToolScript("apt-get",
                      "if [ \"$DEBIAN_FRONTEND\" != noninteractive ]; then\n"
                      "  echo 'Configure database for bareos-database-common "
                      "with dbconfig-common?'\n"
                      "  exit 1\n"
                      "fi\n"
                      "[ \"$*\" = 'install -y bareos-director' ]\n");
  const char* frontend = getenv("DEBIAN_FRONTEND");
  const std::optional<std::string> original_frontend
      = frontend ? std::make_optional<std::string>(frontend) : std::nullopt;
  SetupContext context;
  for (const char* inherited : std::array<const char*, 2>{nullptr, "dialog"}) {
    if (inherited) {
      ASSERT_EQ(setenv("DEBIAN_FRONTEND", inherited, 1), 0);
    } else {
      ASSERT_EQ(unsetenv("DEBIAN_FRONTEND"), 0);
    }
    std::string output;
    EXPECT_EQ(
        context.Run(BuildInstallCmd(PackageManager::Apt, {"bareos-director"}),
                    [&output](std::string_view line, std::string_view) {
                      output += line;
                    }),
        0)
        << output;
    const char* current = getenv("DEBIAN_FRONTEND");
    if (inherited) {
      EXPECT_STREQ(current, inherited);
    } else {
      EXPECT_EQ(current, nullptr);
    }
  }
  if (original_frontend) {
    EXPECT_EQ(setenv("DEBIAN_FRONTEND", original_frontend->c_str(), 1), 0);
  } else {
    EXPECT_EQ(unsetenv("DEBIAN_FRONTEND"), 0);
  }
}

TEST(BareosSetupBrowserLauncher, ReportsFailureWhenAvailableLaunchersFail)
{
  FakeToolPath tools({"xdg-open", "open", "sensible-browser"}, false);
  tools.SetToolScript("xdg-open", "exit 1\n");
  tools.SetToolScript("open", "exit 1\n");
  tools.SetToolScript("sensible-browser", "exit 1\n");
  SetupContext context;

  EXPECT_TRUE(context.IsToolAvailable(SetupTool::XdgOpen));
  EXPECT_TRUE(context.IsToolAvailable(SetupTool::Open));
  EXPECT_TRUE(context.IsToolAvailable(SetupTool::SensibleBrowser));
  EXPECT_FALSE(TryOpenBrowser(context, "http://127.0.0.1:19101/?token=test"));
}

TEST(BareosSetupUnattended, RejectsInvalidOptionsBeforeExecutingCommands)
{
  FakeToolPath tools({"curl", "bash", "apt-get", "systemctl"});
  SetupContext context;
  UnattendedSetupOptions options;
  options.override_repository_urls
      = {"https://ci.example/Debian_12/", "https://ci.example/Debian_13"};
  EXPECT_EQ(RunFixtureUnattended(context, options), 1);
  options.override_repository_urls = {"https://ci.example/Debian_12/"};
  EXPECT_EQ(RunFixtureUnattended(context, options), 1);
  options.override_repository_urls = {"http://ci.example/Debian_12"};
  EXPECT_EQ(RunFixtureUnattended(context, options), 1);
  options.override_repository_urls = {"https://ci.example/Debian_12"};
  options.extra_packages = {"--allow-unauthenticated"};
  EXPECT_EQ(RunFixtureUnattended(context, options), 1);
  EXPECT_TRUE(tools.LoggedCommands().empty());
}

TEST(BareosSetupUnattended, UsesCommunityRepositoryWithoutOverrideOrPrompts)
{
  const auto os = TestOs();
  SetupContext context(true);
  UnattendedSetupOptions options;
  testing::internal::CaptureStdout();
  const int result = RunFixtureUnattended(context, options);
  const auto output = testing::internal::GetCapturedStdout();
  EXPECT_EQ(result, 0);
  EXPECT_NE(output.find("https://download.bareos.org/current/"
                        + BuildRepoOsPath(os.distro, os.version)
                        + "/add_bareos_repositories.sh"),
            std::string::npos);
  EXPECT_EQ(output.find("override the helper's URL"), std::string::npos);
  EXPECT_EQ(output.find("Repository (community/subscription)"),
            std::string::npos);
}

TEST(BareosSetupUnattended, ReportsRepositoryDownloadFailure)
{
  const auto os = TestOs();
  FakeToolPath tools({"curl", "bash"});
  tools.SetToolScript("curl", "echo \"curl $*\" >> '"
                                  + (tools.directory() / "log.txt").string()
                                  + "'\nexit 1\n");
  SetupContext context;
  UnattendedSetupOptions options;
  testing::internal::CaptureStderr();
  const int result = RunFixtureUnattended(context, options);
  const auto error = testing::internal::GetCapturedStderr();
  EXPECT_NE(result, 0);
  EXPECT_NE(error.find(BuildRepoOsPath(os.distro, os.version)),
            std::string::npos);
  EXPECT_NE(error.find("network connectivity"), std::string::npos);
  const auto commands = tools.LoggedCommands();
  ASSERT_EQ(commands.size(), 1);
  EXPECT_NE(commands[0].find("add_bareos_repositories.sh"), std::string::npos);
  EXPECT_EQ(commands[0].find("--head"), std::string::npos);
}

TEST(BareosSetupUnattended, RunsUnmodifiedHelperWithoutUrlAssignment)
{
  const auto os = TestOs();
  FakeToolPath tools({"curl", "apt-get", "dnf", "yum", "zypper", "systemctl",
                      "su", "postgresql-setup"});
  tools.SetToolScript("curl", R"(
while [ "$#" -gt 0 ]; do
  if [ "$1" = --output ]; then
    printf '%s\n' '#!/bin/sh' 'echo unchanged-helper' > "$2"
    exit 0
  fi
  shift
done
exit 0
)");
  // Leave bash real so the downloaded script is actually executed.
  SetupContext context;
  const auto marker = context.CreateTemporaryFile("unmodified-helper-test");
  tools.SetToolScript("systemctl",
                      "echo PGDATA=" + marker.parent_path().string() + "\n");
  UnattendedSetupOptions options;
  options.webui = false;
  testing::internal::CaptureStdout();
  const int result = RunFixtureUnattended(context, options);
  const auto output = testing::internal::GetCapturedStdout();
  // Stop at PostgreSQL initialization rather than touching a real cluster.
  EXPECT_EQ(result, 1);
  EXPECT_NE(output.find("unchanged-helper"), std::string::npos);
  EXPECT_EQ(output.find("Repository helper has no URL assignment"),
            std::string::npos);
  context.Remove(marker);
}

TEST(BareosSetupUnattended, DryRunInstallsFullServerWithoutPrompts)
{
  SetupContext context(true);
  UnattendedSetupOptions options;
  options.override_repository_urls = {"https://ci.example/build/Debian_12"};
  options.extra_packages = {"bareos-storage-droplet"};
  testing::internal::CaptureStdout();
  const int result = RunFixtureUnattended(context, options);
  const auto output = testing::internal::GetCapturedStdout();
  EXPECT_EQ(result, 0) << output;
  EXPECT_NE(output.find("--proto-redir =https"), std::string::npos);
  EXPECT_NE(output.find("--max-time 60"), std::string::npos);
  EXPECT_NE(output.find("bareos-storage-droplet"), std::string::npos);
  EXPECT_NE(output.find("bareos-webui-proxy"), std::string::npos);
  EXPECT_NE(output.find("is-active"), std::string::npos);
  EXPECT_EQ(output.find("Repository (community/subscription)"),
            std::string::npos);
  EXPECT_EQ(output.find("Initial WebUI password:"), std::string::npos);
}

TEST(BareosSetupUnattended, SimulatesSupportedPlatforms)
{
  for (const auto manager :
       {PackageManager::Apt, PackageManager::Dnf, PackageManager::Zypper}) {
    SCOPED_TRACE(PackageManagerName(manager));
    SetupContext context(true);
    UnattendedSetupOptions options;
    options.webui = false;
    testing::internal::CaptureStdout();
    const int result = RunFixtureUnattended(context, options, TestOs(manager));
    const auto output = testing::internal::GetCapturedStdout();
    ASSERT_EQ(result, 0) << output;
    EXPECT_NE(output.find(BuildRepoOsPath(TestOs(manager).distro,
                                          TestOs(manager).version)),
              std::string::npos);
    const auto bareos = output.find("bareos-filedaemon");
    const auto service = output.find("systemctl enable --now postgresql");
    const auto daemons = output.find("systemctl enable --now bareos-");
    ASSERT_NE(bareos, std::string::npos);
    ASSERT_NE(service, std::string::npos);
    ASSERT_NE(daemons, std::string::npos);
    EXPECT_LT(service, daemons);
    if (manager == PackageManager::Apt) {
      const auto postgres = output.find("apt-get install -y postgresql");
      ASSERT_NE(postgres, std::string::npos);
      EXPECT_LT(postgres, service);
      EXPECT_LT(service, bareos);
    } else {
      EXPECT_NE(output.find("postgresql-server"), std::string::npos);
    }
  }
}

TEST(BareosSetupUnattended, CanOmitWebUiWithoutOmittingCatalogOrDaemons)
{
  SetupContext context(true);
  UnattendedSetupOptions options;
  options.override_repository_urls = {"https://ci.example/build/EL_9"};
  options.webui = false;
  testing::internal::CaptureStdout();
  const int result = RunFixtureUnattended(context, options);
  const auto output = testing::internal::GetCapturedStdout();
  EXPECT_EQ(result, 0);
  EXPECT_NE(output.find("postgresql"), std::string::npos);
  EXPECT_NE(output.find("bareos-director"), std::string::npos);
  EXPECT_NE(output.find("is-active"), std::string::npos);
  EXPECT_EQ(output.find("bareos-webui"), std::string::npos);
  EXPECT_EQ(output.find("admin.conf"), std::string::npos);
}

TEST(BareosSetupUnattended, CanDisableTapeWithoutChangingOtherPackages)
{
  SetupContext context(true);
  UnattendedSetupOptions options;
  options.override_repository_urls = {"https://ci.example/build/EL_9"};
  options.tape.enabled = false;
  options.extra_packages = {"bareos"};
  testing::internal::CaptureStdout();
  EXPECT_EQ(RunFixtureUnattended(context, options), 0);
  const auto output = testing::internal::GetCapturedStdout();
  EXPECT_EQ(output.find("dnf install -y bareos-filedaemon bareos-director "
                        "bareos-storage bareos-storage-tape"),
            std::string::npos);
  std::istringstream lines(output);
  std::string line;
  while (std::getline(lines, line)) {
    if (line.find("install") != std::string::npos
        && line.find("[preview]") != std::string::npos) {
      EXPECT_EQ(line.find("bareos-storage-tape"), std::string::npos);
    }
  }
  EXPECT_NE(output.find("bareos-storage-dedupable"), std::string::npos);
  EXPECT_NE(output.find("postgresql"), std::string::npos);
  for (const auto& package :
       {"bareos-storage-tape", "bareos-storage-tape.x86_64",
        "bareos-storage-tape-25.0.0-1.x86_64.rpm"}) {
    options.extra_packages = {package};
    testing::internal::CaptureStdout();
    const int result = RunFixtureUnattended(context, options);
    const auto explicit_output = testing::internal::GetCapturedStdout();
    EXPECT_EQ(result, 0);
    EXPECT_NE(explicit_output.find(package), std::string::npos);
  }
  options.extra_packages.clear();
  options.tape.allow_repositories = true;
  EXPECT_EQ(RunFixtureUnattended(context, options), 1);
}

TEST(BareosSetupTape, BuildsOnlyVerifiedVendorRepositoryCommands)
{
  OsInfo os;
  os.distro = "rhel";
  os.version = "9.4";
  os.arch = "x86_64";
  EXPECT_EQ(BuildTapeRepositoryCommands(os),
            (std::vector<SetupCommand>{
                {SetupTool::SubscriptionManager,
                 {"repos", "--enable=rhel-9-for-x86_64-baseos-rpms",
                  "--enable=rhel-9-for-x86_64-appstream-rpms"}}}));
  os.distro = "sles";
  os.version = "15.6";
  EXPECT_EQ(BuildTapeRepositoryCommands(os),
            (std::vector<SetupCommand>{
                {SetupTool::SuseConnect, {"-p", "PackageHub/15.6/x86_64"}}}));
  os.version = "16";
  EXPECT_THROW(BuildTapeRepositoryCommands(os), std::runtime_error);
  os.distro = "rocky";
  os.version = "9";
  EXPECT_THROW(BuildTapeRepositoryCommands(os), std::runtime_error);
  os.distro = "rhel";
  os.arch = "unknown";
  EXPECT_THROW(BuildTapeRepositoryCommands(os), std::runtime_error);
}

TEST(BareosSetupTape, SkipsPreparationWithoutTapeOrRepositoryConsent)
{
  FakeToolPath tools({"dnf", "rpm", "subscription-manager"});
  SetupContext context;
  OsInfo os;
  os.pkg_mgr = PackageManager::Dnf;
  TapeSupportOptions options;
  const auto output = [](std::string_view, std::string_view) {};
  EXPECT_EQ(PrepareTapeSupport(context, os, options, output), 0);
  for (const auto manager : {PackageManager::Apt, PackageManager::Dnf,
                             PackageManager::Yum, PackageManager::Zypper}) {
    os.pkg_mgr = manager;
    options = {false, false};
    EXPECT_EQ(PrepareTapeSupport(context, os, options, output), 0);
  }
  EXPECT_TRUE(tools.LoggedCommands().empty());
}

TEST(BareosSetupTape, AddsRepositoriesOnlyForMissingDependenciesWithConsent)
{
  FakeToolPath tools({"dnf", "rpm", "subscription-manager"});
  SetupContext context;
  OsInfo os;
  os.distro = "rhel";
  os.version = "9.4";
  os.arch = "x86_64";
  os.pkg_mgr = PackageManager::Dnf;
  TapeSupportOptions options{true, true};
  const auto marker = context.CreateTemporaryFile("tape-repository-test");
  std::filesystem::remove(marker);
  const auto output = [](std::string_view, std::string_view) {};
  tools.SetToolScript("rpm", "printf 'mt-st\\nmtx\\n'\n");
  EXPECT_EQ(PrepareTapeSupport(context, os, options, output), 0);
  EXPECT_TRUE(tools.LoggedCommands().empty());

  tools.SetToolScript("rpm", "exit 0\n");
  tools.SetToolScript("dnf",
                      "if [ \"$2\" = repoquery ]; then "
                      "printf 'mt-st\\nmtx\\n'; fi\n");
  EXPECT_EQ(PrepareTapeSupport(context, os, options, output), 0);
  EXPECT_TRUE(tools.LoggedCommands().empty());

  // Queries return no providers until the vendor repository is enabled.
  tools.SetToolScript("dnf", "if [ \"$2\" = repoquery ] && [ -e '"
                                 + marker.string()
                                 + "' ]; then printf 'mt-st\\nmtx\\n'; fi\n");
  tools.SetToolScript("subscription-manager",
                      "touch '" + marker.string() + "'\n");
  EXPECT_EQ(PrepareTapeSupport(context, os, options, output), 0);
  ASSERT_TRUE(std::filesystem::exists(marker));
  std::filesystem::remove(marker);

  tools.SetToolScript("subscription-manager", "exit 19\n");
  EXPECT_EQ(PrepareTapeSupport(context, os, options, output), 1);
  tools.SetToolScript("subscription-manager", "exit 0\n");
  // A successful repository command without providers must still fail.
  EXPECT_EQ(PrepareTapeSupport(context, os, options, output), 1);
  tools.SetToolScript("rpm", "exit 2\n");
  EXPECT_EQ(PrepareTapeSupport(context, os, options, output), 1);
  tools.SetToolScript("rpm", "exit 0\n");
  tools.SetToolScript("dnf", "exit 23\n");
  EXPECT_EQ(PrepareTapeSupport(context, os, options, output), 1);
  context.Remove(marker);
}

TEST(BareosSetupTape, QueriesAndRefreshesRepositoriesNonInteractively)
{
  for (const auto& [manager, tool] : {std::pair{PackageManager::Dnf, "dnf"},
                                      std::pair{PackageManager::Yum, "yum"}}) {
    FakeToolPath tools({tool, "rpm", "subscription-manager"});
    SetupContext context;
    OsInfo os;
    os.distro = "rhel";
    os.version = "9.4";
    os.arch = "x86_64";
    os.pkg_mgr = manager;
    TapeSupportOptions options{true, true};
    const auto marker = tools.directory() / "enabled";
    tools.SetToolScript(
        tool,
        "case \" $* \" in *\" -y \"*) ;; *) exit 1 ;; esac\n"
        "case \" $* \" in *\" repoquery \"*) "
        "if [ -f '"
            + marker.string()
            + "' ]; then printf 'mt-st\\nmtx\\n'; "
              "else printf 'mt-st\\n'; fi ;; esac\n");
    tools.SetToolScript("subscription-manager",
                        "touch '" + marker.string() + "'\n");
    const auto output = [](std::string_view, std::string_view) {};
    EXPECT_EQ(PrepareTapeSupport(context, os, options, output), 0);
    EXPECT_TRUE(std::filesystem::exists(marker));
  }
}

TEST(BareosSetupTape, RetainsSuseFallbackOnlyWithoutRepositoryConsent)
{
  FakeToolPath tools({"zypper", "SUSEConnect"});
  SetupContext context;
  OsInfo os;
  os.distro = "sles";
  os.version = "15.6";
  os.arch = "x86_64";
  os.pkg_mgr = PackageManager::Zypper;
  tools.SetToolScript("zypper", "exit 104\n");
  const auto output = [](std::string_view, std::string_view) {};
  TapeSupportOptions options;
  EXPECT_EQ(PrepareTapeSupport(context, os, options, output), 0);
  EXPECT_FALSE(options.enabled);
  tools.SetToolScript("zypper", "exit 7\n");
  options = {};
  std::string error;
  EXPECT_NE(
      PrepareTapeSupport(context, os, options,
                         [&](std::string_view line, std::string_view stream) {
                           if (stream == "stderr") error += line;
                         }),
      0);
  EXPECT_TRUE(options.enabled);
  EXPECT_NE(error.find("Cannot query tape dependencies"), std::string::npos);
  tools.SetToolScript("zypper", "exit 104\n");
  options = {true, true};
  // Refresh failure is not a dependency-absence fallback.
  EXPECT_EQ(PrepareTapeSupport(context, os, options, output), 1);
  EXPECT_TRUE(options.enabled);
  tools.SetToolScript("zypper",
                      "if [ \"$2\" = refresh ]; then exit 0; fi\nexit 104\n");
  tools.SetToolScript("SUSEConnect", "exit 19\n");
  EXPECT_EQ(PrepareTapeSupport(context, os, options, output), 1);
  tools.SetToolScript("zypper", "exit 0\n");
  tools.SetToolScript("SUSEConnect", "exit 19\n");
  EXPECT_EQ(PrepareTapeSupport(context, os, options, output), 0);
  tools.SetToolScript(
      "zypper",
      "if [ \"$2\" = refresh ] || "
      "[ -f \"$(dirname \"$0\")/SUSEConnect.enabled\" ]; then exit 0; fi\n"
      "exit 104\n");
  tools.SetToolScript("SUSEConnect", "touch \"$0.enabled\"\n");
  EXPECT_EQ(PrepareTapeSupport(context, os, options, output), 0);
}

TEST(BareosSetupTape, DisablesTapeAfterSuseFallback)
{
  FakeToolPath tools({"zypper", "SUSEConnect"});
  SetupContext context;
  OsInfo os;
  os.distro = "sles";
  os.version = "15.6";
  os.arch = "x86_64";
  os.pkg_mgr = PackageManager::Zypper;
  tools.SetToolScript("zypper", "exit 104\n");
  TapeSupportOptions options{true, false};

  EXPECT_EQ(PrepareTapeSupport(context, os, options,
                               [](std::string_view, std::string_view) {}),
            0);
  EXPECT_FALSE(options.enabled);
}

TEST(BareosSetupTape, PreviewsRepositoryChangesWithoutExecution)
{
  FakeToolPath tools({"dnf", "rpm", "subscription-manager"});
  SetupContext context(true);
  OsInfo os;
  os.distro = "rhel";
  os.version = "10";
  os.arch = "aarch64";
  os.pkg_mgr = PackageManager::Dnf;
  TapeSupportOptions options{true, true};
  std::string output;
  EXPECT_EQ(PrepareTapeSupport(context, os, options,
                               [&](std::string_view line, std::string_view) {
                                 output += std::string(line) + "\n";
                               }),
            0);
  EXPECT_NE(output.find("availability was not checked"), std::string::npos);
  EXPECT_NE(output.find("[preview, if dependencies remain unavailable]"),
            std::string::npos);
  EXPECT_NE(output.find("subscription-manager repos"), std::string::npos);
  EXPECT_TRUE(tools.LoggedCommands().empty());
}

TEST(BareosSetupTape, DryRunDoesNotAssumeDependenciesAreMissing)
{
  FakeToolPath tools({"dnf", "rpm", "zypper"});
  SetupContext context(true);
  OsInfo os;
  os.distro = "fedora";
  os.version = "44";
  os.arch = "x86_64";
  os.pkg_mgr = PackageManager::Dnf;
  TapeSupportOptions options{true, true};
  std::string output;
  const auto collect = [&](std::string_view line, std::string_view) {
    output += std::string(line) + "\n";
  };
  EXPECT_EQ(PrepareTapeSupport(context, os, options, collect), 0);
  EXPECT_TRUE(options.enabled);
  EXPECT_NE(output.find("availability was not checked"), std::string::npos);
  EXPECT_NE(output.find("no approved automatic repository mapping"),
            std::string::npos);
  EXPECT_EQ(output.find("subscription-manager"), std::string::npos);

  output.clear();
  os.pkg_mgr = PackageManager::Zypper;
  options = {true, false};
  EXPECT_EQ(PrepareTapeSupport(context, os, options, collect), 0);
  EXPECT_TRUE(options.enabled);
  EXPECT_NE(output.find("availability was not checked"), std::string::npos);
  EXPECT_TRUE(tools.LoggedCommands().empty());
}

TEST(BareosSetupUnattended, StopsIfRepositoryDownloadFails)
{
  FakeToolPath tools(
      {"curl", "bash", "apt-get", "dnf", "yum", "zypper", "systemctl"});
  tools.SetToolScript("curl", "exit 23\n");
  SetupContext context;
  UnattendedSetupOptions options;
  options.override_repository_urls = {"https://ci.example/build/Debian_12"};
  EXPECT_EQ(RunFixtureUnattended(context, options), 1);
  EXPECT_TRUE(tools.LoggedCommands().empty());
}

TEST(BareosSetupUnattended, StopsIfRepositoryHelperCannotBeRewritten)
{
  FakeToolPath tools(
      {"curl", "bash", "apt-get", "dnf", "yum", "zypper", "systemctl"});
  SetupContext context;
  UnattendedSetupOptions options;
  options.override_repository_urls = {"https://ci.example/build/Debian_12"};
  EXPECT_EQ(RunFixtureUnattended(context, options), 1);
  ASSERT_EQ(tools.LoggedCommands().size(), 1);
  EXPECT_TRUE(tools.LoggedCommands().front().starts_with("curl "));
}

TEST(BareosSetupUnattended, RunsRepositoryPackagesCatalogAndDaemonSteps)
{
  FakeToolPath tools({"curl", "bash", "apt-get", "dnf", "yum", "zypper",
                      "systemctl", "su", "postgresql-setup", "bareos-dir"});
  tools.SetToolScript("curl", "printf 'URL=\"https://example/repo\"\\n'\n");
  SetupContext context;
  UnattendedSetupOptions options;
  options.override_repository_urls = {"https://ci.example/build/EL_9"};
  options.webui = false;
  EXPECT_EQ(
      RunFixtureUnattendedWithPaths(
          context, options, (tools.directory() / "catalog-marker").string(),
          (tools.directory() / "admin.conf").string()),
      0);
  const auto commands = tools.LoggedCommands();
  ASSERT_FALSE(commands.empty());
  EXPECT_TRUE(commands.front().starts_with("bash "));
  EXPECT_NE(std::find(commands.begin(), commands.end(),
                      "systemctl enable --now postgresql"),
            commands.end());
  EXPECT_TRUE(
      std::any_of(commands.begin(), commands.end(), [](const auto& command) {
        return command.find("/postgresql-setup") != std::string::npos;
      }));
  EXPECT_TRUE(
      std::any_of(commands.begin(), commands.end(), [](const auto& command) {
        return command.find("install") != std::string::npos
               && command.find("bareos-director") != std::string::npos;
      }));
  EXPECT_FALSE(std::filesystem::exists(commands.front().substr(5)));
}

TEST(BareosSetupUnattended, ValidatesCatalogBeforeWritingMarker)
{
  const auto manager = TestOs().pkg_mgr;
  const bool has_scripts = !BuildCatalogInitScripts(manager).empty();
  for (const bool initialize_success : {false, true}) {
    if (initialize_success && !has_scripts) continue;
    SCOPED_TRACE(initialize_success);
    const std::string manager_tool = manager == PackageManager::Apt
                                         ? "apt-get"
                                         : PackageManagerName(manager);
    FakeToolPath tools({"curl", "bash", manager_tool, "systemctl", "su",
                        "postgresql-setup", "bareos-dir", "install"});
    tools.SetToolScript("curl", "printf 'URL=\"https://example/repo\"\\n'\n");
    const auto initialized = tools.directory() / "initialized";
    const auto checks = tools.directory() / "checks";
    tools.SetToolScript(
        "bareos-dir",
        "echo check >> '" + checks.string() + "'\n"
            + (initialize_success ? "test -e '" + initialized.string() + "'\n"
                                  : "exit 1\n"));
    tools.SetToolScript("su", "touch '" + initialized.string() + "'\n");
    tools.SetToolScript("install", "touch \"$5\"\n");
    SetupContext context;
    UnattendedSetupOptions options;
    options.override_repository_urls = {"https://ci.example/build/EL_9"};
    options.webui = false;
    const auto marker = tools.directory() / "catalog-marker";
    const int result = RunFixtureUnattendedWithPaths(
        context, options, marker.string(),
        (tools.directory() / "admin.conf").string());
    EXPECT_EQ(result, initialize_success ? 0 : 1);
    EXPECT_EQ(std::filesystem::exists(marker), initialize_success);
    std::ifstream check_log(checks);
    EXPECT_EQ(std::count(std::istreambuf_iterator<char>(check_log),
                         std::istreambuf_iterator<char>(), '\n'),
              2);
  }
}

TEST(BareosSetupUnattended, ConfiguresWebUiWithoutPrintingAdminPassword)
{
  FakeToolPath tools({"curl",      "bash",       "apt-get",
                      "dnf",       "yum",        "zypper",
                      "systemctl", "su",         "postgresql-setup",
                      "install",   "chown",      "a2enmod",
                      "a2ensite",  "a2enflag",   "openssl",
                      "chmod",     "setfacl",    "bareos-dir",
                      "sh",        "getenforce", "setsebool"});
  tools.SetToolScript("getenforce", "echo Permissive\n");
  tools.SetToolScript("curl", "printf 'URL=\"https://example/repo\"\\n'\n");
  tools.SetToolScript("sh", "echo \"$*\" >> '"
                                + (tools.directory() / "shell.log").string()
                                + "'\nexec /bin/sh \"$@\"\n");
  SetupContext context;
  const auto config_path = tools.directory() / "admin.conf";
  UnattendedSetupOptions options;
  options.override_repository_urls = {"https://ci.example/build/EL_9"};
  testing::internal::CaptureStdout();
  testing::internal::CaptureStderr();
  const int result = RunFixtureUnattendedWithPaths(
      context, options, (tools.directory() / "catalog-marker").string(),
      config_path.string());
  const auto output = testing::internal::GetCapturedStdout();
  const auto error_output = testing::internal::GetCapturedStderr();
  EXPECT_EQ(result, 0) << output << error_output;
  EXPECT_EQ(error_output.find("Setup did not complete"), std::string::npos);
  EXPECT_EQ(output.find("Initial WebUI password:"), std::string::npos);
  EXPECT_EQ(output.find("Password ="), std::string::npos);
  EXPECT_NE(output.find("not printed in unattended logs"), std::string::npos);
  const auto commands = tools.LoggedCommands();
  EXPECT_NE(std::find(commands.begin(), commands.end(),
                      "systemctl is-active bareos-webui-proxy"),
            commands.end());
  std::ifstream config(config_path);
  const std::string content((std::istreambuf_iterator<char>(config)),
                            std::istreambuf_iterator<char>());
  EXPECT_NE(content.find("Profile = \"webui-admin\""), std::string::npos)
      << output << error_output;
  std::ifstream shell_log(tools.directory() / "shell.log");
  const std::string shell_commands((std::istreambuf_iterator<char>(shell_log)),
                                   std::istreambuf_iterator<char>());
  EXPECT_NE(shell_commands.find("test ! -e \"$1\" bareos-setup "
                                + config_path.string()),
            std::string::npos);
  EXPECT_EQ(shell_commands.find(SetupAdminConfigPath()), std::string::npos);
}

TEST(BareosSetupUnattended, PropagatesServiceVerificationFailure)
{
  FakeToolPath tools({"curl", "bash", "apt-get", "dnf", "yum", "zypper",
                      "systemctl", "su", "postgresql-setup", "bareos-dir"});
  tools.SetToolScript("curl", "printf 'URL=\"https://example/repo\"\\n'\n");
  tools.SetToolScript("systemctl",
                      "if [ \"$1\" = is-active ]; then exit 9; fi\nexit 0\n");
  SetupContext context;
  UnattendedSetupOptions options;
  options.override_repository_urls = {"https://ci.example/build/EL_9"};
  options.webui = false;
  const auto catalog_marker = (tools.directory() / "catalog-marker").string();
  testing::internal::CaptureStderr();
  const int result = RunFixtureUnattendedWithPaths(
      context, options, catalog_marker,
      (tools.directory() / "admin.conf").string());
  const auto output = testing::internal::GetCapturedStderr();
  EXPECT_EQ(result, 1);
  EXPECT_NE(output.find("Command failed (exit 9): systemctl is-active"),
            std::string::npos);
}

TEST(BareosSetupUnattended, ReportsAdminConfigurationWriteFailure)
{
  FakeToolPath tools({"curl", "bash", "apt-get", "dnf", "yum", "zypper",
                      "systemctl", "su", "postgresql-setup", "sh", "install",
                      "chown", "a2enmod", "a2ensite", "a2enflag", "openssl",
                      "chmod", "cat", "bareos-dir"});
  tools.SetToolScript("curl", "printf 'URL=\"https://example/repo\"\\n'\n");
  tools.SetToolScript("sh",
                      "if [ \"$2\" = 'test ! -e \"$1\"' ]; then exit 0; fi\n"
                      "case \"$2\" in *'service=$1'*) exit 0 ;; esac\n"
                      "while IFS= read -r line; do :; done\nexit 19\n");
  SetupContext context;
  UnattendedSetupOptions options;
  options.override_repository_urls = {"https://ci.example/build/EL_9"};
  const auto config_path = (tools.directory() / "admin.conf").string();
  testing::internal::CaptureStderr();
  const int result = RunFixtureUnattendedWithPaths(
      context, options, (tools.directory() / "catalog-marker").string(),
      config_path);
  const auto output = testing::internal::GetCapturedStderr();
  EXPECT_EQ(result, 1);
  EXPECT_NE(output.find("Command failed (exit 19): sh"), std::string::npos);
  EXPECT_EQ(output.find("Password ="), std::string::npos);
  EXPECT_NE(output.find(config_path), std::string::npos);
  EXPECT_NE(output.find("may have been created"), std::string::npos);
}

TEST(BareosSetupUnattended, RemovesCreatedAdminConfigAfterWebUiSetupFailure)
{
  FakeToolPath tools({"curl",       "bash",     "apt-get",
                      "dnf",        "yum",      "zypper",
                      "systemctl",  "su",       "postgresql-setup",
                      "install",    "chown",    "a2enmod",
                      "a2ensite",   "a2enflag", "openssl",
                      "chmod",      "setfacl",  "bareos-dir",
                      "getenforce", "setsebool"});
  tools.SetToolScript("getenforce", "echo Permissive\n");
  tools.SetToolScript("curl", "printf 'URL=\"https://example/repo\"\\n'\n");
  const auto config_path = tools.directory() / "admin.conf";
  const auto saved_config_path = tools.directory() / "saved-admin.conf";
  tools.SetToolScript("systemctl", "if [ \"$1\" = is-active ]; then cp '"
                                       + config_path.string() + "' '"
                                       + saved_config_path.string()
                                       + "'; exit 9; fi\nexit 0\n");
  SetupContext context;
  UnattendedSetupOptions options;
  options.override_repository_urls = {"https://ci.example/build/EL_9"};
  testing::internal::CaptureStdout();
  testing::internal::CaptureStderr();
  const int result = RunFixtureUnattendedWithPaths(
      context, options, (tools.directory() / "catalog-marker").string(),
      config_path.string());
  const auto output = testing::internal::GetCapturedStdout();
  const auto errors = testing::internal::GetCapturedStderr();
  EXPECT_EQ(result, 1) << output << errors;
  EXPECT_FALSE(std::filesystem::exists(config_path)) << errors;
  EXPECT_NE(errors.find("not rolled back"), std::string::npos);
  std::ifstream saved_config(saved_config_path);
  const std::string content((std::istreambuf_iterator<char>(saved_config)),
                            std::istreambuf_iterator<char>());
  const auto password_start = content.find("Password = \"");
  ASSERT_NE(password_start, std::string::npos);
  const auto first = password_start + std::string_view("Password = \"").size();
  const auto last = content.find('"', first);
  ASSERT_NE(last, std::string::npos);
  const auto password = content.substr(first, last - first);
  ASSERT_FALSE(password.empty());
  EXPECT_EQ(output.find(password), std::string::npos);
  EXPECT_EQ(errors.find(password), std::string::npos);

  tools.SetToolScript("systemctl", "exit 0\n");
  EXPECT_EQ(
      RunFixtureUnattendedWithPaths(
          context, options, (tools.directory() / "catalog-marker").string(),
          config_path.string()),
      0);
  EXPECT_TRUE(std::filesystem::exists(config_path));
}

TEST(BareosSetupUnattended, PreservesChangedAdminConfigAfterSetupFailure)
{
  for (const bool replace : {false, true}) {
    SCOPED_TRACE(replace);
    FakeToolPath tools({"curl",       "bash",     "apt-get",
                        "dnf",        "yum",      "zypper",
                        "systemctl",  "su",       "postgresql-setup",
                        "install",    "chown",    "a2enmod",
                        "a2ensite",   "a2enflag", "openssl",
                        "chmod",      "setfacl",  "bareos-dir",
                        "getenforce", "setsebool"});
    tools.SetToolScript("getenforce", "echo Permissive\n");
    tools.SetToolScript("curl", "printf 'URL=\"https://example/repo\"\\n'\n");
    const auto config_path = tools.directory() / "admin.conf";
    const auto change
        = replace ? "cp '" + config_path.string() + "' '" + config_path.string()
                        + ".replacement' && mv '" + config_path.string()
                        + ".replacement' '" + config_path.string() + "'"
                  : "printf 'administrator changed this file\\n' > '"
                        + config_path.string() + "'";
    tools.SetToolScript("systemctl", "if [ \"$1\" = is-active ]; then\n  "
                                         + change + "\n  exit 9\nfi\nexit 0\n");
    SetupContext context;
    UnattendedSetupOptions options;
    options.override_repository_urls = {"https://ci.example/build/EL_9"};
    testing::internal::CaptureStderr();
    const int result = RunFixtureUnattendedWithPaths(
        context, options, (tools.directory() / "catalog-marker").string(),
        config_path.string());
    const auto errors = testing::internal::GetCapturedStderr();
    EXPECT_EQ(result, 1);
    EXPECT_TRUE(std::filesystem::exists(config_path));
    std::ifstream config(config_path);
    const std::string content((std::istreambuf_iterator<char>(config)),
                              std::istreambuf_iterator<char>());
    if (replace) {
      EXPECT_NE(content.find("Profile = \"webui-admin\""), std::string::npos);
    } else {
      EXPECT_EQ(content, "administrator changed this file\n");
    }
    EXPECT_NE(errors.find(config_path.string()), std::string::npos);
  }
}

TEST(BareosSetupUnattended, PreservesExistingAdminConfig)
{
  FakeToolPath tools({"curl", "bash", "apt-get", "dnf", "yum", "zypper",
                      "systemctl", "su", "postgresql-setup", "install", "chown",
                      "a2enmod", "a2ensite", "a2enflag", "openssl", "chmod",
                      "setfacl", "bareos-dir"});
  tools.SetToolScript("curl", "printf 'URL=\"https://example/repo\"\\n'\n");
  const auto config_path = tools.directory() / "admin.conf";
  std::ofstream(config_path) << "existing administrator configuration\n";
  SetupContext context;
  UnattendedSetupOptions options;
  options.override_repository_urls = {"https://ci.example/build/EL_9"};
  testing::internal::CaptureStderr();
  const int result = RunFixtureUnattendedWithPaths(
      context, options, (tools.directory() / "catalog-marker").string(),
      config_path.string());
  const auto errors = testing::internal::GetCapturedStderr();
  EXPECT_EQ(result, 1);
  std::ifstream config(config_path);
  const std::string content((std::istreambuf_iterator<char>(config)),
                            std::istreambuf_iterator<char>());
  EXPECT_EQ(content, "existing administrator configuration\n");
  EXPECT_NE(errors.find("Refusing to continue"), std::string::npos);
}

TEST(BareosSetupUnattended, PropagatesPackageInstallationFailure)
{
  FakeToolPath tools({"curl", "bash", "apt-get", "dnf", "yum", "zypper",
                      "systemctl", "su", "postgresql-setup"});
  tools.SetToolScript("curl", "printf 'URL=\"https://example/repo\"\\n'\n");
  for (const auto* tool : {"apt-get", "dnf", "yum", "zypper"}) {
    tools.SetToolScript(tool,
                        "echo \"" + std::string(tool) + " $*\" >> '"
                            + (tools.directory() / "log.txt").string()
                            + "'\ncase \" $* \" in *' install '*) exit 17;; "
                              "esac\nexit 0\n");
  }
  SetupContext context;
  UnattendedSetupOptions options;
  options.override_repository_urls = {"https://ci.example/build/EL_9"};
  options.webui = false;
  EXPECT_EQ(RunFixtureUnattended(context, options), 1);
  const auto commands = tools.LoggedCommands();
  EXPECT_TRUE(
      std::any_of(commands.begin(), commands.end(), [](const auto& command) {
        return command.find(" install ") != std::string::npos
               && command.find("bareos-director") != std::string::npos;
      }));
  EXPECT_FALSE(
      std::any_of(commands.begin(), commands.end(), [](const auto& command) {
        return command.find("is-active") != std::string::npos
               || command.find("create_bareos_database") != std::string::npos;
      }));
}

TEST(BareosSetupBoris, SelectsArtworkUsingLocalePrecedence)
{
  const auto ascii = BorisArtwork("C", "", "");
  const auto utf8 = BorisArtwork("C.UTF-8", "", "");
  EXPECT_NE(ascii, utf8);
  EXPECT_EQ(BorisArtwork("", "", ""), ascii);
  EXPECT_EQ(BorisArtwork("POSIX", "", "en_US.UTF-8"), ascii);
  EXPECT_EQ(BorisArtwork("C", "en_US.UTF-8", "en_US.UTF-8"), ascii);
  EXPECT_EQ(BorisArtwork("", "C", "en_US.UTF-8"), ascii);
  EXPECT_EQ(BorisArtwork("", "en_US.utf8", "C"), utf8);
  EXPECT_EQ(BorisArtwork("", "", "en_US.UTF-8"), utf8);
  EXPECT_EQ(BorisArtwork("en_US.UtF-8@modifier", "C", "C"), utf8);
  EXPECT_EQ(BorisArtwork("UTF8", "", ""), utf8);
  EXPECT_EQ(BorisArtwork("en_US", "", ""), ascii);
  EXPECT_EQ(BorisArtwork("en_US.ISO-8859-1", "", ""), ascii);
  EXPECT_EQ(BorisArtwork("en_US.UTF-8-invalid", "", ""), ascii);
  EXPECT_TRUE(std::all_of(ascii.begin(), ascii.end(),
                          [](unsigned char c) { return c < 128; }));
  EXPECT_EQ(std::count(ascii.begin(), ascii.end(), '\n'), 18);
  EXPECT_EQ(std::count(utf8.begin(), utf8.end(), '\n'), 18);
  EXPECT_TRUE(ascii.starts_with("               /\\\n"));
  EXPECT_TRUE(utf8.starts_with("               ╱╲\n"));
  EXPECT_NE(utf8.find("╱════════╲"), std::string_view::npos);
  EXPECT_NE(ascii.find("/========\\"), std::string_view::npos);
  EXPECT_NE(ascii.find("       / /    <|>     .---'--'  |\n"),
            std::string_view::npos);
  EXPECT_NE(utf8.find("      ╱ ╱     ┼      ╭───╰──╯   │\n"),
            std::string_view::npos);
  EXPECT_TRUE(
      ascii.ends_with("         '------------'\n"
                      "          (___)  (___)\n\n"));
  EXPECT_TRUE(
      utf8.ends_with("        ╰───────────╯\n"
                     "          ╰──╯ ╰──╯\n\n"));
}

TEST(BareosSetupBoris, PrintsOnceInUnattendedDryRun)
{
  SetupContext context(true);
  UnattendedSetupOptions options;
  options.override_repository_urls = {"https://ci.example/build/EL_9"};
  const char* lc_all = std::getenv("LC_ALL");
  const char* lc_ctype = std::getenv("LC_CTYPE");
  const char* lang = std::getenv("LANG");
  const auto art = BorisArtwork(lc_all ? lc_all : "", lc_ctype ? lc_ctype : "",
                                lang ? lang : "");
  testing::internal::CaptureStdout();
  const int result = RunFixtureUnattended(context, options);
  const auto output = testing::internal::GetCapturedStdout();
  EXPECT_EQ(result, 0);
  EXPECT_TRUE(output.starts_with(art));
  EXPECT_EQ(output.find(art, art.size()), std::string::npos);
  EXPECT_EQ(output.find("Bareos Setup\n"), art.size());
}

TEST(BareosSetupTui, PreservesInteractiveCommunityDryRun)
{
  FakeToolPath tools({}, false);
  for (const auto manager :
       {PackageManager::Apt, PackageManager::Dnf, PackageManager::Zypper}) {
    SCOPED_TRACE(PackageManagerName(manager));
    const auto os = TestOs(manager);
    std::istringstream input("yes\nno\ncommunity\n");
    auto* original_input = std::cin.rdbuf(input.rdbuf());
    testing::internal::CaptureStdout();
    const int result = RunTuiWizardDryRunForTests(os);
    std::cin.rdbuf(original_input);
    const auto output = testing::internal::GetCapturedStdout();
    EXPECT_EQ(result, 0);
    EXPECT_NE(output.find("Repository (community/subscription)"),
              std::string::npos);
    EXPECT_NE(output.find(BuildRepoOsPath(os.distro, os.version)),
              std::string::npos);
    EXPECT_NE(output.find("bareos-webui-proxy"), std::string::npos);
    const char* lc_all = std::getenv("LC_ALL");
    const char* lc_ctype = std::getenv("LC_CTYPE");
    const char* lang = std::getenv("LANG");
    const auto art = BorisArtwork(lc_all ? lc_all : "",
                                  lc_ctype ? lc_ctype : "", lang ? lang : "");
    EXPECT_TRUE(output.starts_with(art));
    EXPECT_EQ(output.find(art, art.size()), std::string::npos);
  }
}

TEST(BareosSetupTui, PreviewsUbuntuSubscriptionRepository)
{
  FakeToolPath tools({}, false);
  auto os = TestOs();
  os.distro = "ubuntu";
  os.version = "24.04";
  std::istringstream input("no\nsubscription\n");
  auto* original_input = std::cin.rdbuf(input.rdbuf());
  testing::internal::CaptureStdout();
  const int result = RunTuiWizardDryRunForTests(os);
  std::cin.rdbuf(original_input);
  const auto output = testing::internal::GetCapturedStdout();
  EXPECT_EQ(result, 0);
  EXPECT_NE(
      output.find(
          "/release/newest-release/Ubuntu_24.04/add_bareos_repositories.sh"),
      std::string::npos);
}

TEST(BareosSetupCommandRunner, FindsToolPresentInPath)
{
  // "sh" is guaranteed to exist on every supported Linux platform.
  SetupContext context;
  EXPECT_TRUE(context.IsToolAvailable(SetupTool::Sh));
}

TEST(BareosSetupCommandRunner, DoesNotFindNonexistentTool)
{
  FakeToolPath fake_tools({}, false);
  SetupContext context;
  EXPECT_FALSE(context.IsToolAvailable(SetupTool::Sh));
}

TEST(BareosSetupCommandRunner, DoesNotSearchDefaultPathsWhenPathIsUnsetOrEmpty)
{
  FakeToolPath fake_tools({"apt-get"}, false);
  OsInfo debian;
  debian.distro = "debian";
  EXPECT_EQ(DetectPackageManager(debian).manager, PackageManager::Apt);

  ASSERT_EQ(unsetenv("PATH"), 0);
  EXPECT_FALSE(FindExecutableInPath("apt-get"));
  EXPECT_EQ(DetectPackageManager(debian).manager, PackageManager::Unknown);
  EXPECT_FALSE(SetupContext{}.IsToolAvailable(SetupTool::AptGet));

  ASSERT_EQ(setenv("PATH", "", 1), 0);
  EXPECT_FALSE(FindExecutableInPath("apt-get"));
  EXPECT_EQ(DetectPackageManager(debian).manager, PackageManager::Unknown);
  EXPECT_FALSE(SetupContext{}.IsToolAvailable(SetupTool::AptGet));
}

TEST(BareosSetupCommandRunner, FindsFirstExecutableAcrossPathComponents)
{
  FakeToolPath first({"apt-get"}, false);
  const std::string first_dir = getenv("PATH");
  FakeToolPath second({"apt-get"}, false);
  const std::string second_dir = getenv("PATH");
  std::filesystem::permissions(
      first_dir + "/apt-get",
      std::filesystem::perms::owner_read | std::filesystem::perms::owner_write);
  const std::string path = ":" + first_dir + "::" + second_dir + ":";
  ASSERT_EQ(setenv("PATH", path.c_str(), 1), 0);

  EXPECT_EQ(FindExecutableInPath("apt-get"), second_dir + "/apt-get");
  EXPECT_FALSE(FindExecutableInPath("missing"));
  OsInfo debian;
  debian.distro = "debian";
  EXPECT_EQ(DetectPackageManager(debian).manager, PackageManager::Apt);
  EXPECT_TRUE(SetupContext{}.IsToolAvailable(SetupTool::AptGet));

  std::filesystem::permissions(first_dir + "/apt-get",
                               std::filesystem::perms::owner_all);
  EXPECT_EQ(FindExecutableInPath("apt-get"), first_dir + "/apt-get");
}

TEST(BareosSetupCommandRunner, DoesNotSearchCurrentDirectoryForEmptyComponents)
{
  FakeToolPath fake_tools({"apt-get"}, false);
  const std::string directory = getenv("PATH");
  struct RestoreDirectory {
    std::filesystem::path original = std::filesystem::current_path();
    ~RestoreDirectory()
    {
      std::error_code error;
      std::filesystem::current_path(original, error);
      EXPECT_FALSE(error);
    }
  } restore_directory;
  std::filesystem::current_path(directory);
  ASSERT_EQ(setenv("PATH", "::", 1), 0);

  EXPECT_FALSE(FindExecutableInPath("apt-get"));
  OsInfo debian;
  debian.distro = "debian";
  EXPECT_EQ(DetectPackageManager(debian).manager, PackageManager::Unknown);
  EXPECT_FALSE(SetupContext{}.IsToolAvailable(SetupTool::AptGet));
}

TEST(BareosSetupCommandRunner, SkipsDirectoriesAndAcceptsExecutableSymlinks)
{
  FakeToolPath first({}, false);
  FakeToolPath second({"apt-get"}, false);
  const auto first_dir = first.directory();
  const auto second_dir = second.directory();
  std::filesystem::create_directory(first_dir / "apt-get");
  ASSERT_EQ(setenv("PATH",
                   (first_dir.string() + ":" + second_dir.string()).c_str(), 1),
            0);

  EXPECT_EQ(FindExecutableInPath("apt-get"), (second_dir / "apt-get").string());
  ASSERT_EQ(setenv("PATH", first_dir.c_str(), 1), 0);
  EXPECT_FALSE(FindExecutableInPath("apt-get"));
  OsInfo debian;
  debian.distro = "debian";
  EXPECT_EQ(DetectPackageManager(debian).manager, PackageManager::Unknown);
  EXPECT_FALSE(SetupContext{}.IsToolAvailable(SetupTool::AptGet));

  ASSERT_TRUE(std::filesystem::remove(first_dir / "apt-get"));
  std::filesystem::create_symlink(second_dir / "apt-get",
                                  first_dir / "apt-get");
  EXPECT_EQ(FindExecutableInPath("apt-get"), (first_dir / "apt-get").string());
  EXPECT_EQ(DetectPackageManager(debian).manager, PackageManager::Apt);
  EXPECT_TRUE(SetupContext{}.IsToolAvailable(SetupTool::AptGet));
}

TEST(BareosSetupCommandRunner, RestoresUnsetPathAfterFakeTools)
{
  FakeToolPath outer({}, false);
  ASSERT_EQ(unsetenv("PATH"), 0);
  {
    FakeToolPath inner({}, false);
    ASSERT_NE(getenv("PATH"), nullptr);
  }
  EXPECT_EQ(getenv("PATH"), nullptr);
}

TEST(BareosSetupCommandRunner, DeliversCompleteAndPartialOutputLines)
{
  SetupContext context;
  std::vector<std::string> stdout_lines;
  std::vector<std::string> stderr_lines;
  const int result = context.Run(
      Sh({"-c",
          "printf 'first\\nsecond\\npartial'; "
          "printf 'error\\nlast' >&2"}),
      [&](std::string_view line, std::string_view stream) {
        (stream == "stdout" ? stdout_lines : stderr_lines).emplace_back(line);
      });

  EXPECT_EQ(result, 0);
  EXPECT_EQ(stdout_lines,
            (std::vector<std::string>{"first", "second", "partial"}));
  EXPECT_EQ(stderr_lines, (std::vector<std::string>{"error", "last"}));
}

TEST(BareosSetupCommandRunner, ReapsChildAfterOutputCallbackThrows)
{
  for (const bool partial_line : {false, true}) {
    SCOPED_TRACE(partial_line);
    FakeToolPath tools({"sh"}, false);
    const auto pid_file = tools.directory() / "pid";
    const auto finished_file = tools.directory() / "finished";
    std::string script = "printf '%s' \"$$\" > '" + pid_file.string() + "'\n";
    if (partial_line) {
      script += "printf partial\n";
    } else {
      script +=
          "printf 'first\\n'\n"
          "i=0\n"
          "while [ \"$i\" -lt 10000 ]; do\n"
          "  printf 'stdout output long enough to fill a pipe\\n'\n"
          "  printf 'stderr output long enough to fill a pipe\\n' >&2\n"
          "  i=$((i + 1))\n"
          "done\n";
    }
    script += "printf finished > '" + finished_file.string() + "'\n";
    if (partial_line) { script += "exit 23\n"; }
    tools.SetToolScript("sh", script);
    SetupContext context;
    const int first_free_fd = dup(STDERR_FILENO);
    ASSERT_GE(first_free_fd, 0);
    close(first_free_fd);
    int calls = 0;
    try {
      context.Run(Sh({}), [&](std::string_view, std::string_view) {
        ++calls;
        throw std::runtime_error("output consumer disconnected");
      });
      ADD_FAILURE() << "Expected output callback failure";
    } catch (const CommandOutputError& error) {
      EXPECT_EQ(error.command_exit_status(), partial_line ? 23 : 0);
      ASSERT_TRUE(error.callback_error());
      try {
        std::rethrow_exception(error.callback_error());
      } catch (const std::runtime_error& callback_error) {
        EXPECT_STREQ(callback_error.what(), "output consumer disconnected");
      }
    }
    EXPECT_EQ(calls, 1);
    const int next_free_fd = dup(STDERR_FILENO);
    ASSERT_GE(next_free_fd, 0);
    EXPECT_EQ(next_free_fd, first_free_fd);
    close(next_free_fd);
    EXPECT_TRUE(std::filesystem::exists(finished_file));
    std::ifstream pid_input(pid_file);
    pid_t pid = -1;
    pid_input >> pid;
    ASSERT_GT(pid, 0);
    int status = 0;
    errno = 0;
    EXPECT_EQ(waitpid(pid, &status, WNOHANG), -1);
    EXPECT_EQ(errno, ECHILD);
  }
}

TEST(BareosSetupCommandRunner, DeliversBoundedStandardInput)
{
  std::string output;
  SetupContext context;
  EXPECT_EQ(
      context.RunWithInput(Sh({"-c", "cat"}), "setup input",
                           [&output](std::string_view line, std::string_view) {
                             output += line;
                           }),
      0);
  EXPECT_EQ(output, "setup input");
}

TEST(BareosSetupCommandRunner, BrokenPipePreservesSignalState)
{
  EXPECT_EXIT(
      {
        signal(SIGPIPE, SIG_DFL);
        sigset_t signals;
        sigemptyset(&signals);
        sigaddset(&signals, SIGPIPE);
        if (sigprocmask(SIG_UNBLOCK, &signals, nullptr) != 0) _exit(1);
        int fds[2];
        if (pipe(fds) != 0) _exit(2);
        close(fds[0]);
        if (command_runner_internal::WriteInput(fds[1], "input") != EPIPE)
          _exit(3);
        sigset_t mask;
        if (sigprocmask(SIG_SETMASK, nullptr, &mask) != 0
            || sigismember(&mask, SIGPIPE) != 0)
          _exit(4);
        if (sigprocmask(SIG_BLOCK, &signals, nullptr) != 0
            || raise(SIGPIPE) != 0)
          _exit(5);
        if (command_runner_internal::WriteInput(fds[1], "input") != EPIPE)
          _exit(6);
        sigset_t pending;
        if (sigpending(&pending) != 0 || sigismember(&pending, SIGPIPE) != 1)
          _exit(7);
        if (sigprocmask(SIG_SETMASK, nullptr, &mask) != 0
            || sigismember(&mask, SIGPIPE) != 1)
          _exit(8);
        timespec no_wait{};
        if (sigtimedwait(&signals, nullptr, &no_wait) != SIGPIPE) _exit(9);
        if (signal(SIGPIPE, SIG_IGN) == SIG_ERR
            || sigprocmask(SIG_UNBLOCK, &signals, nullptr) != 0)
          _exit(10);
        if (command_runner_internal::WriteInput(fds[1], "input") != EPIPE)
          _exit(11);
        close(fds[1]);
        _exit(0);
      },
      ::testing::ExitedWithCode(0), "");
}

TEST(BareosSetupCommandRunner, RejectsInputExceedingPipeBuf)
{
  SetupContext context;
  EXPECT_THROW(
      context.RunWithInput(Sh({"-c", "cat"}), std::string(PIPE_BUF + 1, 'x'),
                           [](std::string_view, std::string_view) {}),
      std::invalid_argument);
}

TEST(BareosSetupCommandRunner, SetupContextOwnsDryRunAndRemovalBehavior)
{
  std::string pattern = (std::filesystem::temp_directory_path()
                         / "bareos-setup-context-remove-XXXXXX")
                            .string();
  std::vector<char> buffer(pattern.begin(), pattern.end());
  buffer.push_back('\0');
  const int fd = mkstemp(buffer.data());
  ASSERT_GE(fd, 0);
  close(fd);
  const std::filesystem::path path{buffer.data()};

  SetupContext dry_context(true);
  bool command_logged = false;
  bool preview_called = false;
  EXPECT_EQ(dry_context.Run(
                Sh({"-c", "exit 1"}), [](std::string_view, std::string_view) {},
                [&command_logged](const SetupCommand&, bool dry_run, bool) {
                  command_logged = dry_run;
                },
                [&preview_called](bool) { preview_called = true; }),
            0);
  EXPECT_TRUE(command_logged);
  EXPECT_TRUE(preview_called);
  dry_context.Remove(path);
  EXPECT_TRUE(std::filesystem::exists(path));

  SetupContext live_context;
  live_context.Remove(path);
  EXPECT_FALSE(std::filesystem::exists(path));
}

TEST(BareosSetupCommandRunner, SetupContextRefreshesMissingToolPaths)
{
  FakeToolPath empty_path({}, false);
  SetupContext context;
  EXPECT_FALSE(context.IsToolAvailable(SetupTool::SensibleBrowser));
  {
    FakeToolPath installed_tool({"sensible-browser"}, false);
    EXPECT_TRUE(context.IsToolAvailable(SetupTool::SensibleBrowser));
    EXPECT_EQ(context.Run(SensibleBrowser({}),
                          [](std::string_view, std::string_view) {}),
              0);
  }
  EXPECT_FALSE(context.IsToolAvailable(SetupTool::SensibleBrowser));
}

TEST(BareosSetupCommandRunner, CreatesTemporaryFilesInProtectedDirectory)
{
  SetupContext context;
  const auto path = context.CreateTemporaryFile("bareos-setup-test");
  EXPECT_EQ(path.parent_path().parent_path(), "/tmp");
  const auto permissions = std::filesystem::status(path).permissions();
  EXPECT_EQ(
      permissions & std::filesystem::perms::all,
      std::filesystem::perms::owner_read | std::filesystem::perms::owner_write);
  const auto directory_permissions
      = std::filesystem::status(path.parent_path()).permissions();
  EXPECT_EQ(directory_permissions & std::filesystem::perms::all,
            std::filesystem::perms::owner_all);
  context.Remove(path);
  EXPECT_FALSE(std::filesystem::exists(path));
  EXPECT_FALSE(std::filesystem::exists(path.parent_path()));

  SetupContext dry_context(true);
  EXPECT_THROW(dry_context.CreateTemporaryFile("bareos-setup-test"),
               std::logic_error);
}

TEST(BareosSetupSession, ReportsDryRunStateOverWebSocket)
{
  ResetSetupProgressForTests();
  int sockets[2];
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets), 0);
  SetupContext context(true);
  std::thread session([&] {
    RunSetupSession(sockets[0], context);
    close(sockets[0]);
  });

  try {
    WsCodec client = WsCodec::FromUpgradedConnection(sockets[1]);
    client.SendText(R"({"action":"state"})");
    const auto state = client.RecvMessage();
    EXPECT_NE(state.find("\"dry_run\":true"), std::string::npos);
    EXPECT_NE(state.find("\"subscription_credentials_in_browser\":false"),
              std::string::npos);

    client.SendClose();
  } catch (...) {
    shutdown(sockets[1], SHUT_RDWR);
    close(sockets[1]);
    session.join();
    throw;
  }
  close(sockets[1]);
  session.join();
  ResetSetupProgressForTests();
}

TEST(BareosSetupSession, PreviewsActionsWithoutChangingState)
{
  ResetSetupProgressForTests();
  FakeToolPath fake_tools({"install", "chown", "systemctl"}, false);
  int sockets[2];
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets), 0);
  SetupContext context(true);
  std::thread session([&] {
    RunSetupSession(sockets[0], context);
    close(sockets[0]);
  });

  try {
    WsCodec client = WsCodec::FromUpgradedConnection(sockets[1], {},
                                                     std::chrono::seconds(2));
    client.SendText(R"({"action":"state"})");
    const auto state_before = client.RecvMessage();
    client.SendText(R"({"action":"run","step":"admin"})");
    bool previewed = false;
    bool done = false;
    for (int i = 0; i < 20 && !done; ++i) {
      const auto message = client.RecvMessage();
      previewed |= message.find("dry run") != std::string::npos;
      if (message.find("\"type\":\"done\"") != std::string::npos) {
        EXPECT_NE(message.find("\"step\":\"admin\""), std::string::npos);
        EXPECT_NE(message.find("\"exit_code\":0"), std::string::npos);
        done = true;
      }
    }
    EXPECT_TRUE(previewed);
    EXPECT_TRUE(done);
    EXPECT_TRUE(fake_tools.LoggedCommands().empty());
    client.SendText(R"({"action":"rollback"})");
    EXPECT_NE(client.RecvMessage().find("rollback effects not executed"),
              std::string::npos);
    EXPECT_NE(client.RecvMessage().find("\"type\":\"rollback_complete\""),
              std::string::npos);
    client.SendText(R"({"action":"state"})");
    EXPECT_EQ(client.RecvMessage(), state_before);
    client.SendClose();
  } catch (...) {
    shutdown(sockets[1], SHUT_RDWR);
    close(sockets[1]);
    session.join();
    throw;
  }
  close(sockets[1]);
  session.join();
  ResetSetupProgressForTests();
}

TEST(BareosSetupSession, FailedRollbackPreservesProgressForRetry)
{
  ResetSetupProgressForTests();
  FakeToolPath fake_tools({"chown", "systemctl", "setfacl", "rm"});
  fake_tools.SetToolScript("setfacl", "exit 0\n");
  fake_tools.SetToolScript(
      "rm",
      "if [ \"$2\" = -- ]; then /bin/rm \"$@\"; exit $?; fi\n"
      "echo remove-attempt\nexit 17\n");
  const auto config_path = fake_tools.directory() / "admin.conf";
  int sockets[2];
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets), 0);
  SetupContext context;
  std::thread session([&] {
    RunSetupSessionForTests(sockets[0], context, config_path);
    close(sockets[0]);
  });

  try {
    WsCodec client = WsCodec::FromUpgradedConnection(sockets[1], {},
                                                     std::chrono::seconds(2));
    client.SendText(R"({"action":"run","step":"admin"})");
    std::string message;
    std::string transcript;
    do {
      message = client.RecvMessage();
      transcript += message + "\n";
    } while (message.find("\"type\":\"done\"") == std::string::npos
             && message.find("\"type\":\"error\"") == std::string::npos);
    EXPECT_NE(message.find("\"exit_code\":0"), std::string::npos) << transcript;
    EXPECT_TRUE(std::filesystem::exists(config_path));

    client.SendText(R"({"action":"state"})");
    const auto state_before = client.RecvMessage();
    EXPECT_NE(state_before.find("\"admin\""), std::string::npos);

    client.SendText(R"({"action":"rollback"})");
    do {
      message = client.RecvMessage();
    } while (message.find("\"type\":\"error\"") == std::string::npos
             && message.find("\"type\":\"rollback_complete\"")
                    == std::string::npos);
    EXPECT_NE(message.find("\"type\":\"error\""), std::string::npos);
    EXPECT_NE(message.find("\"step\":\"rollback\""), std::string::npos);
    EXPECT_NE(message.find("exit 17"), std::string::npos);
    client.SendText(R"({"action":"state"})");
    EXPECT_EQ(client.RecvMessage(), state_before);

    fake_tools.SetToolScript("rm", "echo remove-attempt\n/bin/rm \"$@\"\n");
    client.SendText(R"({"action":"rollback"})");
    bool retried_removal = false;
    do {
      message = client.RecvMessage();
      retried_removal |= message.find("remove-attempt") != std::string::npos;
    } while (message.find("\"type\":\"error\"") == std::string::npos
             && message.find("\"type\":\"rollback_complete\"")
                    == std::string::npos);
    EXPECT_TRUE(retried_removal);
    EXPECT_NE(message.find("\"type\":\"rollback_complete\""),
              std::string::npos);
    client.SendText(R"({"action":"state"})");
    EXPECT_NE(client.RecvMessage().find("\"completed\":[]"), std::string::npos);
    EXPECT_FALSE(std::filesystem::exists(config_path));
    client.SendClose();
  } catch (...) {
    shutdown(sockets[1], SHUT_RDWR);
    close(sockets[1]);
    session.join();
    throw;
  }
  close(sockets[1]);
  session.join();
  ResetSetupProgressForTests();
}

TEST(BareosSetupSession, RetriesPartiallyCreatedAdminConfiguration)
{
  for (const std::string failing_tool : {"chown", "systemctl"}) {
    SCOPED_TRACE(failing_tool);
    ResetSetupProgressForTests();
    FakeToolPath fake_tools({"chown", "systemctl", "setfacl"});
    fake_tools.SetToolScript("setfacl", "exit 0\n");
    const auto config_path = fake_tools.directory() / "admin.conf";
    fake_tools.SetToolScript(failing_tool, "exit 17\n");
    int sockets[2];
    ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets), 0);
    WsCodec client = WsCodec::FromUpgradedConnection(
        sockets[1], {}, std::chrono::milliseconds(50));
    const auto receive_messages = [&] {
      std::vector<std::string> messages;
      while (true) {
        try {
          messages.push_back(client.RecvMessage());
        } catch (const std::runtime_error&) {
          break;
        }
      }
      return messages;
    };

    EXPECT_EQ(
        RunSetupStepForTests(sockets[0], "admin", "{}", true, false,
                             "/tmp/bareos-test-catalog-marker", config_path),
        1);
    auto messages = receive_messages();
    EXPECT_TRUE(
        std::none_of(messages.begin(), messages.end(), [](const auto& m) {
          return m.find("\"type\":\"admin_credentials\"") != std::string::npos;
        }));
    std::ifstream config(config_path);
    const std::string content((std::istreambuf_iterator<char>(config)),
                              std::istreambuf_iterator<char>());

    fake_tools.SetToolScript(failing_tool, "exit 0\n");
    EXPECT_EQ(
        RunSetupStepForTests(sockets[0], "admin", "{}", true, false,
                             "/tmp/bareos-test-catalog-marker", config_path),
        0);
    messages = receive_messages();
    const auto credential = std::find_if(
        messages.begin(), messages.end(), [](const auto& message) {
          return message.find("\"type\":\"admin_credentials\"")
                 != std::string::npos;
        });
    ASSERT_NE(credential, messages.end());
    EXPECT_FALSE(
        std::any_of(messages.begin(), messages.end(), [](const auto& m) {
          return m.find(".bareos-setup.") != std::string::npos;
        }));
    json_error_t error{};
    json_t* credentials = json_loads(credential->c_str(), 0, &error);
    const char* password
        = credentials
              ? json_string_value(json_object_get(credentials, "password"))
              : nullptr;
    ASSERT_NE(password, nullptr);
    EXPECT_NE(content.find("Password = \"" + std::string(password) + "\""),
              std::string::npos);
    if (credentials) json_decref(credentials);

    close(sockets[0]);
    close(sockets[1]);
    std::filesystem::remove(config_path);
    ResetSetupProgressForTests();
  }
}

TEST(BareosSetupSession, RefusesToResumeChangedAdminConfiguration)
{
  ResetSetupProgressForTests();
  FakeToolPath fake_tools({"chown", "systemctl", "setfacl"});
  fake_tools.SetToolScript("setfacl", "exit 0\n");
  fake_tools.SetToolScript("chown", "exit 17\n");
  const auto config_path = fake_tools.directory() / "admin.conf";
  int sockets[2];
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets), 0);

  EXPECT_EQ(
      RunSetupStepForTests(sockets[0], "admin", "{}", true, false,
                           "/tmp/bareos-test-catalog-marker", config_path),
      1);
  const auto previous_commands = fake_tools.LoggedCommands();
  {
    std::ofstream config(config_path, std::ios::trunc);
    config << "administrator changed this file\n";
  }
  fake_tools.SetToolScript("chown", "exit 0\n");
  try {
    (void)RunSetupStepForTests(sockets[0], "admin", "{}", true, false,
                               "/tmp/bareos-test-catalog-marker", config_path);
    FAIL() << "Expected changed admin config to be rejected";
  } catch (const std::runtime_error& error) {
    EXPECT_NE(std::string(error.what()).find("configuration changed"),
              std::string::npos);
  }
  EXPECT_EQ(fake_tools.LoggedCommands().size(), previous_commands.size());

  close(sockets[0]);
  close(sockets[1]);
  std::filesystem::remove(config_path);
  ResetSetupProgressForTests();
}

TEST(BareosSetupSession, RemoteAdminRetryKeepsSavedPasswordOffWebSocket)
{
  ResetSetupProgressForTests();
  FakeToolPath fake_tools({"chown", "systemctl", "setfacl"});
  fake_tools.SetToolScript("setfacl", "exit 0\n");
  fake_tools.SetToolScript("chown", "exit 17\n");
  const auto config_path = fake_tools.directory() / "admin.conf";
  int sockets[2];
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets), 0);
  WsCodec client = WsCodec::FromUpgradedConnection(
      sockets[1], {}, std::chrono::milliseconds(30));
  const auto receive_messages = [&] {
    std::vector<std::string> messages;
    while (true) {
      try {
        messages.push_back(client.RecvMessage());
      } catch (const std::runtime_error&) {
        break;
      }
    }
    return messages;
  };

  EXPECT_EQ(
      RunSetupStepForTests(sockets[0], "admin", "{}", false, false,
                           "/tmp/bareos-test-catalog-marker", config_path),
      1);
  auto messages = receive_messages();
  fake_tools.SetToolScript("chown", "exit 0\n");
  testing::internal::CaptureStderr();
  EXPECT_EQ(
      RunSetupStepForTests(sockets[0], "admin", "{}", false, false,
                           "/tmp/bareos-test-catalog-marker", config_path),
      0);
  const auto terminal_output = testing::internal::GetCapturedStderr();
  messages = receive_messages();
  const auto credential
      = std::find_if(messages.begin(), messages.end(), [](const auto& message) {
          return message.find("\"type\":\"admin_credentials\"")
                 != std::string::npos;
        });
  ASSERT_NE(credential, messages.end());
  json_error_t error{};
  std::unique_ptr<json_t, decltype(&json_decref)> credentials(
      json_loads(credential->c_str(), 0, &error), &json_decref);
  ASSERT_TRUE(credentials);
  EXPECT_TRUE(json_is_true(
      json_object_get(credentials.get(), "password_printed_to_terminal")));
  EXPECT_EQ(json_object_get(credentials.get(), "password"), nullptr);
  const auto password_start = terminal_output.find("Password: ");
  ASSERT_NE(password_start, std::string::npos);
  const auto password_end = terminal_output.find('\n', password_start);
  ASSERT_NE(password_end, std::string::npos);
  const auto password = terminal_output.substr(
      password_start + 10, password_end - password_start - 10);
  ASSERT_FALSE(password.empty());
  for (const auto& message : messages) {
    EXPECT_EQ(message.find(password), std::string::npos);
  }

  close(sockets[0]);
  close(sockets[1]);
  std::filesystem::remove(config_path);
  ResetSetupProgressForTests();
}

TEST(BareosSetupSession, ReplayingCompletedAdminStepRestoresCredentials)
{
  ResetSetupProgressForTests();
  FakeToolPath fake_tools({"chown", "systemctl", "setfacl"});
  fake_tools.SetToolScript("setfacl", "exit 0\n");
  const auto config_path = fake_tools.directory() / "admin.conf";
  SetupContext context;
  std::string first_password;

  const auto run_admin_session = [&](std::string& password, bool restore,
                                     bool loopback, bool expect_changed,
                                     bool output_failure = false) {
    int sockets[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) != 0) {
      ADD_FAILURE() << "socketpair failed";
      return;
    }
    std::thread session([&] {
      RunSetupSessionForTests(sockets[0], context, config_path, loopback);
      close(sockets[0]);
    });
    bool received_credentials = false;
    bool finished = false;
    try {
      WsCodec client = WsCodec::FromUpgradedConnection(sockets[1], {},
                                                       std::chrono::seconds(2));
      client.SendText(restore ? R"({"action":"restore_admin_credentials"})"
                              : R"({"action":"run","step":"admin"})");
      while (!finished) {
        const auto message = client.RecvMessage();
        if (!loopback && !first_password.empty()) {
          EXPECT_EQ(message.find(first_password), std::string::npos);
        }
        if (message.find("\"type\":\"admin_credentials\"")
            != std::string::npos) {
          EXPECT_FALSE(expect_changed);
          json_error_t error{};
          std::unique_ptr<json_t, decltype(&json_decref)> credentials(
              json_loads(message.c_str(), 0, &error), &json_decref);
          if (!credentials) {
            ADD_FAILURE() << "Invalid admin credentials response";
          } else {
            const auto* value = json_string_value(
                json_object_get(credentials.get(), "password"));
            if (value && loopback) {
              password = value;
              received_credentials = true;
            } else if (!loopback && !value
                       && json_is_true(
                           json_object_get(credentials.get(),
                                           "password_printed_to_terminal"))) {
              received_credentials = true;
            } else {
              ADD_FAILURE() << "Unexpected admin credentials response";
            }
          }
          if (restore) finished = true;
        }
        if (message.find("\"type\":\"error\"") != std::string::npos) {
          EXPECT_TRUE(expect_changed || output_failure);
          EXPECT_NE(
              message.find(output_failure ? "Could not print admin credentials"
                                          : "configuration changed"),
              std::string::npos);
          finished = true;
          received_credentials = expect_changed || output_failure;
        }
        finished |= message.find("\"type\":\"done\"") != std::string::npos;
      }
      client.SendClose();
    } catch (...) {
      shutdown(sockets[1], SHUT_RDWR);
      close(sockets[1]);
      session.join();
      throw;
    }
    close(sockets[1]);
    session.join();
    EXPECT_TRUE(received_credentials);
  };

  run_admin_session(first_password, false, true, false);
  ASSERT_FALSE(first_password.empty());

  std::string resumed_password;
  run_admin_session(resumed_password, false, true, false);
  EXPECT_EQ(resumed_password, first_password);
  const auto commands = fake_tools.LoggedCommands();
  std::string restored_password;
  run_admin_session(restored_password, true, true, false);
  EXPECT_EQ(restored_password, first_password);
  EXPECT_EQ(fake_tools.LoggedCommands(), commands);
  std::string remote_password;
  testing::internal::CaptureStderr();
  run_admin_session(remote_password, true, false, false);
  const auto terminal_output = testing::internal::GetCapturedStderr();
  EXPECT_NE(terminal_output.find(first_password), std::string::npos);
  EXPECT_TRUE(remote_password.empty());
  EXPECT_EQ(fake_tools.LoggedCommands(), commands);
  {
    struct RestoreStderrState {
      ~RestoreStderrState() { std::cerr.clear(); }
    } restore_stderr;
    std::cerr.setstate(std::ios::badbit);
    std::string failed_password;
    run_admin_session(failed_password, true, false, false, true);
    EXPECT_TRUE(failed_password.empty());
  }
  std::ofstream(config_path, std::ios::trunc) << "changed";
  std::string rejected_password;
  run_admin_session(rejected_password, true, true, true);
  EXPECT_TRUE(rejected_password.empty());
  EXPECT_EQ(fake_tools.LoggedCommands(), commands);
  ResetSetupProgressForTests();
}

TEST(BareosSetupSession, CancelsHiddenTerminalPromptAndRestoresEcho)
{
  ResetHttpServerShutdownForTests();
  const int master = posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC);
  ASSERT_GE(master, 0);
  ASSERT_EQ(grantpt(master), 0);
  ASSERT_EQ(unlockpt(master), 0);
  const char* slave_path = ptsname(master);
  ASSERT_NE(slave_path, nullptr);
  const int slave = open(slave_path, O_RDWR | O_NOCTTY | O_CLOEXEC);
  ASSERT_GE(slave, 0);

  termios original{};
  ASSERT_EQ(tcgetattr(slave, &original), 0);
  ASSERT_NE(original.c_lflag & ECHO, 0);
  auto prompt = std::async(std::launch::async, [slave] {
    return ReadTerminalLineForTests(slave, true);
  });
  termios hidden{};
  const auto deadline
      = std::chrono::steady_clock::now() + std::chrono::seconds(1);
  bool echo_disabled = false;
  while (std::chrono::steady_clock::now() < deadline) {
    if (tcgetattr(slave, &hidden) != 0) break;
    if ((hidden.c_lflag & ECHO) == 0) {
      echo_disabled = true;
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  EXPECT_TRUE(echo_disabled);

  RequestHttpServerShutdown();
  const bool cancelled
      = prompt.wait_for(std::chrono::seconds(1)) == std::future_status::ready;
  if (!cancelled) close(master);
  EXPECT_TRUE(cancelled);
  try {
    (void)prompt.get();
    FAIL() << "Expected terminal prompt cancellation";
  } catch (const std::runtime_error& error) {
    if (cancelled) {
      EXPECT_NE(std::string(error.what()).find("cancelled"), std::string::npos);
    }
  }
  if (cancelled) {
    termios restored{};
    EXPECT_EQ(tcgetattr(slave, &restored), 0);
    EXPECT_NE(restored.c_lflag & ECHO, 0);
  }
  ResetHttpServerShutdownForTests();
  close(slave);
  if (cancelled) close(master);
}

TEST(BareosSetupCommandRunner, ReportsNoMissingToolsWhenAllPresent)
{
  FakeToolPath fake_tools(
      {"curl", "bash", "install", "chown", "systemctl", "su", "sh", "apt-get"});
  SetupContext context;
  EXPECT_TRUE(context.MissingRequiredTools(PackageManager::Apt).empty());
}

TEST(BareosSetupCommandRunner, ReportsMissingPackageManager)
{
  FakeToolPath fake_tools(
      {"curl", "bash", "install", "chown", "systemctl", "su", "sh", "rm"},
      false);
  SetupContext context;
  const auto missing = context.MissingRequiredTools(PackageManager::Zypper);
  EXPECT_NE(std::find(missing.begin(), missing.end(), "zypper"), missing.end());
}

TEST(BareosSetupCommandRunner, ChecksPackageSpecificPostInstallTools)
{
  {
    FakeToolPath fake_tools({"a2enmod", "a2ensite"}, false);
    SetupContext context;
    EXPECT_TRUE(context.MissingPostInstallTools(PackageManager::Apt).empty());
  }
  {
    FakeToolPath fake_tools({"a2enmod", "a2enflag", "openssl", "chmod", "cat"},
                            false);
    SetupContext context;
    EXPECT_TRUE(
        context.MissingPostInstallTools(PackageManager::Zypper).empty());
  }
  {
    FakeToolPath fake_tools({"a2enmod", "a2ensite", "a2enflag"}, false);
    SetupContext context;
    const auto missing
        = context.MissingPostInstallTools(PackageManager::Zypper);
    EXPECT_EQ(missing, (std::vector<std::string>{"openssl", "chmod", "cat"}));
  }
}

TEST(BareosSetupCommandRunner, RequiresSuForRunningCatalogScriptsAsPostgres)
{
  FakeToolPath fake_tools(
      {"curl", "bash", "install", "chown", "systemctl", "sh", "dnf", "rm"},
      false);
  SetupContext context;
  const auto missing = context.MissingRequiredTools(PackageManager::Dnf);
  EXPECT_EQ(missing, (std::vector<std::string>{"su"}));
}

TEST(BareosSetupStepsShared, BuildsPostgresInitCmdConsistentlyWithToolLookup)
{
  SetupContext context;
  const auto init_cmd = BuildPostgresInitCmd(context);
  if (context.IsToolAvailable(SetupTool::PostgresqlSetup)) {
    ASSERT_TRUE(init_cmd);
    EXPECT_EQ(init_cmd->tool, SetupTool::Bash);
  } else {
    EXPECT_FALSE(init_cmd);
  }
}

TEST(BareosSetupStepsShared, InitializesOnlyFreshPostgresDataDirectories)
{
  FakeToolPath tools({"systemctl", "postgresql-setup"});
  SetupContext context;
  const auto temporary_file = context.CreateTemporaryFile("postgres-init-test");
  const auto data = temporary_file.parent_path() / "data with spaces";
  tools.SetToolScript("systemctl", "printf '%s\\n' 'OTHER=value \"PGDATA="
                                       + data.string() + "\"'\n");
  const auto command = BuildPostgresInitCmd(context);
  ASSERT_TRUE(command);
  std::string output;
  const auto run = [&]() {
    output.clear();
    return context.Run(*command, [&](std::string_view line, std::string_view) {
      output += std::string(line) + "\n";
    });
  };

  EXPECT_EQ(run(), 0) << output;
  std::filesystem::create_directory(data);
  EXPECT_EQ(run(), 0) << output;
  EXPECT_EQ(tools.LoggedCommands(),
            (std::vector<std::string>{"postgresql-setup --initdb",
                                      "postgresql-setup --initdb"}));

  const auto sentinel = data / ".existing-data";
  std::ofstream(sentinel) << "preserve me";
  EXPECT_NE(run(), 0);
  EXPECT_NE(output.find("not empty"), std::string::npos);
  EXPECT_TRUE(std::filesystem::exists(sentinel));

  std::ofstream(data / "PG_VERSION");
  EXPECT_NE(run(), 0);
  std::ofstream(data / "PG_VERSION") << "17\n";
  EXPECT_EQ(run(), 0);
  EXPECT_NE(output.find("Using existing PostgreSQL cluster"),
            std::string::npos);
  EXPECT_EQ(tools.LoggedCommands().size(), 2);

  std::filesystem::remove(data / "PG_VERSION");
  std::filesystem::remove(sentinel);
  std::filesystem::remove(data);
  tools.SetToolScript("postgresql-setup", "exit 23\n");
  EXPECT_EQ(run(), 23);
  tools.SetToolScript(
      "systemctl",
      "echo PGDATA=" + temporary_file.parent_path().string() + "/plain-data\n");
  EXPECT_EQ(run(), 23);

  tools.SetToolScript("systemctl", "exit 19\n");
  EXPECT_EQ(run(), 19);
  tools.SetToolScript("systemctl", "echo OTHER=value\n");
  EXPECT_NE(run(), 0);
  EXPECT_NE(output.find("Cannot determine"), std::string::npos);
  tools.SetToolScript("systemctl", "echo PGDATA=relative/path\n");
  EXPECT_NE(run(), 0);
  EXPECT_NE(output.find("absolute path"), std::string::npos);
  context.Remove(temporary_file);
}

TEST(BareosSetupStepsShared, BuildsRunAsPostgresCmd)
{
  EXPECT_EQ(
      BuildRunAsPostgresCmd("/usr/lib/bareos/scripts/create_bareos_database"),
      Su({"postgres", "-c", "/usr/lib/bareos/scripts/create_bareos_database"}));
  EXPECT_EQ(
      BuildRunAsPostgresCmd("/usr/lib/bareos/scripts/make_bareos_tables"),
      Su({"postgres", "-c", "/usr/lib/bareos/scripts/make_bareos_tables"}));
  EXPECT_EQ(
      BuildRunAsPostgresCmd("/usr/lib/bareos/scripts/grant_bareos_privileges"),
      Su({"postgres", "-c",
          "/usr/lib/bareos/scripts/grant_bareos_privileges"}));
}

TEST(BareosSetupStepsShared, BuildsMtxAvailabilityCheck)
{
  EXPECT_EQ(BuildMtxAvailabilityCheckCmd(),
            Zypper({"--non-interactive", "search", "--match-exact", "--type",
                    "package", "mtx"}));
}

TEST(BareosSetupStepsShared, BuildsOpenSuseRepositoryPath)
{
  EXPECT_EQ(BuildRepoOsPath("opensuse-leap", "15.6"), "SUSE_15");
  EXPECT_THROW(BuildRepoOsPath("opensuse-tumbleweed", "20260828"),
               std::invalid_argument);
}

TEST(BareosSetupStepsShared, BuildsSlesRepositoryPath)
{
  EXPECT_EQ(BuildRepoOsPath("sles", "16.0"), "SUSE_16");
}

TEST(BareosSetupStepsShared, BuildsRhelRepositoryPath)
{
  EXPECT_EQ(BuildRepoOsPath("rhel", "9.6"), "EL_9");
}

TEST(BareosSetupStepsShared, BuildsUbuntuRepositoryPath)
{
  EXPECT_EQ(BuildRepoOsPath("ubuntu", "24.04"), "Ubuntu_24.04");
}

TEST(BareosSetupStepsShared, BuildsUbuntuRepositoryForSelectedBareosRelease)
{
  EXPECT_EQ(BuildAddRepoCmd("ubuntu", "24.04", "community").Argv().back(),
            "https://download.bareos.org/current/Ubuntu_24.04/"
            "add_bareos_repositories.sh");
  EXPECT_EQ(BuildAddRepoCmd("ubuntu", "24.04", "subscription", true, "25.0.4")
                .Argv()
                .back(),
            "https://download.bareos.com/bareos/release/25.0.4/xUbuntu_24.04/"
            "add_bareos_repositories.sh");
  EXPECT_EQ(BuildAddRepoCmd("ubuntu", "24.04", "subscription", true, "26")
                .Argv()
                .back(),
            "https://download.bareos.com/bareos/release/26/Ubuntu_24.04/"
            "add_bareos_repositories.sh");
  EXPECT_EQ(BuildAddRepoCmd("ubuntu", "24.04", "subscription", true, "27.0.1")
                .Argv()
                .back(),
            "https://download.bareos.com/bareos/release/27.0.1/Ubuntu_24.04/"
            "add_bareos_repositories.sh");
  EXPECT_THROW(
      BuildAddRepoCmd("ubuntu", "24.04", "subscription", true, "not-a-release"),
      std::invalid_argument);
}

TEST(BareosSetupStepsShared, SupportsOpenSuseLeapPlatform)
{
  EXPECT_TRUE(
      IsSupportedSetupPlatform("opensuse-leap", PackageManager::Zypper));
}

TEST(BareosSetupStepsShared, RequiresManualRepositoryChoiceForTumbleweed)
{
  EXPECT_FALSE(
      IsSupportedSetupPlatform("opensuse-tumbleweed", PackageManager::Zypper));
  OsInfo tumbleweed;
  tumbleweed.distro = "opensuse-tumbleweed";
  tumbleweed.version = "20260828";
  const auto paths = SuggestRepoOsPaths(tumbleweed);
  ASSERT_FALSE(paths.empty());
  EXPECT_EQ(paths.front(), "SUSE_16");
  EXPECT_FALSE(IsSupportedSetupPlatform("opensuse", PackageManager::Zypper));
  EXPECT_TRUE(IsSupportedSetupPlatform("sles", PackageManager::Zypper));
}

TEST(BareosSetupStepsShared, BuildsWebServerServiceNameForPackageManager)
{
  EXPECT_EQ(BuildWebServerServiceName(PackageManager::Apt), "apache2");
  EXPECT_EQ(BuildWebServerServiceName(PackageManager::Dnf), "httpd");
  EXPECT_EQ(BuildWebServerServiceName(PackageManager::Yum), "httpd");
  EXPECT_EQ(BuildWebServerServiceName(PackageManager::Zypper), "apache2");
}

TEST(BareosSetupStepsShared, BuildsWebServerHttpsSetup)
{
  EXPECT_EQ(
      BuildWebServerHttpsSetupCmds(PackageManager::Apt),
      (std::vector<SetupCommand>{A2enmod({"ssl"}), A2ensite({"default-ssl"})}));
  const auto zypper_cmds = BuildWebServerHttpsSetupCmds(PackageManager::Zypper);
  ASSERT_EQ(zypper_cmds.size(), 3U);
  EXPECT_EQ(zypper_cmds[0], A2enmod({"ssl"}));
  EXPECT_EQ(zypper_cmds[1], A2enflag({"SSL"}));
  ASSERT_EQ(zypper_cmds[2].arguments.size(), 3U);
  EXPECT_EQ(zypper_cmds[2].tool, SetupTool::Sh);
  EXPECT_EQ(zypper_cmds[2].arguments[0], "-c");
  EXPECT_NE(zypper_cmds[2].arguments[1].find("bareos-setup-ssl.conf"),
            std::string::npos);
  EXPECT_NE(zypper_cmds[2].arguments[1].find("SSLEngine on"),
            std::string::npos);
  EXPECT_TRUE(BuildWebServerHttpsSetupCmds(PackageManager::Dnf).empty());
  EXPECT_TRUE(BuildWebServerHttpsSetupCmds(PackageManager::Yum).empty());
}

TEST(BareosSetupStepsShared, BuildsBareosDaemonServicesForPackageManager)
{
  EXPECT_EQ(BuildBareosDaemonServiceNames(PackageManager::Apt),
            (std::vector<std::string>{"bareos-director", "bareos-storage",
                                      "bareos-filedaemon"}));
  EXPECT_EQ(BuildBareosDaemonServiceNames(PackageManager::Dnf),
            (std::vector<std::string>{"bareos-dir", "bareos-sd", "bareos-fd"}));
  EXPECT_EQ(BuildBareosDaemonServiceNames(PackageManager::Yum),
            BuildBareosDaemonServiceNames(PackageManager::Dnf));
  EXPECT_EQ(BuildBareosDaemonServiceNames(PackageManager::Zypper),
            BuildBareosDaemonServiceNames(PackageManager::Dnf));
}

TEST(BareosSetupStepsShared, CatalogCheckUsesPackageSpecificDirectorUnit)
{
  const auto apt_command = BuildDirectorCatalogCheckCmd(PackageManager::Apt);
  const auto rpm_command = BuildDirectorCatalogCheckCmd(PackageManager::Dnf);
  EXPECT_NE(std::find(apt_command.arguments.begin(),
                      apt_command.arguments.end(), "bareos-director"),
            apt_command.arguments.end());
  EXPECT_NE(std::find(rpm_command.arguments.begin(),
                      rpm_command.arguments.end(), "bareos-dir"),
            rpm_command.arguments.end());
}

TEST(BareosSetupStepsShared, BuildsPackageCacheUpdateForAptAndZypper)
{
  EXPECT_EQ(BuildPackageCacheUpdateCmd(PackageManager::Apt),
            std::optional<SetupCommand>{AptGet({"update"})});
  EXPECT_EQ(BuildPackageCacheUpdateCmd(PackageManager::Zypper),
            std::optional<SetupCommand>{Zypper(
                {"--non-interactive", "--gpg-auto-import-keys", "refresh"})});
  EXPECT_FALSE(BuildPackageCacheUpdateCmd(PackageManager::Dnf));
  EXPECT_FALSE(BuildPackageCacheUpdateCmd(PackageManager::Yum));
}

TEST(BareosSetupStepsShared, BuildsZypperInstallWithAutoKeyImport)
{
  EXPECT_EQ(BuildInstallCmd(PackageManager::Zypper, {"bareos-director"}),
            Zypper({"--non-interactive", "--gpg-auto-import-keys", "install",
                    "bareos-director"}));
}

TEST(BareosSetupStepsShared, RejectsUnknownPackageManagerForInstall)
{
  EXPECT_THROW(BuildInstallCmd(PackageManager::Unknown, {}),
               std::invalid_argument);
  EXPECT_THROW(BuildInstallCmd(PackageManager::Unknown, {"bareos-director"}),
               std::invalid_argument);
}

TEST(BareosSetupStepsShared, JoinsSimpleCommandForDisplayWithoutQuoting)
{
  EXPECT_EQ(
      JoinCommandForDisplay({"systemctl", "enable", "--now", "bareos-dir"}),
      "systemctl enable --now bareos-dir");
}

TEST(BareosSetupStepsShared, JoinsCommandForDisplayQuotingArgsWithSpaces)
{
  EXPECT_EQ(JoinCommandForDisplay({"echo", "hello world"}),
            "echo 'hello world'");
}

TEST(BareosSetupStepsShared, JoinsCommandForDisplayEscapingEmbeddedQuotes)
{
  EXPECT_EQ(JoinCommandForDisplay({"su", "postgres", "-c", "it's fine"}),
            "su postgres -c 'it'\\''s fine'");
}

TEST(BareosSetupStepsShared, BuildsSubscriptionRepoCommandWithoutCredentials)
{
  const auto command
      = BuildAddRepoCmd("sles", "16.0", "subscription", true, "25");
  const auto argv = command.Argv();

  EXPECT_EQ(std::find(argv.begin(), argv.end(), "--config"), argv.end() - 3);
  EXPECT_EQ(std::find(argv.begin(), argv.end(), "-"), argv.end() - 2);
  EXPECT_EQ(std::find(argv.begin(), argv.end(), "login:hunter2"), argv.end());
  EXPECT_EQ(argv.back(),
            "https://download.bareos.com/bareos/release/25/SUSE_16/"
            "add_bareos_repositories.sh");
}

TEST(BareosSetupStepsShared, BuildsCurlUserConfig)
{
  EXPECT_EQ(BuildCurlUserConfig("login", "hunter2"),
            "user = \"login:hunter2\"\n");
  EXPECT_EQ(BuildCurlUserConfig("login", "quote\"slash\\"),
            "user = \"login:quote\\\"slash\\\\\"\n");
}

TEST(BareosSetupStepsShared, RejectsUnsafeCurlCredentialCharacters)
{
  for (const char ch : {'\r', '\n', '\0'}) {
    const std::string unsafe = std::string("before") + ch + "after";
    EXPECT_THROW(BuildCurlUserConfig(unsafe, "password"),
                 std::invalid_argument);
    EXPECT_THROW(BuildCurlUserConfig("login", unsafe), std::invalid_argument);
  }
}

TEST(BareosSetupStepsShared, RejectsExistingSetupConfigsBeforeOverwrite)
{
  const std::string dir_path = (std::filesystem::temp_directory_path()
                                / "bareos-setup-test-existing-config-XXXXXX")
                                   .string();
  std::vector<char> buffer(dir_path.begin(), dir_path.end());
  buffer.push_back('\0');
  ASSERT_NE(mkdtemp(buffer.data()), nullptr);
  const std::filesystem::path fake_dir = buffer.data();
  const std::filesystem::path admin_path = fake_dir / "admin.conf";
  const std::filesystem::path absent_path = fake_dir / "not-created.conf";
  {
    std::ofstream out(admin_path);
    out << "preexisting\n";
  }

  // The check itself is a privileged shell command, because the wizard
  // config directories are not readable for unprivileged users.
  const auto existing_cmd = BuildFileAbsentCheckCmd(admin_path.string());
  const auto existing_argv = existing_cmd.Argv();
  ASSERT_EQ(existing_argv.size(), 5U);
  EXPECT_EQ(existing_argv[0], "sh");
  EXPECT_EQ(existing_argv[4], admin_path.string());
  SetupContext context;
  EXPECT_NE(
      context.Run(existing_cmd, [](std::string_view, std::string_view) {}), 0);
  EXPECT_EQ(context.Run(BuildFileAbsentCheckCmd(absent_path.string()),
                        [](std::string_view, std::string_view) {}),
            0);

  const std::string message
      = BuildExistingSetupConfigError({admin_path.string()});
  EXPECT_NE(message.find(admin_path.string()), std::string::npos);
  EXPECT_EQ(message.find(absent_path.string()), std::string::npos);
  EXPECT_NE(message.find("Refusing to continue"), std::string::npos);

  std::error_code ec;
  std::filesystem::remove_all(fake_dir, ec);
}

TEST(BareosSetupStepsShared, OwnsOnlyTheAdminConfigPath)
{
  // The WebUI proxy configuration is deliberately not setup-owned: setup
  // never writes it, so an administrator's own file must not block setup.
  EXPECT_EQ(SetupOwnedConfigPaths(),
            (std::vector<std::string>{SetupAdminConfigPath()}));
  EXPECT_EQ(SetupAdminConfigPath(),
            "/etc/bareos/bareos-dir.d/console/admin.conf");
}

TEST(BareosSetupStepsShared, CreatesAdminConfigWithoutClobbering)
{
  FakeToolPath tools({"setfacl"});
  tools.SetToolScript("setfacl", "echo setfacl $* >> '"
                                     + (tools.directory() / "log.txt").string()
                                     + "'\nexit 0\n");
  SetupContext context;
  const auto temporary = context.CreateTemporaryFile("exclusive-config-test");
  const auto directory = temporary.parent_path();
  const auto target = directory / "nested" / "admin.conf";
  std::filesystem::create_directory(target.parent_path());
  const auto output = [](std::string_view, std::string_view) {};
  const auto command = BuildExclusiveConfigWriteCmd(target.string());
  ASSERT_EQ(context.RunWithInput(command, "original\n", output), 0);
  EXPECT_EQ(std::filesystem::status(target).permissions()
                & std::filesystem::perms::mask,
            std::filesystem::perms::owner_read
                | std::filesystem::perms::owner_write
                | std::filesystem::perms::group_read);
  EXPECT_NE(context.RunWithInput(command, "", output), 0);
  std::ifstream file(target);
  EXPECT_EQ(std::string((std::istreambuf_iterator<char>(file)),
                        std::istreambuf_iterator<char>()),
            "original\n");
  const auto commands = tools.LoggedCommands();
  EXPECT_NE(std::find_if(commands.begin(), commands.end(),
                         [](const auto& line) {
                           return line.find("setfacl -b ") != std::string::npos;
                         }),
            commands.end());

  const auto link = directory / "dangling";
  std::filesystem::create_symlink(directory / "missing", link);
  EXPECT_NE(context.RunWithInput(BuildExclusiveConfigWriteCmd(link.string()),
                                 "", output),
            0);
  EXPECT_FALSE(std::filesystem::exists(directory / "missing"));
  const auto existing_directory = directory / "existing-directory";
  std::filesystem::create_directory(existing_directory);
  EXPECT_NE(context.RunWithInput(
                BuildExclusiveConfigWriteCmd(existing_directory.string()),
                "secret\n", output),
            0);
  EXPECT_TRUE(std::filesystem::is_empty(existing_directory));
  std::filesystem::remove(existing_directory);
  std::filesystem::remove(link);
  std::filesystem::remove(target);
  std::filesystem::remove(target.parent_path());
  context.Remove(temporary);
}

TEST(BareosSetupStepsShared, DoesNotPublishPartialAdminConfigAfterWriteFailure)
{
  FakeToolPath tools({"setfacl", "cat"});
  tools.SetToolScript("setfacl", "exit 0\n");
  tools.SetToolScript("cat", "head -c 2\nexit 1\n");
  SetupContext context;
  const auto temporary = context.CreateTemporaryFile("exclusive-config-fail");
  const auto directory = temporary.parent_path();
  const auto target = directory / "admin.conf";

  EXPECT_NE(context.RunWithInput(BuildExclusiveConfigWriteCmd(target.string()),
                                 "secret-that-must-not-be-published\n",
                                 [](std::string_view, std::string_view) {}),
            0);
  EXPECT_FALSE(std::filesystem::exists(target));
  for (const auto& entry : std::filesystem::directory_iterator(directory)) {
    EXPECT_FALSE(
        entry.path().filename().string().starts_with(".bareos-setup."));
  }
  context.Remove(temporary);
}

TEST(BareosSetupStepsShared, ConcurrentAdminConfigCreationHasOneWinner)
{
  FakeToolPath tools({"setfacl"});
  tools.SetToolScript("setfacl", "exit 0\n");
  SetupContext context;
  const auto temporary = context.CreateTemporaryFile("exclusive-config-race");
  const auto target = temporary.parent_path() / "admin.conf";
  const auto command = BuildExclusiveConfigWriteCmd(target.string());
  std::barrier start(2);
  std::array<int, 2> results{-1, -1};
  std::array<std::string, 2> errors;
  std::array<std::thread, 2> writers;
  for (size_t i = 0; i < writers.size(); ++i) {
    writers[i] = std::thread([&, i] {
      start.arrive_and_wait();
      try {
        results[i]
            = context.RunWithInput(command, i == 0 ? "first\n" : "second\n",
                                   [](std::string_view, std::string_view) {});
      } catch (const std::exception& error) {
        errors[i] = error.what();
      }
    });
  }
  for (auto& writer : writers) writer.join();
  EXPECT_EQ(std::count(results.begin(), results.end(), 0), 1);
  for (size_t i = 0; i < results.size(); ++i) {
    EXPECT_TRUE(results[i] == 0 || results[i] > 0 || !errors[i].empty());
  }
  std::ifstream file(target);
  const std::string content((std::istreambuf_iterator<char>(file)),
                            std::istreambuf_iterator<char>());
  EXPECT_EQ(content, results[0] == 0 ? "first\n" : "second\n");
  std::filesystem::remove(target);
  context.Remove(temporary);
}

TEST(BareosSetupStepsShared, ReportsMissingAdminConfigWriteTools)
{
  SetupContext context;
  ASSERT_TRUE(context.IsToolAvailable(SetupTool::Sh));
  const auto temporary = context.CreateTemporaryFile("exclusive-config-tools");
  const auto target = temporary.parent_path() / "admin.conf";
  FakeToolPath empty_path({}, false);
  std::string output;
  EXPECT_NE(
      context.RunWithInput(BuildExclusiveConfigWriteCmd(target.string()), "",
                           [&output](std::string_view line, std::string_view) {
                             output += line;
                           }),
      0);
  EXPECT_NE(output.find("mktemp, setfacl, chmod, cat, ln, and rm are required"),
            std::string::npos);
  EXPECT_FALSE(std::filesystem::exists(target));
  context.Remove(temporary);
}

namespace {

// Runs one setup step against a real (but unconnected-to-a-browser)
// WsCodec so RunSetupStepForTests() has a valid fd to send "output"/"done"
// messages to; the messages themselves are discarded since these tests
// only assert on which commands were executed.
int RunStepDiscardingOutput(const std::string& step,
                            const std::string& json_message = "{}",
                            bool peer_is_loopback = true,
                            bool dry_run = false,
                            const std::filesystem::path& catalog_marker
                            = "/var/lib/bareos/.catalog-initialized",
                            const std::filesystem::path& admin_config_path = {},
                            const OsInfo& os = TestOs())
{
  int sockets[2];
  if (socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) != 0) {
    throw std::runtime_error("socketpair failed");
  }
  std::thread drain([fd = sockets[1]]() {
    char buffer[4096];
    while (read(fd, buffer, sizeof(buffer)) > 0) {}
    close(fd);
  });
  // Ensure the drain thread is always joined, even if RunSetupStepForTests()
  // throws (e.g. an unsupported-platform check) -- otherwise a joinable
  // std::thread destructing during stack unwinding calls std::terminate().
  try {
    const int result
        = RunSetupStepForTests(sockets[0], step, json_message, peer_is_loopback,
                               dry_run, catalog_marker, admin_config_path, &os);
    close(sockets[0]);
    drain.join();
    return result;
  } catch (...) {
    close(sockets[0]);
    drain.join();
    throw;
  }
}

}  // namespace

TEST(BareosSetupSessionOrchestration, InstallsPackagesForSupportedPlatforms)
{
  for (const auto manager :
       {PackageManager::Apt, PackageManager::Dnf, PackageManager::Zypper}) {
    SCOPED_TRACE(PackageManagerName(manager));
    FakeToolPath tools({"apt-get", "dnf", "zypper", "systemctl"});
    const auto os = TestOs(manager);
    ASSERT_EQ(
        RunStepDiscardingOutput("packages", "{}", true, false, {}, {}, os), 0);
    const auto commands = tools.LoggedCommands();
    const auto bareos = std::find_if(
        commands.begin(), commands.end(), [](const auto& command) {
          return command.find("bareos-filedaemon") != std::string::npos;
        });
    ASSERT_NE(bareos, commands.end());
    if (manager == PackageManager::Apt) {
      const auto postgres = std::find(commands.begin(), commands.end(),
                                      "apt-get install -y postgresql");
      const auto service = std::find(commands.begin(), commands.end(),
                                     "systemctl enable --now postgresql");
      ASSERT_NE(postgres, commands.end());
      ASSERT_NE(service, commands.end());
      EXPECT_LT(postgres, service);
      EXPECT_LT(service, bareos);
      EXPECT_EQ(bareos->find("postgresql"), std::string::npos);
    } else {
      EXPECT_NE(bareos->find("postgresql-server"), std::string::npos);
    }
  }
}

TEST(BareosSetupSessionOrchestration,
     CatalogStepEnablesDaemonsAfterInitialization)
{
  // Regression test: InstallPackages() alone never enabled/started the
  // bareos-dir/bareos-sd/bareos-fd services, so CreateAdmin()'s
  // "systemctl restart bareos-dir" used to fail with "Unit cannot be
  // restarted because it is inactive." This asserts the catalog step's
  // command sequence still ends with enabling all three daemons.
  const auto os = TestOs();
  FakeToolPath fake_tools(
      {"bash", "postgresql-setup", "systemctl", "su", "install", "bareos-dir"});
  const auto marker = fake_tools.directory() / "catalog-marker";
  ASSERT_EQ(RunStepDiscardingOutput("catalog", "{}", true, false, marker), 0);
  const auto commands = fake_tools.LoggedCommands();
  ASSERT_FALSE(commands.empty());
  const auto daemon_services = BuildBareosDaemonServiceNames(os.pkg_mgr);
  const auto enable_it = std::find_if(
      commands.begin(), commands.end(), [&](const auto& line) {
        return line.find("systemctl enable --now") != std::string::npos
               && std::all_of(daemon_services.begin(), daemon_services.end(),
                              [&](const auto& service) {
                                return line.find(service) != std::string::npos;
                              });
      });
  ASSERT_NE(enable_it, commands.end());
  const auto marker_it
      = std::find_if(commands.begin(), commands.end(), [&](const auto& line) {
          return line.find(marker.string()) != std::string::npos;
        });
  ASSERT_NE(marker_it, commands.end());
  EXPECT_LT(marker_it - commands.begin(), enable_it - commands.begin());
}

TEST(BareosSetupSessionOrchestration, ValidatesCatalogBeforeWritingMarker)
{
  const auto manager = TestOs().pkg_mgr;
  const bool has_scripts = !BuildCatalogInitScripts(manager).empty();
  for (const bool initialize_success : {false, true}) {
    if (initialize_success && !has_scripts) continue;
    SCOPED_TRACE(initialize_success);
    FakeToolPath tools({"bash", "postgresql-setup", "systemctl", "su",
                        "install", "bareos-dir"});
    const auto initialized = tools.directory() / "initialized";
    const auto checks = tools.directory() / "checks";
    const auto sequence = tools.directory() / "sequence";
    tools.SetToolScript(
        "bareos-dir",
        "echo check >> '" + checks.string() + "'\n" + "echo probe >> '"
            + sequence.string() + "'\n"
            + (initialize_success ? "test -e '" + initialized.string() + "'\n"
                                  : "exit 1\n"));
    tools.SetToolScript("su", "echo \"su $*\" >> '" + sequence.string()
                                  + "'\ntouch '" + initialized.string()
                                  + "'\n");
    tools.SetToolScript(
        "systemctl", "echo \"systemctl $*\" >> '" + sequence.string() + "'\n");
    tools.SetToolScript("install", "touch \"$5\"\n");
    const auto marker = tools.directory() / "catalog-marker";
    if (initialize_success) {
      EXPECT_EQ(RunStepDiscardingOutput("catalog", "{}", true, false, marker),
                0);
    } else {
      EXPECT_THROW(
          RunStepDiscardingOutput("catalog", "{}", true, false, marker),
          std::runtime_error);
    }
    EXPECT_EQ(std::filesystem::exists(marker), initialize_success);
    std::ifstream check_log(checks);
    EXPECT_EQ(std::count(std::istreambuf_iterator<char>(check_log),
                         std::istreambuf_iterator<char>(), '\n'),
              2);
    if (initialize_success) {
      std::ifstream sequence_log(sequence);
      const std::string events((std::istreambuf_iterator<char>(sequence_log)),
                               std::istreambuf_iterator<char>());
      const auto grant = events.find("grant_bareos_privileges");
      const auto probe = events.rfind("probe\n");
      const auto enable = events.find("systemctl enable --now bareos-");
      ASSERT_NE(grant, std::string::npos);
      ASSERT_NE(probe, std::string::npos);
      ASSERT_NE(enable, std::string::npos);
      EXPECT_LT(grant, probe);
      EXPECT_LT(probe, enable);
    }
  }
}

TEST(BareosSetupSessionOrchestration, ValidatesCatalogBeforeTrustingMarker)
{
  for (const bool catalog_healthy : {true, false}) {
    SCOPED_TRACE(catalog_healthy);
    FakeToolPath tools({"systemctl", "bareos-dir", "install", "su"});
    const auto marker = tools.directory() / "catalog-marker";
    std::ofstream(marker) << "marker";
    const auto log = tools.directory() / "log.txt";
    tools.SetToolScript(
        "systemctl",
        "echo \"systemctl $*\" >> '" + log.string()
            + "'\n"
              "case \"$*\" in\n"
              "  *--property=User*) echo bareos ;;\n"
              "  *--property=Group*) echo bareos ;;\n"
              "esac\n");
    if (!catalog_healthy) {
      tools.SetToolScript("bareos-dir", "echo \"bareos-dir $*\" >> '"
                                            + log.string() + "'\nexit 1\n");
    }

    if (catalog_healthy) {
      EXPECT_EQ(RunStepDiscardingOutput("catalog", "{}", true, false, marker),
                0);
    } else {
      try {
        RunStepDiscardingOutput("catalog", "{}", true, false, marker);
        ADD_FAILURE() << "Expected catalog validation failure";
      } catch (const std::runtime_error& error) {
        EXPECT_NE(std::string(error.what()).find("could not be validated"),
                  std::string::npos);
      }
    }
    const auto commands = tools.LoggedCommands();
    EXPECT_NE(std::find(commands.begin(), commands.end(),
                        "bareos-dir -t --user bareos --group bareos"),
              commands.end());
    const auto started = std::find_if(
        commands.begin(), commands.end(), [](const auto& command) {
          return command.starts_with("systemctl enable --now");
        });
    EXPECT_EQ(started != commands.end(), catalog_healthy);
    EXPECT_TRUE(std::filesystem::exists(marker));
    EXPECT_TRUE(
        std::none_of(commands.begin(), commands.end(), [](const auto& command) {
          return command.starts_with("su ") || command.starts_with("install ");
        }));
  }
}

TEST(BareosSetupSessionOrchestration, RefusesUnverifiableDirectorServiceGroup)
{
  FakeToolPath tools({"systemctl", "bareos-dir", "id"});
  const auto marker = tools.directory() / "catalog-marker";
  std::ofstream(marker) << "marker";
  tools.SetToolScript(
      "systemctl", "case \"$*\" in *--property=User*) echo bareos ;; esac\n");
  tools.SetToolScript("id", "exit 1\n");
  EXPECT_THROW(RunStepDiscardingOutput("catalog", "{}", true, false, marker),
               std::runtime_error);
  EXPECT_TRUE(tools.LoggedCommands().empty());
}

TEST(BareosSetupSessionOrchestration, UsesDirectorUsersPrimaryGroup)
{
  FakeToolPath tools({"systemctl", "bareos-dir", "id"});
  const auto marker = tools.directory() / "catalog-marker";
  std::ofstream(marker) << "marker";
  tools.SetToolScript(
      "systemctl", "case \"$*\" in *--property=User*) echo bareos ;; esac\n");
  tools.SetToolScript("id", "printf 'primary-group\\n'\n");
  EXPECT_EQ(RunStepDiscardingOutput("catalog", "{}", true, false, marker), 0);
  const auto commands = tools.LoggedCommands();
  EXPECT_NE(std::find(commands.begin(), commands.end(),
                      "bareos-dir -t --user bareos --group primary-group"),
            commands.end());
}

TEST(BareosSetupSessionOrchestration, RefusesUninspectableCatalogMarker)
{
  FakeToolPath tools({"systemctl", "install", "su"});
  const auto marker = tools.directory() / "loop";
  std::filesystem::create_symlink("loop", marker);
  EXPECT_THROW(RunStepDiscardingOutput("catalog", "{}", true, false, marker),
               std::runtime_error);
  EXPECT_TRUE(tools.LoggedCommands().empty());
}

TEST(BareosSetupSessionOrchestration, ValidatesTapeChoicesBeforeCommands)
{
  FakeToolPath tools({"apt-get", "dnf", "yum", "zypper", "systemctl"});
  EXPECT_THROW(
      RunStepDiscardingOutput("packages", R"({"tape_support":"false"})"),
      std::runtime_error);
  EXPECT_THROW(RunStepDiscardingOutput(
                   "packages",
                   R"({"tape_support":false,"allow_tape_repositories":true})"),
               std::runtime_error);
  EXPECT_TRUE(tools.LoggedCommands().empty());
  EXPECT_EQ(RunStepDiscardingOutput("packages", R"({"tape_support":false})",
                                    true, true),
            0);
}
TEST(BareosSetupSessionOrchestration, AdminStepWritesWebuiTlsPskConsole)
{
  ResetSetupProgressForTests();
  const std::string dir_path = (std::filesystem::temp_directory_path()
                                / "bareos-setup-test-admin-conf-XXXXXX")
                                   .string();
  std::vector<char> buffer(dir_path.begin(), dir_path.end());
  buffer.push_back('\0');
  ASSERT_NE(mkdtemp(buffer.data()), nullptr);
  const std::filesystem::path fake_dir = buffer.data();
  const std::filesystem::path log_path = fake_dir / "log.txt";
  const std::filesystem::path resource_path = fake_dir / "admin.conf";

  const auto write_shim
      = [&](const std::string& name, const std::string& body) {
          const std::filesystem::path shim = fake_dir / name;
          std::ofstream out(shim);
          out << "#!/bin/sh\n" << body;
          out.close();
          std::filesystem::permissions(
              shim, std::filesystem::perms::owner_all
                        | std::filesystem::perms::group_read
                        | std::filesystem::perms::group_exec
                        | std::filesystem::perms::others_read
                        | std::filesystem::perms::others_exec);
        };
  write_shim("setfacl", "exit 0\n");
  write_shim("chown",
             "echo \"chown $*\" >> '" + log_path.string() + "'\nexit 0\n");
  write_shim("systemctl",
             "echo \"systemctl $*\" >> '" + log_path.string() + "'\nexit 0\n");

  const char* current_path = getenv("PATH");
  const std::string old_path = current_path != nullptr ? current_path : "";
  setenv("PATH", (fake_dir.string() + ":" + old_path).c_str(), 1);

  const int result = RunStepDiscardingOutput("admin", "{}", true, false,
                                             "/tmp/bareos-test-catalog-marker",
                                             resource_path);

  setenv("PATH", old_path.c_str(), 1);
  std::ifstream resource(resource_path);
  const std::string content((std::istreambuf_iterator<char>(resource)),
                            std::istreambuf_iterator<char>());
  std::ifstream log(log_path);
  const std::string commands((std::istreambuf_iterator<char>(log)),
                             std::istreambuf_iterator<char>());
  std::error_code ec;
  std::filesystem::remove_all(fake_dir, ec);

  ASSERT_EQ(result, 0);
  EXPECT_NE(content.find("Profile = \"webui-admin\""), std::string::npos);
  EXPECT_NE(content.find("TLS Enable = No"), std::string::npos);
  EXPECT_EQ(content.find("TLS Enable = yes"), std::string::npos);
  EXPECT_NE(commands.find("systemctl restart bareos-dir"), std::string::npos);
  ResetSetupProgressForTests();
}

TEST(BareosSetupSessionOrchestration,
     AdminStepAbortsBeforeOverwritingExistingConfig)
{
  const std::string dir_path = (std::filesystem::temp_directory_path()
                                / "bareos-setup-test-existing-check-XXXXXX")
                                   .string();
  std::vector<char> buffer(dir_path.begin(), dir_path.end());
  buffer.push_back('\0');
  ASSERT_NE(mkdtemp(buffer.data()), nullptr);
  const std::filesystem::path fake_dir = buffer.data();
  const std::filesystem::path log_path = fake_dir / "log.txt";

  const auto write_shim
      = [&](const std::string& name, const std::string& body) {
          const std::filesystem::path shim = fake_dir / name;
          std::ofstream out(shim);
          out << "#!/bin/sh\n" << body;
          out.close();
          std::filesystem::permissions(
              shim, std::filesystem::perms::owner_all
                        | std::filesystem::perms::group_read
                        | std::filesystem::perms::group_exec
                        | std::filesystem::perms::others_read
                        | std::filesystem::perms::others_exec);
        };
  write_shim("sh", "echo \"sh $*\" >> '" + log_path.string() + "'\nexit 1\n");
  write_shim("install",
             "echo \"install $*\" >> '" + log_path.string() + "'\nexit 0\n");

  const char* current_path = getenv("PATH");
  const std::string old_path = current_path != nullptr ? current_path : "";
  setenv("PATH", (fake_dir.string() + ":" + old_path).c_str(), 1);

  EXPECT_THROW(RunStepDiscardingOutput("admin", "{}", true, false,
                                       "/tmp/bareos-test-catalog-marker",
                                       fake_dir / "admin.conf"),
               std::runtime_error);

  setenv("PATH", old_path.c_str(), 1);
  std::ifstream log(log_path);
  const std::string commands((std::istreambuf_iterator<char>(log)),
                             std::istreambuf_iterator<char>());
  std::error_code ec;
  std::filesystem::remove_all(fake_dir, ec);

  EXPECT_NE(commands.find("sh -c test ! -e"), std::string::npos);
  EXPECT_EQ(commands.find("install "), std::string::npos);
}

TEST(BareosSetupSessionOrchestration, ProxyStepWritesNoProxyConfiguration)
{
  // bareos-webui-proxy's built-in defaults already describe exactly the
  // layout setup creates (loopback listener on 9104, bareos-dir on 9101),
  // and the service falls back to them when no configuration file exists.
  // Writing one would only restate the defaults -- and, because the
  // service runs as User=bareos/Group=bareos rather than root, it would
  // also need an easy-to-forget chown to stay readable. Not writing it at
  // all avoids that class of bug and leaves an administrator's own
  // configuration untouched.
  const auto os = TestOs();
  FakeToolPath fake_tools({"install", "chown", "systemctl", "a2enmod",
                           "a2ensite", "a2enflag", "openssl", "chmod", "cat",
                           "sh"});
  ASSERT_EQ(RunStepDiscardingOutput("proxy"), 0);
  const auto commands = fake_tools.LoggedCommands();
  ASSERT_FALSE(commands.empty());
  for (const auto& line : commands) {
    EXPECT_EQ(line.find("bareos-webui-proxy.ini"), std::string::npos) << line;
  }
  const auto enable_it
      = std::find_if(commands.begin(), commands.end(), [](const auto& line) {
          return line.find("systemctl enable --now bareos-webui-proxy")
                 != std::string::npos;
        });
  ASSERT_NE(enable_it, commands.end());
  const auto selinux_it
      = std::find_if(commands.begin(), commands.end(), [](const auto& line) {
          return line.find("httpd_can_network_connect") != std::string::npos;
        });
  ASSERT_NE(selinux_it, commands.end());
  const std::string web_server
      = "systemctl enable --now " + BuildWebServerServiceName(os.pkg_mgr);
  const auto web_server_it = std::find_if(
      commands.begin(), commands.end(), [&web_server](const auto& line) {
        return line.find(web_server) != std::string::npos;
      });
  ASSERT_NE(web_server_it, commands.end());
  EXPECT_LT(enable_it - commands.begin(), web_server_it - commands.begin());
  EXPECT_LT(selinux_it - commands.begin(), web_server_it - commands.begin());
}

TEST(BareosSetupSessionOrchestration, InstallPackagesRunsThePackageManager)
{
  const auto os = TestOs();
  const auto install_cmd = BuildInstallCmd(os.pkg_mgr, {"bareos-filedaemon"});
  const auto install_argv = install_cmd.Argv();
  ASSERT_FALSE(install_argv.empty());
  FakeToolPath fake_tools({install_argv.front(), "systemctl", "zypper"});
  ASSERT_EQ(RunStepDiscardingOutput("packages"), 0);
  const auto commands = fake_tools.LoggedCommands();
  ASSERT_FALSE(commands.empty());
  EXPECT_NE(std::find_if(
                commands.begin(), commands.end(),
                [&install_cmd](const auto& line) {
                  return line.starts_with(install_cmd.Argv().front() + " ")
                         && line.find(" install ") != std::string::npos
                         && line.find("bareos-director") != std::string::npos;
                }),
            commands.end());
}

TEST(BareosSetupSessionOrchestration, StorageCustomizationStepIsRemoved)
{
  EXPECT_THROW(RunStepDiscardingOutput("storage"), std::runtime_error);
}

TEST(BareosSetupSessionOrchestration,
     RepositoryStepRejectsRemoteSubscriptionCredentials)
{
  const auto os = TestOs();
  const std::string json_message
      = "{\"distro\":\"" + os.distro + "\",\"version\":\"" + os.version
        + "\",\"repository\":\"subscription\",\"repository_login\":\"login\","
          "\"repository_password\":\"hunter2\"}";

  EXPECT_THROW(RunStepDiscardingOutput("repository", json_message, false),
               std::runtime_error);
}

TEST(BareosSetupSessionOrchestration, RepositoryStepRejectsChangedPlatform)
{
  FakeToolPath tools({"curl", "bash"});
  const std::string message
      = R"({"distro":"debian","version":"12","repository":"community"})";
  try {
    RunStepDiscardingOutput("repository", message);
    FAIL() << "Expected platform change to be rejected";
  } catch (const std::runtime_error& error) {
    EXPECT_NE(std::string(error.what()).find("detected platform changed"),
              std::string::npos);
  }
  EXPECT_TRUE(tools.LoggedCommands().empty());
}

TEST(BareosSetupSessionOrchestration,
     DryRunRepositoryStepDoesNotExecuteCommands)
{
  auto os = TestOs();
  os.distro = "ubuntu";
  os.version = "24.04";
  FakeToolPath fake_tools({"curl", "bash", PackageManagerName(os.pkg_mgr),
                           "apt-get", "zypper", "dnf", "yum"});
  const std::string json_message = "{\"distro\":\"" + os.distro
                                   + "\",\"version\":\"" + os.version
                                   + "\",\"repository\":\"subscription\"}";
  EXPECT_EQ(RunStepDiscardingOutput("repository", json_message, false, true, {},
                                    {}, os),
            0);
  EXPECT_TRUE(fake_tools.LoggedCommands().empty());
}

TEST(BareosSetupSessionOrchestration, RepositoryDownloadStopsOnFailure)
{
  const auto os = TestOs();
  FakeToolPath tools({"curl", "bash"});
  tools.SetToolScript("curl", "echo \"curl $*\" >> '"
                                  + (tools.directory() / "log.txt").string()
                                  + "'\nexit 1\n");

  const std::string json_message = "{\"distro\":\"" + os.distro
                                   + "\",\"version\":\"" + os.version
                                   + "\",\"repository\":\"community\"}";
  try {
    RunStepDiscardingOutput("repository", json_message);
    FAIL() << "Expected repository download failure";
  } catch (const std::runtime_error& error) {
    EXPECT_NE(
        std::string(error.what()).find(BuildRepoOsPath(os.distro, os.version)),
        std::string::npos);
    EXPECT_NE(std::string(error.what()).find("network connectivity"),
              std::string::npos);
  }
  const auto commands = tools.LoggedCommands();
  ASSERT_EQ(commands.size(), 1);
  EXPECT_NE(commands[0].find("add_bareos_repositories.sh"), std::string::npos);
  EXPECT_EQ(commands[0].find("--head"), std::string::npos);
}

TEST(BareosSetupSessionOrchestration, RepositoryDownloadDoesNotRequireHead)
{
  const auto os = TestOs();
  FakeToolPath tools({"curl", "bash", "apt-get", "dnf", "yum", "zypper"});
  tools.SetToolScript("curl", "echo \"curl $*\" >> '"
                                  + (tools.directory() / "log.txt").string()
                                  + "'\ncase \" $* \" in *' --head '*) exit 1 ;; esac\n"
                                    "exit 0\n");
  const std::string message = "{\"distro\":\"" + os.distro + "\",\"version\":\""
                              + os.version + "\",\"repository\":\"community\"}";
  EXPECT_EQ(RunStepDiscardingOutput("repository", message), 0);
  const auto commands = tools.LoggedCommands();
  ASSERT_GE(commands.size(), 2);
  EXPECT_NE(commands[0].find("add_bareos_repositories.sh"), std::string::npos);
  EXPECT_EQ(commands[0].find("--head"), std::string::npos);
  EXPECT_TRUE(commands[1].starts_with("bash "));
}

TEST(BareosSetupSessionOrchestration, SubscriptionUsesAuthenticatedDownloads)
{
  const auto os = TestOs();
  for (const bool succeeds : {false, true}) {
    FakeToolPath tools({"curl", "bash", "apt-get", "dnf", "yum", "zypper"});
    const auto stdin_marker = tools.directory() / "stdin-received";
    tools.SetToolScript(
        "curl", "echo \"curl $*\" >> '"
                    + (tools.directory() / "log.txt").string()
                    + "'\ncase \" $* \" in *' --head '*) exit 1 ;; esac\n"
                      "case \" $* \" in *' --config - '*) ;; *) exit 2 ;; esac\n"
                      "credentials=$(cat)\n"
                      "if [ \"$credentials\" != 'user = \"login:password\"' ]; "
                      "then exit 3; fi\n"
                      "echo received >> '"
                    + stdin_marker.string()
                    + "'\n"
                      "case \"$*\" in */bareos/release/) "
                      "echo '<a href=\"25/\">25</a>'; exit 0 ;; esac\n"
                    + (succeeds ? "exit 0\n" : "exit 1\n"));
    const std::string message
        = "{\"distro\":\"" + os.distro + "\",\"version\":\"" + os.version
          + "\",\"repository\":\"subscription\",\"repository_login\":\"login\","
            "\"repository_password\":\"password\",\"repo_os_path\":\""
          + BuildRepoOsPath(os.distro, os.version) + "\"}";
    try {
      EXPECT_EQ(RunStepDiscardingOutput("repository", message), 0);
      EXPECT_TRUE(succeeds);
    } catch (const std::runtime_error& error) {
      EXPECT_FALSE(succeeds);
      EXPECT_NE(std::string(error.what()).find("subscription credentials"),
                std::string::npos);
    }
    const auto commands = tools.LoggedCommands();
    ASSERT_GE(commands.size(), 2);
    EXPECT_NE(commands[0].find("/bareos/release/"), std::string::npos);
    EXPECT_NE(commands[1].find("/25/"), std::string::npos);
    EXPECT_NE(commands[0].find("--config -"), std::string::npos);
    EXPECT_NE(commands[1].find("--config -"), std::string::npos);
    std::ifstream received(stdin_marker);
    const std::string records((std::istreambuf_iterator<char>(received)),
                              std::istreambuf_iterator<char>());
    EXPECT_EQ(records, "received\nreceived\n");
    for (const auto& command : commands) {
      EXPECT_EQ(command.find("--head"), std::string::npos);
      EXPECT_EQ(command.find("password"), std::string::npos);
    }
    EXPECT_EQ(commands.size() > 2, succeeds);
  }
}

TEST(BareosSetupSessionOrchestration,
     UbuntuRepositoryUsesDiscoveredSubscriptionRelease)
{
  auto os = TestOs();
  os.distro = "ubuntu";
  os.version = "24.04";
  const std::array<std::string, 2> cases[]{{"25", "xUbuntu_24.04"},
                                           {"26", "Ubuntu_24.04"}};
  for (const auto& [release, repo_path] : cases) {
    SCOPED_TRACE(release);
    FakeToolPath tools({"curl", "bash", "apt-get"});
    tools.SetToolScript(
        "curl", "echo \"curl $*\" >> '"
                    + (tools.directory() / "log.txt").string()
                    + "'\ncat >/dev/null\n"
                      "case \"$*\" in */bareos/release/) "
                      "echo '<a href=\""
                    + release + "/\">" + release
                    + "</a>' ;; esac\nexit 0\n");
    const std::string message
        = "{\"distro\":\"ubuntu\",\"version\":\"24.04\","
          "\"repository\":\"subscription\",\"repository_login\":\"login\","
          "\"repository_password\":\"password\"}";
    ASSERT_EQ(
        RunStepDiscardingOutput("repository", message, true, false, {}, {}, os),
        0);
    const auto commands = tools.LoggedCommands();
    ASSERT_GE(commands.size(), 2);
    EXPECT_NE(commands[1].find("/release/" + release + "/" + repo_path
                               + "/add_bareos_repositories.sh"),
              std::string::npos);
  }
}

TEST(BareosSetupSessionOrchestration,
     SmokeTestOnlyChecksDaemonStatusNotConfigAsRoot)
{
  // Regression test: this step used to also run "bareos-dir -t"/
  // "bareos-sd -t" directly (as root) to validate the config, which
  // fails with "Peer authentication failed for user \"bareos\"" since
  // these daemons connect to the catalog via PostgreSQL peer auth as
  // their own systemd User= (not root). Since InitializeCatalog()
  // already starts these daemons via "systemctl enable --now", a
  // successful "systemctl is-active" already implies the config parsed
  // and the daemon is running correctly -- so smoke_test must rely on
  // is-active alone and never invoke the daemon binaries directly.
  const auto os = TestOs();
  FakeToolPath fake_tools({"systemctl"});
  ASSERT_EQ(RunStepDiscardingOutput("smoke_test"), 0);
  const auto commands = fake_tools.LoggedCommands();
  auto services = BuildBareosDaemonServiceNames(os.pkg_mgr);
  services.emplace_back("bareos-webui-proxy");
  for (const auto& service : services) {
    const std::string expected = std::string("systemctl is-active ") + service;
    EXPECT_NE(std::find_if(commands.begin(), commands.end(),
                           [&expected](const auto& line) {
                             return line.find(expected) != std::string::npos;
                           }),
              commands.end());
  }
  const std::string web_server
      = "systemctl is-active " + BuildWebServerServiceName(os.pkg_mgr);
  EXPECT_NE(std::find_if(commands.begin(), commands.end(),
                         [&web_server](const auto& line) {
                           return line.find(web_server) != std::string::npos;
                         }),
            commands.end());
}

TEST(BareosSetupStepsShared, ParsesIdLikeFromOsRelease)
{
  const auto info = ParseOsRelease(
      "ID=eurolinux\nID_LIKE=\"rhel centos fedora\"\nVERSION_ID=\"9.4\"\n"
      "PRETTY_NAME=\"EuroLinux 9.4\"\n");

  EXPECT_EQ(info.distro, "eurolinux");
  EXPECT_EQ(info.version, "9.4");
  EXPECT_EQ(info.pretty_name, "EuroLinux 9.4");
  EXPECT_EQ(info.id_like,
            (std::vector<std::string>{"rhel", "centos", "fedora"}));
}

TEST(BareosSetupStepsShared, ParsesOsReleaseWithoutIdLike)
{
  const auto info = ParseOsRelease("ID=debian\nVERSION_ID=\"13\"\n");

  EXPECT_EQ(info.distro, "debian");
  EXPECT_TRUE(info.id_like.empty());
}

TEST(BareosSetupStepsShared, ParsesOsReleaseWithSingleQuotesAndEscapes)
{
  const auto info = ParseOsRelease(
      "# ignored comment=with a value\n"
      "\n"
      "ID='debian'\n"
      "VERSION_ID='13'\n"
      "PRETTY_NAME='Debian GNU/Linux \"bookworm\"'\n"
      "ID_LIKE='rhel centos fedora'\n");

  EXPECT_EQ(info.distro, "debian");
  EXPECT_EQ(info.version, "13");
  EXPECT_EQ(info.pretty_name, "Debian GNU/Linux \"bookworm\"");
  EXPECT_EQ(info.id_like,
            (std::vector<std::string>{"rhel", "centos", "fedora"}));
}

TEST(BareosSetupStepsShared, ParsesEscapedOsReleaseCharacters)
{
  const auto info = ParseOsRelease(
      "  ID = \"debian\"\n"
      "PRETTY_NAME=\"Test \\$release\\\"\"\n");
  EXPECT_EQ(info.distro, "debian");
  EXPECT_EQ(info.pretty_name, "Test $release\"");
}

TEST(BareosSetupStepsShared, PreservesShellBackslashesAccordingToQuoteStyle)
{
  const auto info = ParseOsRelease(
      R"(PRETTY_NAME='single\path\$literal')"
      "\n"
      R"(VERSION_CODENAME="double\q \$dollar \`tick \"quote\" \\slash")"
      "\n"
      R"(VERSION_ID=13\_stable)"
      "\n");
  EXPECT_EQ(info.pretty_name, R"(single\path\$literal)");
  EXPECT_EQ(info.codename, R"(double\q $dollar `tick "quote" \slash)");
  EXPECT_EQ(info.version, "13_stable");
}

TEST(BareosSetupStepsShared, DetectsOsWithoutFailingOnUnknownSystems)
{
  // DetectOs() must never throw: the wizard has to stay usable on systems
  // without /etc/os-release so it can offer a manual repository choice.
  const auto info = DetectOs();
  EXPECT_FALSE(info.arch.empty());
}

TEST(BareosSetupStepsShared, SelectsPackageManagerFromDistribution)
{
  FakeToolPath tools({"apt-get", "dnf", "yum", "zypper"}, false);

  OsInfo debian;
  debian.distro = "debian";
  EXPECT_EQ(DetectPackageManager(debian).manager, PackageManager::Apt);

  OsInfo fedora;
  fedora.distro = "fedora";
  EXPECT_EQ(DetectPackageManager(fedora).manager, PackageManager::Dnf);

  OsInfo suse;
  suse.distro = "opensuse-leap";
  EXPECT_EQ(DetectPackageManager(suse).manager, PackageManager::Zypper);
}

TEST(BareosSetupStepsShared, SelectsPackageManagerFromIdLike)
{
  FakeToolPath tools({"apt-get", "dnf", "yum", "zypper"}, false);

  OsInfo mint;
  mint.distro = "linuxmint";
  mint.id_like = {"ubuntu", "debian"};
  EXPECT_EQ(DetectPackageManager(mint).manager, PackageManager::Apt);

  OsInfo rocky;
  rocky.distro = "rocky";
  rocky.id_like = {"rhel", "fedora"};
  EXPECT_EQ(DetectPackageManager(rocky).manager, PackageManager::Dnf);
}

TEST(BareosSetupStepsShared, UsesYumWhenDnfIsUnavailableOnRpmFamily)
{
  FakeToolPath tools({"apt-get", "yum", "zypper"}, false);

  OsInfo rhel;
  rhel.distro = "rhel";
  EXPECT_EQ(DetectPackageManager(rhel).manager, PackageManager::Yum);
}

TEST(BareosSetupStepsShared, DetectsUnambiguousPackageManagerOnUnknownSystems)
{
  const std::vector<std::pair<std::vector<std::string>, PackageManager>> cases{
      {{}, PackageManager::Unknown},
      {{"apt-get"}, PackageManager::Apt},
      {{"dnf"}, PackageManager::Dnf},
      {{"yum"}, PackageManager::Yum},
      {{"dnf", "yum"}, PackageManager::Dnf},
      {{"zypper"}, PackageManager::Zypper},
  };
  for (const auto& [executables, expected] : cases) {
    FakeToolPath tools(executables, false);
    for (const std::string distro : {"", "unknown"}) {
      OsInfo os;
      os.distro = distro;
      const auto detection = DetectPackageManager(os);
      EXPECT_EQ(detection.manager, expected);
      EXPECT_FALSE(detection.ambiguous);
    }
  }
}

TEST(BareosSetupStepsShared, RejectsAmbiguousUnknownPackageManagerFamilies)
{
  for (const std::vector<std::string>& executables :
       {std::vector<std::string>{"apt-get", "dnf", "yum"},
        {"apt-get", "zypper"},
        {"dnf", "zypper"}}) {
    FakeToolPath tools(executables, false);
    const auto detection = DetectPackageManager(OsInfo{});
    EXPECT_EQ(detection.manager, PackageManager::Unknown);
    EXPECT_TRUE(detection.ambiguous);
  }
  OsInfo os;
  os.package_manager_ambiguous = true;
  EXPECT_NE(std::string_view(PackageManagerDetectionError(os)).find("Multiple"),
            std::string_view::npos);
  os.package_manager_ambiguous = false;
  EXPECT_NE(
      std::string_view(PackageManagerDetectionError(os)).find("No supported"),
      std::string_view::npos);
}

TEST(BareosSetupStepsShared, DoesNotGuessForMissingKnownFamilyPackageManager)
{
  OsInfo debian;
  debian.distro = "debian";
  FakeToolPath no_apt({"dnf"}, false);
  const auto detection = DetectPackageManager(debian);
  EXPECT_EQ(detection.manager, PackageManager::Unknown);
  EXPECT_FALSE(detection.ambiguous);
}

TEST(BareosSetupStepsShared, ValidatesRepositoryOsPaths)
{
  for (const auto& path : KnownRepoOsPaths()) {
    EXPECT_TRUE(IsValidRepoOsPath(path)) << path;
  }

  // IsSafeSetupIdentifier() permits '.', so ".." must be rejected explicitly
  // or a manual entry could escape the release directory of the download URL.
  EXPECT_FALSE(IsValidRepoOsPath(".."));
  EXPECT_FALSE(IsValidRepoOsPath("EL_9/.."));
  EXPECT_FALSE(IsValidRepoOsPath("../EL_9"));
  EXPECT_FALSE(IsValidRepoOsPath("EL..9"));
  EXPECT_FALSE(IsValidRepoOsPath("."));
  EXPECT_FALSE(IsValidRepoOsPath(""));
  EXPECT_FALSE(IsValidRepoOsPath("-EL_9"));
  EXPECT_FALSE(IsValidRepoOsPath("EL_9."));
  EXPECT_FALSE(IsValidRepoOsPath("EL 9"));
  EXPECT_FALSE(IsValidRepoOsPath(std::string(65, 'a')));
}

TEST(BareosSetupStepsShared, SuggestsRepositoryPathsFromIdLike)
{
  OsInfo el;
  el.distro = "eurolinux";
  el.id_like = {"rhel", "centos", "fedora"};
  el.version = "9.4";
  const auto el_paths = SuggestRepoOsPaths(el);
  ASSERT_FALSE(el_paths.empty());
  EXPECT_EQ(el_paths.front(), "EL_9");

  OsInfo debian;
  debian.distro = "devuan";
  debian.id_like = {"debian"};
  debian.version = "13";
  const auto debian_paths = SuggestRepoOsPaths(debian);
  ASSERT_FALSE(debian_paths.empty());
  EXPECT_EQ(debian_paths.front(), "Debian_13");

  OsInfo ubuntu;
  ubuntu.distro = "linuxmint";
  ubuntu.id_like = {"ubuntu", "debian"};
  ubuntu.version = "24.04";
  const auto ubuntu_paths = SuggestRepoOsPaths(ubuntu);
  ASSERT_FALSE(ubuntu_paths.empty());
  EXPECT_EQ(ubuntu_paths.front(), "Ubuntu_24.04");

  OsInfo suse;
  suse.distro = "suse-derivative";
  suse.id_like = {"suse"};
  suse.version = "16.0";
  const auto suse_paths = SuggestRepoOsPaths(suse);
  ASSERT_FALSE(suse_paths.empty());
  EXPECT_EQ(suse_paths.front(), "SUSE_16");
}

TEST(BareosSetupStepsShared, SuggestsFamilyPathsWhenTheVersionDoesNotMatch)
{
  // Amazon Linux 2023 declares ID_LIKE=fedora but VERSION_ID=2023, which is
  // not a published Bareos repository. The guess must be dropped and only
  // real family paths offered, so the user cannot be sent to a 404.
  OsInfo amazon;
  amazon.distro = "amzn";
  amazon.id_like = {"fedora"};
  amazon.version = "2023";
  const auto paths = SuggestRepoOsPaths(amazon);

  ASSERT_FALSE(paths.empty());
  EXPECT_EQ(std::find(paths.begin(), paths.end(), "Fedora_2023"), paths.end());
  for (const auto& path : paths) {
    EXPECT_NE(
        std::find(KnownRepoOsPaths().begin(), KnownRepoOsPaths().end(), path),
        KnownRepoOsPaths().end())
        << path;
  }
}

TEST(BareosSetupStepsShared, SuggestsNothingForAnUnrelatedDistribution)
{
  OsInfo other;
  other.distro = "nixos";
  other.version = "25.05";
  EXPECT_TRUE(SuggestRepoOsPaths(other).empty());
}

TEST(BareosSetupStepsShared, BuildsAddRepoCommandForAnExplicitPath)
{
  const auto command = BuildAddRepoCmdForPath("EL_10", "community");
  const auto argv = command.Argv();

  EXPECT_EQ(argv.back(),
            "https://download.bareos.org/current/EL_10/"
            "add_bareos_repositories.sh");
  EXPECT_EQ(BuildAddRepoCmdForPath("EL_10", "community"),
            BuildAddRepoCmd("rhel", "10.2", "community"));
}

TEST(BareosSetupStepsShared, RepositoryDownloadErrorIncludesCredentialGuidance)
{
  const auto community = BuildRepositoryDownloadError("EL_9", false);
  const auto subscription = BuildRepositoryDownloadError("EL_9", true);
  EXPECT_NE(community.find("EL_9"), std::string::npos);
  EXPECT_EQ(community.find("credentials"), std::string::npos);
  EXPECT_NE(subscription.find("subscription credentials"), std::string::npos);
}

TEST(BareosSetupStepsShared, HttpsCurlCommandsDisallowDowngradeRedirects)
{
  const auto expect_https_redirects = [](const SetupCommand& command) {
    const auto argv = command.Argv();
    const auto option = std::find(argv.begin(), argv.end(), "--proto-redir");
    ASSERT_NE(option, argv.end());
    ASSERT_NE(option + 1, argv.end());
    EXPECT_EQ(*(option + 1), "=https");
  };

  expect_https_redirects(BuildAddRepoCmdForPath("EL_9", "community"));
  expect_https_redirects(BuildSubscriptionReleaseIndexCmd());
}

TEST(BareosSetupStepsShared, RepositoryDownloadsHaveTransferDeadlines)
{
  const auto expect_deadline = [](const SetupCommand& command) {
    const auto argv = command.Argv();
    const auto option = std::find(argv.begin(), argv.end(), "--max-time");
    ASSERT_NE(option, argv.end());
    ASSERT_NE(option + 1, argv.end());
    EXPECT_EQ(*(option + 1), "60");
  };
  expect_deadline(BuildAddRepoCmdForPath("EL_9", "community"));
  expect_deadline(BuildAddRepoCmdForPath("EL_9", "subscription", true, "25"));
  expect_deadline(BuildSubscriptionReleaseIndexCmd(true));
}

TEST(BareosSetupStepsShared, SelectsLatestSubscriptionRelease)
{
  const std::string index = R"(
    <a href="24/">24/</a>
    <a href="25/">25/</a>
    <a href="25.1/">25.1/</a>
    <a href="100000000000000000000000000000000000000/">100000000000000000000000000000000000000/</a>
    <a href="not-a-release/">not-a-release/</a>
    <a href="26-rc1/">26-rc1/</a>
  )";
  EXPECT_EQ(ParseLatestSubscriptionRelease(index),
            "100000000000000000000000000000000000000");
}

TEST(BareosSetupStepsShared,
     SelectsLatestSubscriptionReleaseWithMixedSegmentCounts)
{
  // Regression test: legacy multi-segment releases (e.g. "12.4") must not be
  // mistaken for newer than later single-segment releases (e.g. "25") just
  // because they sort later in the index and have more version segments.
  const std::string index = R"(
    <a href="25/">25/</a>
    <a href="24/">24/</a>
    <a href="20/">20/</a>
    <a href="19.2/">19.2/</a>
    <a href="13.2/">13.2/</a>
    <a href="12.4/">12.4/</a>
  )";
  EXPECT_EQ(ParseLatestSubscriptionRelease(index), "25");
}

TEST(BareosSetupStepsShared, RejectsInvalidSubscriptionReleaseIndex)
{
  EXPECT_TRUE(
      ParseLatestSubscriptionRelease(
          R"(<a href="latest/">latest/</a><a href="25-rc1/">25-rc1</a>)")
          .empty());
}

TEST(BareosSetupStepsShared, BuildsSubscriptionReleaseIndexCommand)
{
  const auto command = BuildSubscriptionReleaseIndexCmd(true);
  const auto argv = command.Argv();
  EXPECT_EQ(argv.back(), "https://download.bareos.com/bareos/release/");
  EXPECT_NE(std::find(argv.begin(), argv.end(), "--config"), argv.end());
}

TEST(BareosSetupStepsShared, ConfiguresSelinuxOnlyWhenEnforcing)
{
  SetupContext context;
  ASSERT_TRUE(context.IsToolAvailable(SetupTool::Sh));
  FakeToolPath tools({"getenforce", "setsebool"}, false);
  const auto command = BuildWebUiSelinuxSetupCmd();
  std::string output;
  const auto run = [&] {
    output.clear();
    return context.Run(command, [&](std::string_view line, std::string_view) {
      output += std::string(line) + "\n";
    });
  };

  tools.SetToolScript("getenforce", "echo Permissive\n");
  EXPECT_EQ(run(), 0);
  EXPECT_TRUE(tools.LoggedCommands().empty());
  tools.SetToolScript("getenforce", "echo Enforcing\n");
  EXPECT_EQ(run(), 0);
  EXPECT_EQ(
      tools.LoggedCommands(),
      (std::vector<std::string>{"setsebool -P httpd_can_network_connect on"}));

  const auto tool_dir = std::filesystem::path(getenv("PATH"));
  std::filesystem::remove(tool_dir / "setsebool");
  EXPECT_EQ(run(), 127);
  EXPECT_NE(output.find("setsebool is not available"), std::string::npos);
  std::filesystem::remove(tool_dir / "getenforce");
  EXPECT_EQ(run(), 0);
}

TEST(BareosSetupCommandRunner, ResolvesShellToolsBeforeRunning)
{
  SetupContext context;
  ASSERT_TRUE(context.IsToolAvailable(SetupTool::Sh));
  FakeToolPath tools({"install"}, false);
  const auto temporary_file = context.CreateTemporaryFile("shell-tools-test");
  const auto spaced_path = temporary_file.parent_path() / "tools with spaces";
  std::filesystem::create_directory_symlink(getenv("PATH"), spaced_path);
  ASSERT_EQ(setenv("PATH", spaced_path.c_str(), 1), 0);
  ASSERT_TRUE(context.IsToolAvailable(SetupTool::Install));
  const SetupCommand command{
      SetupTool::Sh,
      {"-c", "\"$1\" 'argument with spaces'", "bareos-setup"},
      {SetupTool::Install}};
  ASSERT_EQ(setenv("PATH", "", 1), 0);
  std::string output;
  EXPECT_EQ(context.Run(command,
                        [&](std::string_view line, std::string_view) {
                          output += std::string(line) + "\n";
                        }),
            0)
      << output;
  EXPECT_EQ(tools.LoggedCommands(),
            (std::vector<std::string>{"install argument with spaces"}));
  std::filesystem::remove(spaced_path);
  context.Remove(temporary_file);
}

TEST(BareosSetupStepsShared, RunsSuseHttpsToolsAndReusesCertificate)
{
  SetupContext context;
  ASSERT_TRUE(context.IsToolAvailable(SetupTool::Sh));
  FakeToolPath tools({"install", "openssl", "chmod", "cat"}, false);
  auto command = BuildWebServerHttpsSetupCmds(PackageManager::Zypper).back();
  const auto temporary_file = context.CreateTemporaryFile("suse-https-test");
  const auto apache_dir = temporary_file.parent_path() / "apache";
  std::filesystem::create_directories(apache_dir / "ssl.crt");
  std::filesystem::create_directories(apache_dir / "vhosts.d");
  auto& script = command.arguments[1];
  const std::string original = "/etc/apache2";
  for (size_t pos = 0; (pos = script.find(original, pos)) != std::string::npos;
       pos += apache_dir.string().size()) {
    script.replace(pos, original.size(), apache_dir.string());
  }
  std::string output;
  const auto run = [&] {
    output.clear();
    return context.Run(command, [&](std::string_view line, std::string_view) {
      output += std::string(line) + "\n";
    });
  };
  EXPECT_EQ(run(), 0) << output;
  const auto first = tools.LoggedCommands();
  ASSERT_EQ(first.size(), 5U);
  EXPECT_TRUE(first[0].starts_with("install "));
  EXPECT_TRUE(first[1].starts_with("install "));
  EXPECT_TRUE(first[2].starts_with("openssl "));
  EXPECT_TRUE(first[3].starts_with("chmod "));
  EXPECT_TRUE(first[4].starts_with("cat "));

  std::ofstream(apache_dir / "ssl.crt/bareos-setup.crt") << "existing";
  EXPECT_EQ(run(), 0) << output;
  const auto both = tools.LoggedCommands();
  ASSERT_EQ(both.size(), 9U);
  EXPECT_TRUE(both[7].starts_with("chmod "));
  EXPECT_TRUE(both[8].starts_with("cat "));

  std::filesystem::remove_all(apache_dir);
  context.Remove(temporary_file);
}

TEST(BareosSetupStepsShared, IdentifiesSuseRepositoryPaths)
{
  EXPECT_TRUE(IsSuseRepoOsPath("SUSE_16"));
  EXPECT_TRUE(IsSuseRepoOsPath("SUSE_15"));
  EXPECT_FALSE(IsSuseRepoOsPath("EL_9"));
  EXPECT_FALSE(IsSuseRepoOsPath(""));
}

TEST(BareosSetupStepsShared, SeparatesPackageManagerFromDistributionSupport)
{
  // An unknown distribution can still be installed through a manual
  // repository choice, but an unknown package manager cannot.
  EXPECT_TRUE(IsSupportedPackageManager(PackageManager::Apt));
  EXPECT_TRUE(IsSupportedPackageManager(PackageManager::Zypper));
  EXPECT_FALSE(IsSupportedPackageManager(PackageManager::Unknown));
  EXPECT_FALSE(IsSupportedSetupPlatform("eurolinux", PackageManager::Dnf));
  EXPECT_THROW(BuildDefaultPackageList(PackageManager::Unknown),
               std::invalid_argument);
}

TEST(BareosSetupStepsShared, NamesPackageManagers)
{
  EXPECT_STREQ(PackageManagerName(PackageManager::Apt), "apt");
  EXPECT_STREQ(PackageManagerName(PackageManager::Dnf), "dnf");
  EXPECT_STREQ(PackageManagerName(PackageManager::Yum), "yum");
  EXPECT_STREQ(PackageManagerName(PackageManager::Zypper), "zypper");
  EXPECT_STREQ(PackageManagerName(PackageManager::Unknown), "unknown");
}

TEST(BareosSetupSessionOrchestration, RejectsUnsafeSubscriptionCredentials)
{
  const auto os = TestOs();
  FakeToolPath tools({"curl"});
  const std::string message
      = R"({"distro":")" + os.distro + R"(","version":")" + os.version
        + R"(","repository":"subscription","repository_login":"login\n)"
          R"(url = example","repository_password":"password"})";
  EXPECT_THROW(RunStepDiscardingOutput("repository", message),
               std::invalid_argument);
  EXPECT_TRUE(tools.LoggedCommands().empty());
}

TEST(BareosSetupSessionOrchestration, RepositoryStepRejectsOverrideWhenDetected)
{
  const auto os = TestOs();
  // A recognised system must never be pointed at a mismatched repository.
  const auto detected_path = BuildRepoOsPath(os.distro, os.version);
  const auto mismatch = detected_path == "Debian_13" ? "EL_9" : "Debian_13";
  const std::string message = R"({"distro":")" + os.distro + R"(","version":")"
                              + os.version
                              + R"(","repository":"community",)"
                                R"("repo_os_path":")"
                              + mismatch + R"("})";

  EXPECT_THROW(RunStepDiscardingOutput("repository", message, true, true),
               std::runtime_error);
}

TEST(BareosSetupSessionOrchestration,
     RepositoryStepAcceptsTheDetectedPathAsOverride)
{
  const auto os = TestOs();
  const std::string message
      = R"({"distro":")" + os.distro + R"(","version":")" + os.version
        + R"(","repository":"community",)"
          R"("repo_os_path":")"
        + BuildRepoOsPath(os.distro, os.version) + R"("})";

  EXPECT_EQ(RunStepDiscardingOutput("repository", message, true, true), 0);
}

TEST(BareosSetupSessionOrchestration, RepositoryStepRejectsUnsafeOverridePaths)
{
  auto os = TestOs();
  os.distro = "alpine";
  const std::string message = R"({"distro":")" + os.distro + R"(","version":")"
                              + os.version
                              + R"(","repository":"community",)"
                                R"("repo_os_path":".."})";

  try {
    RunStepDiscardingOutput("repository", message, true, true, {}, {}, os);
    FAIL() << "Expected invalid repository selection";
  } catch (const std::runtime_error& error) {
    EXPECT_NE(std::string(error.what()).find("Invalid Bareos repository"),
              std::string::npos);
  }
}

TEST(BareosSetupSessionOrchestration,
     RepositoryStepRequiresAChoiceOnUnknownDistributions)
{
  auto os = TestOs();
  os.distro = "alpine";
  const std::string message = R"({"distro":")" + os.distro + R"(","version":")"
                              + os.version + R"(","repository":"community"})";

  try {
    RunStepDiscardingOutput("repository", message, true, true, {}, {}, os);
    FAIL() << "Expected manual repository selection to be required";
  } catch (const std::runtime_error& error) {
    EXPECT_NE(std::string(error.what()).find("Select a compatible"),
              std::string::npos);
  }
}

TEST(BareosSetupStepsShared, CapturesCommandOutputLargerThanTheReadBuffer)
{
  // Regression test: the output drain used to issue a single 4096 byte
  // read per poll wakeup, so anything still buffered when the pipe hung up
  // was silently dropped.
  constexpr int kLines = 4000;
  std::string collected;
  int lines = 0;
  SetupContext context;
  const int rc = context.Run(
      Sh({"-c", "i=0; while [ $i -lt " + std::to_string(kLines)
                    + " ]; do echo aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa; "
                      "i=$((i+1)); done"}),
      [&](std::string_view line, std::string_view) {
        collected += line;
        ++lines;
      });

  EXPECT_EQ(rc, 0);
  EXPECT_EQ(lines, kLines);
  EXPECT_EQ(collected.size(), static_cast<size_t>(kLines) * 40);
}
