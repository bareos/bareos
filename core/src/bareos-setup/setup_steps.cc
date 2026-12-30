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
#include "setup_steps.h"

#include "command_runner.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include <fcntl.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {

std::string MajorVersion(const std::string& version)
{
  const auto dot = version.find('.');
  return dot == std::string::npos ? version : version.substr(0, dot);
}

bool IsElDistro(const std::string& distro)
{
  return distro == "almalinux" || distro == "centos" || distro == "ol"
         || distro == "openela" || distro == "oracle" || distro == "rhel"
         || distro == "rocky";
}

std::string RepoBaseUrl(const std::string& repo_type,
                        const std::string& release = {})
{
  if (repo_type != "subscription") return "https://download.bareos.org/current";
  return "https://download.bareos.com/bareos/release/" + release;
}

bool IsNumericVersion(const std::string& version)
{
  if (version.empty()) return false;
  bool expect_digit = true;
  for (const unsigned char ch : version) {
    if (std::isdigit(ch) != 0) {
      expect_digit = false;
    } else if (ch == '.' && !expect_digit) {
      expect_digit = true;
    } else {
      return false;
    }
  }
  return !expect_digit;
}

bool IsNewerVersion(const std::string& candidate, const std::string& current)
{
  std::istringstream candidate_stream(candidate);
  std::istringstream current_stream(current);
  std::string candidate_part;
  std::string current_part;
  for (;;) {
    // Both streams must be advanced every iteration: using "||" here would
    // short-circuit and skip reading the second stream whenever the first
    // one still has segments left, comparing a stale (or empty) part
    // against the wrong segment.
    const bool have_candidate = static_cast<bool>(
        std::getline(candidate_stream, candidate_part, '.'));
    if (!have_candidate) candidate_part.clear();
    const bool have_current
        = static_cast<bool>(std::getline(current_stream, current_part, '.'));
    if (!have_current) current_part.clear();
    if (!have_candidate && !have_current) break;
    const auto first_significant = [](const std::string& part) {
      const auto first = part.find_first_not_of('0');
      return first == std::string::npos ? part.size() : first;
    };
    const auto candidate_first = first_significant(candidate_part);
    const auto current_first = first_significant(current_part);
    const auto candidate_length = candidate_part.size() - candidate_first;
    const auto current_length = current_part.size() - current_first;
    if (candidate_length != current_length) {
      return candidate_length > current_length;
    }
    if (candidate_length != 0) {
      const int comparison
          = candidate_part.compare(candidate_first, candidate_length,
                                   current_part, current_first, current_length);
      if (comparison != 0) return comparison > 0;
    }
  }
  return false;
}

std::string CurlConfigQuote(const std::string& value)
{
  std::string quoted = "\"";
  for (const char ch : value) {
    if (ch == '\\' || ch == '"') quoted += '\\';
    quoted += ch;
  }
  quoted += '"';
  return quoted;
}

void FillRandomBytes(std::vector<unsigned char>& random)
{
  size_t offset = 0;
  while (offset < random.size()) {
    const ssize_t result
        = getrandom(random.data() + offset, random.size() - offset, 0);
    if (result > 0) {
      offset += static_cast<size_t>(result);
      continue;
    }
    if (result < 0 && errno == EINTR) continue;
    if (result == 0) {
      throw std::runtime_error("getrandom() returned no data");
    }
    throw std::runtime_error("getrandom() failed: "
                             + std::string(std::strerror(errno)));
  }
}

}  // namespace

std::optional<AdminConfigSnapshot> ReadAdminConfig(
    const std::filesystem::path& path)
{
  const int fd
      = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
  if (fd < 0) {
    if (errno == ENOENT) return std::nullopt;
    throw std::runtime_error("Cannot verify the admin configuration: "
                             + std::string(strerror(errno)));
  }
  struct DescriptorGuard {
    int fd;
    ~DescriptorGuard() { close(fd); }
  } guard{fd};

  struct stat metadata{};
  if (fstat(fd, &metadata) != 0) {
    throw std::runtime_error("Cannot inspect the admin configuration: "
                             + std::string(strerror(errno)));
  }
  if (!S_ISREG(metadata.st_mode)) {
    throw std::runtime_error(
        "The admin configuration is no longer a regular "
        "file.");
  }

  std::string contents;
  std::array<char, 4096> buffer{};
  while (true) {
    const ssize_t count = read(fd, buffer.data(), buffer.size());
    if (count < 0) {
      if (errno == EINTR) continue;
      throw std::runtime_error("Cannot read the admin configuration: "
                               + std::string(strerror(errno)));
    }
    if (count == 0) break;
    if (contents.size() + static_cast<size_t>(count) > 65536) {
      throw std::runtime_error(
          "The admin configuration is unexpectedly large.");
    }
    contents.append(buffer.data(), static_cast<size_t>(count));
  }
  return AdminConfigSnapshot{std::move(contents), metadata.st_dev,
                             metadata.st_ino};
}

std::string AdminConfigContents(std::string_view password)
{
  return "Console {\n"
         "  Name = admin\n"
         "  Password = \"" + std::string(password)
         + "\"\n"
           "  Profile = \"webui-admin\"\n"
           "  TLS Enable = No\n"
           "}\n";
}

std::string CapFirst(std::string s)
{
  if (!s.empty()) s[0] = static_cast<char>(std::toupper(s[0]));
  return s;
}

std::string Trim(std::string value)
{
  auto is_space = [](unsigned char ch) { return std::isspace(ch) != 0; };
  while (!value.empty() && is_space(value.front())) value.erase(0, 1);
  while (!value.empty() && is_space(value.back())) value.pop_back();
  return value;
}

std::vector<std::string> BuildDefaultPackageList(PackageManager pkg_mgr)
{
  std::vector<std::string> packages = {"bareos-filedaemon",
                                       "bareos-director",
                                       "bareos-storage",
                                       "bareos-storage-tape",
                                       "bareos-storage-dedupable",
                                       "bareos-database-tools",
                                       "bareos-tools",
                                       "bareos-bconsole",
                                       "bareos-webui-new",
                                       "bareos-webui-proxy",
                                       "policycoreutils",
                                       "acl"};
  if (pkg_mgr == PackageManager::Dnf || pkg_mgr == PackageManager::Yum) {
    packages.push_back("mod_ssl");
  }
  // The Bareos catalog packages do not pull in a local PostgreSQL server
  // (Bareos also supports remote catalogs), so the wizard has to add it
  // explicitly for a single-host setup. Package names/splits differ by
  // distribution family.
  switch (pkg_mgr) {
    case PackageManager::Apt:
      // Debian/Ubuntu's "postgresql" metapackage includes both server and
      // client (psql) and auto-initializes a default cluster on install.
      packages.push_back("postgresql");
      break;
    case PackageManager::Dnf:
    case PackageManager::Yum:
    case PackageManager::Zypper:
      // Fedora/RHEL/openSUSE family: postgresql-server pulls in the
      // postgresql client package (providing psql) as a dependency.
      packages.push_back("postgresql-server");
      break;
    case PackageManager::Unknown:
      throw std::invalid_argument("Unsupported package manager: unknown");
  }
  return packages;
}

std::vector<std::string> BuildPackageListWithoutPostgresServer(
    PackageManager pkg_mgr)
{
  auto packages = BuildDefaultPackageList(pkg_mgr);
  packages.erase(std::remove_if(packages.begin(), packages.end(),
                                [](const std::string& package) {
                                  return package == "postgresql"
                                         || package == "postgresql-server";
                                }),
                 packages.end());
  return packages;
}

std::vector<std::string> BuildCatalogInitScripts(PackageManager pkg_mgr)
{
  switch (pkg_mgr) {
    case PackageManager::Apt:
      return {};
    case PackageManager::Dnf:
    case PackageManager::Yum:
    case PackageManager::Zypper:
      return {"/usr/lib/bareos/scripts/create_bareos_database",
              "/usr/lib/bareos/scripts/make_bareos_tables",
              "/usr/lib/bareos/scripts/grant_bareos_privileges"};
    case PackageManager::Unknown:
      throw std::invalid_argument("Unsupported package manager: unknown");
  }
  throw std::invalid_argument("Unsupported package manager");
}

std::optional<SetupCommand> BuildPostgresInitCmd(const SetupContext& context)
{
  if (context.IsToolAvailable(SetupTool::PostgresqlSetup)) {
    // Inspect the service's PGDATA as root, just like postgresql-setup does.
    return SetupCommand{SetupTool::Bash,
                        {"-c", R"postgres(
environment=$("$1" show --property=Environment --value postgresql) || exit $?
pgdata_pattern='(^|[[:space:]])("PGDATA=([^"\\]+)"|PGDATA=([^[:space:]"\\]+))($|[[:space:]])'
if [[ $environment =~ $pgdata_pattern ]]; then
  pgdata=${BASH_REMATCH[3]:-${BASH_REMATCH[4]}}
else
  echo "Cannot determine PostgreSQL PGDATA from the postgresql service." >&2
  exit 1
fi
if [[ $pgdata != /* ]]; then
  echo "PostgreSQL PGDATA must be an absolute path: $pgdata" >&2
  exit 1
fi
if [[ -f "$pgdata/PG_VERSION" && -s "$pgdata/PG_VERSION" ]]; then
  echo "Using existing PostgreSQL cluster in $pgdata."
  exit 0
fi
if [[ -e $pgdata || -L $pgdata ]]; then
  if [[ ! -d $pgdata || ! -r $pgdata || ! -x $pgdata ]]; then
    echo "Cannot inspect PostgreSQL data directory: $pgdata" >&2
    exit 1
  fi
  shopt -s nullglob dotglob
  entries=("$pgdata"/*)
  if (( ${#entries[@]} != 0 )); then
    echo "PostgreSQL data directory is not empty and has no valid PG_VERSION: $pgdata" >&2
    exit 1
  fi
fi
exec "$2" --initdb
)postgres",
                         "bareos-setup"},
                        {SetupTool::Systemctl, SetupTool::PostgresqlSetup}};
  }
  return std::nullopt;
}

SetupCommand BuildRunAsPostgresCmd(const std::string& script)
{
  return Su({"postgres", "-c", script});
}

SetupCommand BuildDirectorCatalogCheckCmd(PackageManager pkg_mgr)
{
  const auto director_service = BuildBareosDaemonServiceNames(pkg_mgr).front();
  return SetupCommand{
      SetupTool::Sh,
      {"-c", R"check(
service=$1
systemctl=$2
director=$3
id=$4
user=$("$systemctl" show "$service" --property=User --value) || exit 1
group=$("$systemctl" show "$service" --property=Group --value) || exit 1
if [ -n "$user" ] && [ -z "$group" ]; then
  if [ -z "$id" ] || ! group=$("$id" -gn -- "$user") || [ -z "$group" ]; then
    echo "Cannot resolve the Director user's primary group; set Group= in the service unit." >&2
    exit 1
  fi
fi
set -- "$director" -t
if [ -n "$user" ]; then set -- "$@" --user "$user"; fi
if [ -n "$group" ]; then set -- "$@" --group "$group"; fi
exec "$@"
)check",
       "bareos-setup", director_service},
      {SetupTool::Systemctl, SetupTool::BareosDir, SetupTool::Id}};
}

static std::optional<std::vector<SetupCommand>> FindTapeRepositoryCommands(
    const OsInfo& os)
{
  if (os.arch != "x86_64" && os.arch != "aarch64") { return std::nullopt; }
  if (os.distro == "rhel"
      && (MajorVersion(os.version) == "9"
          || MajorVersion(os.version) == "10")) {
    const auto prefix = "rhel-" + MajorVersion(os.version) + "-for-" + os.arch;
    return std::vector<SetupCommand>{
        {SetupTool::SubscriptionManager,
         {"repos", "--enable=" + prefix + "-baseos-rpms",
          "--enable=" + prefix + "-appstream-rpms"}}};
  }
  if ((os.distro == "sles" || os.distro == "sled")
      && (os.version == "15.6" || os.version == "15.7")) {
    return std::vector<SetupCommand>{
        {SetupTool::SuseConnect,
         {"-p", "PackageHub/" + os.version + "/" + os.arch}}};
  }
  return std::nullopt;
}

std::vector<SetupCommand> BuildTapeRepositoryCommands(const OsInfo& os)
{
  auto commands = FindTapeRepositoryCommands(os);
  if (commands) return std::move(*commands);
  if (os.arch != "x86_64" && os.arch != "aarch64") {
    throw std::runtime_error(
        "No approved tape dependency repository mapping for this architecture. "
        "Configure vendor repositories manually or disable tape support.");
  }
  throw std::runtime_error(
      "No approved automatic tape dependency repositories for this platform. "
      "Use an entitled RHEL system or registered SLES with PackageHub, "
      "configure repositories manually, or disable tape support.");
}

int PrepareTapeSupport(const SetupContext& context,
                       const OsInfo& os,
                       TapeSupportOptions& options,
                       OutputCallback output)
{
  if (!options.enabled) {
    output("Tape support disabled; bareos-storage-tape will not be installed.",
           "stdout");
    return 0;
  }
  const auto run = [&](const SetupCommand& command) {
    const int result = context.Run(
        command, output, [&](const SetupCommand& logged, bool dry, bool) {
          if (dry)
            output("[preview] " + JoinCommandForDisplay(logged), "stdout");
        });
    if (result != 0) {
      output("Command failed (exit " + std::to_string(result)
                 + "): " + JoinCommandForDisplay(command),
             "stderr");
    }
    return result;
  };
  if (!options.allow_repositories) {
    if (os.pkg_mgr == PackageManager::Zypper) {
      const int result = run(BuildMtxAvailabilityCheckCmd());
      if (context.dry_run()) {
        output("Dry run: tape dependency availability was not checked.",
               "stdout");
      } else if (result == 104) {
        output(
            "Warning: mtx is not available from the configured SUSE "
            "repositories; installing without tape support. Enable approved "
            "dependency repositories explicitly to install tape support.",
            "stdout");
        options.enabled = false;
      } else if (result != 0) {
        output(
            "Cannot query tape dependencies; repair zypper repositories "
            "first.",
            "stderr");
        return 1;
      }
    }
    return 0;
  }
  if (os.pkg_mgr != PackageManager::Dnf && os.pkg_mgr != PackageManager::Yum
      && os.pkg_mgr != PackageManager::Zypper) {
    output("Tape dependencies use the existing repositories on this platform.",
           "stdout");
    return 0;
  }
  const auto refresh = os.pkg_mgr == PackageManager::Zypper
                           ? Zypper({"--non-interactive", "refresh"})
                       : os.pkg_mgr == PackageManager::Dnf
                           ? Dnf({"makecache", "--refresh", "-y"})
                           : Yum({"makecache", "-y"});
  if (context.dry_run()) {
    output("Dry run: tape dependency availability was not checked.", "stdout");
    output("[preview, if dependencies are unavailable] "
               + JoinCommandForDisplay(refresh),
           "stdout");
    const auto commands = FindTapeRepositoryCommands(os);
    if (!commands) {
      output(
          "If tape dependencies remain unavailable, no approved automatic "
          "repository mapping exists; configure repositories manually or "
          "disable tape support.",
          "stdout");
      return 0;
    }
    for (const auto& command : *commands) {
      output("[preview, if dependencies remain unavailable] "
                 + JoinCommandForDisplay(command),
             "stdout");
    }
    output("[preview, after enabling repositories] "
               + JoinCommandForDisplay(refresh),
           "stdout");
    return 0;
  }
  const auto available = [&]() -> std::optional<bool> {
    if (os.pkg_mgr == PackageManager::Zypper) {
      const int result = context.Run(BuildMtxAvailabilityCheckCmd(), output);
      if (result == 0) return true;
      // zypper's documented "no matching capability" status.
      if (result == 104) return false;
      output(
          "Cannot query tape dependencies; repair zypper repositories first.",
          "stderr");
      return std::nullopt;
    }
    std::set<std::string> names;
    const auto collect = [&](std::string_view line, std::string_view stream) {
      if (stream == "stdout" && (line == "mt-st" || line == "mtx")) {
        names.emplace(line);
      } else if (stream == "stderr") {
        output(line, stream);
      }
    };
    const int installed
        = context.Run({SetupTool::Rpm, {"-qa", "--qf", "%{NAME}\n"}}, collect);
    if (installed != 0) {
      output("Cannot query installed tape dependencies.", "stderr");
      return std::nullopt;
    }
    if (names.size() == 2) return true;
    const std::vector<std::string> arguments{
        "--quiet", "repoquery", "--qf", "%{name}", "mt-st", "mtx", "-y"};
    const int result = context.Run(
        os.pkg_mgr == PackageManager::Dnf ? Dnf(arguments) : Yum(arguments),
        collect);
    if (result != 0) {
      output(
          "Cannot query tape dependencies; check the package manager output "
          "and repository configuration.",
          "stderr");
      return std::nullopt;
    }
    return names.size() == 2;
  };
  // Do not enable repositories if the dependencies are already installed.
  auto ready = available();
  if (!ready) return 1;
  if (*ready) return 0;
  if (run(refresh) != 0) return 1;
  ready = available();
  if (!ready) return 1;
  if (*ready) return 0;
  const auto commands = BuildTapeRepositoryCommands(os);
  output(
      "Explicit consent: enabling vendor tape dependency repositories. "
      "RHEL requires an entitlement; SUSE PackageHub requires registration.",
      "stdout");
  for (const auto& command : commands) {
    output("Vendor repository command: " + JoinCommandForDisplay(command),
           "stdout");
    if (run(command) != 0) return 1;
  }
  if (run(refresh) != 0) return 1;
  ready = available();
  if (!ready || !*ready) {
    output(
        "Tape dependencies are still unavailable after enabling vendor "
        "repositories. Check entitlements and repository contents, or "
        "disable tape support.",
        "stderr");
    return 1;
  }
  return 0;
}

std::string BuildRepoOsPath(const std::string& distro,
                            const std::string& version,
                            const std::string& bareos_release)
{
  if (IsElDistro(distro)) return "EL_" + MajorVersion(version);
  if (distro == "opensuse-tumbleweed") {
    throw std::invalid_argument(
        "openSUSE Tumbleweed requires a manual repository choice");
  }
  if (distro == "opensuse-leap" || distro == "sles") {
    return "SUSE_" + MajorVersion(version);
  }
  if (distro == "ubuntu") {
    if (!bareos_release.empty() && !IsNumericVersion(bareos_release)) {
      throw std::invalid_argument("Invalid Bareos repository release");
    }
    const bool legacy
        = !bareos_release.empty() && IsNewerVersion("26", bareos_release);
    return (legacy ? "xUbuntu_" : "Ubuntu_") + version;
  }
  return CapFirst(distro) + "_" + version;
}

SetupCommand BuildAddRepoCmd(const std::string& distro,
                             const std::string& version,
                             const std::string& repo_type,
                             bool read_curl_config_from_stdin,
                             const std::string& release)
{
  return BuildAddRepoCmdForPath(
      BuildRepoOsPath(distro, version,
                      repo_type == "subscription" ? release : ""),
      repo_type, read_curl_config_from_stdin, release);
}

const std::vector<std::string>& KnownRepoOsPaths()
{
  static const std::vector<std::string> paths{
      "EL_10",     "EL_9",         "EL_8",         "Debian_13",    "Debian_12",
      "Debian_11", "Ubuntu_26.04", "Ubuntu_24.04", "Ubuntu_22.04", "Fedora_44",
      "Fedora_43", "SUSE_16",      "SUSE_15",
  };
  return paths;
}

bool IsValidRepoOsPath(const std::string& value)
{
  if (!IsSafeSetupIdentifier(value)) return false;
  // IsSafeSetupIdentifier() permits '.', so ".." would pass and escape the
  // release directory of the constructed download URL.
  if (value.find("..") != std::string::npos) return false;
  const auto is_edge_ok = [](char c) { return std::isalnum(c) != 0; };
  return is_edge_ok(value.front()) && is_edge_ok(value.back());
}

bool IsSuseRepoOsPath(const std::string& repo_os_path)
{
  return repo_os_path.rfind("SUSE_", 0) == 0;
}

std::vector<std::string> SuggestRepoOsPaths(const OsInfo& info)
{
  // Determine the family from the ID first, then from ID_LIKE.
  std::string prefix;
  const auto family_of = [](const std::string& id) -> std::string {
    if (IsElDistro(id) || id == "fedora") {
      return id == "fedora" ? "Fedora_" : "EL_";
    }
    if (id == "sles" || id == "suse" || id == "opensuse"
        || id == "opensuse-leap" || id == "opensuse-tumbleweed") {
      return "SUSE_";
    }
    if (id == "ubuntu") return "Ubuntu_";
    if (id == "debian") return "Debian_";
    return {};
  };

  prefix = family_of(info.distro);
  for (const auto& like : info.id_like) {
    if (!prefix.empty()) break;
    prefix = family_of(like);
  }
  if (prefix.empty()) return {};

  // The version is only a guess: a derivative's VERSION_ID often does not
  // match the version its family's repository is named after.
  const std::string guess
      = prefix
        + (prefix == "Ubuntu_" ? info.version : MajorVersion(info.version));

  std::vector<std::string> suggestions;
  const auto& known = KnownRepoOsPaths();
  if (std::find(known.begin(), known.end(), guess) != known.end()) {
    suggestions.push_back(guess);
  }
  for (const auto& path : known) {
    if (path.rfind(prefix, 0) != 0) continue;
    if (std::find(suggestions.begin(), suggestions.end(), path)
        != suggestions.end()) {
      continue;
    }
    suggestions.push_back(path);
  }
  return suggestions;
}

SetupCommand BuildAddRepoCmdForPath(const std::string& repo_os_path,
                                    const std::string& repo_type,
                                    bool read_curl_config_from_stdin,
                                    const std::string& release)
{
  const std::string script_url = RepoBaseUrl(repo_type, release) + "/"
                                 + repo_os_path + "/add_bareos_repositories.sh";

  SetupCommand command
      = Curl({"--fail", "--silent", "--show-error", "--location",
              "--proto-redir", "=https", "--max-time", "60"});
  if (read_curl_config_from_stdin)
    command.arguments.insert(command.arguments.end(), {"--config", "-"});
  command.arguments.emplace_back(script_url);
  return command;
}

SetupCommand BuildSubscriptionReleaseIndexCmd(bool read_curl_config_from_stdin)
{
  SetupCommand command
      = Curl({"--fail", "--silent", "--show-error", "--location",
              "--proto-redir", "=https", "--max-time", "60"});
  if (read_curl_config_from_stdin)
    command.arguments.insert(command.arguments.end(), {"--config", "-"});
  command.arguments.emplace_back("https://download.bareos.com/bareos/release/");
  return command;
}

std::string ParseLatestSubscriptionRelease(const std::string& index)
{
  static const std::regex directory_link(R"(href="([0-9]+(?:\.[0-9]+)*)/")");
  std::string latest;
  for (std::sregex_iterator it(index.begin(), index.end(), directory_link), end;
       it != end; ++it) {
    const std::string candidate = (*it)[1];
    if (IsNumericVersion(candidate)
        && (latest.empty() || IsNewerVersion(candidate, latest))) {
      latest = candidate;
    }
  }
  return latest;
}

std::string BuildCurlUserConfig(const std::string& login,
                                const std::string& password)
{
  const auto unsafe = [](const std::string& value) {
    return std::any_of(value.begin(), value.end(), [](char ch) {
      return ch == '\r' || ch == '\n' || ch == '\0';
    });
  };
  if (unsafe(login) || unsafe(password)) {
    throw std::invalid_argument(
        "Subscription credentials must not contain line breaks or NUL bytes.");
  }
  return "user = " + CurlConfigQuote(login + ":" + password) + "\n";
}

std::string BuildRepositoryDownloadError(const std::string& repo_os_path,
                                         bool subscription)
{
  return "Could not download the Bareos repository helper for \"" + repo_os_path
         + "\". Check network connectivity and the repository"
         + (subscription ? " and subscription credentials." : ".");
}

std::string SetupAdminConfigPath()
{
  return "/etc/bareos/bareos-dir.d/console/admin.conf";
}

std::vector<std::string> SetupOwnedConfigPaths()
{
  return {SetupAdminConfigPath()};
}

SetupCommand BuildFileAbsentCheckCmd(const std::string& path)
{
  // The wizard-owned configuration directories are usually root-only, so
  // the check has to run through the privileged command runner instead of
  // stat()ing the path directly.
  return Sh({"-c", "test ! -e \"$1\"", "bareos-setup", path});
}

SetupCommand BuildExclusiveConfigWriteCmd(const std::string& path)
{
  // Build the file privately, then publish it with a no-replace hard link.
  return {SetupTool::Sh,
          {"-c",
           "if [ -z \"$3\" ] || [ -z \"$4\" ] || [ -z \"$5\" ] || "
           "[ -z \"$6\" ] || [ -z \"$7\" ] || [ -z \"$8\" ]; then "
           "echo 'mktemp, setfacl, chmod, cat, ln, and rm are required to "
           "create the admin configuration' >&2; exit 127; fi; "
           "temporary=$(\"$3\" \"$2/.bareos-setup.XXXXXX\") || exit; "
           "trap '\"$8\" -f -- \"$temporary\"' 0; "
           "trap 'exit 1' HUP INT TERM; "
           "\"$4\" -b \"$temporary\" || exit; "
           "\"$5\" 0600 \"$temporary\" || exit; "
           "\"$6\" > \"$temporary\" || exit; "
           "\"$5\" 0640 \"$temporary\" || exit; "
           "\"$7\" -T -- \"$temporary\" \"$1\" || { "
           "echo 'admin configuration already exists or could not be "
           "published' >&2; exit 1; }; "
           "\"$8\" -f -- \"$temporary\" || { "
           "echo 'admin configuration was published but temporary cleanup "
           "failed' >&2; exit 1; }; "
           "trap - 0 HUP INT TERM",
           "bareos-setup", path,
           std::filesystem::path(path).parent_path().string()},
          {SetupTool::Mktemp, SetupTool::Setfacl, SetupTool::Chmod,
           SetupTool::Cat, SetupTool::Ln, SetupTool::Rm}};
}

std::string BuildExistingSetupConfigError(
    const std::vector<std::string>& existing_paths)
{
  std::ostringstream message;
  message << "Refusing to continue because existing Bareos setup "
             "configuration would be overwritten:";
  for (const auto& path : existing_paths) message << " " << path;
  message << ". Move or back up the file(s) and rerun bareos-setup.";
  return message.str();
}

SetupCommand BuildMtxAvailabilityCheckCmd()
{
  return Zypper({"--non-interactive", "search", "--match-exact", "--type",
                 "package", "mtx"});
}

std::string BuildWebServerServiceName(PackageManager pkg_mgr)
{
  switch (pkg_mgr) {
    case PackageManager::Apt:
    case PackageManager::Zypper:
      return "apache2";
    case PackageManager::Dnf:
    case PackageManager::Yum:
      return "httpd";
    case PackageManager::Unknown:
      throw std::invalid_argument("Unsupported package manager: unknown");
  }
  throw std::invalid_argument("Unsupported package manager");
}

std::vector<SetupCommand> BuildWebServerHttpsSetupCmds(PackageManager pkg_mgr)
{
  switch (pkg_mgr) {
    case PackageManager::Apt:
      return {A2enmod({"ssl"}), A2ensite({"default-ssl"})};
    case PackageManager::Zypper:
      return {
          A2enmod({"ssl"}),
          A2enflag({"SSL"}),
          {SetupTool::Sh,
           {"-c",
            "\"$1\" -d -m 0755 /etc/apache2/ssl.crt && "
            "\"$1\" -d -m 0700 /etc/apache2/ssl.key && "
            "test -s /etc/apache2/ssl.crt/bareos-setup.crt || "
            "\"$2\" req -x509 -nodes -newkey rsa:2048 -days 397 "
            "-subj /CN=localhost "
            "-keyout /etc/apache2/ssl.key/bareos-setup.key "
            "-out /etc/apache2/ssl.crt/bareos-setup.crt && "
            "\"$3\" 0600 /etc/apache2/ssl.key/bareos-setup.key && "
            "\"$4\" >/etc/apache2/vhosts.d/bareos-setup-ssl.conf <<'EOF'\n"
            "<IfDefine SSL>\n"
            "<IfDefine !NOSSL>\n"
            "<VirtualHost _default_:443>\n"
            "  DocumentRoot \"/srv/www/htdocs\"\n"
            "  ErrorLog /var/log/apache2/error_log\n"
            "  TransferLog /var/log/apache2/access_log\n"
            "  SSLEngine on\n"
            "  SSLCertificateFile /etc/apache2/ssl.crt/bareos-setup.crt\n"
            "  SSLCertificateKeyFile /etc/apache2/ssl.key/bareos-setup.key\n"
            "</VirtualHost>\n"
            "</IfDefine>\n"
            "</IfDefine>\n"
            "EOF",
            "bareos-setup"},
           {SetupTool::Install, SetupTool::OpenSSL, SetupTool::Chmod,
            SetupTool::Cat}}};
    case PackageManager::Dnf:
    case PackageManager::Yum:
      return {};
    case PackageManager::Unknown:
      throw std::invalid_argument("Unsupported package manager: unknown");
  }
  throw std::invalid_argument("Unsupported package manager");
}

SetupCommand BuildWebUiSelinuxSetupCmd()
{
  return {SetupTool::Sh,
          {"-c",
           "if [ -n \"$1\" ] && [ \"$(\"$1\")\" = Enforcing ]; then "
           "if [ -z \"$2\" ]; then "
           "echo 'setsebool is not available in PATH' >&2; exit 127; fi; "
           "\"$2\" -P httpd_can_network_connect on; "
           "fi",
           "bareos-setup"},
          {SetupTool::Getenforce, SetupTool::Setsebool}};
}

std::vector<std::string> BuildBareosDaemonServiceNames(PackageManager pkg_mgr)
{
  switch (pkg_mgr) {
    case PackageManager::Apt:
      return {"bareos-director", "bareos-storage", "bareos-filedaemon"};
    case PackageManager::Dnf:
    case PackageManager::Yum:
    case PackageManager::Zypper:
      return {"bareos-dir", "bareos-sd", "bareos-fd"};
    case PackageManager::Unknown:
      throw std::invalid_argument("Unsupported package manager: unknown");
  }
  throw std::invalid_argument("Unsupported package manager");
}

bool IsValidSetupRepositoryUrl(const std::string& value)
{
  static const std::regex url(
      R"(^https://[A-Za-z0-9.-]+(:[0-9]+)?(/[A-Za-z0-9._~%+/-]+)*/*$)");
  return std::regex_match(value, url);
}

std::string RewriteSetupRepositoryScript(const std::string& script,
                                         const std::string& repository_url)
{
  if (!IsValidSetupRepositoryUrl(repository_url)) {
    throw std::invalid_argument("Invalid custom repository URL");
  }
  std::istringstream input(script);
  std::string result;
  std::string line;
  bool replaced = false;
  while (std::getline(input, line)) {
    if (line.starts_with("URL=")) {
      line = "URL='" + repository_url + "'";
      replaced = true;
    }
    result += line + "\n";
  }
  if (!replaced) {
    throw std::runtime_error(
        "Repository helper has no URL assignment; cannot use the CI mirror");
  }
  return result;
}

std::optional<SetupCommand> BuildPackageCacheUpdateCmd(PackageManager pkg_mgr)
{
  switch (pkg_mgr) {
    case PackageManager::Apt:
      return AptGet({"update"});
    case PackageManager::Zypper:
      return Zypper({"--non-interactive", "--gpg-auto-import-keys", "refresh"});
    case PackageManager::Dnf:
    case PackageManager::Yum:
      return std::nullopt;
    case PackageManager::Unknown:
      throw std::invalid_argument("Unsupported package manager: unknown");
  }
  throw std::invalid_argument("Unsupported package manager");
}

SetupCommand BuildInstallCmd(PackageManager pkg_mgr,
                             const std::vector<std::string>& packages)
{
  const auto selected_packages
      = packages.empty() ? BuildDefaultPackageList(pkg_mgr) : packages;

  std::vector<std::string> arguments;
  switch (pkg_mgr) {
    case PackageManager::Apt:
      arguments = {"install", "-y"};
      break;
    case PackageManager::Dnf:
      arguments = {"install", "-y"};
      break;
    case PackageManager::Yum:
      arguments = {"install", "-y"};
      break;
    case PackageManager::Zypper:
      arguments = {"--non-interactive", "--gpg-auto-import-keys", "install"};
      break;
    case PackageManager::Unknown:
      throw std::invalid_argument("Unsupported package manager: unknown");
  }
  arguments.insert(arguments.end(), selected_packages.begin(),
                   selected_packages.end());
  switch (pkg_mgr) {
    case PackageManager::Apt:
      return AptGet(std::move(arguments));
    case PackageManager::Dnf:
      return Dnf(std::move(arguments));
    case PackageManager::Yum:
      return Yum(std::move(arguments));
    case PackageManager::Zypper:
      return Zypper(std::move(arguments));
    case PackageManager::Unknown:
      throw std::invalid_argument("Unsupported package manager: unknown");
  }
  throw std::logic_error("Invalid package manager");
}

bool IsSupportedSetupPlatform(const std::string& distro,
                              PackageManager package_manager)
{
  static const std::set<std::string> supported{
      "almalinux", "centos", "debian", "fedora", "ol",     "openela",
      "oracle",    "rhel",   "rocky",  "sles",   "ubuntu", "opensuse-leap",
  };
  return supported.contains(distro)
         && IsSupportedPackageManager(package_manager);
}

bool IsSupportedPackageManager(PackageManager package_manager)
{
  switch (package_manager) {
    case PackageManager::Apt:
    case PackageManager::Dnf:
    case PackageManager::Yum:
    case PackageManager::Zypper:
      return true;
    case PackageManager::Unknown:
      return false;
  }
  return false;
}

bool IsSafeSetupIdentifier(const std::string& value)
{
  if (value.empty() || value.size() > 64) return false;
  return std::all_of(value.begin(), value.end(), [](unsigned char c) {
    return std::isalnum(c) || c == '_' || c == '-' || c == '.';
  });
}

std::string GenerateSetupSecret(size_t length)
{
  static constexpr char alphabet[]
      = "ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz23456789!@#$%";
  if (length == 0 || length > 256) {
    throw std::invalid_argument("Invalid setup secret length");
  }

  std::vector<unsigned char> random(length);
  FillRandomBytes(random);
  std::string result;
  result.reserve(length);
  constexpr size_t alphabet_size = sizeof(alphabet) - 1;
  for (const auto byte : random) result += alphabet[byte % alphabet_size];
  return result;
}

std::string RedactSetupSecrets(std::string_view value,
                               const std::vector<std::string>& secrets)
{
  std::string redacted{value};
  for (const auto& secret : secrets) {
    if (secret.empty()) continue;
    size_t pos = 0;
    while ((pos = redacted.find(secret, pos)) != std::string::npos) {
      redacted.replace(pos, secret.size(), "[redacted]");
      pos += sizeof("[redacted]") - 1;
    }
  }
  return redacted;
}

std::string JoinCommandForDisplay(const std::vector<std::string>& argv)
{
  constexpr std::string_view needs_quoting = " \t\n\"'\\$`|&;<>()[]{}*?~!#";
  std::string result;
  for (const auto& arg : argv) {
    if (!result.empty()) result += ' ';
    const bool must_quote
        = arg.empty() || arg.find_first_of(needs_quoting) != std::string::npos;
    if (!must_quote) {
      result += arg;
      continue;
    }
    result += '\'';
    for (const char c : arg) {
      // Close the quote, emit an escaped literal quote, then reopen it.
      if (c == '\'')
        result += "'\\''";
      else
        result += c;
    }
    result += '\'';
  }
  return result;
}

std::string JoinCommandForDisplay(const SetupCommand& command)
{
  return JoinCommandForDisplay(command.Argv());
}
