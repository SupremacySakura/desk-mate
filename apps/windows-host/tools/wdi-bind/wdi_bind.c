/*
 * wdi-bind: Standalone Windows WinUSB driver binder for DeskMate AOA devices.
 *
 * Built against libwdi (https://github.com/pbatard/libwdi).
 * This standalone helper executable is licensed under the GNU Lesser General
 * Public License v3.0 or later (LGPL-3.0-or-later) so it remains cleanly
 * separated from the DeskMate host executable.
 *
 * Whitelist guarantee:
 *   Only binds WinUSB to Android Open Accessory (AOA) devices matching
 *   VID 0x18D1 and PID 0x2D00..0x2D05 (and Interface 0 / MI_00 for composite
 *   devices). It never touches HDC (12D1:5000), MTP, or unrelated USB devices.
 *
 * Windows 10/11 inbox WinUSB strategy:
 *   Uses libwdi's external_inf mode with a Windows 10/11 inbox WinUSB INF
 *   template (Include=winusb.inf, Needs=WINUSB.NT, AddService=WinUSB,
 *   DeviceInterfaceGUIDs=%DeviceGUID%) and WDI_CDC's binary-free .cat list so
 *   no legacy Win7/8 WDK co-installer DLLs are required while still installing
 *   genuine WinUSB.sys with self-signed catalog verification.
 */

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "libwdi.h"

/* IMPORTANT: Keep LF (\n) line endings only! Upstream libwdi's
 * wdi_tokenize_file() opens the template with fopen(src, "r") (text mode) and
 * checks fread(buf, 1, ftell_size, fd) == ftell_size, which fails if any \r\n
 * is stripped during text-mode read. libwdi converts \n -> \r\n when writing
 * the final UTF-16 .inf. */
static const char kWin10WinUsbInfTemplate[] =
    "; #INF_FILENAME#\n"
    "; DeskMate Windows 10/11 inbox WinUSB driver (libwdi)\n"
    "[Strings]\n"
    "DeviceName = \"#DEVICE_DESCRIPTION#\"\n"
    "VendorName = \"#DEVICE_MANUFACTURER#\"\n"
    "SourceName = \"#DEVICE_DESCRIPTION# Install Disk\"\n"
    "DeviceID   = \"#DEVICE_HARDWARE_ID#\"\n"
    "DeviceGUID = \"#DEVICE_INTERFACE_GUID#\"\n"
    "\n"
    "[Version]\n"
    "Signature   = \"$Windows NT$\"\n"
    "Class       = \"USBDevice\"\n"
    "ClassGuid   = {88bae032-5a81-49f0-bc3d-a4ff138216d6}\n"
    "Provider    = \"DeskMate (libwdi)\"\n"
    "CatalogFile = #CAT_FILENAME#\n"
    "DriverVer   = #DRIVER_DATE#, 10.0.0.0\n"
    "\n"
    "[ClassInstall32]\n"
    "Addreg = WinUSBDeviceClassReg\n"
    "\n"
    "[WinUSBDeviceClassReg]\n"
    "HKR,,,0,\"Universal Serial Bus devices\"\n"
    "HKR,,Icon,,-20\n"
    "\n"
    "[Manufacturer]\n"
    "%VendorName% = libusbDevice_WinUSB,NTamd64,NTarm64\n"
    "\n"
    "[libusbDevice_WinUSB.NTamd64]\n"
    "%DeviceName% = USB_Install, USB\\%DeviceID%\n"
    "\n"
    "[libusbDevice_WinUSB.NTarm64]\n"
    "%DeviceName% = USB_Install, USB\\%DeviceID%\n"
    "\n"
    "[USB_Install]\n"
    "Include = winusb.inf\n"
    "Needs   = WINUSB.NT\n"
    "\n"
    "[USB_Install.Services]\n"
    "Include    = winusb.inf\n"
    "AddService = WinUSB,0x00000002,WinUSB_ServiceInstall\n"
    "\n"
    "[WinUSB_ServiceInstall]\n"
    "DisplayName   = \"WinUSB - Kernel Driver #DRIVER_DATE# 10.0.0.0\"\n"
    "ServiceType   = 1\n"
    "StartType     = 3\n"
    "ErrorControl  = 1\n"
    "ServiceBinary = %12%\\WinUSB.sys\n"
    "\n"
    "[USB_Install.Wdf]\n"
    "KmdfService = WINUSB, WinUsb_Install\n"
    "\n"
    "[WinUSB_Install]\n"
    "KmdfLibraryVersion = 1.11\n"
    "\n"
    "[USB_Install.HW]\n"
    "AddReg = #USE_DEVICE_INTERFACE_GUID#\n"
    "\n"
    "[NoDeviceInterfaceGUID]\n"
    "\n"
    "[AddDeviceInterfaceGUID]\n"
    "HKR,,DeviceInterfaceGUIDs,0x10000,%DeviceGUID%\n"
    "\n"
    "[USB_Install.NTamd64.CoInstallers]\n"
    ";\n"
    "\n"
    "[USB_Install.NTarm64.CoInstallers]\n"
    ";\n";

static int ascii_ieq(const char* a, const char* b) {
  if (a == NULL || b == NULL) {
    return 0;
  }
  while (*a && *b) {
    if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) {
      return 0;
    }
    ++a;
    ++b;
  }
  return *a == '\0' && *b == '\0';
}

static int is_supported_driver(const char* drv) {
  if (drv == NULL || drv[0] == '\0') {
    return 0;
  }
  return ascii_ieq(drv, "WinUSB") || ascii_ieq(drv, "libusbK") ||
         ascii_ieq(drv, "libusb0") || ascii_ieq(drv, "UsbDk");
}

static int is_whitelisted_aoa_device(const struct wdi_device_info* dev) {
  if (dev == NULL) {
    return 0;
  }
  if (dev->vid != 0x18D1 || dev->pid < 0x2D00 || dev->pid > 0x2D05) {
    return 0;
  }
  if (dev->is_composite) {
    return dev->mi == 0;
  }
  /* Skip the composite parent itself (usbccgp); bind its MI_00 child instead. */
  if (dev->driver != NULL && ascii_ieq(dev->driver, "usbccgp")) {
    return 0;
  }
  return 1;
}

static int wide_to_utf8(const wchar_t* wide, char* out, size_t out_cap) {
  if (wide == NULL || out == NULL || out_cap == 0) {
    return 0;
  }
  int needed =
      WideCharToMultiByte(CP_UTF8, 0, wide, -1, out, (int)out_cap, NULL, NULL);
  if (needed <= 0) {
    out[0] = '\0';
    return 0;
  }
  return 1;
}

static int write_text_file_w(const wchar_t* path, const char* text) {
  if (path == NULL || path[0] == L'\0' || text == NULL) {
    return 0;
  }
  FILE* fp = _wfopen(path, L"wb");
  if (fp == NULL) {
    return 0;
  }
  size_t len = strlen(text);
  size_t written = fwrite(text, 1, len, fp);
  fclose(fp);
  return written == len;
}

static void write_result_file_w(const wchar_t* path, const char* utf8_msg) {
  (void)write_text_file_w(path, utf8_msg);
}

static void remove_dir_recursive_w(const wchar_t* dir) {
  if (dir == NULL || dir[0] == L'\0') {
    return;
  }
  wchar_t pattern[MAX_PATH * 2];
  int plen = _snwprintf(pattern, sizeof(pattern) / sizeof(pattern[0]),
                        L"%ls\\*", dir);
  if (plen <= 0 || (size_t)plen >= sizeof(pattern) / sizeof(pattern[0])) {
    return;
  }
  WIN32_FIND_DATAW ffd;
  HANDLE hfind = FindFirstFileW(pattern, &ffd);
  if (hfind != INVALID_HANDLE_VALUE) {
    do {
      if (wcscmp(ffd.cFileName, L".") == 0 ||
          wcscmp(ffd.cFileName, L"..") == 0) {
        continue;
      }
      wchar_t child[MAX_PATH * 2];
      int clen = _snwprintf(child, sizeof(child) / sizeof(child[0]),
                            L"%ls\\%ls", dir, ffd.cFileName);
      if (clen <= 0 || (size_t)clen >= sizeof(child) / sizeof(child[0])) {
        continue;
      }
      if ((ffd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        remove_dir_recursive_w(child);
      } else {
        SetFileAttributesW(child, FILE_ATTRIBUTE_NORMAL);
        DeleteFileW(child);
      }
    } while (FindNextFileW(hfind, &ffd));
    FindClose(hfind);
  }
  RemoveDirectoryW(dir);
}

static void print_usage(void) {
  printf(
      "DeskMate WinUSB Driver Binder (libwdi, LGPL-3.0)\n"
      "Usage:\n"
      "  wdi-bind.exe --auto-aoa [--timeout-ms N] [--result-file PATH]\n"
      "Exit codes:\n"
      "  0  Bound WinUSB successfully (or already bound)\n"
      "  2  No AOA device (18D1:2D00..2D05) detected\n"
      "  1  Error during driver preparation or installation\n");
}

int main(void) {
  int argc = 0;
  LPWSTR* argv_w = CommandLineToArgvW(GetCommandLineW(), &argc);
  if (argv_w == NULL) {
    fprintf(stderr, "无法解析命令行参数。\n");
    return 1;
  }

  int auto_aoa = 0;
  DWORD timeout_ms = 45000;
  const wchar_t* result_file = NULL;

  for (int i = 1; i < argc; ++i) {
    if (wcscmp(argv_w[i], L"--auto-aoa") == 0) {
      auto_aoa = 1;
    } else if (wcscmp(argv_w[i], L"--timeout-ms") == 0 && i + 1 < argc) {
      unsigned long v = wcstoul(argv_w[++i], NULL, 10);
      if (v >= 5000 && v <= 180000) {
        timeout_ms = (DWORD)v;
      }
    } else if (wcscmp(argv_w[i], L"--result-file") == 0 && i + 1 < argc) {
      result_file = argv_w[++i];
    } else if (wcscmp(argv_w[i], L"--help") == 0 ||
               wcscmp(argv_w[i], L"-h") == 0) {
      print_usage();
      LocalFree(argv_w);
      return 0;
    }
  }

  if (!auto_aoa) {
    print_usage();
    LocalFree(argv_w);
    return 1;
  }

  struct wdi_options_create_list cl_opts;
  memset(&cl_opts, 0, sizeof(cl_opts));
  cl_opts.list_all = TRUE;
  cl_opts.list_hubs = FALSE;
  cl_opts.trim_whitespaces = TRUE;

  struct wdi_device_info* list = NULL;
  int rc = wdi_create_list(&list, &cl_opts);
  if (rc == WDI_ERROR_NO_DEVICE) {
    const char* msg =
        "未检测到处于 AOA 配件模式（18D1:2D0x）的设备；请连接数据线并在平板上允许 USB 配件。";
    write_result_file_w(result_file, msg);
    fprintf(stderr, "%s\n", msg);
    LocalFree(argv_w);
    return 2;
  }
  if (rc != WDI_SUCCESS) {
    char msg[256];
    snprintf(msg, sizeof(msg), "枚举 USB 设备失败：%s", wdi_strerror(rc));
    write_result_file_w(result_file, msg);
    fprintf(stderr, "%s\n", msg);
    LocalFree(argv_w);
    return 1;
  }

  wchar_t temp_root_w[MAX_PATH] = {0};
  DWORD temp_len = GetTempPathW(MAX_PATH, temp_root_w);
  if (temp_len == 0 || temp_len >= MAX_PATH) {
    wcscpy(temp_root_w, L".\\");
  }
  unsigned long pid = (unsigned long)GetCurrentProcessId();
  wchar_t extract_dir_w[MAX_PATH * 2] = {0};
  wchar_t tpl_dir_w[MAX_PATH * 2] = {0};
  _snwprintf(extract_dir_w, sizeof(extract_dir_w) / sizeof(extract_dir_w[0]),
             L"%lsdeskmate_wdi_%lu", temp_root_w, pid);
  _snwprintf(tpl_dir_w, sizeof(tpl_dir_w) / sizeof(tpl_dir_w[0]),
             L"%lsdeskmate_wdi_tpl_%lu", temp_root_w, pid);
  CreateDirectoryW(extract_dir_w, NULL);
  CreateDirectoryW(tpl_dir_w, NULL);

  char extract_dir_utf8[MAX_PATH * 4] = {0};
  int exit_code = 1;
  if (!wide_to_utf8(extract_dir_w, extract_dir_utf8,
                    sizeof(extract_dir_utf8))) {
    const char* msg = "无法转换临时目录路径为 UTF-8。";
    write_result_file_w(result_file, msg);
    fprintf(stderr, "%s\n", msg);
    wdi_destroy_list(list);
    remove_dir_recursive_w(tpl_dir_w);
    remove_dir_recursive_w(extract_dir_w);
    LocalFree(argv_w);
    return 1;
  }

  int matched_count = 0;
  int bound_count = 0;
  int already_ok_count = 0;
  char last_err[512] = {0};

  for (struct wdi_device_info* dev = list; dev != NULL; dev = dev->next) {
    if (!is_whitelisted_aoa_device(dev)) {
      continue;
    }
    ++matched_count;
    if (is_supported_driver(dev->driver)) {
      ++already_ok_count;
      continue;
    }

    char inf_name[96];
    snprintf(inf_name, sizeof(inf_name), "deskmate_aoa_%04x_%04x_mi%02x.inf",
             (unsigned)dev->vid, (unsigned)dev->pid,
             dev->is_composite ? (unsigned)dev->mi : 0U);

    wchar_t inf_name_w[96];
    _snwprintf(inf_name_w, sizeof(inf_name_w) / sizeof(inf_name_w[0]),
               L"deskmate_aoa_%04x_%04x_mi%02x.inf", (unsigned)dev->vid,
               (unsigned)dev->pid, dev->is_composite ? (unsigned)dev->mi : 0U);

    wchar_t tpl_path_w[MAX_PATH * 2];
    _snwprintf(tpl_path_w, sizeof(tpl_path_w) / sizeof(tpl_path_w[0]),
               L"%ls\\%ls", tpl_dir_w, inf_name_w);
    char tpl_path_utf8[MAX_PATH * 4] = {0};
    if (!wide_to_utf8(tpl_path_w, tpl_path_utf8, sizeof(tpl_path_utf8)) ||
        !write_text_file_w(tpl_path_w, kWin10WinUsbInfTemplate)) {
      snprintf(last_err, sizeof(last_err), "无法写入临时 WinUSB INF 模板：%s",
               tpl_path_utf8);
      continue;
    }

    struct wdi_options_prepare_driver pd_opts;
    memset(&pd_opts, 0, sizeof(pd_opts));
    /* Use WDI_CDC only for its binary-free .cat list while external_inf
     * supplies our Windows 10/11 inbox WinUSB.sys INF template. */
    pd_opts.driver_type = WDI_CDC;
    pd_opts.external_inf = TRUE;
    pd_opts.vendor_name = "DeskMate (WinUSB)";

    rc = wdi_prepare_driver(dev, extract_dir_utf8, tpl_path_utf8, &pd_opts);
    if (rc != WDI_SUCCESS) {
      snprintf(last_err, sizeof(last_err),
               "准备 WinUSB 驱动包失败 (%04X:%04X): %s", (unsigned)dev->vid,
               (unsigned)dev->pid, wdi_strerror(rc));
      continue;
    }

    struct wdi_options_install_driver id_opts;
    memset(&id_opts, 0, sizeof(id_opts));
    id_opts.hWnd = NULL;
    id_opts.install_filter_driver = FALSE;
    id_opts.pending_install_timeout = timeout_ms;

    rc = wdi_install_driver(dev, extract_dir_utf8, inf_name, &id_opts);
    if (rc != WDI_SUCCESS) {
      snprintf(last_err, sizeof(last_err),
               "安装 WinUSB 驱动失败 (%04X:%04X): %s", (unsigned)dev->vid,
               (unsigned)dev->pid, wdi_strerror(rc));
      continue;
    }
    ++bound_count;
  }

  wdi_destroy_list(list);

  if (matched_count == 0) {
    const char* msg =
        "未检测到处于 AOA 配件模式（18D1:2D0x）的设备；请确认数据线已连接并在平板上点击「允许访问 USB 配件」。";
    write_result_file_w(result_file, msg);
    fprintf(stderr, "%s\n", msg);
    exit_code = 2;
  } else if (bound_count > 0) {
    char msg[256];
    snprintf(msg, sizeof(msg),
             "已成功为 %d 个 AOA 配件接口绑定 WinUSB 驱动，正在自动重连…",
             bound_count);
    write_result_file_w(result_file, msg);
    printf("%s\n", msg);
    exit_code = 0;
  } else if (already_ok_count > 0 && last_err[0] == '\0') {
    const char* msg = "检测到 AOA 配件已绑定 WinUSB 驱动，正在尝试重新连接…";
    write_result_file_w(result_file, msg);
    printf("%s\n", msg);
    exit_code = 0;
  } else {
    if (last_err[0] == '\0') {
      snprintf(last_err, sizeof(last_err),
               "WinUSB 驱动绑定未完成，请重试或改用 Zadig。");
    }
    write_result_file_w(result_file, last_err);
    fprintf(stderr, "%s\n", last_err);
    exit_code = 1;
  }

  remove_dir_recursive_w(tpl_dir_w);
  remove_dir_recursive_w(extract_dir_w);
  LocalFree(argv_w);
  return exit_code;
}
