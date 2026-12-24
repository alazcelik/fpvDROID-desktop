#include "win_driver.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <set>
#include <sstream>
#include <unordered_map>

#include "log.h"

#ifdef _WIN32

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <initguid.h>
#include <devpkey.h>
#include <setupapi.h>
#include <newdev.h>
#include <cfgmgr32.h>
#include <wincrypt.h>
#include <wintrust.h>
#include <mscat.h>
#include <shellapi.h>
#include <regstr.h>
#include <nlohmann/json.hpp>

namespace kp::desktop::win_driver {

namespace fs = std::filesystem;
using nlohmann::json;

namespace {

constexpr const wchar_t *kCertSubjectW = L"CN=fpvDROID WinUSB (auto)";
constexpr const char *kCertSubjectA = "CN=fpvDROID WinUSB (auto)";
constexpr const wchar_t *kKeyContainerW = L"fpvDROID WinUSB Temp Key";
constexpr const wchar_t *kCertFriendlyNameW = L"fpvDROID Auto-WinUSB";
constexpr DWORD kConfigFlagReinstall = 0x00000020;

// INF SIP subject GUID for catalog v1
const GUID kInfSipGuid = {0xDE351A42, 0x8E59, 0x11D0, {0x8C, 0x47, 0x00, 0xC0, 0x4F, 0xC2, 0x95, 0xEE}};

struct ManagedRecord {
  std::string instance_id;
  uint16_t vid = 0;
  uint16_t pid = 0;
  std::string orig_service;
  std::string oem_inf;
};

std::mutex g_mu;
bool g_loaded_session = false;
std::unordered_map<std::string, ManagedRecord> g_records;  // keyed by uppercased instance_id
std::set<std::string> g_oem_infs;                          // lowercased oemNN.inf names

// ---- String helpers ----

std::string to_lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

std::string to_upper(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
  return s;
}

std::wstring to_lower_w(std::wstring s) {
  std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
  return s;
}

std::string wide_to_utf8(const std::wstring &w) {
  if (w.empty()) return {};
  const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
  if (n <= 0) return {};
  std::string out(static_cast<size_t>(n), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
  return out;
}

std::wstring utf8_to_wide(const std::string &s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
  if (n <= 0) return {};
  std::wstring out(static_cast<size_t>(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), n);
  return out;
}

std::string win_err_str(DWORD err) {
  wchar_t *buf = nullptr;
  const DWORD n = FormatMessageW(
      FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
      nullptr, err, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), reinterpret_cast<LPWSTR>(&buf), 0, nullptr);
  std::string msg;
  if (n && buf) {
    msg = wide_to_utf8(std::wstring(buf, n));
    while (!msg.empty() && (msg.back() == '\r' || msg.back() == '\n' || msg.back() == ' ')) msg.pop_back();
    LocalFree(buf);
  }
  char code[32];
  std::snprintf(code, sizeof code, "0x%08lX", static_cast<unsigned long>(err));
  return msg.empty() ? std::string(code) : (msg + " (" + code + ")");
}

bool parse_hex4(const std::string &s, size_t pos, uint16_t &out) {
  if (pos + 4 > s.size()) return false;
  uint16_t v = 0;
  for (size_t i = 0; i < 4; i++) {
    const unsigned char c = static_cast<unsigned char>(s[pos + i]);
    v <<= 4;
    if (c >= '0' && c <= '9') v |= static_cast<uint16_t>(c - '0');
    else if (c >= 'a' && c <= 'f') v |= static_cast<uint16_t>(10 + (c - 'a'));
    else if (c >= 'A' && c <= 'F') v |= static_cast<uint16_t>(10 + (c - 'A'));
    else return false;
  }
  out = v;
  return true;
}

bool extract_vid_pid(const std::string &id, uint16_t &vid, uint16_t &pid) {
  const std::string up = to_upper(id);
  const size_t vp = up.find("VID_");
  if (vp == std::string::npos) return false;
  const size_t pp = up.find("PID_", vp + 4);
  if (pp == std::string::npos) return false;
  return parse_hex4(up, vp + 4, vid) && parse_hex4(up, pp + 4, pid);
}

bool is_oem_inf_name(const std::string &inf) {
  const std::string lo = to_lower(inf);
  if (lo.size() < 8) return false;
  return lo.rfind("oem", 0) == 0 && lo.substr(lo.size() - 4) == ".inf";
}

std::string device_interface_guid(uint16_t vid, uint16_t pid) {
  // Deterministic valid v4-style GUID unique per supported RTL8812BU VID:PID.
  char buf[64];
  std::snprintf(buf, sizeof buf, "{F09D001D-8812-4B00-8000-%04X%04X0001}", vid, pid);
  return buf;
}

std::wstring temp_work_dir() {
  wchar_t tmp[MAX_PATH] = {};
  const DWORD n = GetTempPathW(MAX_PATH, tmp);
  std::wstring base = (n > 0 && n < MAX_PATH) ? std::wstring(tmp, n) : L".\\";
  return (fs::path(base) / L"fpvDROID-winusb").wstring();
}

fs::path session_file_path() {
  std::string base;
  if (const char *env = std::getenv("APPDATA"); env && *env) base = env;
  else if (const char *up = std::getenv("USERPROFILE"); up && *up) base = up;
  else base = ".";
  return fs::path(base) / "fpvDROID" / "winusb_session.json";
}

// ---- RAII handles ----

struct DevInfoGuard {
  HDEVINFO h = INVALID_HANDLE_VALUE;
  ~DevInfoGuard() {
    if (h != INVALID_HANDLE_VALUE) SetupDiDestroyDeviceInfoList(h);
  }
};

struct RegKeyGuard {
  HKEY h = nullptr;
  ~RegKeyGuard() {
    if (h && h != INVALID_HANDLE_VALUE) RegCloseKey(h);
  }
};

struct FileGuard {
  HANDLE h = INVALID_HANDLE_VALUE;
  ~FileGuard() {
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
  }
};

struct CertStoreGuard {
  HCERTSTORE h = nullptr;
  ~CertStoreGuard() {
    if (h) CertCloseStore(h, 0);
  }
};

struct CertContextGuard {
  PCCERT_CONTEXT p = nullptr;
  ~CertContextGuard() {
    if (p) CertFreeCertificateContext(p);
  }
};

struct CryptProvGuard {
  HCRYPTPROV h = 0;
  ~CryptProvGuard() {
    if (h) CryptReleaseContext(h, 0);
  }
};

struct CryptKeyGuard {
  HCRYPTKEY h = 0;
  ~CryptKeyGuard() {
    if (h) CryptDestroyKey(h);
  }
};

struct ModuleGuard {
  HMODULE h = nullptr;
  ~ModuleGuard() {
    if (h) FreeLibrary(h);
  }
};

// ---- Session persistence (crash recovery) ----

void load_session_locked() {
  if (g_loaded_session) return;
  g_loaded_session = true;
  std::ifstream in(session_file_path());
  if (!in) return;
  try {
    json j = json::parse(in);
    if (j.contains("entries") && j["entries"].is_array()) {
      for (const auto &e : j["entries"]) {
        ManagedRecord r;
        r.instance_id = e.value("instance_id", "");
        r.vid = static_cast<uint16_t>(e.value("vid", 0));
        r.pid = static_cast<uint16_t>(e.value("pid", 0));
        r.orig_service = e.value("orig_service", "");
        r.oem_inf = to_lower(e.value("oem_inf", ""));
        if (!r.instance_id.empty() && is_supported_vid_pid(r.vid, r.pid)) {
          g_records[to_upper(r.instance_id)] = r;
        }
        if (is_oem_inf_name(r.oem_inf)) g_oem_infs.insert(r.oem_inf);
      }
    }
    if (j.contains("oem_infs") && j["oem_infs"].is_array()) {
      for (const auto &v : j["oem_infs"]) {
        const std::string inf = to_lower(v.get<std::string>());
        if (is_oem_inf_name(inf)) g_oem_infs.insert(inf);
      }
    }
  } catch (...) {
  }
}

void save_session_locked() {
  const fs::path p = session_file_path();
  std::error_code ec;
  if (g_records.empty() && g_oem_infs.empty()) {
    fs::remove(p, ec);
    return;
  }
  fs::create_directories(p.parent_path(), ec);
  json j;
  j["entries"] = json::array();
  for (const auto &[_, r] : g_records) {
    j["entries"].push_back({
        {"instance_id", r.instance_id},
        {"vid", r.vid},
        {"pid", r.pid},
        {"orig_service", r.orig_service},
        {"oem_inf", r.oem_inf},
    });
  }
  j["oem_infs"] = json::array();
  for (const auto &inf : g_oem_infs) j["oem_infs"].push_back(inf);
  std::ofstream out(p, std::ios::trunc);
  if (out) out << j.dump(2) << "\n";
}

// ---- SetupAPI property readers ----

std::wstring get_dev_instance_id(HDEVINFO hdi, SP_DEVINFO_DATA *did) {
  DWORD req = 0;
  SetupDiGetDeviceInstanceIdW(hdi, did, nullptr, 0, &req);
  if (req == 0) return {};
  std::wstring buf(req, L'\0');
  if (!SetupDiGetDeviceInstanceIdW(hdi, did, buf.data(), req, &req)) return {};
  while (!buf.empty() && buf.back() == L'\0') buf.pop_back();
  return buf;
}

std::wstring get_reg_string_prop(HDEVINFO hdi, SP_DEVINFO_DATA *did, DWORD prop) {
  DWORD type = 0, req = 0;
  SetupDiGetDeviceRegistryPropertyW(hdi, did, prop, &type, nullptr, 0, &req);
  if (req == 0) return {};
  std::wstring buf((req + sizeof(wchar_t) - 1) / sizeof(wchar_t), L'\0');
  if (!SetupDiGetDeviceRegistryPropertyW(hdi, did, prop, &type,
                                         reinterpret_cast<PBYTE>(buf.data()), req, &req)) {
    return {};
  }
  if (type != REG_SZ && type != REG_EXPAND_SZ && type != REG_MULTI_SZ) return {};
  const size_t nul = buf.find(L'\0');
  if (nul != std::wstring::npos) buf.resize(nul);
  return buf;
}

std::wstring get_dev_inf_path(HDEVINFO hdi, SP_DEVINFO_DATA *did) {
  DEVPROPTYPE type = 0;
  DWORD req = 0;
  SetupDiGetDevicePropertyW(hdi, did, &DEVPKEY_Device_DriverInfPath, &type, nullptr, 0, &req, 0);
  if (req == 0) return {};
  std::wstring buf((req + sizeof(wchar_t) - 1) / sizeof(wchar_t), L'\0');
  if (!SetupDiGetDevicePropertyW(hdi, did, &DEVPKEY_Device_DriverInfPath, &type,
                                 reinterpret_cast<PBYTE>(buf.data()), req, &req, 0)) {
    return {};
  }
  if (type != DEVPROP_TYPE_STRING) return {};
  while (!buf.empty() && buf.back() == L'\0') buf.pop_back();
  return buf;
}

bool has_device_interface_guid(HDEVINFO hdi, SP_DEVINFO_DATA *did) {
  RegKeyGuard key;
  key.h = SetupDiOpenDevRegKey(hdi, did, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
  if (!key.h || key.h == INVALID_HANDLE_VALUE) return false;
  DWORD type = 0, cb = 0;
  LONG rc = RegQueryValueExW(key.h, L"DeviceInterfaceGUIDs", nullptr, &type, nullptr, &cb);
  if (rc == ERROR_SUCCESS && cb > sizeof(wchar_t) * 2 && (type == REG_MULTI_SZ || type == REG_SZ)) {
    return true;
  }
  cb = 0;
  rc = RegQueryValueExW(key.h, L"DeviceInterfaceGUID", nullptr, &type, nullptr, &cb);
  return (rc == ERROR_SUCCESS && cb > sizeof(wchar_t) * 2 && type == REG_SZ);
}

bool match_supported_device(HDEVINFO hdi, SP_DEVINFO_DATA *did, uint16_t &vid, uint16_t &pid,
                            std::wstring &instance_id) {
  instance_id = get_dev_instance_id(hdi, did);
  if (!instance_id.empty() && extract_vid_pid(wide_to_utf8(instance_id), vid, pid)) {
    return is_supported_vid_pid(vid, pid);
  }
  DWORD type = 0, req = 0;
  SetupDiGetDeviceRegistryPropertyW(hdi, did, SPDRP_HARDWAREID, &type, nullptr, 0, &req);
  if (req == 0) return false;
  std::wstring buf((req + sizeof(wchar_t) - 1) / sizeof(wchar_t), L'\0');
  if (!SetupDiGetDeviceRegistryPropertyW(hdi, did, SPDRP_HARDWAREID, &type,
                                         reinterpret_cast<PBYTE>(buf.data()), req, &req)) {
    return false;
  }
  const wchar_t *p = buf.c_str();
  while (*p) {
    const std::string hwid = wide_to_utf8(p);
    if (extract_vid_pid(hwid, vid, pid) && is_supported_vid_pid(vid, pid)) return true;
    p += std::wcslen(p) + 1;
  }
  return false;
}

// ---- mssign32.dll dynamic ABI definitions (64-bit Win32) ----

#define FPV_SIGNER_SUBJECT_FILE 1
#define FPV_SIGNER_CERT_STORE 2
#define FPV_SIGNER_CERT_POLICY_CHAIN 2
#define FPV_SIGNER_NO_ATTR 0

typedef struct _FPV_SIGNER_FILE_INFO {
  DWORD cbSize;
  LPCWSTR pwszFileName;
  HANDLE hFile;
} FPV_SIGNER_FILE_INFO;

typedef struct _FPV_SIGNER_BLOB_INFO {
  DWORD cbSize;
  GUID *pGuidSubject;
  DWORD cbBlob;
  BYTE *pbBlob;
  LPCWSTR pwszDisplayName;
} FPV_SIGNER_BLOB_INFO;

typedef struct _FPV_SIGNER_SUBJECT_INFO {
  DWORD cbSize;
  DWORD *pdwIndex;
  DWORD dwSubjectChoice;
  union {
    FPV_SIGNER_FILE_INFO *pSignerFileInfo;
    FPV_SIGNER_BLOB_INFO *pSignerBlobInfo;
  };
} FPV_SIGNER_SUBJECT_INFO;

typedef struct _FPV_SIGNER_CERT_STORE_INFO {
  DWORD cbSize;
  PCCERT_CONTEXT pSigningCert;
  DWORD dwCertPolicy;
  HCERTSTORE hCertStore;
} FPV_SIGNER_CERT_STORE_INFO;

typedef struct _FPV_SIGNER_CERT {
  DWORD cbSize;
  DWORD dwCertChoice;
  union {
    LPCWSTR pwszSpcFile;
    FPV_SIGNER_CERT_STORE_INFO *pCertStoreInfo;
    void *pSpcChainInfo;
  };
  HWND hwnd;
} FPV_SIGNER_CERT;

typedef struct _FPV_CRYPT_ATTRIBUTES_ARRAY {
  DWORD cAttr;
  PCRYPT_ATTRIBUTE rgAttr;
} FPV_CRYPT_ATTRIBUTES_ARRAY;

typedef struct _FPV_SIGNER_SIGNATURE_INFO {
  DWORD cbSize;
  ALG_ID algidHash;
  DWORD dwAttrChoice;
  union {
    void *pAttrAuthcode;
  };
  FPV_CRYPT_ATTRIBUTES_ARRAY *psAuthenticated;
  FPV_CRYPT_ATTRIBUTES_ARRAY *psUnauthenticated;
} FPV_SIGNER_SIGNATURE_INFO;

typedef struct _FPV_SIGNER_CONTEXT {
  DWORD cbSize;
  DWORD cbBlob;
  BYTE *pbBlob;
} FPV_SIGNER_CONTEXT;

using SignerSignExFn = HRESULT(WINAPI *)(DWORD, FPV_SIGNER_SUBJECT_INFO *, FPV_SIGNER_CERT *,
                                         FPV_SIGNER_SIGNATURE_INFO *, void *, LPCWSTR,
                                         PCRYPT_ATTRIBUTE, LPVOID, FPV_SIGNER_CONTEXT **);
using SignerFreeSignerContextFn = HRESULT(WINAPI *)(FPV_SIGNER_CONTEXT *);

// ---- Certificate & catalog helpers ----

void remove_cert_from_store(const wchar_t *store_name) {
  CertStoreGuard store;
  store.h = CertOpenStore(CERT_STORE_PROV_SYSTEM_W, X509_ASN_ENCODING, 0,
                          CERT_SYSTEM_STORE_LOCAL_MACHINE, store_name);
  if (!store.h) return;

  for (;;) {
    PCCERT_CONTEXT found = CertFindCertificateInStore(
        store.h, X509_ASN_ENCODING, 0, CERT_FIND_SUBJECT_STR_W, L"fpvDROID WinUSB (auto)", nullptr);
    if (!found) break;
    // CertDeleteCertificateFromStore frees the context passed to it.
    if (!CertDeleteCertificateFromStore(found)) break;
  }
}

bool add_cert_to_store(PCCERT_CONTEXT cert, const wchar_t *store_name) {
  CertStoreGuard store;
  store.h = CertOpenStore(CERT_STORE_PROV_SYSTEM_W, X509_ASN_ENCODING, 0,
                          CERT_SYSTEM_STORE_LOCAL_MACHINE, store_name);
  if (!store.h) return false;
  return CertAddCertificateContextToStore(store.h, cert, CERT_STORE_ADD_REPLACE_EXISTING, nullptr) != FALSE;
}

bool add_encoded_cert_to_store(const BYTE *encoded, DWORD cb_encoded, const wchar_t *store_name) {
  CertStoreGuard store;
  store.h = CertOpenStore(CERT_STORE_PROV_SYSTEM_W, X509_ASN_ENCODING, 0,
                          CERT_SYSTEM_STORE_LOCAL_MACHINE, store_name);
  if (!store.h) return false;
  PCCERT_CONTEXT out = nullptr;
  if (!CertAddEncodedCertificateToStore(store.h, X509_ASN_ENCODING, encoded, cb_encoded,
                                        CERT_STORE_ADD_REPLACE_EXISTING, &out)) {
    return false;
  }
  if (out) {
    CRYPT_DATA_BLOB friendly{};
    friendly.pbData = reinterpret_cast<BYTE *>(const_cast<wchar_t *>(kCertFriendlyNameW));
    friendly.cbData = static_cast<DWORD>((std::wcslen(kCertFriendlyNameW) + 1) * sizeof(wchar_t));
    CertSetCertificateContextProperty(out, CERT_FRIENDLY_NAME_PROP_ID, 0, &friendly);
    CertFreeCertificateContext(out);
  }
  return true;
}

void delete_temp_private_key(PCCERT_CONTEXT cert) {
  HCRYPTPROV hProv = 0;
  // Delete the machine key container so no private key for the temp Root CA remains on disk.
  CryptAcquireContextW(&hProv, kKeyContainerW, nullptr, PROV_RSA_AES,
                       CRYPT_MACHINE_KEYSET | CRYPT_SILENT | CRYPT_DELETEKEYSET);
  if (cert) {
    add_encoded_cert_to_store(cert->pbCertEncoded, cert->cbCertEncoded, L"Root");
    add_encoded_cert_to_store(cert->pbCertEncoded, cert->cbCertEncoded, L"TrustedPublisher");
  }
}

bool write_winusb_inf(const fs::path &inf_path, const std::string &cat_filename, uint16_t vid, uint16_t pid,
                      const std::string &friendly_name, std::string *err) {
  const std::string guid = device_interface_guid(vid, pid);
  char vid_pid[32];
  std::snprintf(vid_pid, sizeof vid_pid, "VID_%04X&PID_%04X", vid, pid);
  std::string dev_name = friendly_name.empty() ? "RTL8812BU Adapter" : friendly_name;
  // Keep INF string safe (strip quotes/newlines).
  dev_name.erase(std::remove_if(dev_name.begin(), dev_name.end(),
                                [](char c) { return c == '"' || c == '\r' || c == '\n'; }),
                 dev_name.end());

  std::ostringstream ss;
  ss << "; Auto-generated by fpvDROID Desktop (removed automatically on exit)\r\n"
     << "[Version]\r\n"
     << "Signature   = \"$Windows NT$\"\r\n"
     << "Class       = USBDevice\r\n"
     << "ClassGuid   = {88BAE032-5A81-49f0-BC3D-A4FF138216D6}\r\n"
     << "Provider    = \"fpvDROID\"\r\n"
     << "CatalogFile = " << cat_filename << "\r\n"
     // Intentionally old DriverVer so if power is lost before exit restore, the newer
     // Realtek/TP-Link Wi-Fi driver naturally outranks it on replug. INSTALLFLAG_FORCE
     // overrides rank while fpvDROID is running.
     << "DriverVer   = 01/01/2010,1.0.0.0\r\n"
     << "PnpLockdown = 1\r\n"
     << "\r\n"
     << "[Manufacturer]\r\n"
     << "%VendorName% = Standard,NTamd64,NTarm64\r\n"
     << "\r\n"
     << "[Standard.NTamd64]\r\n"
     << "%DeviceName% = USB_Install, USB\\" << vid_pid << "\r\n"
     << "\r\n"
     << "[Standard.NTarm64]\r\n"
     << "%DeviceName% = USB_Install, USB\\" << vid_pid << "\r\n"
     << "\r\n"
     << "[USB_Install]\r\n"
     << "Include = winusb.inf\r\n"
     << "Needs   = WINUSB.NT\r\n"
     << "\r\n"
     << "[USB_Install.Services]\r\n"
     << "Include = winusb.inf\r\n"
     << "Needs   = WINUSB.NT.Services\r\n"
     << "\r\n"
     << "[USB_Install.HW]\r\n"
     << "AddReg = Dev_AddReg\r\n"
     << "\r\n"
     << "[Dev_AddReg]\r\n"
     << "HKR,,DeviceInterfaceGUIDs,0x10000,\"" << guid << "\"\r\n"
     << "\r\n"
     << "[Strings]\r\n"
     << "VendorName = \"fpvDROID\"\r\n"
     << "DeviceName = \"" << dev_name << " (WinUSB)\"\r\n";

  std::ofstream out(inf_path, std::ios::binary | std::ios::trunc);
  if (!out) {
    if (err) *err = "Failed to write INF file: " + inf_path.string();
    return false;
  }
  const std::string data = ss.str();
  out.write(data.data(), static_cast<std::streamsize>(data.size()));
  if (!out.good()) {
    if (err) *err = "Failed writing contents of INF file: " + inf_path.string();
    return false;
  }
  return true;
}

bool create_catalog_for_inf(const std::wstring &cat_path, const std::wstring &inf_path,
                            const std::wstring &inf_basename, uint16_t vid, uint16_t pid,
                            std::string *err) {
  // Compute SHA-1 Authenticode hash of the INF (required for CRYPTCAT_VERSION_1).
  FileGuard inf_file;
  inf_file.h = CreateFileW(inf_path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
  if (inf_file.h == INVALID_HANDLE_VALUE) {
    if (err) *err = "Open INF for hashing failed: " + win_err_str(GetLastError());
    return false;
  }
  BYTE sha1_hash[20] = {};
  DWORD cb_hash = sizeof(sha1_hash);
  if (!CryptCATAdminCalcHashFromFileHandle(inf_file.h, &cb_hash, sha1_hash, 0) || cb_hash != sizeof(sha1_hash)) {
    if (err) *err = "CryptCATAdminCalcHashFromFileHandle failed: " + win_err_str(GetLastError());
    return false;
  }

  CryptProvGuard prov;
  if (!CryptAcquireContextW(&prov.h, nullptr, nullptr, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT)) {
    if (err) *err = "CryptAcquireContextW(PROV_RSA_FULL) failed: " + win_err_str(GetLastError());
    return false;
  }

  HANDLE hCat = CryptCATOpen(const_cast<LPWSTR>(cat_path.c_str()), CRYPTCAT_OPEN_CREATENEW, prov.h,
                             CRYPTCAT_VERSION_1, 0);
  if (hCat == INVALID_HANDLE_VALUE || !hCat) {
    if (err) *err = "CryptCATOpen failed: " + win_err_str(GetLastError());
    return false;
  }

  const DWORD attr_flags = CRYPTCAT_ATTR_AUTHENTICATED | CRYPTCAT_ATTR_NAMEASCII | CRYPTCAT_ATTR_DATAASCII;
  wchar_t hwid_w[64];
  std::swprintf(hwid_w, 64, L"usb\\vid_%04x&pid_%04x", vid, pid);
  const wchar_t *os_w = L"7_X64,8_X64,10_X64,10_ARM64";
  const wchar_t *os_attr_w = L"2:5.1,2:5.2,2:6.0,2:6.1";
  const std::wstring inf_name_lo = to_lower_w(inf_basename);

  bool ok = true;
  if (!CryptCATPutCatAttrInfo(hCat, const_cast<LPWSTR>(L"HWID1"), attr_flags,
                              static_cast<DWORD>((std::wcslen(hwid_w) + 1) * sizeof(wchar_t)),
                              reinterpret_cast<BYTE *>(hwid_w))) {
    if (err) *err = "CryptCATPutCatAttrInfo(HWID1) failed: " + win_err_str(GetLastError());
    ok = false;
  }
  if (ok && !CryptCATPutCatAttrInfo(hCat, const_cast<LPWSTR>(L"OS"), attr_flags,
                                    static_cast<DWORD>((std::wcslen(os_w) + 1) * sizeof(wchar_t)),
                                    reinterpret_cast<BYTE *>(const_cast<wchar_t *>(os_w)))) {
    if (err) *err = "CryptCATPutCatAttrInfo(OS) failed: " + win_err_str(GetLastError());
    ok = false;
  }

  BYTE encoded_link[64] = {};
  DWORD cb_encoded = sizeof(encoded_link);
  if (ok) {
    SPC_LINK spc_link{};
    spc_link.dwLinkChoice = SPC_FILE_LINK_CHOICE;
    spc_link.pwszUrl = const_cast<LPWSTR>(L"<<<Obsolete>>>");
    if (!CryptEncodeObject(X509_ASN_ENCODING, SPC_CAB_DATA_OBJID, &spc_link, encoded_link, &cb_encoded)) {
      if (err) *err = "CryptEncodeObject(SPC_CAB_DATA_OBJID) failed: " + win_err_str(GetLastError());
      ok = false;
    }
  }

  if (ok) {
    SIP_INDIRECT_DATA sip_data{};
    sip_data.Data.pszObjId = const_cast<LPSTR>(SPC_CAB_DATA_OBJID);
    sip_data.Data.Value.cbData = cb_encoded;
    sip_data.Data.Value.pbData = encoded_link;
    sip_data.DigestAlgorithm.pszObjId = const_cast<LPSTR>(szOID_OIWSEC_sha1);
    sip_data.DigestAlgorithm.Parameters.cbData = 0;
    sip_data.DigestAlgorithm.Parameters.pbData = nullptr;
    sip_data.Digest.cbData = sizeof(sha1_hash);
    sip_data.Digest.pbData = sha1_hash;

    wchar_t hex_hash[41] = {};
    for (int i = 0; i < 20; i++) std::swprintf(&hex_hash[i * 2], 3, L"%02X", sha1_hash[i]);

    CRYPTCATMEMBER *member = CryptCATPutMemberInfo(
        hCat, nullptr, hex_hash, const_cast<GUID *>(&kInfSipGuid), 0x200,
        static_cast<DWORD>(sizeof(sip_data)), reinterpret_cast<BYTE *>(&sip_data));
    if (!member) {
      if (err) *err = "CryptCATPutMemberInfo failed: " + win_err_str(GetLastError());
      ok = false;
    } else {
      if (!CryptCATPutAttrInfo(hCat, member, const_cast<LPWSTR>(L"File"), attr_flags,
                               static_cast<DWORD>((inf_name_lo.size() + 1) * sizeof(wchar_t)),
                               reinterpret_cast<BYTE *>(const_cast<wchar_t *>(inf_name_lo.c_str())))) {
        if (err) *err = "CryptCATPutAttrInfo(File) failed: " + win_err_str(GetLastError());
        ok = false;
      }
      if (ok && !CryptCATPutAttrInfo(hCat, member, const_cast<LPWSTR>(L"OSAttr"), attr_flags,
                                     static_cast<DWORD>((std::wcslen(os_attr_w) + 1) * sizeof(wchar_t)),
                                     reinterpret_cast<BYTE *>(const_cast<wchar_t *>(os_attr_w)))) {
        if (err) *err = "CryptCATPutAttrInfo(OSAttr) failed: " + win_err_str(GetLastError());
        ok = false;
      }
    }
  }

  if (ok && !CryptCATPersistStore(hCat)) {
    if (err) *err = "CryptCATPersistStore failed: " + win_err_str(GetLastError());
    ok = false;
  }
  CryptCATClose(hCat);
  return ok;
}

bool self_sign_catalog(const std::wstring &cat_path, std::string *err) {
  ModuleGuard mssign;
  mssign.h = LoadLibraryW(L"mssign32.dll");
  if (!mssign.h) {
    if (err) *err = "LoadLibraryW(mssign32.dll) failed: " + win_err_str(GetLastError());
    return false;
  }
  auto pSignerSignEx = reinterpret_cast<SignerSignExFn>(reinterpret_cast<void *>(GetProcAddress(mssign.h, "SignerSignEx")));
  auto pSignerFreeSignerContext = reinterpret_cast<SignerFreeSignerContextFn>(
      reinterpret_cast<void *>(GetProcAddress(mssign.h, "SignerFreeSignerContext")));
  if (!pSignerSignEx || !pSignerFreeSignerContext) {
    if (err) *err = "Failed to resolve SignerSignEx / SignerFreeSignerContext in mssign32.dll";
    return false;
  }

  remove_cert_from_store(L"Root");
  remove_cert_from_store(L"TrustedPublisher");

  // Acquire/create RSA-2048 machine key container using PROV_RSA_AES (supports SHA-256 signing).
  CryptProvGuard csp;
  HCRYPTPROV del_tmp = 0;
  CryptAcquireContextW(&del_tmp, kKeyContainerW, nullptr, PROV_RSA_AES,
                       CRYPT_MACHINE_KEYSET | CRYPT_SILENT | CRYPT_DELETEKEYSET);
  if (!CryptAcquireContextW(&csp.h, kKeyContainerW, nullptr, PROV_RSA_AES,
                            CRYPT_NEWKEYSET | CRYPT_MACHINE_KEYSET | CRYPT_SILENT)) {
    if (err) *err = "CryptAcquireContextW(NEWKEYSET) failed: " + win_err_str(GetLastError());
    return false;
  }

  CryptKeyGuard key;
  if (!CryptGenKey(csp.h, AT_SIGNATURE, (2048u << 16) | CRYPT_EXPORTABLE, &key.h)) {
    if (err) *err = "CryptGenKey(RSA-2048) failed: " + win_err_str(GetLastError());
    return false;
  }

  // Encode X.500 subject name.
  CERT_NAME_BLOB subject_blob{};
  if (!CertStrToNameA(X509_ASN_ENCODING, kCertSubjectA, CERT_X500_NAME_STR, nullptr, nullptr,
                      &subject_blob.cbData, nullptr)) {
    if (err) *err = "CertStrToNameA(size) failed: " + win_err_str(GetLastError());
    return false;
  }
  std::vector<BYTE> subject_buf(subject_blob.cbData);
  subject_blob.pbData = subject_buf.data();
  if (!CertStrToNameA(X509_ASN_ENCODING, kCertSubjectA, CERT_X500_NAME_STR, nullptr, subject_blob.pbData,
                      &subject_blob.cbData, nullptr)) {
    if (err) *err = "CertStrToNameA failed: " + win_err_str(GetLastError());
    return false;
  }

  // Code Signing Enhanced Key Usage (critical).
  LPSTR eku_oid = const_cast<LPSTR>("1.3.6.1.5.5.7.3.3");  // szOID_PKIX_KP_CODE_SIGNING
  CERT_ENHKEY_USAGE eku{1, &eku_oid};
  DWORD cb_eku = 0;
  if (!CryptEncodeObject(X509_ASN_ENCODING, X509_ENHANCED_KEY_USAGE, &eku, nullptr, &cb_eku)) {
    if (err) *err = "CryptEncodeObject(EKU size) failed: " + win_err_str(GetLastError());
    return false;
  }
  std::vector<BYTE> eku_buf(cb_eku);
  if (!CryptEncodeObject(X509_ASN_ENCODING, X509_ENHANCED_KEY_USAGE, &eku, eku_buf.data(), &cb_eku)) {
    if (err) *err = "CryptEncodeObject(EKU) failed: " + win_err_str(GetLastError());
    return false;
  }
  CERT_EXTENSION ext{};
  ext.pszObjId = const_cast<LPSTR>(szOID_ENHANCED_KEY_USAGE);
  ext.fCritical = TRUE;
  ext.Value.cbData = cb_eku;
  ext.Value.pbData = eku_buf.data();
  CERT_EXTENSIONS exts{1, &ext};

  CRYPT_KEY_PROV_INFO kpi{};
  kpi.pwszContainerName = const_cast<LPWSTR>(kKeyContainerW);
  kpi.pwszProvName = nullptr;
  kpi.dwProvType = PROV_RSA_AES;
  kpi.dwFlags = CRYPT_MACHINE_KEYSET;
  kpi.cProvParam = 0;
  kpi.rgProvParam = nullptr;
  kpi.dwKeySpec = AT_SIGNATURE;

  CRYPT_ALGORITHM_IDENTIFIER sig_alg{};
  sig_alg.pszObjId = const_cast<LPSTR>(szOID_RSA_SHA256RSA);

  SYSTEMTIME exp{};
  GetSystemTime(&exp);
  exp.wYear += 5;

  CertContextGuard cert;
  cert.p = CertCreateSelfSignCertificate(csp.h, &subject_blob, 0, &kpi, &sig_alg, nullptr, &exp, &exts);
  if (!cert.p) {
    if (err) *err = "CertCreateSelfSignCertificate failed: " + win_err_str(GetLastError());
    return false;
  }

  // Release key/CSP handles before modifying stores / signing.
  key.h = (CryptDestroyKey(key.h), 0);
  csp.h = (CryptReleaseContext(csp.h, 0), 0);

  bool ok = add_cert_to_store(cert.p, L"Root") && add_cert_to_store(cert.p, L"TrustedPublisher");
  if (!ok) {
    if (err) *err = "Failed to install temporary certificate into LocalMachine stores: " + win_err_str(GetLastError());
    delete_temp_private_key(nullptr);
    remove_cert_from_store(L"Root");
    remove_cert_from_store(L"TrustedPublisher");
    return false;
  }

  // Sign catalog with SHA-256.
  BYTE oid_sp_opus[] = {0x30, 0x00};
  BYTE oid_stmt_type[] = {0x30, 0x0c, 0x06, 0x0a, 0x2b, 0x06, 0x01, 0x04, 0x01, 0x82, 0x37, 0x02, 0x01, 0x15};
  CRYPT_INTEGER_BLOB opus_blob{sizeof(oid_sp_opus), oid_sp_opus};
  CRYPT_INTEGER_BLOB stmt_blob{sizeof(oid_stmt_type), oid_stmt_type};
  CRYPT_ATTRIBUTE attrs[2] = {};
  attrs[0].pszObjId = const_cast<LPSTR>("1.3.6.1.4.1.311.2.1.12");  // SPC_SP_OPUS_INFO_OBJID
  attrs[0].cValue = 1;
  attrs[0].rgValue = &opus_blob;
  attrs[1].pszObjId = const_cast<LPSTR>("1.3.6.1.4.1.311.2.1.11");  // SPC_STATEMENT_TYPE_OBJID
  attrs[1].cValue = 1;
  attrs[1].rgValue = &stmt_blob;
  FPV_CRYPT_ATTRIBUTES_ARRAY auth_attrs{2, attrs};

  FPV_SIGNER_FILE_INFO file_info{};
  file_info.cbSize = sizeof(file_info);
  file_info.pwszFileName = cat_path.c_str();

  DWORD idx = 0;
  FPV_SIGNER_SUBJECT_INFO subject_info{};
  subject_info.cbSize = sizeof(subject_info);
  subject_info.pdwIndex = &idx;
  subject_info.dwSubjectChoice = FPV_SIGNER_SUBJECT_FILE;
  subject_info.pSignerFileInfo = &file_info;

  FPV_SIGNER_CERT_STORE_INFO store_info{};
  store_info.cbSize = sizeof(store_info);
  store_info.pSigningCert = cert.p;
  store_info.dwCertPolicy = FPV_SIGNER_CERT_POLICY_CHAIN;

  FPV_SIGNER_CERT signer_cert{};
  signer_cert.cbSize = sizeof(signer_cert);
  signer_cert.dwCertChoice = FPV_SIGNER_CERT_STORE;
  signer_cert.pCertStoreInfo = &store_info;

  FPV_SIGNER_SIGNATURE_INFO sig_info{};
  sig_info.cbSize = sizeof(sig_info);
  sig_info.algidHash = CALG_SHA_256;
  sig_info.dwAttrChoice = FPV_SIGNER_NO_ATTR;
  sig_info.psAuthenticated = &auth_attrs;

  FPV_SIGNER_CONTEXT *signer_ctx = nullptr;
  const HRESULT hr = pSignerSignEx(0, &subject_info, &signer_cert, &sig_info, nullptr, nullptr, nullptr, nullptr,
                                   &signer_ctx);
  if (signer_ctx) pSignerFreeSignerContext(signer_ctx);

  // Immediately delete the private key container so nothing sensitive persists on disk.
  if (SUCCEEDED(hr)) {
    delete_temp_private_key(cert.p);
  } else {
    if (err) *err = "SignerSignEx failed: " + win_err_str(static_cast<DWORD>(hr));
    delete_temp_private_key(nullptr);
    remove_cert_from_store(L"Root");
    remove_cert_from_store(L"TrustedPublisher");
    return false;
  }

  return true;
}

std::wstring quote_win_arg(const std::wstring &arg) {
  if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) return arg;
  std::wstring out = L"\"";
  size_t backslashes = 0;
  for (wchar_t ch : arg) {
    if (ch == L'\\') {
      backslashes++;
    } else if (ch == L'"') {
      out.append(backslashes * 2 + 1, L'\\');
      out.push_back(L'"');
      backslashes = 0;
    } else {
      out.append(backslashes, L'\\');
      backslashes = 0;
      out.push_back(ch);
    }
  }
  out.append(backslashes * 2, L'\\');
  out.push_back(L'"');
  return out;
}

}  // namespace

bool is_supported_platform() { return true; }

bool is_supported_vid_pid(uint16_t vid, uint16_t pid) {
  return (vid == 0x2357 && (pid == 0x0115 || pid == 0x0116 || pid == 0x012d || pid == 0x0138)) ||
         (vid == 0x0bda && pid == 0xb812);
}

bool is_elevated() {
  BOOL admin = FALSE;
  SID_IDENTIFIER_AUTHORITY nt_auth = SECURITY_NT_AUTHORITY;
  PSID admin_group = nullptr;
  if (AllocateAndInitializeSid(&nt_auth, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS,
                               0, 0, 0, 0, 0, 0, &admin_group)) {
    CheckTokenMembership(nullptr, admin_group, &admin);
    FreeSid(admin_group);
  }
  return admin != FALSE;
}

bool relaunch_elevated(int argc, char **argv) {
  wchar_t exe[MAX_PATH] = {};
  if (GetModuleFileNameW(nullptr, exe, MAX_PATH) == 0) return false;

  std::wstring params;
  bool has_no_elevate = false;
  for (int i = 1; i < argc; i++) {
    std::string a = argv[i] ? argv[i] : "";
    if (a == "--no-elevate") has_no_elevate = true;
    if (!params.empty()) params.push_back(L' ');
    params += quote_win_arg(utf8_to_wide(a));
  }
  if (!has_no_elevate) {
    if (!params.empty()) params.push_back(L' ');
    params += L"--no-elevate";
  }

  HINSTANCE rc = ShellExecuteW(nullptr, L"runas", exe, params.empty() ? nullptr : params.c_str(), nullptr,
                               SW_SHOWNORMAL);
  return reinterpret_cast<intptr_t>(rc) > 32;
}

std::vector<DeviceDriverInfo> list_adapters() {
  std::vector<DeviceDriverInfo> out;
  std::lock_guard<std::mutex> lk(g_mu);
  load_session_locked();

  DevInfoGuard di;
  di.h = SetupDiGetClassDevsW(nullptr, L"USB", nullptr, DIGCF_ALLCLASSES | DIGCF_PRESENT);
  if (di.h == INVALID_HANDLE_VALUE) return out;

  SP_DEVINFO_DATA did{};
  did.cbSize = sizeof(did);
  for (DWORD idx = 0; SetupDiEnumDeviceInfo(di.h, idx, &did); idx++) {
    uint16_t vid = 0, pid = 0;
    std::wstring inst_w;
    if (!match_supported_device(di.h, &did, vid, pid, inst_w)) continue;

    DeviceDriverInfo info;
    info.vid = vid;
    info.pid = pid;
    info.instance_id = wide_to_utf8(inst_w);
    info.service = wide_to_utf8(get_reg_string_prop(di.h, &did, SPDRP_SERVICE));
    info.inf_name = to_lower(wide_to_utf8(get_dev_inf_path(di.h, &did)));
    const bool svc_winusb = (to_upper(info.service) == "WINUSB");
    info.is_winusb = svc_winusb && has_device_interface_guid(di.h, &did);
    info.managed_by_us = (g_records.count(to_upper(info.instance_id)) > 0) ||
                         (is_oem_inf_name(info.inf_name) && g_oem_infs.count(info.inf_name) > 0);
    out.push_back(std::move(info));
  }
  return out;
}

bool has_managed_devices() {
  std::lock_guard<std::mutex> lk(g_mu);
  load_session_locked();
  return !g_records.empty() || !g_oem_infs.empty();
}

bool ensure_winusb_bound(uint16_t vid, uint16_t pid, const std::string &friendly_name,
                         bool *switched, std::string *detail) {
  if (switched) *switched = false;
  if (!is_supported_vid_pid(vid, pid)) {
    if (detail) *detail = "Unsupported USB VID:PID";
    return false;
  }

  // Check current state of all present matching devices.
  bool any_found = false;
  bool all_ready = true;
  std::vector<ManagedRecord> pending_records;
  {
    DevInfoGuard di;
    di.h = SetupDiGetClassDevsW(nullptr, L"USB", nullptr, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (di.h == INVALID_HANDLE_VALUE) {
      if (detail) *detail = "SetupDiGetClassDevsW failed: " + win_err_str(GetLastError());
      return false;
    }
    SP_DEVINFO_DATA did{};
    did.cbSize = sizeof(did);
    for (DWORD idx = 0; SetupDiEnumDeviceInfo(di.h, idx, &did); idx++) {
      uint16_t dv = 0, dp = 0;
      std::wstring inst_w;
      if (!match_supported_device(di.h, &did, dv, dp, inst_w)) continue;
      if (dv != vid || dp != pid) continue;
      any_found = true;
      const std::string svc = wide_to_utf8(get_reg_string_prop(di.h, &did, SPDRP_SERVICE));
      const bool ready = (to_upper(svc) == "WINUSB") && has_device_interface_guid(di.h, &did);
      if (!ready) {
        all_ready = false;
        ManagedRecord r;
        r.instance_id = wide_to_utf8(inst_w);
        r.vid = dv;
        r.pid = dp;
        r.orig_service = svc;
        pending_records.push_back(std::move(r));
      }
    }
  }

  if (!any_found) {
    if (detail) *detail = "Adapter not found in Windows Device Manager";
    return false;
  }
  if (all_ready) {
    if (detail) *detail = "WinUSB already bound";
    return true;
  }

  if (!is_elevated()) {
    if (detail) *detail = "Administrator privileges required to switch Windows USB driver.";
    return false;
  }

  // Record original devices BEFORE switching so restore_all_drivers knows what we touched.
  {
    std::lock_guard<std::mutex> lk(g_mu);
    load_session_locked();
    for (const auto &r : pending_records) {
      const std::string key = to_upper(r.instance_id);
      if (g_records.count(key) == 0) g_records[key] = r;
    }
    save_session_locked();
  }

  // Generate INF + catalog + self-signature in %TEMP%\fpvDROID-winusb
  const fs::path work_dir = fs::path(temp_work_dir());
  std::error_code ec;
  fs::create_directories(work_dir, ec);
  char base_name[64];
  std::snprintf(base_name, sizeof base_name, "fpvdroid_%04x_%04x", vid, pid);
  const std::string inf_name = std::string(base_name) + ".inf";
  const std::string cat_name = std::string(base_name) + ".cat";
  const fs::path inf_path = work_dir / inf_name;
  const fs::path cat_path = work_dir / cat_name;

  std::string err;
  if (!write_winusb_inf(inf_path, cat_name, vid, pid, friendly_name, &err)) {
    KP_LOGE("win_driver: %s", err.c_str());
    if (detail) *detail = err;
    return false;
  }
  if (!create_catalog_for_inf(cat_path.wstring(), inf_path.wstring(), utf8_to_wide(inf_name), vid, pid, &err)) {
    KP_LOGE("win_driver: %s", err.c_str());
    if (detail) *detail = err;
    return false;
  }
  if (!self_sign_catalog(cat_path.wstring(), &err)) {
    KP_LOGE("win_driver: %s", err.c_str());
    if (detail) *detail = err;
    return false;
  }

  wchar_t hwid_w[64];
  std::swprintf(hwid_w, 64, L"USB\\VID_%04X&PID_%04X", vid, pid);
  BOOL need_reboot = FALSE;
  KP_LOGI("win_driver: switching %04x:%04x (%s) to WinUSB...", vid, pid, friendly_name.c_str());
  const BOOL ok = UpdateDriverForPlugAndPlayDevicesW(nullptr, hwid_w, inf_path.wstring().c_str(),
                                                     INSTALLFLAG_FORCE, &need_reboot);
  if (!ok) {
    const DWORD gle = GetLastError();
    err = "UpdateDriverForPlugAndPlayDevicesW failed: " + win_err_str(gle);
    KP_LOGE("win_driver: %s", err.c_str());
    if (detail) *detail = err;
    return false;
  }

  CMP_WaitNoPendingInstallEvents(4000);

  // Poll up to 2.0s for WinUSB service + DeviceInterfaceGUIDs to appear, and capture published oemNN.inf.
  bool bound = false;
  for (int attempt = 0; attempt < 20; attempt++) {
    DevInfoGuard di;
    di.h = SetupDiGetClassDevsW(nullptr, L"USB", nullptr, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (di.h != INVALID_HANDLE_VALUE) {
      SP_DEVINFO_DATA did{};
      did.cbSize = sizeof(did);
      bool all_now_ready = true;
      bool saw = false;
      std::lock_guard<std::mutex> lk(g_mu);
      load_session_locked();
      for (DWORD idx = 0; SetupDiEnumDeviceInfo(di.h, idx, &did); idx++) {
        uint16_t dv = 0, dp = 0;
        std::wstring inst_w;
        if (!match_supported_device(di.h, &did, dv, dp, inst_w)) continue;
        if (dv != vid || dp != pid) continue;
        saw = true;
        const std::string inst = wide_to_utf8(inst_w);
        const std::string svc = wide_to_utf8(get_reg_string_prop(di.h, &did, SPDRP_SERVICE));
        const std::string oem = to_lower(wide_to_utf8(get_dev_inf_path(di.h, &did)));
        if (is_oem_inf_name(oem)) {
          g_oem_infs.insert(oem);
          auto &rec = g_records[to_upper(inst)];
          rec.instance_id = inst;
          rec.vid = dv;
          rec.pid = dp;
          rec.oem_inf = oem;
        }
        if (to_upper(svc) != "WINUSB" || !has_device_interface_guid(di.h, &did)) {
          all_now_ready = false;
        }
      }
      save_session_locked();
      if (saw && all_now_ready) {
        bound = true;
        break;
      }
    }
    Sleep(100);
  }

  if (switched) *switched = true;
  if (!bound) {
    if (detail) *detail = "WinUSB installed, waiting for PnP restart (reboot may be required).";
    KP_LOGW("win_driver: WinUSB installed for %04x:%04x but interface not yet ready", vid, pid);
    return false;
  }

  if (detail) *detail = need_reboot ? "Switched to WinUSB (reboot flagged)" : "Switched to WinUSB";
  KP_LOGI("win_driver: %04x:%04x bound to WinUSB%s", vid, pid, need_reboot ? " (reboot flagged)" : "");
  return true;
}

int restore_all_drivers(std::string *detail) {
  std::unordered_map<std::string, ManagedRecord> records;
  std::set<std::string> oem_infs;
  {
    std::lock_guard<std::mutex> lk(g_mu);
    load_session_locked();
    if (g_records.empty() && g_oem_infs.empty()) {
      if (detail) *detail = "No managed devices to restore";
      return 0;
    }
    records = g_records;
    oem_infs = g_oem_infs;
  }

  if (!is_elevated()) {
    if (detail) *detail = "Administrator privileges required to restore Wi-Fi driver.";
    return -1;
  }

  using DiRollbackDriverFn = BOOL(WINAPI *)(HDEVINFO, PSP_DEVINFO_DATA, HWND, DWORD, PBOOL);
  using DiInstallDeviceFn = BOOL(WINAPI *)(HWND, HDEVINFO, PSP_DEVINFO_DATA, PSP_DRVINFO_DATA, DWORD, PBOOL);
  ModuleGuard newdev_mod;
  newdev_mod.h = LoadLibraryW(L"newdev.dll");
  auto pDiRollbackDriver =
      newdev_mod.h ? reinterpret_cast<DiRollbackDriverFn>(
                         reinterpret_cast<void *>(GetProcAddress(newdev_mod.h, "DiRollbackDriver")))
                   : nullptr;
  auto pDiInstallDevice =
      newdev_mod.h ? reinterpret_cast<DiInstallDeviceFn>(
                         reinterpret_cast<void *>(GetProcAddress(newdev_mod.h, "DiInstallDevice")))
                   : nullptr;

  int restored_count = 0;
  std::vector<std::wstring> need_fallback_ids;
  std::set<std::string> all_oems = oem_infs;

  // Step 1: Roll back every matched devnode (present AND non-present, e.g. USB 2.0 + USB 3.0 nodes).
  {
    DevInfoGuard di;
    di.h = SetupDiGetClassDevsW(nullptr, L"USB", nullptr, DIGCF_ALLCLASSES);
    if (di.h != INVALID_HANDLE_VALUE) {
      SP_DEVINFO_DATA did{};
      did.cbSize = sizeof(did);
      for (DWORD idx = 0; SetupDiEnumDeviceInfo(di.h, idx, &did); idx++) {
        uint16_t dv = 0, dp = 0;
        std::wstring inst_w;
        if (!match_supported_device(di.h, &did, dv, dp, inst_w)) continue;

        const std::string inst = wide_to_utf8(inst_w);
        const std::string inst_up = to_upper(inst);
        const std::string cur_inf = to_lower(wide_to_utf8(get_dev_inf_path(di.h, &did)));

        const bool in_records = (records.count(inst_up) > 0);
        const bool is_our_inf = (is_oem_inf_name(cur_inf) && all_oems.count(cur_inf) > 0);
        if (!in_records && !is_our_inf) continue;

        if (is_oem_inf_name(cur_inf)) all_oems.insert(cur_inf);

        BOOL need_reboot = FALSE;
        if (pDiRollbackDriver && pDiRollbackDriver(di.h, &did, nullptr, ROLLBACK_FLAG_NO_UI, &need_reboot)) {
          KP_LOGI("win_driver: rolled back %s to original Wi-Fi driver", inst.c_str());
          restored_count++;
        } else {
          const DWORD gle = pDiRollbackDriver ? GetLastError() : ERROR_PROC_NOT_FOUND;
          KP_LOGW("win_driver: DiRollbackDriver(%s) failed: %s (will fall back)", inst.c_str(),
                  win_err_str(gle).c_str());
          need_fallback_ids.push_back(inst_w);
        }
      }
    }
  }

  // Step 2: Remove our temporary oemNN.inf packages from DriverStore so Windows cannot re-bind WinUSB.
  for (const auto &oem : all_oems) {
    if (!is_oem_inf_name(oem)) continue;
    const std::wstring oem_w = utf8_to_wide(oem);
    if (SetupUninstallOEMInfW(oem_w.c_str(), SUOI_FORCEDELETE, nullptr)) {
      KP_LOGI("win_driver: removed temporary driver package %s", oem.c_str());
    } else {
      KP_LOGW("win_driver: SetupUninstallOEMInfW(%s) failed: %s", oem.c_str(),
              win_err_str(GetLastError()).c_str());
    }
  }

  // Step 3: Fallback for devnodes where DiRollbackDriver had no backup (e.g. fresh USB 3.0 devnode).
  for (const auto &inst_w : need_fallback_ids) {
    DevInfoGuard di;
    di.h = SetupDiCreateDeviceInfoList(nullptr, nullptr);
    if (di.h == INVALID_HANDLE_VALUE) continue;
    SP_DEVINFO_DATA did{};
    did.cbSize = sizeof(did);
    if (!SetupDiOpenDeviceInfoW(di.h, inst_w.c_str(), nullptr, 0, &did)) continue;

    DEVINST dev_inst = 0;
    const bool present =
        (CM_Locate_DevNodeW(&dev_inst, const_cast<DEVINSTID_W>(inst_w.c_str()), CM_LOCATE_DEVNODE_NORMAL) ==
         CR_SUCCESS);
    if (present) {
      BOOL need_reboot = FALSE;
      if (pDiInstallDevice && pDiInstallDevice(nullptr, di.h, &did, nullptr, DIIDFLAG_NOFINISHINSTALLUI, &need_reboot)) {
        KP_LOGI("win_driver: reinstalled best Wi-Fi driver on %s", wide_to_utf8(inst_w).c_str());
        restored_count++;
      } else {
        const DWORD gle = pDiInstallDevice ? GetLastError() : ERROR_PROC_NOT_FOUND;
        KP_LOGW("win_driver: DiInstallDevice(%s) failed: %s", wide_to_utf8(inst_w).c_str(),
                win_err_str(gle).c_str());
      }
    } else {
      DWORD flags = 0;
      DWORD type = 0, req = sizeof(flags);
      SetupDiGetDeviceRegistryPropertyW(di.h, &did, SPDRP_CONFIGFLAGS, &type,
                                        reinterpret_cast<PBYTE>(&flags), sizeof(flags), &req);
      flags |= kConfigFlagReinstall;
      SetupDiSetDeviceRegistryPropertyW(di.h, &did, SPDRP_CONFIGFLAGS,
                                        reinterpret_cast<const BYTE *>(&flags), sizeof(flags));
      KP_LOGI("win_driver: flagged non-present node %s for reinstall", wide_to_utf8(inst_w).c_str());
      restored_count++;
    }
  }

  CMP_WaitNoPendingInstallEvents(3000);

  // Step 4: Clean up temporary certificate, temp dir, and session file.
  delete_temp_private_key(nullptr);
  remove_cert_from_store(L"Root");
  remove_cert_from_store(L"TrustedPublisher");
  std::error_code ec;
  fs::remove_all(fs::path(temp_work_dir()), ec);

  {
    std::lock_guard<std::mutex> lk(g_mu);
    g_records.clear();
    g_oem_infs.clear();
    save_session_locked();
  }

  if (detail) {
    char buf[96];
    std::snprintf(buf, sizeof buf, "Restored %d adapter node(s) to Wi-Fi driver", restored_count);
    *detail = buf;
  }
  return restored_count;
}

}  // namespace kp::desktop::win_driver

#else  // !_WIN32

namespace kp::desktop::win_driver {

bool is_supported_platform() { return false; }

bool is_supported_vid_pid(uint16_t vid, uint16_t pid) {
  return (vid == 0x2357 && (pid == 0x0115 || pid == 0x0116 || pid == 0x012d || pid == 0x0138)) ||
         (vid == 0x0bda && pid == 0xb812);
}

bool is_elevated() { return false; }
bool relaunch_elevated(int, char **) { return false; }
std::vector<DeviceDriverInfo> list_adapters() { return {}; }
bool has_managed_devices() { return false; }

bool ensure_winusb_bound(uint16_t, uint16_t, const std::string &, bool *switched, std::string *detail) {
  if (switched) *switched = false;
  if (detail) *detail = "Not applicable on this platform";
  return true;
}

int restore_all_drivers(std::string *detail) {
  if (detail) *detail = "Not applicable on this platform";
  return 0;
}

}  // namespace kp::desktop::win_driver

#endif  // _WIN32
