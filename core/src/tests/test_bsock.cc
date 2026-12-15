/*
   BAREOS® - Backup Archiving REcovery Open Sourced

   Copyright (C) 2018-2026 Bareos GmbH & Co. KG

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
#include "gtest/gtest.h"
#include "include/bareos.h"

#include "bsock_test.h"
#include "create_resource.h"
#include "lib/s_password.h"
#include "lib/global_resource.h"
#include "tests/bareos_test_sockets.h"
#include "tests/init_openssl.h"
#include <filesystem>
#include <iostream>
#include <fstream>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>

#include <thread>
#include <future>
#include <unistd.h>

#include "console/console.h"
#include "console/console_conf.h"
#include "console/console_globals.h"
#include "stored/stored_conf.h"
#include "dird/dird_conf.h"
#include "dird/dird_globals.h"

#include "lib/tls/openssl.h"
#include "lib/bsock_tcp.h"
#include "lib/bnet.h"
#include "lib/bstringlist.h"
#include "lib/version.h"
#include "lib/bsock.h"
#include "lib/tls_conf.h"

#include "include/jcr.h"

#include <openssl/err.h>
#include <openssl/pem.h>
#include <openssl/rsa.h>
#include <openssl/x509v3.h>

#define CLIENT_AS_A_THREAD 0

class StorageResource;
#include "dird/authenticate.h"

#define MIN_MSG_LEN 15
#define MAX_MSG_LEN 175 + 25
#define CONSOLENAME "testconsole"
#define CONSOLEPASSWORD "secret"

static std::string cipher_server, cipher_client;

static std::unique_ptr<directordaemon::ConsoleResource> dir_cons_config;
static std::unique_ptr<directordaemon::DirectorResource> dir_dir_config;
static std::unique_ptr<console::DirectorResource> cons_dir_config;
static std::unique_ptr<console::ConsoleResource> cons_cons_config;

namespace {

#define UNIQUE_PTR(Type, Free) \
  std::unique_ptr<Type, decltype([](Type* val) { Free(val); })>

using EvpPkeyPtr = UNIQUE_PTR(EVP_PKEY, EVP_PKEY_free);
using X509Ptr = UNIQUE_PTR(X509, X509_free);
using EvpPkeyCtxPtr = UNIQUE_PTR(EVP_PKEY_CTX, EVP_PKEY_CTX_free);
using X509NamePtr = UNIQUE_PTR(X509_NAME, X509_NAME_free);
using X509CrlPtr = UNIQUE_PTR(X509_CRL, X509_CRL_free);
using X509RevokedPtr = UNIQUE_PTR(X509_REVOKED, X509_REVOKED_free);
using Asn1IntegerPtr = UNIQUE_PTR(ASN1_INTEGER, ASN1_INTEGER_free);
using Asn1TimePtr = UNIQUE_PTR(ASN1_TIME, ASN1_TIME_free);
using X509ExtensionPtr = UNIQUE_PTR(X509_EXTENSION, X509_EXTENSION_free);

#undef UNIQUE_PTR

struct GeneratedTlsArtifacts {
  std::filesystem::path directory;
  std::filesystem::path ca_cert;
  std::filesystem::path server_cert;
  std::filesystem::path server_key;
  std::filesystem::path client_cert;
  std::filesystem::path client_key;
  std::filesystem::path crl;

  GeneratedTlsArtifacts() = default;
  GeneratedTlsArtifacts(const GeneratedTlsArtifacts&) = delete;
  GeneratedTlsArtifacts& operator=(const GeneratedTlsArtifacts&) = delete;
  GeneratedTlsArtifacts(GeneratedTlsArtifacts&&) = default;
  GeneratedTlsArtifacts& operator=(GeneratedTlsArtifacts&&) = default;

  ~GeneratedTlsArtifacts()
  {
    if (!directory.empty()) {
      std::error_code ec;
      std::filesystem::remove_all(directory, ec);
    }
  }
};

std::string GetOpenSslError()
{
  const unsigned long error = ERR_get_error();
  if (!error) { return "unknown OpenSSL error"; }

  char buffer[256];
  ERR_error_string_n(error, buffer, sizeof(buffer));
  return buffer;
}

bool WritePrivateKeyPem(const std::filesystem::path& path,
                        EVP_PKEY* key,
                        std::string* error)
{
  FILE* file = fopen(path.c_str(), "wb");
  if (!file) {
    *error = "Could not open " + path.string() + " for writing";
    return false;
  }

  const bool ok
      = PEM_write_PrivateKey(file, key, nullptr, nullptr, 0, nullptr, nullptr)
        == 1;
  fclose(file);

  if (!ok) {
    *error = "Could not write private key " + path.string() + ": "
             + GetOpenSslError();
  }

  return ok;
}

bool WriteCertificatePem(const std::filesystem::path& path,
                         X509* cert,
                         std::string* error)
{
  FILE* file = fopen(path.c_str(), "wb");
  if (!file) {
    *error = "Could not open " + path.string() + " for writing";
    return false;
  }

  const bool ok = PEM_write_X509(file, cert) == 1;
  fclose(file);

  if (!ok) {
    *error = "Could not write certificate " + path.string() + ": "
             + GetOpenSslError();
  }

  return ok;
}

bool WriteCrlPem(const std::filesystem::path& path,
                 X509_CRL* crl,
                 std::string* error)
{
  FILE* file = fopen(path.c_str(), "wb");
  if (!file) {
    *error = "Could not open " + path.string() + " for writing";
    return false;
  }

  const bool ok = PEM_write_X509_CRL(file, crl) == 1;
  fclose(file);

  if (!ok) {
    *error = "Could not write CRL " + path.string() + ": " + GetOpenSslError();
  }

  return ok;
}

EvpPkeyPtr GenerateRsaKey(std::string* error)
{
  EvpPkeyCtxPtr ctx{EVP_PKEY_CTX_new_id(EVP_PKEY_RSA, nullptr)};
  if (!ctx) {
    *error = "Could not create key generation context: " + GetOpenSslError();
    return nullptr;
  }

  if (EVP_PKEY_keygen_init(ctx.get()) <= 0
      || EVP_PKEY_CTX_set_rsa_keygen_bits(ctx.get(), 2048) <= 0) {
    *error = "Could not initialize RSA key generation: " + GetOpenSslError();
    return nullptr;
  }

  EVP_PKEY* raw_key = nullptr;
  if (EVP_PKEY_keygen(ctx.get(), &raw_key) <= 0) {
    *error = "Could not generate RSA key: " + GetOpenSslError();
    return nullptr;
  }

  return EvpPkeyPtr{raw_key};
}

bool AddExtension(X509* cert,
                  X509* issuer_cert,
                  int nid,
                  const char* value,
                  std::string* error)
{
  X509V3_CTX ctx;
  X509V3_set_ctx_nodb(&ctx);
  X509V3_set_ctx(&ctx, issuer_cert ? issuer_cert : cert, cert, nullptr, nullptr,
                 0);

  X509ExtensionPtr extension{
      X509V3_EXT_conf_nid(nullptr, &ctx, nid, const_cast<char*>(value))};
  if (!extension) {
    *error = "Could not create X509 extension: " + GetOpenSslError();
    return false;
  }

  if (X509_add_ext(cert, extension.get(), -1) != 1) {
    *error = "Could not add X509 extension: " + GetOpenSslError();
    return false;
  }

  return true;
}

X509Ptr GenerateCertificate(std::string* error,
                            EVP_PKEY* subject_key,
                            std::string_view common_name,
                            long serial,
                            int valid_days,
                            EVP_PKEY* issuer_key,
                            X509* issuer_cert,
                            bool is_ca,
                            const char* extended_key_usage,
                            const char* subject_alt_name = nullptr)
{
  X509Ptr cert{X509_new()};
  if (!cert) {
    *error = "Could not create X509 certificate: " + GetOpenSslError();
    return nullptr;
  }

  if (X509_set_version(cert.get(), 2) != 1
      || ASN1_INTEGER_set(X509_get_serialNumber(cert.get()), serial) != 1
      || X509_gmtime_adj(X509_get_notBefore(cert.get()), 0) == nullptr
      || X509_gmtime_adj(X509_get_notAfter(cert.get()),
                         60L * 60 * 24 * valid_days)
             == nullptr
      || X509_set_pubkey(cert.get(), subject_key) != 1) {
    *error = "Could not initialize X509 certificate: " + GetOpenSslError();
    return nullptr;
  }

  X509NamePtr subject{X509_NAME_new()};
  if (!subject
      || (!common_name.empty()
          && X509_NAME_add_entry_by_txt(
                 subject.get(), "CN", MBSTRING_UTF8,
                 reinterpret_cast<const unsigned char*>(common_name.data()),
                 static_cast<int>(common_name.size()), -1, 0)
                 != 1)
      || X509_set_subject_name(cert.get(), subject.get()) != 1) {
    *error = "Could not set certificate subject: " + GetOpenSslError();
    return nullptr;
  }

  auto* issuer_name = issuer_cert ? X509_get_subject_name(issuer_cert)
                                  : X509_get_subject_name(cert.get());
  if (!issuer_name || X509_set_issuer_name(cert.get(), issuer_name) != 1) {
    *error = "Could not set certificate issuer: " + GetOpenSslError();
    return nullptr;
  }

  if (is_ca) {
    if (!AddExtension(cert.get(), issuer_cert, NID_basic_constraints,
                      "critical,CA:TRUE", error)
        || !AddExtension(cert.get(), issuer_cert, NID_key_usage,
                         "critical,keyCertSign,cRLSign", error)) {
      return nullptr;
    }
  } else {
    if (!AddExtension(cert.get(), issuer_cert, NID_basic_constraints,
                      "critical,CA:FALSE", error)
        || !AddExtension(cert.get(), issuer_cert, NID_key_usage,
                         "critical,digitalSignature,keyEncipherment", error)
        || !AddExtension(cert.get(), issuer_cert, NID_ext_key_usage,
                         extended_key_usage, error)) {
      return nullptr;
    }
  }

  if (subject_alt_name
      && !AddExtension(cert.get(), issuer_cert, NID_subject_alt_name,
                       subject_alt_name, error)) {
    return nullptr;
  }

  if (X509_sign(cert.get(), issuer_key ? issuer_key : subject_key, EVP_sha256())
      <= 0) {
    *error = "Could not sign certificate: " + GetOpenSslError();
    return nullptr;
  }

  return cert;
}

X509CrlPtr GenerateCrl(X509* ca_cert,
                       EVP_PKEY* ca_key,
                       long revoked_serial,
                       std::string* error)
{
  X509CrlPtr crl{X509_CRL_new()};
  if (!crl) {
    *error = "Could not create X509 CRL: " + GetOpenSslError();
    return nullptr;
  }

  Asn1TimePtr last_update{ASN1_TIME_new()};
  Asn1TimePtr next_update{ASN1_TIME_new()};
  Asn1TimePtr revocation_date{ASN1_TIME_new()};
  if (!last_update || !next_update || !revocation_date) {
    *error = "Could not allocate ASN1_TIME objects";
    return nullptr;
  }

  if (X509_CRL_set_version(crl.get(), 1) != 1
      || X509_CRL_set_issuer_name(crl.get(), X509_get_subject_name(ca_cert))
             != 1
      || ASN1_TIME_adj(last_update.get(), time(nullptr), 0, 0) == nullptr
      || ASN1_TIME_adj(next_update.get(), time(nullptr), 7, 0) == nullptr
      || ASN1_TIME_adj(revocation_date.get(), time(nullptr), 0, 0) == nullptr
      || X509_CRL_set1_lastUpdate(crl.get(), last_update.get()) != 1
      || X509_CRL_set1_nextUpdate(crl.get(), next_update.get()) != 1) {
    *error = "Could not initialize CRL: " + GetOpenSslError();
    return nullptr;
  }

  X509RevokedPtr revoked{X509_REVOKED_new()};
  Asn1IntegerPtr serial_number{ASN1_INTEGER_new()};
  if (!revoked || !serial_number) {
    *error = "Could not allocate revoked certificate entry";
    return nullptr;
  }

  if (ASN1_INTEGER_set(serial_number.get(), revoked_serial) != 1
      || X509_REVOKED_set_serialNumber(revoked.get(), serial_number.get()) != 1
      || X509_REVOKED_set_revocationDate(revoked.get(), revocation_date.get())
             != 1
      || X509_CRL_add0_revoked(crl.get(), revoked.get()) != 1) {
    *error = "Could not add revoked certificate to CRL: " + GetOpenSslError();
    return nullptr;
  }

  // X509_CRL_add0_revoked() takes ownership of revoked on succes
  revoked.release();

  if (X509_CRL_sort(crl.get()) != 1
      || X509_CRL_sign(crl.get(), ca_key, EVP_sha256()) <= 0) {
    *error = "Could not sign CRL: " + GetOpenSslError();
    return nullptr;
  }

  return crl;
}

bool GenerateTlsArtifacts(GeneratedTlsArtifacts* artifacts,
                          std::string* error,
                          std::string_view client_common_name,
                          std::string_view server_common_name = "bareos-server",
                          const char* server_subject_alt_name = nullptr)
{
  char temp_directory[] = "/tmp/bsock-crl-XXXXXX";
  char* created_directory = mkdtemp(temp_directory);
  if (!created_directory) {
    *error = "Could not create temporary directory";
    return false;
  }

  artifacts->directory = created_directory;
  artifacts->ca_cert = artifacts->directory / "ca-cert.pem";
  artifacts->server_cert = artifacts->directory / "server-cert.pem";
  artifacts->server_key = artifacts->directory / "server-key.pem";
  artifacts->client_cert = artifacts->directory / "client-cert.pem";
  artifacts->client_key = artifacts->directory / "client-key.pem";
  artifacts->crl = artifacts->directory / "revoked-client.crl.pem";

  auto ca_key = GenerateRsaKey(error);
  if (!ca_key) { return false; }

  auto ca_cert = GenerateCertificate(error, ca_key.get(), "Bareos Test CA", 1,
                                     30, ca_key.get(), nullptr, true, nullptr);
  if (!ca_cert) { return false; }

  auto server_key = GenerateRsaKey(error);
  if (!server_key) { return false; }

  auto server_cert = GenerateCertificate(
      error, server_key.get(), server_common_name, 2, 30, ca_key.get(),
      ca_cert.get(), false, "serverAuth", server_subject_alt_name);
  if (!server_cert) { return false; }

  auto client_key = GenerateRsaKey(error);
  if (!client_key) { return false; }

  auto client_cert
      = GenerateCertificate(error, client_key.get(), client_common_name, 3, 30,
                            ca_key.get(), ca_cert.get(), false, "clientAuth");
  if (!client_cert) { return false; }

  auto crl = GenerateCrl(ca_cert.get(), ca_key.get(), 3, error);
  if (!crl) { return false; }

  return WritePrivateKeyPem(artifacts->server_key, server_key.get(), error)
         && WriteCertificatePem(artifacts->server_cert, server_cert.get(),
                                error)
         && WritePrivateKeyPem(artifacts->client_key, client_key.get(), error)
         && WriteCertificatePem(artifacts->client_cert, client_cert.get(),
                                error)
         && WriteCertificatePem(artifacts->ca_cert, ca_cert.get(), error)
         && WriteCrlPem(artifacts->crl, crl.get(), error);
}

void ConfigureTlsForPeerVerification(
    const GeneratedTlsArtifacts& artifacts,
    const std::filesystem::path& server_crl,
    const std::vector<std::string>& allowed_client_common_names)
{
  cons_dir_config->tls_enable_ = true;
  cons_dir_config->tls_cert_.verify_peer_ = VerifyPeerSetting::Disabled;
  cons_dir_config->tls_cert_.ca_certfile_ = artifacts.ca_cert.string();
  cons_dir_config->tls_cert_.certfile_ = artifacts.client_cert.string();
  cons_dir_config->tls_cert_.keyfile_ = artifacts.client_key.string();
  cons_dir_config->tls_cert_.crlfile_.clear();

  dir_cons_config->tls_enable_ = true;
  dir_cons_config->tls_cert_.verify_peer_ = VerifyPeerSetting::Required;
  dir_cons_config->tls_cert_.ca_certfile_ = artifacts.ca_cert.string();
  dir_cons_config->tls_cert_.certfile_ = artifacts.server_cert.string();
  dir_cons_config->tls_cert_.keyfile_ = artifacts.server_key.string();
  dir_cons_config->tls_cert_.crlfile_ = server_crl.string();
  dir_cons_config->tls_cert_.allowed_certificate_common_names_
      = allowed_client_common_names;
}

void ConfigureTlsForHostVerification(const GeneratedTlsArtifacts& artifacts,
                                     bool use_default_ca_paths)
{
  cons_dir_config->tls_enable_ = true;
  cons_dir_config->tls_cert_.verify_peer_ = VerifyPeerSetting::Required;
  cons_dir_config->tls_cert_.ca_certfile_
      = use_default_ca_paths ? "" : artifacts.ca_cert.string();
  cons_dir_config->tls_cert_.ca_certdir_.clear();
  cons_dir_config->tls_cert_.certfile_ = artifacts.client_cert.string();
  cons_dir_config->tls_cert_.keyfile_ = artifacts.client_key.string();
  cons_dir_config->tls_cert_.allowed_certificate_common_names_.clear();

  dir_cons_config->tls_enable_ = true;
  dir_cons_config->tls_cert_.verify_peer_ = VerifyPeerSetting::Disabled;
  dir_cons_config->tls_cert_.ca_certfile_.clear();
  dir_cons_config->tls_cert_.ca_certdir_.clear();
  dir_cons_config->tls_cert_.certfile_ = artifacts.server_cert.string();
  dir_cons_config->tls_cert_.keyfile_ = artifacts.server_key.string();
  dir_cons_config->tls_cert_.crlfile_.clear();
  dir_cons_config->tls_cert_.allowed_certificate_common_names_.clear();
}

class ScopedEnvironmentVariable {
 public:
  explicit ScopedEnvironmentVariable(std::string name) : name_{std::move(name)}
  {
    const char* value = getenv(name_.c_str());
    if (value) {
      original_value_ = value;
      had_original_value_ = true;
    }
  }

  ScopedEnvironmentVariable(const ScopedEnvironmentVariable&) = delete;
  ScopedEnvironmentVariable& operator=(const ScopedEnvironmentVariable&)
      = delete;

  ~ScopedEnvironmentVariable()
  {
    if (had_original_value_) {
      setenv(name_.c_str(), original_value_.c_str(), 1);
    } else {
      unsetenv(name_.c_str());
    }
  }

  bool Set(const std::string& value) const
  {
    return setenv(name_.c_str(), value.c_str(), 1) == 0;
  }

 private:
  std::string name_;
  std::string original_value_;
  bool had_original_value_{};
};
}  // namespace

static void InitSignalHandler()
{
#if !defined(HAVE_WIN32)
  struct sigaction sig = {};
  sig.sa_handler = SIG_IGN;
  sigaction(SIGUSR2, &sig, nullptr);
  sigaction(SIGPIPE, &sig, nullptr);
#endif
}

void InitForTest()
{
  OSDependentInit();
  InitOpenSsl();
  InitSignalHandler();

  dir_cons_config.reset(
      directordaemon::CreateAndInitializeNewConsoleResource());
  dir_dir_config.reset(
      directordaemon::CreateAndInitializeNewDirectorResource());
  cons_dir_config.reset(console::CreateAndInitializeNewDirectorResource());
  cons_cons_config.reset(console::CreateAndInitializeNewConsoleResource());

  directordaemon::me = dir_dir_config.get();
  console::me = cons_cons_config.get();

  INIT_LANGUAGES("");

  debug_level = 0;
  SetTrace(0);

  working_directory = "/tmp";
  MyNameIs(0, NULL, "bsock_test");
}

static void clone_a_server_socket(BareosSocket* bs)
{
  std::unique_ptr<BareosSocket> bs2(bs->clone());
  bs2->fsend("cloned-bareos-socket-0987654321");
  bs2->close();

  bs->fsend("bareos-socket-1234567890");
}

struct dummy_auth : ::TlsConfigProvider {
  dummy_auth(std::string console_name, std::string console_password)
      : name{std::move(console_name)}, password{std::move(console_password)}
  {
  }

  const TlsResource* get(global_resource::Type type,
                         std::string_view res_name) override
  {
    Dmsg1(10, "Cons->Dir: received %s:%s",
          std::string{global_resource::GetNameFromType(type)}.c_str(),
          std::string{res_name}.c_str());

    // some tests use clients instead, so we should not check this
    // if (type != global_resource::Type::Console) { return nullptr; }

    // for some reason, the tests test some nonsensical stuff.
    // E.g. they test that you _can_ login, even if you provide a different name
    // As such we can not check this:
    // if (res_name != name) { return nullptr; }

    res = *dir_cons_config;
    res.password_.value = password.data();

    return &res;
  }

  std::string name;
  std::string password;

  TlsResource res{};
};

struct test_job_auth : ::TlsConfigProvider {
  test_job_auth(const TlsResource& job_tls_resource, std::string job_name_value)
      : job_tls{job_tls_resource}, job_name{std::move(job_name_value)}
  {
  }

  const TlsResource* get(global_resource::Type type,
                         std::string_view res_name) override
  {
    if (type != global_resource::Type::Job || res_name != job_name) {
      return nullptr;
    }

    return &job_tls;
  }

  const TlsResource& job_tls;
  std::string job_name;
};

static std::optional<ParsedHello> accept_storage_job_connection(
    BareosSocket* socket,
    const TlsResource& initial_tls,
    const TlsResource& job_tls)
{
  test_job_auth auth{job_tls, "test-job"};
  return BareosAccept(socket, global_resource::Type::Storage, &initial_tls,
                      &auth);
}

static void start_tls_handshake_server(std::promise<bool>* promise,
                                       const listening_socket& ls)
{
  int newsockfd = accept_socket(ls);
  if (newsockfd < 0) {
    promise->set_value(false);
    return;
  }

  std::unique_ptr<BareosSocket> bs(create_new_bareos_socket(newsockfd));
  TlsResource server_res = *dir_cons_config;
  dummy_auth auth{"tls-server", "secret"};
  auto tls = Tls::CreateServerContext(Tls::ImplementationType::kOpenSsl,
                                      &server_res, &auth);
  bool success = tls && tls->TlsBsockAccept(bs.get());
  bs->close();
  promise->set_value(success);
}

static bool connect_tls_client(const TlsResource& resource,
                               const std::string& server_address,
                               int server_port,
                               const std::string& tls_server_name)
{
  utime_t heart_beat = 0;
  JobControlRecord jcr;
  BareosSocketTCP socket;

  if (!socket.connect(NULL, 1, 15, heart_beat, "Director daemon",
                      (char*)server_address.c_str(), NULL, server_port,
                      false)) {
    return false;
  }

  char* host = strdup(tls_server_name.c_str());
  if (!host) {
    socket.close();
    return false;
  }
  free(socket.host());
  socket.SetHost(host);

  auto tls = Tls::CreateClientContext(Tls::ImplementationType::kOpenSsl,
                                      &resource, nullptr);
  if (!tls) {
    socket.close();
    return false;
  }

  bool success = tls->TlsBsockConnect(&jcr, &socket);
  socket.close();
  return success;
}

static void start_bareos_server(std::promise<bool>* promise,
                                std::string console_name,
                                std::string console_password,
                                std::string,
                                const listening_socket& ls)

{
  int newsockfd = accept_socket(ls);

  if (newsockfd < 0) { return; }

  std::unique_ptr<BareosSocket> bs(create_new_bareos_socket(newsockfd));

  bool success = false;

  dummy_auth auth{console_name, console_password};

  TlsResource console_res = *dir_cons_config;
  console_res.password_ = {p_encoding_md5, console_password.data()};
  // tls_enable = false, actually means tls_require = false
  //                     for new-style connections
  console_res.tls_enable_ = false;

  if (!BareosAccept(bs.get(), global_resource::Type::Director, &console_res,
                    &auth)) {
    Dmsg0(10, "Server: inbound auth failed\n");
  } else {
    bs->fsend(T_("1000 OK: %s Version: %s (%s)\n"), my_name,
              kBareosVersionStrings.Full, kBareosVersionStrings.Date);
    Dmsg0(10, "Server: inbound auth successful\n");
    std::string cipher;
    if (bs->tls_conn) {
      cipher = bs->tls_conn->TlsCipherGetName();
      Dmsg1(10, "Server used cipher: <%s>\n", cipher.c_str());
      cipher_server = cipher;
    }
    if (dir_cons_config->IsTlsConfigured()) {
      Dmsg0(10, bs->TlsEstablished() ? "Tls enable\n"
                                     : "Tls failed to establish\n");
      success = bs->TlsEstablished();
    } else {
      Dmsg0(10, "Tls disabled by command\n");
      if (bs->TlsEstablished()) {
        Dmsg0(10, "bs->tls_established_ should be false but is true\n");
      }
      success = !bs->TlsEstablished();
    }
  }
  if (success) { clone_a_server_socket(bs.get()); }
  bs->close();
  promise->set_value(success);
}

static void clone_a_client_socket(std::shared_ptr<BareosSocket> UA_sock)
{
  std::string received_msg;
  std::string orig_msg2("cloned-bareos-socket-0987654321");
  std::unique_ptr<BareosSocket> UA_sock2(UA_sock->clone());
  UA_sock2->recv();
  received_msg = UA_sock2->msg;
  EXPECT_STREQ(orig_msg2.c_str(), received_msg.c_str());
  UA_sock2->close();

  std::string orig_msg("bareos-socket-1234567890");
  UA_sock->recv();
  received_msg = UA_sock->msg;
  EXPECT_STREQ(orig_msg.c_str(), received_msg.c_str());
}

#if CLIENT_AS_A_THREAD
static int connect_to_server(std::string console_name,
                             std::string console_password,
                             std::string server_address,
                             int server_port,
                             bool cleartext_auth = false)
#else
static bool connect_to_server(std::string console_name,
                              std::string console_password,
                              std::string server_address,
                              int server_port,
                              bool cleartext_auth = false)
#endif
{
  utime_t heart_beat = 0;

  JobControlRecord jcr;

  std::shared_ptr<BareosSocketTCP> UA_sock(new BareosSocketTCP);
  UA_sock->sleep_time_after_authentication_error = 0;

  bool success = false;

  if (!UA_sock->connect(NULL, 1, 15, heart_beat, "Director daemon",
                        (char*)server_address.c_str(), NULL, server_port,
                        false)) {
    Dmsg0(10, "socket connect failed\n");
  } else {
    Dmsg0(10, "socket connect OK\n");
    uint32_t response_id = kMessageIdUnknown;
    BStringList response_args;

    TlsResource custom = *cons_dir_config;
    custom.password_.value = console_password.data();

    bool auth_success = [&] {
      if (!cleartext_auth) {
        return BareosConnect<global_resource::Type::Console,
                             global_resource::Type::Director>(
            &jcr, UA_sock.get(), console_name, &custom, cleartext_auth);
      } else {
        /* old style tls is only supported for clients,
         * so we need to connect as a client*/

        return BareosConnect<global_resource::Type::Client,
                             global_resource::Type::Director>(
            &jcr, UA_sock.get(), console_name, &custom, cleartext_auth);
      }
    }();

    if (!auth_success) {
      Emsg0(M_ERROR, 0, "Authenticate Failed\n");
      return false;
    }

    if (!UA_sock->ReceiveAndEvaluateResponseMessage(response_id,
                                                    response_args)) {
      Emsg0(M_ERROR, 0, "Did not receive correct response\n");
      return false;
    }

    EXPECT_EQ(response_id, kMessageIdOk) << "Received the wrong message id.";
    Dmsg0(10, "Authenticate Connect to Server successful!\n");
    std::string cipher;
    if (UA_sock->tls_conn) {
      cipher = UA_sock->tls_conn->TlsCipherGetName();
      Dmsg1(10, "Client used cipher: <%s>\n", cipher.c_str());
      cipher_client = cipher;
    }
    if (cons_dir_config->IsTlsConfigured()) {
      Dmsg0(10, UA_sock->TlsEstablished() ? "Tls enable\n"
                                          : "Tls failed to establish\n");
      success = UA_sock->TlsEstablished();
    } else {
      Dmsg0(10, "Tls disabled by command\n");
      if (UA_sock->TlsEstablished()) {
        Dmsg0(10, "UA_sock->tls_established_ should be false but is true\n");
      }
      success = !UA_sock->TlsEstablished();
    }
  }
  if (success) { clone_a_client_socket(UA_sock); }
  if (UA_sock) { UA_sock->close(); }
  return success;
}

std::string client_cons_name;
std::string client_cons_password;

std::string server_cons_name;
std::string server_cons_password;

TEST(BareosAccept, AllowsCleartextClientToStorageJobWhenTlsIsOptional)
{
  InitForTest();

  auto sockets = create_connected_server_and_client_bareos_socket();
  ASSERT_NE(sockets, nullptr);

  TlsResource server_tls;
  server_tls.tls_enable_ = true;
  TlsResource job_tls = server_tls;
  std::string password{"correct-password"};
  job_tls.password_ = {p_encoding_md5, password.data()};

  TlsResource client_tls;
  client_tls.password_ = {p_encoding_md5, password.data()};

  std::promise<std::optional<ParsedHello>> promise;
  auto future = promise.get_future();
  std::thread server_thread([&] {
    promise.set_value(accept_storage_job_connection(sockets->server.get(),
                                                    server_tls, job_tls));
  });

  JobControlRecord jcr;
  bool authenticated = BareosConnect<global_resource::Type::Client,
                                     global_resource::Type::Storage>(
      &jcr, sockets->client.get(), "test-job", &client_tls);

  server_thread.join();
  auto parsed_hello = future.get();

  EXPECT_TRUE(authenticated);
  ASSERT_TRUE(parsed_hello);
  EXPECT_EQ(parsed_hello->from, global_resource::Type::Client);
  EXPECT_EQ(parsed_hello->type, global_resource::Type::Job);
  EXPECT_FALSE(sockets->client->TlsEstablished());
}

TEST(BareosAccept, RejectsCleartextClientToStorageJobWhenTlsIsRequired)
{
  InitForTest();

  auto sockets = create_connected_server_and_client_bareos_socket();
  ASSERT_NE(sockets, nullptr);

  TlsResource server_tls;
  server_tls.tls_enable_ = true;
  server_tls.tls_require_ = true;
  TlsResource job_tls = server_tls;
  std::string password{"correct-password"};
  job_tls.password_ = {p_encoding_md5, password.data()};

  auto hello
      = hello_formatter<global_resource::Type::Client,
                        global_resource::Type::Storage>::format("test-job");
  ASSERT_TRUE(static_cast<BareosSocket*>(sockets->client.get())
                  ->send(hello.data(), static_cast<uint32_t>(hello.size())));

  EXPECT_FALSE(accept_storage_job_connection(sockets->server.get(), server_tls,
                                             job_tls));
}

TEST(BareosAccept, RejectsCleartextStorageToStorageJob)
{
  InitForTest();

  auto sockets = create_connected_server_and_client_bareos_socket();
  ASSERT_NE(sockets, nullptr);

  TlsResource server_tls;
  server_tls.tls_enable_ = true;
  TlsResource job_tls = server_tls;
  std::string password{"correct-password"};
  job_tls.password_ = {p_encoding_md5, password.data()};

  auto hello
      = hello_formatter<global_resource::Type::Storage,
                        global_resource::Type::Storage>::format("test-job");
  ASSERT_TRUE(static_cast<BareosSocket*>(sockets->client.get())
                  ->send(hello.data(), static_cast<uint32_t>(hello.size())));

  EXPECT_FALSE(accept_storage_job_connection(sockets->server.get(), server_tls,
                                             job_tls));
}

TEST(BareosAccept, StillAuthenticatesCleartextClientToStorageJob)
{
  InitForTest();

  auto sockets = create_connected_server_and_client_bareos_socket();
  ASSERT_NE(sockets, nullptr);

  TlsResource server_tls;
  server_tls.tls_enable_ = true;
  TlsResource job_tls = server_tls;
  std::string correct_password{"correct-password"};
  std::string wrong_password{"wrong-password"};
  job_tls.password_ = {p_encoding_md5, correct_password.data()};

  TlsResource client_tls;
  client_tls.password_ = {p_encoding_md5, wrong_password.data()};

  std::promise<std::optional<ParsedHello>> promise;
  auto future = promise.get_future();
  std::thread server_thread([&] {
    promise.set_value(accept_storage_job_connection(sockets->server.get(),
                                                    server_tls, job_tls));
  });

  JobControlRecord jcr;
  bool authenticated = BareosConnect<global_resource::Type::Client,
                                     global_resource::Type::Storage>(
      &jcr, sockets->client.get(), "test-job", &client_tls);

  server_thread.join();

  EXPECT_FALSE(authenticated);
  EXPECT_FALSE(future.get());
}

TEST(bsock, auth_works)
{
  std::promise<bool> promise;
  std::future<bool> future = promise.get_future();

  client_cons_name = "clientname";
  client_cons_password = "verysecretpassword";

  server_cons_name = client_cons_name;
  server_cons_password = client_cons_password;

  InitForTest();

  cons_dir_config->tls_enable_ = false;
  dir_cons_config->tls_enable_ = false;

  auto ls = create_listening_socket();
  ASSERT_NE(ls, std::nullopt);

  Dmsg0(10, "starting listen thread...\n");
  std::thread server_thread(start_bareos_server, &promise, server_cons_name,
                            server_cons_password, HOST, std::ref(*ls));

  Dmsg0(10, "connecting to server\n");
  EXPECT_TRUE(connect_to_server(client_cons_name, client_cons_password, HOST,
                                ls->port));

  server_thread.join();
  EXPECT_TRUE(future.get());
}


TEST(bsock, auth_works_with_different_names)
{
  std::promise<bool> promise;
  std::future<bool> future = promise.get_future();

  client_cons_name = "clientname";
  client_cons_password = "verysecretpassword";

  server_cons_name = "differentclientname";
  server_cons_password = client_cons_password;

  InitForTest();

  cons_dir_config->tls_enable_ = false;
  dir_cons_config->tls_enable_ = false;

  auto ls = create_listening_socket();
  ASSERT_NE(ls, std::nullopt);

  Dmsg0(10, "starting listen thread...\n");
  std::thread server_thread(start_bareos_server, &promise, server_cons_name,
                            server_cons_password, HOST, std::ref(*ls));

  Dmsg0(10, "connecting to server\n");
  EXPECT_TRUE(connect_to_server(client_cons_name, client_cons_password, HOST,
                                ls->port));

  server_thread.join();
  EXPECT_TRUE(future.get());
}

TEST(bsock, auth_fails_with_different_passwords)
{
  std::promise<bool> promise;
  std::future<bool> future = promise.get_future();

  client_cons_name = "clientname";
  client_cons_password = "verysecretpassword";

  server_cons_name = client_cons_name;
  server_cons_password = "othersecretpassword";

  InitForTest();

  cons_dir_config->tls_enable_ = false;
  dir_cons_config->tls_enable_ = false;

  auto ls = create_listening_socket();
  ASSERT_NE(ls, std::nullopt);

  Dmsg0(10, "starting listen thread...\n");
  std::thread server_thread(start_bareos_server, &promise, server_cons_name,
                            server_cons_password, HOST, std::ref(*ls));

  Dmsg0(10, "connecting to server\n");
  EXPECT_FALSE(connect_to_server(client_cons_name, client_cons_password, HOST,
                                 ls->port));


  server_thread.join();
  EXPECT_FALSE(future.get());
}

TEST(bsock, auth_works_with_tls_cert)
{
  std::promise<bool> promise;
  std::future<bool> future = promise.get_future();

  client_cons_name = "clientname";
  client_cons_password = "verysecretpassword";

  server_cons_name = client_cons_name;
  server_cons_password = client_cons_password;

  InitForTest();

  cons_dir_config->tls_enable_ = true;
  dir_cons_config->tls_enable_ = true;

  auto ls = create_listening_socket();
  ASSERT_NE(ls, std::nullopt);

  Dmsg0(10, "starting listen thread...\n");
  std::thread server_thread(start_bareos_server, &promise, server_cons_name,
                            server_cons_password, HOST, std::ref(*ls));

  Dmsg0(10, "connecting to server\n");

#if CLIENT_AS_A_THREAD
  std::thread client_thread(connect_to_server, client_cons_name,
                            client_cons_password, HOST, ls->port,
                            cons_dir_config.get());
  client_thread.join();
#else
  EXPECT_TRUE(connect_to_server(client_cons_name, client_cons_password, HOST,
                                ls->port));
#endif

  server_thread.join();

  EXPECT_TRUE(cipher_server == cipher_client);
  EXPECT_TRUE(future.get());
}

TEST(bsock, tls_client_accepts_wildcard_san)
{
  std::promise<bool> promise;
  std::future<bool> future = promise.get_future();

  InitForTest();

  GeneratedTlsArtifacts artifacts;
  std::string error;
  ASSERT_TRUE(GenerateTlsArtifacts(&artifacts, &error, "bareos-client",
                                   "bareos-server", "DNS:*.example.test"))
      << error;
  ConfigureTlsForHostVerification(artifacts, false);

  auto ls = create_listening_socket();
  ASSERT_NE(ls, std::nullopt);

  std::thread server_thread(start_tls_handshake_server, &promise,
                            std::ref(*ls));

  TlsResource client_res = *cons_dir_config;
  EXPECT_TRUE(
      connect_tls_client(client_res, HOST, ls->port, "backup.example.test"));

  server_thread.join();
  EXPECT_TRUE(future.get());
}

TEST(bsock, tls_client_rejects_nonmatching_wildcard_san)
{
  std::promise<bool> promise;
  std::future<bool> future = promise.get_future();

  InitForTest();

  GeneratedTlsArtifacts artifacts;
  std::string error;
  ASSERT_TRUE(GenerateTlsArtifacts(&artifacts, &error, "bareos-client",
                                   "bareos-server", "DNS:*.example.test"))
      << error;
  ConfigureTlsForHostVerification(artifacts, false);

  auto ls = create_listening_socket();
  ASSERT_NE(ls, std::nullopt);

  std::thread server_thread(start_tls_handshake_server, &promise,
                            std::ref(*ls));

  TlsResource client_res = *cons_dir_config;
  EXPECT_FALSE(
      connect_tls_client(client_res, HOST, ls->port, "backup.other.test"));

  server_thread.join();
  EXPECT_TRUE(future.get());
}

TEST(bsock, tls_client_accepts_wildcard_common_name)
{
  std::promise<bool> promise;
  std::future<bool> future = promise.get_future();

  InitForTest();

  GeneratedTlsArtifacts artifacts;
  std::string error;
  ASSERT_TRUE(GenerateTlsArtifacts(&artifacts, &error, "bareos-client",
                                   "*.example.test"))
      << error;
  ConfigureTlsForHostVerification(artifacts, false);

  auto ls = create_listening_socket();
  ASSERT_NE(ls, std::nullopt);

  std::thread server_thread(start_tls_handshake_server, &promise,
                            std::ref(*ls));

  TlsResource client_res = *cons_dir_config;
  EXPECT_TRUE(
      connect_tls_client(client_res, HOST, ls->port, "backup.example.test"));

  server_thread.join();
  EXPECT_TRUE(future.get());
}

TEST(bsock, tls_client_rejects_partial_wildcard_common_name)
{
  std::promise<bool> promise;
  std::future<bool> future = promise.get_future();

  InitForTest();

  GeneratedTlsArtifacts artifacts;
  std::string error;
  ASSERT_TRUE(GenerateTlsArtifacts(&artifacts, &error, "bareos-client",
                                   "back*.example.test"))
      << error;
  ConfigureTlsForHostVerification(artifacts, false);

  auto ls = create_listening_socket();
  ASSERT_NE(ls, std::nullopt);

  std::thread server_thread(start_tls_handshake_server, &promise,
                            std::ref(*ls));

  TlsResource client_res = *cons_dir_config;
  EXPECT_FALSE(
      connect_tls_client(client_res, HOST, ls->port, "backup.example.test"));

  server_thread.join();
  EXPECT_TRUE(future.get());
}

TEST(bsock, tls_client_uses_default_ca_paths)
{
  std::promise<bool> promise;
  std::future<bool> future = promise.get_future();

  InitForTest();

  GeneratedTlsArtifacts artifacts;
  std::string error;
  ASSERT_TRUE(GenerateTlsArtifacts(&artifacts, &error, "bareos-client",
                                   "bareos-server", "DNS:backup.example.test"))
      << error;
  ConfigureTlsForHostVerification(artifacts, true);

  ScopedEnvironmentVariable ssl_cert_file{"SSL_CERT_FILE"};
  ASSERT_TRUE(ssl_cert_file.Set(artifacts.ca_cert.string()));

  auto ls = create_listening_socket();
  ASSERT_NE(ls, std::nullopt);

  std::thread server_thread(start_tls_handshake_server, &promise,
                            std::ref(*ls));

  TlsResource client_res = *cons_dir_config;
  EXPECT_TRUE(
      connect_tls_client(client_res, HOST, ls->port, "backup.example.test"));

  server_thread.join();
  EXPECT_TRUE(future.get());
}

TEST(bsock, auth_works_with_old_style_tls)
{
  std::promise<bool> promise;
  std::future<bool> future = promise.get_future();

  client_cons_name = "clientname";
  client_cons_password = "verysecretpassword";

  server_cons_name = client_cons_name;
  server_cons_password = client_cons_password;

  InitForTest();

  cons_dir_config->tls_enable_ = true;
  dir_cons_config->tls_enable_ = true;
  dir_cons_config->tls_require_ = false;

  auto ls = create_listening_socket();
  ASSERT_NE(ls, std::nullopt);

  Dmsg0(10, "starting listen thread...\n");
  std::thread server_thread(start_bareos_server, &promise, server_cons_name,
                            server_cons_password, HOST, std::ref(*ls));

  Dmsg0(10, "connecting to server\n");

  EXPECT_TRUE(connect_to_server(client_cons_name, client_cons_password, HOST,
                                ls->port, true));

  server_thread.join();

  EXPECT_TRUE(cipher_server == cipher_client);
  EXPECT_TRUE(future.get());
}

TEST(bsock, auth_fails_with_revoked_tls_cert)
{
  std::promise<bool> promise;
  std::future<bool> future = promise.get_future();

  client_cons_name = "clientname";
  client_cons_password = "verysecretpassword";

  server_cons_name = client_cons_name;
  server_cons_password = client_cons_password;

  InitForTest();

  GeneratedTlsArtifacts artifacts;
  std::string error;
  ASSERT_TRUE(GenerateTlsArtifacts(&artifacts, &error, "bareos-client"))
      << error;

  cipher_server.clear();
  cipher_client.clear();

  ConfigureTlsForPeerVerification(artifacts, artifacts.crl, {});

  auto ls = create_listening_socket();
  ASSERT_NE(ls, std::nullopt);

  Dmsg0(10, "starting listen thread...\n");
  std::thread server_thread(start_bareos_server, &promise, server_cons_name,
                            server_cons_password, HOST, std::ref(*ls));

  Dmsg0(10, "connecting to server\n");
  EXPECT_FALSE(connect_to_server(client_cons_name, client_cons_password, HOST,
                                 ls->port));

  server_thread.join();
  EXPECT_FALSE(future.get());
}

TEST(bsock, auth_works_with_utf8_tls_common_name)
{
  constexpr std::u8string_view client_common_name_utf8{u8"Bäreos Client"};
  std::promise<bool> promise;
  std::future<bool> future = promise.get_future();

  client_cons_name = "clientname";
  client_cons_password = "verysecretpassword";

  server_cons_name = client_cons_name;
  server_cons_password = client_cons_password;

  InitForTest();

  GeneratedTlsArtifacts artifacts;
  std::string error;

  std::string client_common_name{
      reinterpret_cast<const char*>(client_common_name_utf8.data()),
      client_common_name_utf8.size()};

  ASSERT_TRUE(GenerateTlsArtifacts(&artifacts, &error, client_common_name))
      << error;

  ConfigureTlsForPeerVerification(artifacts, {}, {client_common_name});

  auto ls = create_listening_socket();
  ASSERT_NE(ls, std::nullopt);

  std::thread server_thread(start_bareos_server, &promise, server_cons_name,
                            server_cons_password, HOST, std::ref(*ls));

  EXPECT_TRUE(connect_to_server(client_cons_name, client_cons_password, HOST,
                                ls->port));

  server_thread.join();
  EXPECT_TRUE(future.get());
}

TEST(bsock, auth_fails_with_missing_tls_common_name)
{
  std::promise<bool> promise;
  std::future<bool> future = promise.get_future();

  client_cons_name = "clientname";
  client_cons_password = "verysecretpassword";

  server_cons_name = client_cons_name;
  server_cons_password = client_cons_password;

  InitForTest();

  GeneratedTlsArtifacts artifacts;
  std::string error;
  ASSERT_TRUE(GenerateTlsArtifacts(&artifacts, &error, "")) << error;

  ConfigureTlsForPeerVerification(artifacts, {}, {"bareos-client"});

  auto ls = create_listening_socket();
  ASSERT_NE(ls, std::nullopt);

  std::thread server_thread(start_bareos_server, &promise, server_cons_name,
                            server_cons_password, HOST, std::ref(*ls));

  EXPECT_FALSE(connect_to_server(client_cons_name, client_cons_password, HOST,
                                 ls->port));

  server_thread.join();
  EXPECT_FALSE(future.get());
}

TEST(bsock, auth_fails_with_embedded_nul_tls_common_name)
{
  using namespace std::string_view_literals;
  constexpr std::string_view client_common_name{"bareos\0client"sv};
  std::promise<bool> promise;
  std::future<bool> future = promise.get_future();

  client_cons_name = "clientname";
  client_cons_password = "verysecretpassword";

  server_cons_name = client_cons_name;
  server_cons_password = client_cons_password;

  InitForTest();

  GeneratedTlsArtifacts artifacts;
  std::string error;
  ASSERT_TRUE(GenerateTlsArtifacts(&artifacts, &error, client_common_name))
      << error;

  ConfigureTlsForPeerVerification(artifacts, {}, {"bareos"});

  auto ls = create_listening_socket();
  ASSERT_NE(ls, std::nullopt);

  std::thread server_thread(start_bareos_server, &promise, server_cons_name,
                            server_cons_password, HOST, std::ref(*ls));

  EXPECT_FALSE(connect_to_server(client_cons_name, client_cons_password, HOST,
                                 ls->port));

  server_thread.join();
  EXPECT_FALSE(future.get());
}

class BareosSocketTCPMock : public BareosSocketTCP {
 public:
  BareosSocketTCPMock(std::string& t) : test_variable_(t) {}

  virtual ~BareosSocketTCPMock() { test_variable_ = "Destructor Called"; }
  std::string& test_variable_;
};

TEST(bsock, create_bareos_socket_unique_ptr)
{
  std::string test_variable;
  {
    std::unique_ptr<BareosSocketTCPMock, std::function<void(BareosSocket*)>> p;
    {
      std::unique_ptr<BareosSocketTCPMock, std::function<void(BareosSocket*)>>
          p1(new BareosSocketTCPMock(test_variable),
             [](BareosSocket* ptr) { delete ptr; });
      EXPECT_NE(p1.get(), nullptr);
      p = std::move(p1);
      EXPECT_EQ(p1.get(), nullptr);
      EXPECT_TRUE(test_variable.empty());
    }
    EXPECT_NE(p.get(), nullptr);
  }
  EXPECT_STREQ(test_variable.c_str(), "Destructor Called");
}

TEST(BNet, FormatAndSendResponseMessage)
{
  std::unique_ptr<TestSockets> test_sockets(
      create_connected_server_and_client_bareos_socket());
  EXPECT_NE(test_sockets.get(), nullptr)
      << "Could not create Bareos test sockets.";
  if (!test_sockets) { return; }

  std::string m("Test123");

  SendResponseMessage(test_sockets->client.get(), kMessageIdOk, m.c_str());

  uint32_t id = kMessageIdUnknown;
  BStringList args;
  bool ok = test_sockets->server->ReceiveAndEvaluateResponseMessage(id, args);

  EXPECT_TRUE(ok) << "ReceiveAndEvaluateResponseMessage errored.";
  EXPECT_EQ(id, kMessageIdOk) << "Wrong MessageID received.";

  std::string test("1000 Test123");
  EXPECT_STREQ(args.JoinReadable().c_str(), test.c_str());
}
