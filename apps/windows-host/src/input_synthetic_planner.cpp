#include "deskmate/windows/input_injector.hpp"

#include <algorithm>
#include <cstddef>
#include <map>
#include <string>
#include <vector>

namespace deskmate::windows {

const char* touch_mode_id(TouchInputMode mode) noexcept {
  switch (mode) {
    case TouchInputMode::NativeTouch:
      return "native_touch";
    case TouchInputMode::VirtualTrackpad:
      return "virtual_trackpad";
    case TouchInputMode::CompatibleGestures:
      return "compatible_gestures";
    case TouchInputMode::SingleTouchOnly:
      return "single_touch_only";
    case TouchInputMode::GameTouch:
      return "game_touch";
  }
  return "compatible_gestures";
}

TouchInputMode touch_mode_from_id(const std::string& id) noexcept {
  if (id == "native_touch") {
    return TouchInputMode::NativeTouch;
  }
  if (id == "virtual_trackpad") {
    return TouchInputMode::VirtualTrackpad;
  }
  if (id == "single_touch_only") {
    return TouchInputMode::SingleTouchOnly;
  }
  if (id == "game_touch") {
    return TouchInputMode::GameTouch;
  }
  return TouchInputMode::CompatibleGestures;
}

std::string touch_mode_display_name(TouchInputMode mode) {
  switch (mode) {
    case TouchInputMode::NativeTouch:
      return "原生屏幕触控 (实验性)";
    case TouchInputMode::VirtualTrackpad:
      return "虚拟触控板";
    case TouchInputMode::CompatibleGestures:
      return "兼容手势映射";
    case TouchInputMode::SingleTouchOnly:
      return "仅单点触控";
    case TouchInputMode::GameTouch:
      return "触屏游戏模式（卡牌/策略直控）";
  }
  return "兼容手势映射";
}

std::string touch_mode_short_label(TouchInputMode mode) {
  switch (mode) {
    case TouchInputMode::NativeTouch:
      return "原生触控";
    case TouchInputMode::VirtualTrackpad:
      return "虚拟触控板";
    case TouchInputMode::CompatibleGestures:
      return "兼容手势";
    case TouchInputMode::SingleTouchOnly:
      return "仅单点触控";
    case TouchInputMode::GameTouch:
      return "触屏游戏";
  }
  return "兼容手势";
}

std::string touch_mode_summary_text(TouchInputMode mode) {
  switch (mode) {
    case TouchInputMode::NativeTouch:
      return "将客户端触点通过 Windows 触摸注入传给应用，支持最多 10 个独立触点；不可用时自动采用兼容手势映射。";
    case TouchInputMode::VirtualTrackpad:
      return "与键鼠模式同款物理触控板引擎：支持单指精准移动/轻拍拖拽、双指 120 Hz 惯性滚动/右键/捏合与三指拖移手势。";
    case TouchInputMode::CompatibleGestures:
      return "将客户端触控映射为鼠标操作与 Windows 系统快捷键。";
    case TouchInputMode::SingleTouchOnly:
      return "保留单指点击和拖动，关闭多指手势。";
    case TouchInputMode::GameTouch:
      return "无需鼠标先移到副屏，落指零延迟绝对定位左键点击/拖拽，内置最小按压保底防漏点，并关闭三/四指系统手势防误切桌面。";
  }
  return {};
}

std::vector<TouchGestureRow> touch_mode_gesture_rows(TouchInputMode mode) {
  if (mode == TouchInputMode::GameTouch) {
    return {
        {"单指", "落指即精准左键点击/拖拽（自动跨屏直达，防 60 FPS 游戏漏点）"},
        {"双指轻点", "在双指中点触发鼠标右键（取消选牌/查看详情）"},
        {"双指滑动", "在当前位置平滑滚轮滚动（缩放视野/列表翻页）"},
        {"三指 / 四指", "已禁用系统快捷键，避免游戏中误切桌面"},
    };
  }
  if (mode != TouchInputMode::CompatibleGestures) {
    return {};
  }
  return {
      {"单指", "点击、拖动与指针移动"},
      {"双指", "滚动、右键与前台应用缩放（Ctrl+/-）"},
      {"三指 / 四指", "虚拟桌面切换、任务视图与显示桌面"},
  };
}

std::vector<std::string> touch_mode_trackpad_guidance(TouchInputMode mode) {
  if (mode != TouchInputMode::VirtualTrackpad) {
    return {};
  }
  return {
      "单指相对移动/轻点左键/双击轻拍拖拽，双指轻点右键、惯性滚动与捏合缩放，三指拖移与系统手势。",
      "可在平板端「系统设置 → 触控板指针/滚动速度」中实时调校灵敏度。",
  };
}

TouchCapabilityStatus describe_touch_capability(TouchInputMode mode,
                                                  bool native_available) {
  switch (mode) {
    case TouchInputMode::NativeTouch:
      if (native_available) {
        return {true, false, "Windows 原生触摸注入 (最多 10 触点)",
                "已启用 Windows 合成指针 / 原生多点触控注入通路。"};
      }
      return {false, true, "兼容手势映射（回退）",
              "当前环境未初始化 Windows 触摸注入，已自动回退为兼容手势映射。"};
    case TouchInputMode::VirtualTrackpad:
      return {native_available, false, "相对触控板手势映射",
              "使用相对指针移动 + 长按拖拽锁存与系统桌面手势。"};
    case TouchInputMode::CompatibleGestures:
      return {native_available, false, "兼容手势映射",
              "使用 SendInput 鼠标/滚轮事件与系统快捷键执行单指与多指操作。"};
    case TouchInputMode::SingleTouchOnly:
      return {native_available, false, "仅单点触控",
              "仅处理主触点点击与拖动，忽略多指手势。"};
    case TouchInputMode::GameTouch:
      return {native_available, false, "触屏游戏直控（鼠标绝对定位）",
              "单指零延迟左键点击/拖拽与 28 ms 防漏点保底，双指右键/滚轮，已禁用三/四指系统手势。"};
  }
  return {};
}

SyntheticPoint to_synthetic_pointer_pixel(
    int screen_x, int screen_y, const DesktopRect& virtual_bounds) noexcept {
  return {screen_x - virtual_bounds.left, screen_y - virtual_bounds.top};
}

bool virtual_bounds_changed(const DesktopRect& prev,
                            const DesktopRect& curr) noexcept {
  return prev.left != curr.left || prev.top != curr.top ||
         prev.width != curr.width || prev.height != curr.height;
}

std::vector<SyntheticTouchFrameItem> plan_synthetic_touch_frame(
    const std::map<int, TouchContactSample>& prev_contacts,
    const std::vector<TouchContactSample>& next_contacts,
    int& primary_contact_id, const DesktopRect& virtual_bounds, bool canceled) {
  constexpr std::uint32_t kPtrFlagNew = 0x00000001U;
  constexpr std::uint32_t kPtrFlagInRange = 0x00000002U;
  constexpr std::uint32_t kPtrFlagInContact = 0x00000004U;
  constexpr std::uint32_t kPtrFlagFirstButton = 0x00000010U;
  constexpr std::uint32_t kPtrFlagPrimary = 0x00002000U;
  constexpr std::uint32_t kPtrFlagCanceled = 0x00008000U;
  constexpr std::uint32_t kPtrFlagDown = 0x00010000U;
  constexpr std::uint32_t kPtrFlagUpdate = 0x00020000U;
  constexpr std::uint32_t kPtrFlagUp = 0x00040000U;
  constexpr std::int32_t kBtnChangeNone = 0;
  constexpr std::int32_t kBtnChangeFirstDown = 1;
  constexpr std::int32_t kBtnChangeFirstUp = 2;
  constexpr std::size_t kMaxContacts = 10U;

  std::vector<SyntheticTouchFrameItem> items;
  if (canceled) {
    items.reserve(std::min<std::size_t>(kMaxContacts, prev_contacts.size()));
    for (const auto& [old_id, old_sample] : prev_contacts) {
      if (items.size() >= kMaxContacts) {
        break;
      }
      const SyntheticPoint pt = to_synthetic_pointer_pixel(
          old_sample.screen_x, old_sample.screen_y, virtual_bounds);
      SyntheticTouchFrameItem item{};
      item.pointer_id = static_cast<std::uint32_t>(old_id);
      item.pointer_flags = kPtrFlagUp | kPtrFlagCanceled;
      if (old_id == primary_contact_id) {
        item.pointer_flags |= kPtrFlagPrimary;
      }
      item.button_change_type = kBtnChangeFirstUp;
      item.x = pt.x;
      item.y = pt.y;
      item.contact_left = pt.x - 2;
      item.contact_top = pt.y - 2;
      item.contact_right = pt.x + 2;
      item.contact_bottom = pt.y + 2;
      items.push_back(item);
    }
    primary_contact_id = -1;
    return items;
  }

  std::vector<TouchContactSample> active;
  active.reserve(std::min<std::size_t>(kMaxContacts, next_contacts.size()));
  for (const auto& c : next_contacts) {
    if (active.size() >= kMaxContacts) {
      break;
    }
    const bool dup = std::any_of(active.begin(), active.end(),
                                 [&](const TouchContactSample& s) {
                                   return s.id == c.id;
                                 });
    if (!dup) {
      active.push_back(c);
    }
  }
  auto is_active = [&](int cid) {
    return std::any_of(active.begin(), active.end(),
                       [&](const TouchContactSample& s) {
                         return s.id == cid;
                       });
  };

  int frame_primary_id = -1;
  if (primary_contact_id >= 0 &&
      (prev_contacts.count(primary_contact_id) != 0 ||
       is_active(primary_contact_id))) {
    frame_primary_id = primary_contact_id;
  } else if (!active.empty()) {
    primary_contact_id = active.front().id;
    frame_primary_id = primary_contact_id;
  } else {
    primary_contact_id = -1;
  }

  items.reserve(std::min<std::size_t>(kMaxContacts,
                                      active.size() + prev_contacts.size()));
  for (const auto& c : active) {
    const bool existed = prev_contacts.count(c.id) != 0;
    const SyntheticPoint pt =
        to_synthetic_pointer_pixel(c.screen_x, c.screen_y, virtual_bounds);
    SyntheticTouchFrameItem item{};
    item.pointer_id = static_cast<std::uint32_t>(c.id);
    if (!existed) {
      item.pointer_flags = kPtrFlagNew | kPtrFlagInRange | kPtrFlagInContact |
                           kPtrFlagDown | kPtrFlagFirstButton;
      item.button_change_type = kBtnChangeFirstDown;
    } else {
      item.pointer_flags = kPtrFlagInRange | kPtrFlagInContact |
                           kPtrFlagUpdate | kPtrFlagFirstButton;
      item.button_change_type = kBtnChangeNone;
    }
    if (c.id == frame_primary_id) {
      item.pointer_flags |= kPtrFlagPrimary;
    }
    item.x = pt.x;
    item.y = pt.y;
    item.contact_left = pt.x - 2;
    item.contact_top = pt.y - 2;
    item.contact_right = pt.x + 2;
    item.contact_bottom = pt.y + 2;
    items.push_back(item);
  }

  for (const auto& [old_id, old_sample] : prev_contacts) {
    if (items.size() >= kMaxContacts) {
      break;
    }
    if (is_active(old_id)) {
      continue;
    }
    const SyntheticPoint pt = to_synthetic_pointer_pixel(
        old_sample.screen_x, old_sample.screen_y, virtual_bounds);
    SyntheticTouchFrameItem item{};
    item.pointer_id = static_cast<std::uint32_t>(old_id);
    item.pointer_flags = kPtrFlagUp;
    if (old_id == frame_primary_id) {
      item.pointer_flags |= kPtrFlagPrimary;
    }
    item.button_change_type = kBtnChangeFirstUp;
    item.x = pt.x;
    item.y = pt.y;
    item.contact_left = pt.x - 2;
    item.contact_top = pt.y - 2;
    item.contact_right = pt.x + 2;
    item.contact_bottom = pt.y + 2;
    items.push_back(item);
  }

  if (active.empty()) {
    primary_contact_id = -1;
  } else if (!is_active(primary_contact_id)) {
    primary_contact_id = active.front().id;
  }
  return items;
}

std::vector<SyntheticPenFrameSpec> plan_synthetic_pen_frames(
    bool prev_in_range, bool prev_in_contact, const PenContactSample& sample) {
  using deskmate::protocol::PenPhase;
  constexpr std::uint32_t kPtrFlagNew = 0x00000001U;
  constexpr std::uint32_t kPtrFlagInRange = 0x00000002U;
  constexpr std::uint32_t kPtrFlagInContact = 0x00000004U;
  constexpr std::uint32_t kPtrFlagFirstButton = 0x00000010U;
  constexpr std::uint32_t kPtrFlagSecondButton = 0x00000020U;
  constexpr std::uint32_t kPtrFlagPrimary = 0x00002000U;
  constexpr std::uint32_t kPtrFlagCanceled = 0x00008000U;
  constexpr std::uint32_t kPtrFlagDown = 0x00010000U;
  constexpr std::uint32_t kPtrFlagUpdate = 0x00020000U;
  constexpr std::uint32_t kPtrFlagUp = 0x00040000U;
  constexpr std::int32_t kBtnChangeNone = 0;
  constexpr std::int32_t kBtnChangeFirstDown = 1;
  constexpr std::int32_t kBtnChangeFirstUp = 2;
  constexpr std::uint32_t kPenFlagBarrel = 0x00000001U;
  constexpr std::uint32_t kPenFlagInverted = 0x00000002U;
  constexpr std::uint32_t kPenFlagEraser = 0x00000004U;
  constexpr std::uint32_t kPenMaskPressure = 0x00000001U;
  constexpr std::uint32_t kPenMaskRotation = 0x00000002U;
  constexpr std::uint32_t kPenMaskTiltX = 0x00000004U;
  constexpr std::uint32_t kPenMaskTiltY = 0x00000008U;

  std::vector<SyntheticPenFrameSpec> steps;
  auto make_step = [&](std::uint32_t pflags, std::int32_t button_change,
                       bool next_in_range, bool next_in_contact,
                       std::uint32_t pressure) {
    SyntheticPenFrameSpec spec{};
    if (sample.barrel && next_in_range) {
      pflags |= kPtrFlagSecondButton;
    }
    spec.pointer_flags = pflags | kPtrFlagPrimary;
    std::uint32_t pen_flags = 0U;
    if (sample.barrel) pen_flags |= kPenFlagBarrel;
    if (sample.inverted) pen_flags |= kPenFlagInverted;
    if (sample.eraser) pen_flags |= kPenFlagEraser;
    spec.pen_flags = pen_flags;
    std::uint32_t pen_mask =
        kPenMaskPressure | kPenMaskTiltX | kPenMaskTiltY;
    if (sample.rotation != 0U) {
      pen_mask |= kPenMaskRotation;
    }
    spec.pen_mask = pen_mask;
    spec.pressure = next_in_contact ? std::min<std::uint32_t>(1024U, pressure)
                                    : 0U;
    spec.rotation = sample.rotation % 360U;
    spec.tilt_x = std::clamp<std::int32_t>(sample.tilt_x, -90, 90);
    spec.tilt_y = std::clamp<std::int32_t>(sample.tilt_y, -90, 90);
    spec.button_change_type = button_change;
    spec.next_in_range = next_in_range;
    spec.next_in_contact = next_in_contact;
    return spec;
  };

  bool in_range = prev_in_range;
  bool in_contact = prev_in_contact;
  auto ensure_in_range = [&]() {
    if (!in_range) {
      steps.push_back(make_step(kPtrFlagInRange | kPtrFlagNew | kPtrFlagUpdate,
                                kBtnChangeNone, true, false, 0U));
      in_range = true;
      in_contact = false;
    }
  };

  switch (sample.phase) {
    case PenPhase::HoverEnter:
    case PenPhase::HoverMove: {
      if (in_contact) {
        steps.push_back(make_step(kPtrFlagInRange | kPtrFlagUp,
                                  kBtnChangeFirstUp, true, false, 0U));
        in_range = true;
        in_contact = false;
      }
      const std::uint32_t new_flag = in_range ? 0U : kPtrFlagNew;
      steps.push_back(make_step(kPtrFlagInRange | kPtrFlagUpdate | new_flag,
                                kBtnChangeNone, true, false, 0U));
      break;
    }
    case PenPhase::Down: {
      ensure_in_range();
      if (in_contact) {
        steps.push_back(make_step(kPtrFlagInRange | kPtrFlagInContact |
                                      kPtrFlagUpdate | kPtrFlagFirstButton,
                                  kBtnChangeNone, true, true, sample.pressure));
      } else {
        steps.push_back(make_step(kPtrFlagInRange | kPtrFlagInContact |
                                      kPtrFlagDown | kPtrFlagFirstButton,
                                  kBtnChangeFirstDown, true, true,
                                  sample.pressure));
      }
      break;
    }
    case PenPhase::Move: {
      ensure_in_range();
      if (!in_contact) {
        steps.push_back(make_step(kPtrFlagInRange | kPtrFlagInContact |
                                      kPtrFlagDown | kPtrFlagFirstButton,
                                  kBtnChangeFirstDown, true, true,
                                  sample.pressure));
      } else {
        steps.push_back(make_step(kPtrFlagInRange | kPtrFlagInContact |
                                      kPtrFlagUpdate | kPtrFlagFirstButton,
                                  kBtnChangeNone, true, true, sample.pressure));
      }
      break;
    }
    case PenPhase::Up: {
      if (in_contact) {
        steps.push_back(make_step(kPtrFlagInRange | kPtrFlagUp,
                                  kBtnChangeFirstUp, true, false, 0U));
      } else if (in_range) {
        steps.push_back(make_step(kPtrFlagInRange | kPtrFlagUpdate,
                                  kBtnChangeNone, true, false, 0U));
      }
      break;
    }
    case PenPhase::HoverExit: {
      if (in_contact) {
        steps.push_back(make_step(kPtrFlagInRange | kPtrFlagUp,
                                  kBtnChangeFirstUp, true, false, 0U));
        in_range = true;
        in_contact = false;
      }
      if (in_range) {
        steps.push_back(make_step(kPtrFlagUpdate, kBtnChangeNone, false, false,
                                  0U));
      }
      break;
    }
    case PenPhase::Cancel: {
      if (in_contact || in_range) {
        steps.push_back(make_step(
            kPtrFlagCanceled | (in_contact ? kPtrFlagUp : kPtrFlagUpdate),
            in_contact ? kBtnChangeFirstUp : kBtnChangeNone, false, false, 0U));
      }
      break;
    }
  }
  return steps;
}

}  // namespace deskmate::windows
