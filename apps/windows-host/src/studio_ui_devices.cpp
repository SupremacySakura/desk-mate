#include "studio_ui_internal.hpp"

#ifdef _WIN32

namespace deskmate::windows::studio_ui {

void StudioWindowController::show_device_menu(const PairedDevice& dev,
                                              float dip_x, float dip_y) {
  HMENU menu = CreatePopupMenu();
  HMENU pos_sub = CreatePopupMenu();
  if (menu == nullptr || pos_sub == nullptr) {
    if (menu) DestroyMenu(menu);
    if (pos_sub) DestroyMenu(pos_sub);
    return;
  }
  AppendMenuW(pos_sub,
              MF_STRING | (!dev.preferred_position.has_value() ? MF_CHECKED : 0),
              kCmdDevPosAuto, L"自动分配空闲侧");
  AppendMenuW(pos_sub, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(pos_sub,
              MF_STRING | (dev.preferred_position == DisplayPosition::Right
                               ? MF_CHECKED
                               : 0),
              kCmdDevPosRight, L"主屏右侧");
  AppendMenuW(pos_sub,
              MF_STRING | (dev.preferred_position == DisplayPosition::Left
                               ? MF_CHECKED
                               : 0),
              kCmdDevPosLeft, L"主屏左侧");
  AppendMenuW(pos_sub,
              MF_STRING | (dev.preferred_position == DisplayPosition::Top
                               ? MF_CHECKED
                               : 0),
              kCmdDevPosTop, L"主屏上方");
  AppendMenuW(pos_sub,
              MF_STRING | (dev.preferred_position == DisplayPosition::Bottom
                               ? MF_CHECKED
                               : 0),
              kCmdDevPosBottom, L"主屏下方");

  AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(pos_sub),
              L"默认扩展方位");

  std::uint64_t active_link = 0;
  for (const auto& s : state_.active_sessions) {
    if (s.device_id == dev.id) {
      active_link = s.link_id;
      break;
    }
  }
  const bool is_online = state_.online_device_ids.count(dev.id) != 0;
  const bool is_manual =
      state_.manually_disconnected_device_ids.count(dev.id) != 0;
  const bool is_passive =
      state_.passively_disconnected_device_ids.count(dev.id) != 0;
  if (active_link != 0) {
    AppendMenuW(menu, MF_STRING, kCmdDevDisconnect, L"断开当前连接");
  } else if (dev.allowed && (is_manual || is_passive || is_online)) {
    AppendMenuW(menu, MF_STRING, kCmdDevReconnect, L"重新连接");
  }
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(menu, MF_STRING, kCmdDevRename, L"重命名设备");
  AppendMenuW(menu, MF_STRING, kCmdDevCopyId, L"复制设备标识");
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(menu, MF_STRING, kCmdDevRemove, L"移除设备");

  const float s = dpi_scale(main_hwnd_);
  POINT pt{static_cast<LONG>(std::lround(dip_x * s)),
           static_cast<LONG>(std::lround(dip_y * s))};
  ClientToScreen(main_hwnd_, &pt);
  SetForegroundWindow(main_hwnd_);
  const UINT cmd =
      TrackPopupMenuEx(menu, TPM_RETURNCMD, pt.x, pt.y, main_hwnd_, nullptr);
  DestroyMenu(menu);

  switch (cmd) {
    case kCmdDevPosAuto:
      controller_.set_device_preferred_position(dev.id, std::nullopt);
      refresh_now();
      break;
    case kCmdDevPosRight:
      controller_.set_device_preferred_position(dev.id, DisplayPosition::Right);
      refresh_now();
      break;
    case kCmdDevPosLeft:
      controller_.set_device_preferred_position(dev.id, DisplayPosition::Left);
      refresh_now();
      break;
    case kCmdDevPosTop:
      controller_.set_device_preferred_position(dev.id, DisplayPosition::Top);
      refresh_now();
      break;
    case kCmdDevPosBottom:
      controller_.set_device_preferred_position(dev.id,
                                                DisplayPosition::Bottom);
      refresh_now();
      break;
    case kCmdDevDisconnect:
      if (active_link != 0) {
        controller_.disconnect_link(active_link);
        refresh_now();
      }
      break;
    case kCmdDevReconnect:
      controller_.reconnect_device(dev.id);
      refresh_now();
      break;
    case kCmdDevRename:
      begin_rename(dev.id, dev.display_name());
      break;
    case kCmdDevCopyId:
      copy_to_clipboard(main_hwnd_, dev.id);
      break;
    case kCmdDevRemove:
      if (renaming_device_id_ == dev.id) {
        cancel_rename();
      }
      controller_.remove_device(dev.id);
      refresh_now();
      break;
    default:
      break;
  }
}

void StudioWindowController::begin_rename(const std::string& id,
                                          const std::string& initial) {
  renaming_device_id_ = id;
  if (rename_edit_ == nullptr) {
    rename_edit_ = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"EDIT", utf8_to_wide(initial).c_str(),
        WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 100, 26, main_hwnd_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kEditRenameId)),
        GetModuleHandleW(nullptr), nullptr);
    HFONT font = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                             CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                             DEFAULT_PITCH, L"Microsoft YaHei UI");
    if (font != nullptr) {
      SendMessageW(rename_edit_, WM_SETFONT, reinterpret_cast<WPARAM>(font),
                   TRUE);
    }
  } else {
    SetWindowTextW(rename_edit_, utf8_to_wide(initial).c_str());
    ShowWindow(rename_edit_, SW_SHOW);
  }
  SetFocus(rename_edit_);
  SendMessageW(rename_edit_, EM_SETSEL, 0, -1);
  InvalidateRect(main_hwnd_, nullptr, FALSE);
}

void StudioWindowController::commit_rename() {
  if (renaming_device_id_.empty() || rename_edit_ == nullptr) {
    return;
  }
  wchar_t buf[256]{};
  GetWindowTextW(rename_edit_, buf, 256);
  controller_.rename_device(renaming_device_id_, wide_to_utf8(buf));
  cancel_rename();
  refresh_now();
}

void StudioWindowController::cancel_rename() {
  renaming_device_id_.clear();
  if (rename_edit_ != nullptr) {
    ShowWindow(rename_edit_, SW_HIDE);
  }
  InvalidateRect(main_hwnd_, nullptr, FALSE);
}

float StudioWindowController::draw_devices_tab(const RenderTarget& t, float x,
                                               float y, float w) {
  const ThemePalette& p = *t.theme;
  rename_box_valid_ = false;
  t.draw_text("已配对客户端设备", D2D1::RectF(x, y, x + w - 190.0F, y + 26.0F),
              f_ui_20_l_.Get(), p.ink);
  draw_status_badge(
      t, x + w - 178.0F, y + 2.0F,
      std::to_string(state_.paired_devices.size()) + " 台设备",
      state_.paired_devices.empty() ? Tone::Neutral : Tone::Positive,
      f_ui_11_b_.Get());
  draw_secondary_button(t, x + w - 76.0F, y - 1.0F, "↻ 刷新", f_ui_11_b_.Get(),
                        [this] {
                          controller_.refresh_devices();
                          refresh_now();
                        }, 76.0F);
  y += 28.0F;
  t.draw_text(
      "管理允许通过 USB 连接此 Windows 主机的设备；关闭授权将禁止自动接管并立即断开当前会话。",
      D2D1::RectF(x, y, x + w, y + 22.0F), f_ui_11_.Get(), p.ink_secondary);
  y += 32.0F;

  if (state_.paired_devices.empty()) {
    const D2D1_RECT_F empty = D2D1::RectF(x, y, x + w, y + 80.0F);
    t.fill_round(empty, 16.0F, p.surface);
    t.stroke_round(empty, 16.0F, p.hairline, 1.0F);
    t.draw_text("暂无已配对的客户端设备",
                D2D1::RectF(x + 18.0F, y + 16.0F, x + w - 18.0F, y + 34.0F),
                f_ui_12_b_.Get(), p.ink);
    t.draw_text(
        "使用 USB 数据线连接手机或平板并打开 DeskMate 后，设备会自动记录在这里；也可点击右上角「刷新」手动扫描。",
        D2D1::RectF(x + 18.0F, y + 38.0F, x + w - 18.0F, y + 70.0F),
        f_ui_11_.Get(), p.ink_muted);
    return y + 90.0F;
  }

  for (const auto& dev : state_.paired_devices) {
    const bool is_connected =
        state_.connected_device_ids.count(dev.id) != 0 ||
        state_.connected_device_id == dev.id;
    const bool is_online =
        is_connected || state_.online_device_ids.count(dev.id) != 0;
    const bool is_manual =
        state_.manually_disconnected_device_ids.count(dev.id) != 0;
    const bool is_passive =
        state_.passively_disconnected_device_ids.count(dev.id) != 0;
    const bool show_reconnect =
        !is_connected && dev.allowed && (is_manual || is_passive || is_online);
    const float right_reserve = show_reconnect ? 190.0F : 130.0F;
    const bool is_renaming = (renaming_device_id_ == dev.id);
    const float card_h =
        (!dev.last_resolution.empty() ? 76.0F : 62.0F) +
        (is_renaming ? 48.0F : 0.0F);
    const D2D1_RECT_F card = D2D1::RectF(x, y, x + w, y + card_h);
    t.fill_round(card, 16.0F, p.surface);

    draw_device_glyph(t, x + 16.0F, y + 14.0F, 36.0F, is_connected,
                      dev.allowed);
    t.draw_text(dev.display_name(),
                D2D1::RectF(x + 62.0F, y + 11.0F, x + w - right_reserve,
                            y + 30.0F),
                f_ui_12_b_.Get(), p.ink, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);

    float bx = x + 62.0F;
    if (is_connected) {
      bx += draw_status_badge(t, bx, y + 32.0F, "当前连接", Tone::Accent,
                              f_ui_10_b_.Get()) +
            8.0F;
    } else if (!dev.allowed) {
      bx += draw_status_badge(t, bx, y + 32.0F, "已禁止连接", Tone::Warning,
                              f_ui_10_b_.Get()) +
            8.0F;
    } else if (is_manual) {
      bx += draw_status_badge(t, bx, y + 32.0F, "已手动断开", Tone::Neutral,
                              f_ui_10_b_.Get()) +
            8.0F;
    } else if (is_passive) {
      bx += draw_status_badge(t, bx, y + 32.0F, "连接已断开", Tone::Warning,
                              f_ui_10_b_.Get()) +
            8.0F;
    } else if (is_online) {
      bx += draw_status_badge(t, bx, y + 32.0F, "USB 已接入", Tone::Positive,
                              f_ui_10_b_.Get()) +
            8.0F;
    } else {
      bx += draw_status_badge(t, bx, y + 32.0F, "未接入", Tone::Neutral,
                              f_ui_10_b_.Get()) +
            8.0F;
    }

    if (dev.preferred_position.has_value()) {
      const std::string ptxt =
          "默认" + display_position_short_label(*dev.preferred_position);
      const float pw =
          std::ceil(res_.measure(ptxt, f_ui_10_.Get()).width) + 14.0F;
      const D2D1_RECT_F pr = D2D1::RectF(bx, y + 32.0F, bx + pw, y + 54.0F);
      t.fill_round(pr, 11.0F, p.subtle);
      t.draw_text(ptxt, pr, f_ui_10_.Get(), p.ink_secondary,
                  DWRITE_TEXT_ALIGNMENT_CENTER,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
      bx += pw + 8.0F;
    }

    t.draw_text("最近连接 " +
                    SettingsStore::relative_time_text(dev.last_connected_epoch_s),
                D2D1::RectF(bx, y + 33.0F, x + w - right_reserve, y + 52.0F),
                f_ui_11_.Get(), p.ink_muted, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);

    if (!dev.last_resolution.empty()) {
      t.draw_text(
          dev.last_resolution,
          D2D1::RectF(x + 62.0F, y + 56.0F, x + w - right_reserve, y + 72.0F),
          f_mono_10_.Get(), p.ink_muted);
    }

    if (show_reconnect) {
      draw_primary_button(t, x + w - 180.0F, y + 16.0F, "重新连接",
                          f_ui_11_b_.Get(), [this, id = dev.id] {
                            controller_.reconnect_device(id);
                            refresh_now();
                          }, 74.0F);
    }

    draw_hairline_toggle(t, x + w - 98.0F, y + 20.0F, dev.allowed,
                         [this, id = dev.id, allow = !dev.allowed] {
                           controller_.set_device_allowed(id, allow);
                           refresh_now();
                         });

    const D2D1_RECT_F menu_r =
        D2D1::RectF(x + w - 46.0F, y + 17.0F, x + w - 16.0F, y + 45.0F);
    t.fill_round(menu_r, 9.0F, t.is_hovered(menu_r) ? p.hover : p.subtle);
    t.stroke_round(menu_r, 9.0F, p.hairline, 1.0F);
    t.draw_text("···", menu_r, f_ui_11_b_.Get(), p.ink_secondary,
                DWRITE_TEXT_ALIGNMENT_CENTER,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    t.add_hit(menu_r, [this, dev, menu_r] {
      show_device_menu(dev, menu_r.left, menu_r.bottom + 2.0F);
    });

    if (is_renaming) {
      const float ry = y + (!dev.last_resolution.empty() ? 76.0F : 62.0F);
      t.line(x, ry, x + w, ry, p.soft_hairline, 1.0F);
      t.fill_rect(
          D2D1::RectF(x + 1.0F, ry + 0.5F, x + w - 1.0F, y + card_h - 1.0F),
          p.subtle);
      rename_box_rect_ =
          D2D1::RectF(x + 16.0F, ry + 10.0F, x + w - 160.0F, ry + 38.0F);
      rename_box_valid_ = true;
      draw_primary_button(t, x + w - 148.0F, ry + 8.0F, "保存",
                          f_ui_11_b_.Get(), [this] { commit_rename(); }, 62.0F);
      draw_secondary_button(t, x + w - 78.0F, ry + 9.0F, "取消",
                            f_ui_11_b_.Get(), [this] { cancel_rename(); },
                            62.0F);
    }

    t.stroke_round(card, 16.0F, is_connected ? p.accent_border : p.hairline,
                   is_connected ? 1.4F : 1.0F);
    y += card_h + 10.0F;
  }
  return y;
}

}  // namespace deskmate::windows::studio_ui

#endif
