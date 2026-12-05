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

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

static int write_text_file(const char* path, const char* text) {
  if (path == NULL || path[0] == '\0' || text == NULL) {
    return 0;
  }
  FILE* fp = fopen(path, "wb");
  if (fp == NULL) {
    return 0;
  }
  size_t len = strlen(text);
  size_t written = fwrite(text, 1, len, fp);
  fclose(fp);
  return written == len;
}

static void write_result_file(const char* path, const char* utf8_msg) {
  (void)write_text_file(path, utf8_msg);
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

int main(int argc, char** argv) {
  int auto_aoa = 0;
  DWORD timeout_ms = 45000;
  const char* result_file = NULL;

  for (int i = 1; i < argc; ++i) {
    if (strcmp(argv[i], "--auto-aoa") == 0) {
      auto_aoa = 1;
    } else if (strcmp(argv[i], "--timeout-ms") == 0 && i + 1 < argc) {
      unsigned long v = strtoul(argv[++i], NULL, 10);
      if (v >= 5000 && v <= 180000) {
        timeout_ms = (DWORD)v;
      }
    } else if (strcmp(argv[i], "--result-file") == 0 && i + 1 < argc) {
      result_file = argv[++i];
    } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
      print_usage();
      return 0;
    }
  }

  if (!auto_aoa) {
    print_usage();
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
    write_result_file(result_file, msg);
    fprintf(stderr, "%s\n", msg);
    return 2;
  }
  if (rc != WDI_SUCCESS) {
    char msg[256];
    snprintf(msg, sizeof(msg), "枚举 USB 设备失败：%s", wdi_strerror(rc));
    write_result_file(result_file, msg);
    fprintf(stderr, "%s\n", msg);
    return 1;
  }

  char temp_root[MAX_PATH] = {0};
  if (GetTempPathA(MAX_PATH, temp_root) == 0) {
    strcpy(temp_root, ".");
  }
  unsigned long pid = (unsigned long)GetCurrentProcessId();
  char extract_dir[MAX_PATH] = {0};
  char tpl_dir[MAX_PATH] = {0};
  snprintf(extract_dir, sizeof(extract_dir), "%sdeskmate_wdi_%lu", temp_root,
           pid);
  snprintf(tpl_dir, sizeof(tpl_dir), "%sdeskmate_wdi_tpl_%lu", temp_root, pid);
  CreateDirectoryA(tpl_dir, NULL);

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

    char tpl_path[MAX_PATH];
    snprintf(tpl_path, sizeof(tpl_path), "%s\\%s", tpl_dir, inf_name);
    if (!write_text_file(tpl_path, kWin10WinUsbInfTemplate)) {
      snprintf(last_err, sizeof(last_err), "无法写入临时 WinUSB INF 模板：%s",
               tpl_path);
      continue;
    }

    struct wdi_options_prepare_driver pd_opts;
    memset(&pd_opts, 0, sizeof(pd_opts));
    /* Use WDI_CDC only for its binary-free .cat list while external_inf
     * supplies our Windows 10/11 inbox WinUSB.sys INF template. */
    pd_opts.driver_type = WDI_CDC;
    pd_opts.external_inf = TRUE;
    pd_opts.vendor_name = "DeskMate (WinUSB)";

    rc = wdi_prepare_driver(dev, extract_dir, tpl_path, &pd_opts);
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

    rc = wdi_install_driver(dev, extract_dir, inf_name, &id_opts);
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
    write_result_file(result_file, msg);
    fprintf(stderr, "%s\n", msg);
    return 2;
  }

  if (bound_count > 0) {
    char msg[256];
    snprintf(msg, sizeof(msg),
             "已成功为 %d 个 AOA 配件接口绑定 WinUSB 驱动，正在自动重连…",
             bound_count);
    write_result_file(result_file, msg);
    printf("%s\n", msg);
    return 0;
  }

  if (already_ok_count > 0 && last_err[0] == '\0') {
    const char* msg = "检测到 AOA 配件已绑定 WinUSB 驱动，正在尝试重新连接…";
    write_result_file(result_file, msg);
    printf("%s\n", msg);
    return 0;
  }

  if (last_err[0] == '\0') {
    snprintf(last_err, sizeof(last_err), "WinUSB 驱动绑定未完成，请重试或改用 Zadig。");
  }
  write_result_file(result_file, last_err);
  fprintf(stderr, "%s\n", last_err);
  return 1;
}
