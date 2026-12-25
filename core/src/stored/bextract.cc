/*
   BAREOS® - Backup Archiving REcovery Open Sourced

   Copyright (C) 2000-2011 Free Software Foundation Europe e.V.
   Copyright (C) 2011-2012 Planets Communications B.V.
   Copyright (C) 2013-2026 Bareos GmbH & Co. KG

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
// Kern E. Sibbald, MM
/**
 * @file
 * Dumb program to extract files from a Bareos backup.
 */

#if !defined(HAVE_MSVC)
#  include <unistd.h>
#endif
#include "include/bareos.h"
#include "include/exit_codes.h"
#include "include/filetypes.h"
#include "include/streams.h"
#include "stored/stored.h"
#include "stored/stored_globals.h"
#include "lib/crypto.h"
#include "lib/crypto_cache.h"
#include "stored/acquire.h"
#include "stored/butil.h"
#include "stored/device_control_record.h"
#include "stored/stored_jcr_impl.h"
#include "stored/mount.h"
#include "stored/read_record.h"
#include "findlib/find.h"
#include "findlib/attribs.h"
#include "findlib/create_file.h"
#include "findlib/match.h"
#include "findlib/get_priv.h"
#include "lib/address_conf.h"
#include "lib/attribs.h"
#include "lib/berrno.h"
#include "lib/cli.h"
#include "lib/edit.h"
#include "lib/bsignal.h"
#include "lib/parse_bsr.h"
#include "lib/parse_conf.h"
#include "include/jcr.h"
#include "lib/compression.h"
#include "lib/serial.h"

namespace storagedaemon {
extern bool ParseSdConfig(const char* configfile, int exit_code);
}

using namespace storagedaemon;

static void DoExtract(char* devname,
                      std::string VolumeName,
                      BootStrapRecord* bsr,
                      DirectorResource* director);
static bool RecordCb(DeviceControlRecord* dcr, DeviceRecord* rec);
static bool StoreData(BareosFilePacket* bfd, char* data, const int32_t length);

static Device* dev = nullptr;
static DeviceControlRecord* g_dcr;
static BareosFilePacket g_bfd;
static JobControlRecord* g_jcr;
static FindFilesPacket* ff;
static bool extract = false;
static int non_support_data = 0;
static long total = 0;
static Attributes* attr;
static char* where;
static uint32_t num_files = 0;
static int prog_name_msg = 0;
static int win32_data_msg = 0;

static AclData acl_data;
static XattrData xattr_data;
static alist<DelayedDataStream*>* delayed_streams = nullptr;

static char* wbuf;            /* write buffer address */
static uint32_t wsize;        /* write size */
static uint64_t fileAddr = 0; /* file write address */
static uint32_t num_decryption_errors = 0;

static constexpr bool IsEncryptedStream(int32_t stream)
{
  switch (stream) {
    case STREAM_ENCRYPTED_FILE_DATA:
    case STREAM_ENCRYPTED_WIN32_DATA:
    case STREAM_ENCRYPTED_FILE_GZIP_DATA:
    case STREAM_ENCRYPTED_WIN32_GZIP_DATA:
    case STREAM_ENCRYPTED_FILE_COMPRESSED_DATA:
    case STREAM_ENCRYPTED_WIN32_COMPRESSED_DATA:
      return true;
    default:
      return false;
  }
}

static_assert(IsEncryptedStream(STREAM_ENCRYPTED_FILE_DATA));
static_assert(IsEncryptedStream(STREAM_ENCRYPTED_FILE_COMPRESSED_DATA));
static_assert(!IsEncryptedStream(STREAM_FILE_DATA));
static_assert(!IsEncryptedStream(STREAM_SPARSE_DATA));

// Key pairs that can decrypt data of clients using "Pki Encryption"
class DecryptionKeys {
 public:
  DecryptionKeys() = default;
  DecryptionKeys(const DecryptionKeys&) = delete;
  DecryptionKeys& operator=(const DecryptionKeys&) = delete;
  ~DecryptionKeys()
  {
    for (auto* keypair : keypairs_) { CryptoKeypairFree(keypair); }
  }

  // The PEM file must contain both the certificate and the private key.
  bool Load(const char* file)
  {
    X509_KEYPAIR* keypair = crypto_keypair_new();
    if (!keypair) { return false; }
    keypairs_.append(keypair);
    return CryptoKeypairLoadCert(keypair, file)
           && CryptoKeypairLoadKey(keypair, file, nullptr, nullptr);
  }

  bool empty() const { return keypairs_.empty(); }
  alist<X509_KEYPAIR*>* get() { return &keypairs_; }

 private:
  alist<X509_KEYPAIR*> keypairs_{10, not_owned_by_alist};
};

static DecryptionKeys* decryption_keys = nullptr;

/* Decrypts the data of one file.
 *
 * The client puts the length in front of each block of (compressed) data and
 * encrypts the result as one continuous stream. The records on the volume are
 * therefore not aligned with these blocks. */
class FileDecryptor {
 public:
  // Start a new file with the content of its encrypted session data record.
  crypto_error_t Start(const DeviceRecord* rec)
  {
    Reset();
    CRYPTO_SESSION* session = nullptr;
    crypto_error_t error
        = CryptoSessionDecode(reinterpret_cast<const uint8_t*>(rec->data),
                              rec->data_len, decryption_keys->get(), &session);
    session_.reset(session);
    return error;
  }

  // Decrypt a data record and write all blocks that are complete.
  bool Process(const DeviceRecord* rec)
  {
    if (!cipher_) {
      if (!session_) { return false; }
      cipher_.reset(
          crypto_cipher_new(session_.get(), false, &cipher_blocksize_));
      if (!cipher_) { return false; }
      stream_ = rec->maskedStream;
    }

    uint32_t decrypted = 0;
    if (!CryptoCipherUpdate(
            cipher_.get(), reinterpret_cast<const uint8_t*>(rec->data),
            rec->data_len, Reserve(rec->data_len), &decrypted)) {
      return false;
    }
    used_ += decrypted;
    return WriteCompleteBlocks();
  }

  // Write what is left. Fails if the data of the file is not complete.
  bool Finish()
  {
    // There is no data after the session data if the file is empty.
    bool ok = !session_ || cipher_ || attr->statp.st_size == 0;
    if (cipher_) {
      uint32_t decrypted = 0;
      ok = CryptoCipherFinalize(cipher_.get(), Reserve(0), &decrypted);
      if (ok) {
        used_ += decrypted;
        ok = WriteCompleteBlocks() && used_ == 0;
      }
    }
    Reset();
    return ok;
  }

  void Reset()
  {
    cipher_.reset();
    session_.reset();
    used_ = 0;
  }

 private:
  static constexpr std::size_t kLengthSize = sizeof(uint32_t);
  /* Far more than a client sends at once. A bigger length means that the data
   * is damaged, do not try to collect that much of it. */
  static constexpr uint32_t kMaxBlockLength = 64 * 1024 * 1024;

  struct SessionDeleter {
    void operator()(CRYPTO_SESSION* session) { CryptoSessionFree(session); }
  };
  struct CipherDeleter {
    void operator()(CIPHER_CONTEXT* cipher) { CryptoCipherFree(cipher); }
  };

  // Make room for the output of the cipher, returns where to put it.
  uint8_t* Reserve(std::size_t length)
  {
    std::size_t needed = used_ + length + cipher_blocksize_;
    if (buffer_.size() < needed) { buffer_.resize(needed); }
    return reinterpret_cast<uint8_t*>(buffer_.data() + used_);
  }

  bool WriteCompleteBlocks()
  {
    std::size_t pos = 0;
    while (used_ - pos >= kLengthSize) {
      uint32_t block_length;
      unser_declare;
      UnserBegin(buffer_.data() + pos, kLengthSize);
      unser_uint32(block_length);
      if (block_length > kMaxBlockLength) { return false; }
      if (used_ - pos - kLengthSize < block_length) { break; }

      if (!WriteBlock(buffer_.data() + pos + kLengthSize, block_length)) {
        return false;
      }
      pos += kLengthSize + block_length;
    }
    memmove(buffer_.data(), buffer_.data() + pos, used_ - pos);
    used_ -= pos;
    return true;
  }

  bool WriteBlock(char* data, uint32_t length)
  {
    switch (stream_) {
      case STREAM_ENCRYPTED_FILE_DATA:
      case STREAM_ENCRYPTED_WIN32_DATA:
        break;
      default:
        if (!DecompressData(g_jcr, attr->ofname, stream_, &data, &length,
                            false)) {
          return false;
        }
        break;
    }
    if (!StoreData(&g_bfd, data, length)) { return false; }
    total += length;
    fileAddr += length;
    return true;
  }

  std::unique_ptr<CRYPTO_SESSION, SessionDeleter> session_;
  std::unique_ptr<CIPHER_CONTEXT, CipherDeleter> cipher_;
  uint32_t cipher_blocksize_ = 0;
  int32_t stream_ = 0;
  std::vector<char> buffer_; /* decrypted, but not yet written */
  std::size_t used_ = 0;     /* used bytes of buffer_ */
};

static FileDecryptor* decryptor = nullptr;

static void DecryptionError(const char* reason)
{
  num_decryption_errors++;
  num_files--; /* was counted as restored when it was created */
  Emsg2(M_ERROR, 0, T_("Could not decrypt %s: %s\n"), attr->ofname, reason);
}


int main(int argc, char* argv[])
{
  INIT_LANGUAGES("");
  InitStackDump();

  working_directory = "/tmp";
  MyNameIs(argc, argv, "bextract");
  InitDaemonMsg(nullptr); /* setup message handler */

  OSDependentInit();

  (void)WSA_Init(); /* Initialize Windows sockets */

  ff = init_find_files();
  binit(&g_bfd);

  CLI::App bextract_app;
  InitCLIApp(bextract_app, "The Bareos Extraction tool.", 2000);

  BootStrapRecord* bsr = nullptr;
  bextract_app
      .add_option(
          "-b,--parse-bootstrap",
          [&bsr](std::vector<std::string> vals) {
            bsr = libbareos::parse_bsr(nullptr, vals.front().data());
            return true;
          },
          "Specify a bootstrap file.")
      ->check(CLI::ExistingFile)
      ->type_name("<file>");

  bextract_app
      .add_option(
          "-c,--config",
          [](std::vector<std::string> val) {
            if (configfile != nullptr) { free(configfile); }
            configfile = strdup(val.front().c_str());
            return true;
          },
          "Use <path> as configuration file or directory.")
      ->check(CLI::ExistingPath)
      ->type_name("<path>");

  std::string DirectorName{};
  bextract_app
      .add_option("-D,--director", DirectorName,
                  "Specify a director name specified in the storage.\n"
                  "Configuration file for the Key Encryption Key selection.")
      ->type_name("<director>");

  AddDebugOptions(bextract_app);

  FILE* fd;
  char line[1000];
  bextract_app
      .add_option(
          "-e,--exclude",
          [&line, &fd](std::vector<std::string> val) {
            if ((fd = fopen(val.front().c_str(), "rb")) == nullptr) {
              BErrNo be;
              Pmsg2(0, T_("Could not open exclude file: %s, ERR=%s\n"),
                    val.front().c_str(), be.bstrerror());
              exit(BEXIT_FAILURE);
            }
            while (fgets(line, sizeof(line), fd) != nullptr) {
              StripTrailingJunk(line);
              Dmsg1(900, "add_exclude %s\n", line);
              AddFnameToExcludeList(ff, line);
            }
            fclose(fd);
            return true;
          },
          "Exclude list.")
      ->type_name("<file>");

  bool got_inc = false;

  bextract_app
      .add_option(
          "-i,--include-list",
          [&line, &fd, &got_inc](std::vector<std::string> val) {
            if ((fd = fopen(val.front().c_str(), "rb")) == nullptr) {
              BErrNo be;
              Pmsg2(0, T_("Could not open include file: %s, ERR=%s\n"),
                    val.front().c_str(), be.bstrerror());
              exit(BEXIT_FAILURE);
            }
            while (fgets(line, sizeof(line), fd) != nullptr) {
              StripTrailingJunk(line);
              Dmsg1(900, "add_include %s\n", line);
              AddFnameToIncludeList(ff, 0, line);
            }
            fclose(fd);
            got_inc = true;
            return true;
          },
          "Include list.")
      ->type_name("<file>");

  bextract_app.add_flag("-p,--ignore-errors", forge_on,
                        "Proceed inspite of IO errors.");

  AddVerboseOption(bextract_app);

  std::vector<std::string> decryption_key_files;
  bextract_app
      .add_option("-k,--decryption-key", decryption_key_files,
                  "PEM file with the certificate and the private key of the "
                  "client or of a master key. Required to extract files that "
                  "were encrypted by the client. Can be given multiple times.")
      ->check(CLI::ExistingFile)
      ->type_name("<file>")
      ->allow_extra_args(false);

  std::string VolumeNames;
  bextract_app
      .add_option("-V,--volumes", VolumeNames, "Volume names (separated by |).")
      ->type_name("<vol1|vol2|...>");

  std::string archive_device_name;
  bextract_app
      .add_option("bareos-archive-device-name", archive_device_name,
                  "Specify the input device name (either as name of a Bareos "
                  "Storage Daemon Device resource or identical to the Archive "
                  "Device in a Bareos Storage Daemon Device resource).")
      ->type_name(" ");

  std::string directory_to_store_files;
  bextract_app
      .add_option("target-directory", directory_to_store_files,
                  "Specify directory where to store files.")
      ->type_name(" ");

  ParseBareosApp(bextract_app, argc, argv);

  if (InitCrypto() != 0) {
    Emsg0(M_ERROR_TERM, 0, T_("Cryptography library initialization failed.\n"));
  }

  // Must be freed before OpenSSL cleans up at exit, so do not make it static.
  DecryptionKeys keys;
  decryption_keys = &keys;
  for (const auto& file : decryption_key_files) {
    if (!keys.Load(file.c_str())) {
      Emsg1(M_ERROR_TERM, 0,
            T_("Could not load certificate and private key from %s\n"),
            file.c_str());
    }
  }

  my_config = InitSdConfig(configfile, M_CONFIG_ERROR);
  ParseSdConfig(configfile, M_CONFIG_ERROR);

  if (archive_device_name.empty()) {
    printf(T_("Missing device. %sNothing done.\n"),
           AvailableDevicesListing().c_str());
    return BEXIT_CLI_PARSING_ERROR;
  }

  static DirectorResource* director = nullptr;
  if (!DirectorName.empty()) {
    foreach_res (director, R_DIRECTOR) {
      if (bstrcmp(director->resource_name_, DirectorName.c_str())) { break; }
    }
    if (!director) {
      Emsg2(
          M_ERROR_TERM, 0,
          T_("No Director resource named %s defined in %s. Cannot continue.\n"),
          DirectorName.c_str(), configfile);
    }
  }

  LoadSdPlugins(me->plugin_directory, me->plugin_names);


  ReadCryptoCache(me->working_directory, "bareos-sd",
                  GetFirstPortHostOrder(me->SDaddrs));

  if (!got_inc) {                      /* If no include file, */
    AddFnameToIncludeList(ff, 0, "/"); /*   include everything */
  }

  where = directory_to_store_files.data();
  DoExtract(archive_device_name.data(), VolumeNames, bsr, director);

  if (bsr) { libbareos::FreeBsr(bsr); }
  if (prog_name_msg) {
    Pmsg1(000,
          T_("%d Program Name and/or Program Data Stream records ignored.\n"),
          prog_name_msg);
  }
  if (win32_data_msg) {
    Pmsg1(000,
          T_("%d Win32 data or Win32 gzip data stream records. Ignored.\n"),
          win32_data_msg);
  }
  TermIncludeExcludeFiles(ff);
  TermFindFiles(ff);
  if (num_decryption_errors > 0) {
    Pmsg1(000, T_("%u files could not be decrypted.\n"), num_decryption_errors);
    return BEXIT_FAILURE;
  }
  return BEXIT_SUCCESS;
}

// Cleanup of delayed restore stack with streams for later processing.
static inline void DropDelayedDataStreams()
{
  if (!delayed_streams || delayed_streams->empty()) { return; }

  for (auto* dds : delayed_streams) { free(dds->content); }

  delayed_streams->destroy();
}

// Push a data stream onto the delayed restore stack for later processing.
static inline void PushDelayedDataStream(int stream,
                                         char* content,
                                         uint32_t content_length)
{
  DelayedDataStream* dds;

  if (!delayed_streams) {
    delayed_streams = new alist<DelayedDataStream*>(10, owned_by_alist);
  }

  dds = (DelayedDataStream*)malloc(sizeof(DelayedDataStream));
  dds->stream = stream;
  dds->content = (char*)malloc(content_length);
  memcpy(dds->content, content, content_length);
  dds->content_length = content_length;

  delayed_streams->append(dds);
}

/*
 * Restore any data streams that are restored after the file
 * is fully restored and has its attributes restored. Things
 * like acls and xattr are restored after we set the file
 * attributes otherwise we might clear some security flags
 * by setting the attributes.
 */
static inline void PopDelayedDataStreams()
{
  // See if there is anything todo.
  if (!delayed_streams || delayed_streams->empty()) { return; }

  /* Only process known delayed data streams here.
   * If you start using more delayed data streams
   * be sure to add them in this loop and add the
   * proper calls here.
   *
   * Currently we support delayed data stream
   * processing for the following type of streams:
   * - *_ACL_*
   * - *_XATTR_* */
  for (auto* dds : delayed_streams) {
    switch (dds->stream) {
      case STREAM_UNIX_ACCESS_ACL:
      case STREAM_UNIX_DEFAULT_ACL:
      case STREAM_ACL_AIX_TEXT:
      case STREAM_ACL_DARWIN_ACCESS_ACL:
      case STREAM_ACL_FREEBSD_DEFAULT_ACL:
      case STREAM_ACL_FREEBSD_ACCESS_ACL:
      case STREAM_ACL_HPUX_ACL_ENTRY:
      case STREAM_ACL_IRIX_DEFAULT_ACL:
      case STREAM_ACL_IRIX_ACCESS_ACL:
      case STREAM_ACL_LINUX_DEFAULT_ACL:
      case STREAM_ACL_LINUX_ACCESS_ACL:
      case STREAM_ACL_TRU64_DEFAULT_ACL:
      case STREAM_ACL_TRU64_DEFAULT_DIR_ACL:
      case STREAM_ACL_TRU64_ACCESS_ACL:
      case STREAM_ACL_SOLARIS_ACLENT:
      case STREAM_ACL_SOLARIS_ACE:
      case STREAM_ACL_AFS_TEXT:
      case STREAM_ACL_AIX_AIXC:
      case STREAM_ACL_AIX_NFS4:
      case STREAM_ACL_FREEBSD_NFS4_ACL:
      case STREAM_ACL_HURD_DEFAULT_ACL:
      case STREAM_ACL_HURD_ACCESS_ACL:
        parse_acl_streams(g_jcr, &acl_data, dds->stream, dds->content,
                          dds->content_length);
        free(dds->content);
        break;
      case STREAM_XATTR_HURD:
      case STREAM_XATTR_IRIX:
      case STREAM_XATTR_TRU64:
      case STREAM_XATTR_AIX:
      case STREAM_XATTR_OPENBSD:
      case STREAM_XATTR_SOLARIS_SYS:
      case STREAM_XATTR_DARWIN:
      case STREAM_XATTR_FREEBSD:
      case STREAM_XATTR_LINUX:
      case STREAM_XATTR_NETBSD:
        ParseXattrStreams(g_jcr, &xattr_data, dds->stream, dds->content,
                          dds->content_length);
        free(dds->content);
        break;
      default:
        Jmsg(g_jcr, M_WARNING, 0,
             T_("Unknown stream=%d ignored. This shouldn't happen!\n"),
             dds->stream);
        break;
    }
  }

  // We processed the stack so we can destroy it.
  delayed_streams->destroy();

  // (Re)Initialize the stack for a new use.
  delayed_streams->init(10, owned_by_alist);

  return;
}

static void ClosePreviousStream(void)
{
  if (!decryptor->Finish()) {
    DecryptionError(T_("Data is damaged or incomplete"));
  }
  PopDelayedDataStreams();
  SetAttributes(g_jcr, attr, &g_bfd);
}

static void DoExtract(char* devname,
                      std::string VolumeName,
                      BootStrapRecord* bsr,
                      DirectorResource* director)
{
  struct stat statp;
  /* uint32_t decompress_buf_size; */

  EnableBackupPrivileges(nullptr, 1);

  g_dcr = new DeviceControlRecord;
  g_jcr = SetupJcr("bextract", devname, bsr, director, g_dcr, VolumeName,
                   true); /* read device */
  if (!g_jcr) { exit(BEXIT_FAILURE); }
  dev = g_jcr->sd_impl->read_dcr->dev;
  if (!dev) { exit(BEXIT_FAILURE); }
  g_dcr = g_jcr->sd_impl->read_dcr;

  // Let SD plugins setup the record translation
  if (GeneratePluginEvent(g_jcr, bSdEventSetupRecordTranslation, g_dcr)
      != bRC_OK) {
    Jmsg(g_jcr, M_FATAL, 0,
         T_("bSdEventSetupRecordTranslation call failed!\n"));
  }

  // Make sure where directory exists and that it is a directory
  if (stat(where, &statp) < 0) {
    BErrNo be;
    Emsg2(M_ERROR_TERM, 0, T_("Cannot stat %s. It must exist. ERR=%s\n"), where,
          be.bstrerror());
  }
  if (!S_ISDIR(statp.st_mode)) {
    Emsg1(M_ERROR_TERM, 0, T_("%s must be a directory.\n"), where);
  }

  free(g_jcr->where);
  g_jcr->where = strdup(where);
  attr = new_attr(g_jcr);

  g_jcr->buf_size = DEFAULT_NETWORK_BUFFER_SIZE;

  uint32_t decompress_buf_size;

  SetupDecompressionBuffers(g_jcr, &decompress_buf_size);
  if (decompress_buf_size > 0) {
    // See if we need to create a new compression buffer or make sure the
    // existing is big enough.
    if (!g_jcr->compress.inflate_buffer) {
      g_jcr->compress.inflate_buffer = GetMemory(decompress_buf_size);
      g_jcr->compress.inflate_buffer_size = decompress_buf_size;
    } else {
      if (decompress_buf_size > g_jcr->compress.inflate_buffer_size) {
        g_jcr->compress.inflate_buffer = ReallocPoolMemory(
            g_jcr->compress.inflate_buffer, decompress_buf_size);
        g_jcr->compress.inflate_buffer_size = decompress_buf_size;
      }
    }
  }

  FileDecryptor file_decryptor;
  decryptor = &file_decryptor;

  acl_data.last_fname = GetPoolMemory(PM_FNAME);
  xattr_data.last_fname = GetPoolMemory(PM_FNAME);

  ReadRecords(g_dcr, RecordCb, MountNextReadVolume);

  /* If output file is still open, it was the last one in the
   * archive since we just hit an end of file, so close the file. */
  if (IsBopen(&g_bfd)) { ClosePreviousStream(); }
  FreeAttr(attr);

  FreePoolMemory(acl_data.last_fname);
  FreePoolMemory(xattr_data.last_fname);

  if (delayed_streams) {
    DropDelayedDataStreams();
    delete delayed_streams;
  }


  CleanDevice(g_jcr->sd_impl->dcr);

  delete dev;

  FreeDeviceControlRecord(g_dcr);

  CleanupCompression(g_jcr);
  FreePlugins(g_jcr);
  FreeJcr(g_jcr);
  UnloadSdPlugins();


  printf(T_("%u files restored.\n"), num_files);

  return;
}

static bool StoreData(BareosFilePacket* bfd, char* data, const int32_t length)
{
  if (is_win32_stream(attr->data_stream) && !have_win32_api()) {
    SetPortableBackup(bfd);
    if (!processWin32BackupAPIBlock(bfd, data, length)) {
      BErrNo be;
      Emsg2(M_ERROR_TERM, 0, T_("Write error on %s: %s\n"), attr->ofname,
            be.bstrerror());
      return false;
    }
  } else if (bwrite(bfd, data, length) != (ssize_t)length) {
    BErrNo be;
    Emsg2(M_ERROR_TERM, 0, T_("Write error on %s: %s\n"), attr->ofname,
          be.bstrerror());
    return false;
  }

  return true;
}

// Called here for each record from ReadRecords()
static bool RecordCb(DeviceControlRecord* dcr, DeviceRecord* rec)
{
  int status;
  JobControlRecord* jcr = dcr->jcr;

  if (rec->FileIndex < 0) { return true; /* we don't want labels */ }

  /* File Attributes stream */

  switch (rec->maskedStream) {
    case STREAM_UNIX_ATTRIBUTES:
    case STREAM_UNIX_ATTRIBUTES_EX:

      /* If extracting, it was from previous stream, so
       * close the output file.
       */
      if (extract) {
        if (!IsBopen(&g_bfd)) {
          Emsg0(M_ERROR, 0,
                T_("Logic error output file should be open but is not.\n"));
        }
        ClosePreviousStream();
        extract = false;
      }

      if (!UnpackAttributesRecord(jcr, rec->Stream, rec->data, rec->data_len,
                                  attr)) {
        Emsg0(M_ERROR_TERM, 0, T_("Cannot continue.\n"));
      }

      if (FileIsIncluded(ff, attr->fname) && !FileIsExcluded(ff, attr->fname)) {
        attr->data_stream = DecodeStat(attr->attr, &attr->statp,
                                       sizeof(attr->statp), &attr->LinkFI);
        if (!IsRestoreStreamSupported(attr->data_stream)) {
          if (!non_support_data++) {
            Jmsg(jcr, M_ERROR, 0,
                 T_("%s stream not supported on this Client.\n"),
                 stream_to_ascii(attr->data_stream));
          }
          extract = false;
          return true;
        }

        BuildAttrOutputFnames(jcr, attr);

        if (attr->type
            == FT_DELETED) { /* TODO: choose the right fname/ofname */
          Jmsg(jcr, M_INFO, 0, T_("%s was deleted.\n"), attr->fname);
          extract = false;
          return true;
        }

        extract = false;
        status = CreateFile(jcr, attr, &g_bfd, REPLACE_ALWAYS);
        switch (status) {
          case CF_ERROR:
          case CF_SKIP:
            break;
          case CF_EXTRACT:
            extract = true;
            PrintLsOutput(jcr, attr);
            num_files++;
            fileAddr = 0;
            break;
          case CF_CREATED:
            ClosePreviousStream();
            PrintLsOutput(jcr, attr);
            num_files++;
            fileAddr = 0;
            break;
        }
      }
      break;

    case STREAM_RESTORE_OBJECT:
      /* nothing to do */
      break;

    /* Data stream and extracting */
    case STREAM_FILE_DATA:
    case STREAM_SPARSE_DATA:
    case STREAM_WIN32_DATA:

      if (extract) {
        if (rec->maskedStream == STREAM_SPARSE_DATA) {
          ser_declare;
          uint64_t faddr;
          wbuf = rec->data + OFFSET_FADDR_SIZE;
          wsize = rec->data_len - OFFSET_FADDR_SIZE;
          SerBegin(rec->data, OFFSET_FADDR_SIZE);
          unser_uint64(faddr);
          if (fileAddr != faddr) {
            fileAddr = faddr;
            if (blseek(&g_bfd, (boffset_t)fileAddr, SEEK_SET) < 0) {
              BErrNo be;
              Emsg2(M_ERROR_TERM, 0, T_("Seek error on %s: %s\n"), attr->ofname,
                    be.bstrerror());
            }
          }
        } else {
          wbuf = rec->data;
          wsize = rec->data_len;
        }
        total += wsize;
        Dmsg2(8, "Write %u bytes, total=%ld\n", wsize, total);
        StoreData(&g_bfd, wbuf, wsize);
        fileAddr += wsize;
      }
      break;

    /* GZIP data stream and Compressed data stream */
    case STREAM_GZIP_DATA:
    case STREAM_SPARSE_GZIP_DATA:
    case STREAM_COMPRESSED_DATA:
    case STREAM_SPARSE_COMPRESSED_DATA:
    case STREAM_WIN32_COMPRESSED_DATA:
      if (extract) {
        if (rec->maskedStream == STREAM_SPARSE_GZIP_DATA
            || rec->maskedStream == STREAM_SPARSE_COMPRESSED_DATA) {
          ser_declare;
          uint64_t faddr;
          char ec1[50];

          wbuf = rec->data + OFFSET_FADDR_SIZE;
          wsize = rec->data_len - OFFSET_FADDR_SIZE;

          SerBegin(rec->data, OFFSET_FADDR_SIZE);
          unser_uint64(faddr);
          SerEnd(rec->data, OFFSET_FADDR_SIZE);

          if (fileAddr != faddr) {
            fileAddr = faddr;
            if (blseek(&g_bfd, (boffset_t)fileAddr, SEEK_SET) < 0) {
              BErrNo be;

              Emsg3(M_ERROR, 0, T_("Seek to %s error on %s: ERR=%s\n"),
                    edit_uint64(fileAddr, ec1), attr->ofname, be.bstrerror());
              extract = false;
              return true;
            }
          }
        } else {
          wbuf = rec->data;
          wsize = rec->data_len;
        }

        if (DecompressData(jcr, attr->ofname, rec->maskedStream, &wbuf, &wsize,
                           false)) {
          Dmsg2(100,
                "Write uncompressed %" PRIu32
                " bytes, total before write=%ld\n",
                wsize, total);
          StoreData(&g_bfd, wbuf, wsize);
          total += wsize;
          fileAddr += wsize;
          Dmsg2(100, "Compress len=%" PRIu32 " uncompressed=%" PRIu32 "\n",
                rec->data_len, wsize);
        } else {
          extract = false;
          return false;
        }
      }
      break;

    case STREAM_MD5_DIGEST:
    case STREAM_SHA1_DIGEST:
    case STREAM_SHA256_DIGEST:
    case STREAM_SHA512_DIGEST:
    case STREAM_XXH128_DIGEST:
      break;

    case STREAM_SIGNED_DIGEST:
      break;

    case STREAM_ENCRYPTED_SESSION_DATA:
      /* The client also sends session data if it does not encrypt the data of
       * the file, which is the case for data with offsets. */
      if (extract && IsEncryptedStream(attr->data_stream)) {
        const char* reason = nullptr;
        if (decryption_keys->empty()) {
          reason = T_("No decryption key given");
        } else if (crypto_error_t error = decryptor->Start(rec);
                   error != CRYPTO_ERROR_NONE) {
          reason = crypto_strerror(error);
        }
        if (reason) {
          DecryptionError(reason);
          // Do not leave an empty file that looks like a restored one.
          bclose(&g_bfd);
          SecureErase(jcr, attr->ofname);
          extract = false;
        }
      }
      break;

    case STREAM_ENCRYPTED_FILE_DATA:
    case STREAM_ENCRYPTED_WIN32_DATA:
    case STREAM_ENCRYPTED_FILE_GZIP_DATA:
    case STREAM_ENCRYPTED_WIN32_GZIP_DATA:
    case STREAM_ENCRYPTED_FILE_COMPRESSED_DATA:
    case STREAM_ENCRYPTED_WIN32_COMPRESSED_DATA:
      if (extract && !decryptor->Process(rec)) {
        DecryptionError(T_("Data is damaged"));
        decryptor->Reset();
        ClosePreviousStream();
        extract = false;
      }
      break;

    case STREAM_PROGRAM_NAMES:
    case STREAM_PROGRAM_DATA:
      if (!prog_name_msg) {
        Pmsg0(000, T_("Got Program Name or Data Stream. Ignored.\n"));
        prog_name_msg++;
      }
      break;

    case STREAM_UNIX_ACCESS_ACL:  /* Deprecated Standard ACL attributes on UNIX
                                   */
    case STREAM_UNIX_DEFAULT_ACL: /* Deprecated Default ACL attributes on UNIX
                                   */
    case STREAM_ACL_AIX_TEXT:
    case STREAM_ACL_DARWIN_ACCESS_ACL:
    case STREAM_ACL_FREEBSD_DEFAULT_ACL:
    case STREAM_ACL_FREEBSD_ACCESS_ACL:
    case STREAM_ACL_HPUX_ACL_ENTRY:
    case STREAM_ACL_IRIX_DEFAULT_ACL:
    case STREAM_ACL_IRIX_ACCESS_ACL:
    case STREAM_ACL_LINUX_DEFAULT_ACL:
    case STREAM_ACL_LINUX_ACCESS_ACL:
    case STREAM_ACL_TRU64_DEFAULT_ACL:
    case STREAM_ACL_TRU64_DEFAULT_DIR_ACL:
    case STREAM_ACL_TRU64_ACCESS_ACL:
    case STREAM_ACL_SOLARIS_ACLENT:
    case STREAM_ACL_SOLARIS_ACE:
    case STREAM_ACL_AFS_TEXT:
    case STREAM_ACL_AIX_AIXC:
    case STREAM_ACL_AIX_NFS4:
    case STREAM_ACL_FREEBSD_NFS4_ACL:
    case STREAM_ACL_HURD_DEFAULT_ACL:
    case STREAM_ACL_HURD_ACCESS_ACL:
      if (extract) {
        PmStrcpy(acl_data.last_fname, attr->ofname);
        PushDelayedDataStream(rec->maskedStream, rec->data, rec->data_len);
      }
      break;

    case STREAM_XATTR_HURD:
    case STREAM_XATTR_IRIX:
    case STREAM_XATTR_TRU64:
    case STREAM_XATTR_AIX:
    case STREAM_XATTR_OPENBSD:
    case STREAM_XATTR_SOLARIS_SYS:
    case STREAM_XATTR_SOLARIS:
    case STREAM_XATTR_DARWIN:
    case STREAM_XATTR_FREEBSD:
    case STREAM_XATTR_LINUX:
    case STREAM_XATTR_NETBSD:
      if (extract) {
        PmStrcpy(xattr_data.last_fname, attr->ofname);
        PushDelayedDataStream(rec->maskedStream, rec->data, rec->data_len);
      }
      break;

    case STREAM_NDMP_SEPARATOR:
      break;

    default:
      // If extracting, weird stream (not 1 or 2), close output file anyway
      if (extract) {
        if (!IsBopen(&g_bfd)) {
          Emsg0(M_ERROR, 0,
                T_("Logic error output file should be open but is not.\n"));
        }
        ClosePreviousStream();
        extract = false;
      }
      Jmsg(jcr, M_ERROR, 0,
           T_("Unknown stream=%d ignored. This shouldn't happen!\n"),
           rec->Stream);
      break;

  } /* end switch */
  return true;
}
