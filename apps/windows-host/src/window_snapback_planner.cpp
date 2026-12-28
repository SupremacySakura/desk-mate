#include "deskmate/windows/window_snapback.hpp"
#include "deskmate/platform/utf8_path.hpp"
#include "json_dom.hpp"
#include "deskmate_desktop_core.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace deskmate::windows {

std::string snapback_ascii_lower(std::string_view input) {
  std::string out;
  out.reserve(input.size());
  for (unsigned char ch : input) {
    out.push_back(static_cast<char>(std::tolower(ch)));
  }
  return out;
}

std::string snapback_trim(std::string_view input) {
  std::size_t start = 0;
  while (start < input.size() &&
         std::isspace(static_cast<unsigned char>(input[start])) != 0) {
    ++start;
  }
  std::size_t end = input.size();
  while (end > start &&
         std::isspace(static_cast<unsigned char>(input[end - 1])) != 0) {
    --end;
  }
  return std::string(input.substr(start, end - start));
}

std::string normalize_snapback_app_id(std::string_view path_or_name) {
  if (path_or_name.empty()) {
    return {};
  }
  const auto* in_ptr = reinterpret_cast<const std::uint8_t*>(path_or_name.data());
  const std::size_t need =
      dm_snapback_normalize_app_id(in_ptr, path_or_name.size(), nullptr, 0);
  if (need == 0) {
    return {};
  }
  std::string out(need, '\0');
  (void)dm_snapback_normalize_app_id(
      in_ptr, path_or_name.size(),
      reinterpret_cast<std::uint8_t*>(out.data()), out.size());
  return out;
}

bool is_snapback_excluded_window_class(std::string_view class_name) {
  const std::string lower = snapback_ascii_lower(snapback_trim(class_name));
  if (lower.empty()) {
    return true;
  }
  static constexpr const char* kExcluded[] = {
      "progman",
      "workerw",
      "shell_traywnd",
      "shell_secondarytraywnd",
      "notifyiconoverflowwindow",
      "tasklistthumbnailwnd",
      "windows.ui.core.corewindow",
      "applicationframeinputsinkwindow",
      "edgeuiinputtopwndclass",
      "dummydwmlistenerwindow",
      "foregroundstaging",
      "multitaskingviewframe",
      "dv2controlhost",
      "msgrimewindowclass",
      "sysshadow",
      "tooltips_class32",
      "ime",
      "msctfime ui",
  };
  for (const char* item : kExcluded) {
    if (lower == item) {
      return true;
    }
  }
  return false;
}

SnapbackRect workspace_rect_to_screen_rect(
    const SnapbackRect& workspace_rect, const SnapbackRect& monitor_bounds,
    const SnapbackRect& monitor_work_area) noexcept {
  if (!workspace_rect.valid() || !monitor_bounds.valid() ||
      !monitor_work_area.valid()) {
    return workspace_rect;
  }
  const int offset_x = monitor_work_area.left - monitor_bounds.left;
  const int offset_y = monitor_work_area.top - monitor_bounds.top;
  return SnapbackRect{
      workspace_rect.left + offset_x,
      workspace_rect.top + offset_y,
      workspace_rect.width,
      workspace_rect.height,
  };
}

SnapbackRect fallback_normal_rect_in_work_area(
    const SnapbackRect& target_work_area) noexcept {
  if (!target_work_area.valid()) {
    return {};
  }
  const int min_w = std::min(200, target_work_area.width);
  const int min_h = std::min(150, target_work_area.height);
  const int w = std::clamp(
      static_cast<int>(
          std::lround(static_cast<double>(target_work_area.width) * 0.8)),
      min_w, target_work_area.width);
  const int h = std::clamp(
      static_cast<int>(
          std::lround(static_cast<double>(target_work_area.height) * 0.8)),
      min_h, target_work_area.height);
  const int left = target_work_area.left + (target_work_area.width - w) / 2;
  const int top = target_work_area.top + (target_work_area.height - h) / 2;
  return SnapbackRect{left, top, w, h};
}

SnapbackRect resolve_maximized_normal_rect_for_target(
    const SnapbackRect& workspace_normal_rect,
    const SnapbackRect& normal_monitor_bounds,
    const SnapbackRect& normal_monitor_work_area,
    const SnapbackRect& target_bounds,
    const SnapbackRect& target_work_area) noexcept {
  if (workspace_normal_rect.valid()) {
    const SnapbackRect screen_normal = workspace_rect_to_screen_rect(
        workspace_normal_rect, normal_monitor_bounds, normal_monitor_work_area);
    if (target_bounds.valid() &&
        target_bounds.contains_center_of(screen_normal)) {
      return screen_normal;
    }
  }
  return fallback_normal_rect_in_work_area(target_work_area);
}

SavedDisplayWindow normalize_window_to_work_area(
    const LiveWindowCandidate& candidate, const SnapbackRect& work_area) {
  SavedDisplayWindow saved;
  saved.app_id = normalize_snapback_app_id(candidate.app_id);
  saved.title = snapback_trim(candidate.title);
  saved.window_handle = candidate.window_handle;
  saved.was_maximized = candidate.is_maximized;

  const SnapbackRect& src =
      candidate.normal_rect.valid() ? candidate.normal_rect
                                    : candidate.current_rect;
  if (work_area.valid() && src.valid()) {
    const DmSnapbackRect frame{
        static_cast<double>(src.left),
        static_cast<double>(src.top),
        static_cast<double>(src.width),
        static_cast<double>(src.height),
    };
    const DmSnapbackRect work{
        static_cast<double>(work_area.left),
        static_cast<double>(work_area.top),
        static_cast<double>(work_area.width),
        static_cast<double>(work_area.height),
    };
    double rel_x = 0.0;
    double rel_y = 0.0;
    double rel_w = 0.0;
    double rel_h = 0.0;
    std::uint8_t inferred_zoomed = 0;
    if (dm_snapback_normalize_window(frame, work, 0.0, 0, &rel_x, &rel_y,
                                     &rel_w, &rel_h, &inferred_zoomed) != 0) {
      saved.rel_x = rel_x;
      saved.rel_y = rel_y;
      saved.rel_w = rel_w;
      saved.rel_h = rel_h;
    }
  }
  return saved;
}

SnapbackRect restore_rect_in_work_area(double rel_x, double rel_y, double rel_w,
                                       double rel_h,
                                       const SnapbackRect& work_area) {
  if (!work_area.valid()) {
    return {};
  }
  const DmSnapbackRect work{
      static_cast<double>(work_area.left),
      static_cast<double>(work_area.top),
      static_cast<double>(work_area.width),
      static_cast<double>(work_area.height),
  };
  const DmSnapbackRect rect =
      dm_snapback_restore_rect(rel_x, rel_y, rel_w, rel_h, 0, 0, work);
  return SnapbackRect{
      static_cast<int>(std::lround(rect.x)),
      static_cast<int>(std::lround(rect.y)),
      static_cast<int>(std::lround(rect.width)),
      static_cast<int>(std::lround(rect.height)),
  };
}


std::vector<WindowSnapbackMove> plan_window_snapback_moves(
    const WindowSnapbackSnapshot& snapshot,
    const std::vector<LiveWindowCandidate>& candidates,
    const SnapbackRect& target_work_area) {
  std::vector<WindowSnapbackMove> moves;
  if (!target_work_area.valid() || snapshot.windows.empty() ||
      candidates.empty()) {
    return moves;
  }

  std::vector<DmSavedWindow> ffi_saved;
  ffi_saved.reserve(snapshot.windows.size());
  for (const auto& s : snapshot.windows) {
    ffi_saved.push_back(DmSavedWindow{
        reinterpret_cast<const std::uint8_t*>(s.app_id.data()),
        s.app_id.size(),
        reinterpret_cast<const std::uint8_t*>(s.title.data()),
        s.title.size(),
        s.window_handle,
        s.rel_x,
        s.rel_y,
        s.rel_w,
        s.rel_h,
        static_cast<std::uint8_t>(s.was_maximized ? 1 : 0),
    });
  }

  std::vector<std::size_t> orig_cand_indices;
  std::vector<DmLiveWindow> ffi_cands;
  orig_cand_indices.reserve(candidates.size());
  ffi_cands.reserve(candidates.size());
  for (std::size_t i = 0; i < candidates.size(); ++i) {
    const auto& c = candidates[i];
    if (c.window_handle == 0) {
      continue;
    }
    orig_cand_indices.push_back(i);
    ffi_cands.push_back(DmLiveWindow{
        static_cast<std::uint64_t>(i),
        c.window_handle,
        reinterpret_cast<const std::uint8_t*>(c.app_id.data()),
        c.app_id.size(),
        reinterpret_cast<const std::uint8_t*>(c.title.data()),
        c.title.size(),
        static_cast<std::uint8_t>(c.is_on_target_display ? 1 : 0),
    });
  }
  if (ffi_cands.empty()) {
    return moves;
  }

  const DmSnapbackRect work{
      static_cast<double>(target_work_area.left),
      static_cast<double>(target_work_area.top),
      static_cast<double>(target_work_area.width),
      static_cast<double>(target_work_area.height),
  };

  std::vector<DmSnapbackMove> ffi_moves(ffi_cands.size());
  const std::size_t count = dm_snapback_plan_moves(
      ffi_saved.data(), ffi_saved.size(), ffi_cands.data(), ffi_cands.size(),
      work, 0, ffi_moves.data(), ffi_moves.size());
  if (count > ffi_moves.size()) {
    ffi_moves.resize(count);
    (void)dm_snapback_plan_moves(
        ffi_saved.data(), ffi_saved.size(), ffi_cands.data(), ffi_cands.size(),
        work, 0, ffi_moves.data(), ffi_moves.size());
  }
  ffi_moves.resize(count);

  moves.reserve(count);
  for (const auto& m : ffi_moves) {
    if (m.candidate_index >= orig_cand_indices.size()) {
      continue;
    }
    const auto& cand = candidates[orig_cand_indices[m.candidate_index]];
    WindowSnapbackMove mv;
    mv.window_handle = cand.window_handle;
    mv.app_id = normalize_snapback_app_id(cand.app_id);
    mv.title = snapback_trim(cand.title);
    mv.target_rect = SnapbackRect{
        static_cast<int>(std::lround(m.target_frame.x)),
        static_cast<int>(std::lround(m.target_frame.y)),
        static_cast<int>(std::lround(m.target_frame.width)),
        static_cast<int>(std::lround(m.target_frame.height)),
    };
    mv.should_maximize = m.was_zoomed != 0;
    mv.match_tier = static_cast<int>(m.match_tier);
    if (mv.target_rect.valid()) {
      moves.push_back(std::move(mv));
    }
  }
  return moves;
}

WindowSnapbackStore::WindowSnapbackStore(std::string storage_path)
    : storage_path_(std::move(storage_path)) {
  if (!storage_path_.empty()) {
    (void)load();
  }
}

void WindowSnapbackStore::set_storage_path(std::string path) {
  storage_path_ = std::move(path);
  if (!storage_path_.empty()) {
    (void)load();
  }
}

std::optional<WindowSnapbackSnapshot> WindowSnapbackStore::snapshot_for(
    const std::string& device_id) const {
  const auto it = snapshots_.find(device_id);
  if (it == snapshots_.end()) {
    return std::nullopt;
  }
  return it->second;
}

bool WindowSnapbackStore::record_sample(const std::string& device_id,
                                        std::vector<SavedDisplayWindow> windows,
                                        bool display_online_and_extended,
                                        std::int64_t epoch_s) {
  if (device_id.empty()) {
    return false;
  }
  if (windows.size() > kMaxSnapbackWindowsPerDevice) {
    windows.resize(kMaxSnapbackWindowsPerDevice);
  }
  const std::int64_t ts =
      epoch_s > 0
          ? epoch_s
          : std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::system_clock::now().time_since_epoch())
                .count();

  const bool has_existing = snapshots_.find(device_id) != snapshots_.end();
  std::uint32_t empty_count =
      static_cast<std::uint32_t>(std::max(0, consecutive_empty_[device_id]));
  const std::int32_t action = dm_snapback_next_empty_action(
      has_existing ? 1 : 0, windows.empty() ? 1 : 0,
      display_online_and_extended ? 1 : 0, 1, &empty_count);
  consecutive_empty_[device_id] = static_cast<int>(empty_count);

  if (windows.empty()) {
    if (action == DM_SNAPBACK_ACTION_CLEAR_SNAPSHOT) {
      const auto erased = snapshots_.erase(device_id);
      if (erased > 0) {
        (void)save();
        return true;
      }
    }
    return false;
  }

  consecutive_empty_[device_id] = 0;
  auto it = snapshots_.find(device_id);
  if (it != snapshots_.end() && it->second.windows == windows) {
    it->second.updated_epoch_s = ts;
    return false;
  }
  WindowSnapbackSnapshot snap;
  snap.device_id = device_id;
  snap.updated_epoch_s = ts;
  snap.windows = std::move(windows);
  snapshots_[device_id] = std::move(snap);
  (void)save();
  return true;
}

void WindowSnapbackStore::clear_device(const std::string& device_id) {
  consecutive_empty_.erase(device_id);
  if (snapshots_.erase(device_id) > 0) {
    (void)save();
  }
}

bool WindowSnapbackStore::load() {
  if (storage_path_.empty()) {
    return false;
  }
  std::ifstream in(deskmate::platform::utf8_to_fs_path(storage_path_),
                   std::ios::binary);
  if (!in.is_open()) {
    return false;
  }
  std::ostringstream ss;
  ss << in.rdbuf();
  json_dom::JsonValue root;
  json_dom::JsonParser parser(ss.str());
  if (!parser.parse(root) ||
      root.type != json_dom::JsonValue::Type::Object) {
    return false;
  }
  const auto* devices = root.find("devices");
  if (devices == nullptr ||
      devices->type != json_dom::JsonValue::Type::Array) {
    return false;
  }
  std::unordered_map<std::string, WindowSnapbackSnapshot> loaded;
  for (const auto& dev_val : devices->arr_val) {
    if (dev_val.type != json_dom::JsonValue::Type::Object) {
      continue;
    }
    WindowSnapbackSnapshot snap;
    snap.device_id = dev_val.get_string("device_id");
    if (snap.device_id.empty()) {
      continue;
    }
    snap.updated_epoch_s = dev_val.get_i64("updated_epoch_s", 0);
    const auto* wins = dev_val.find("windows");
    if (wins != nullptr &&
        wins->type == json_dom::JsonValue::Type::Array) {
      for (const auto& w_val : wins->arr_val) {
        if (w_val.type != json_dom::JsonValue::Type::Object) {
          continue;
        }
        SavedDisplayWindow w;
        w.app_id = normalize_snapback_app_id(w_val.get_string("app_id"));
        if (w.app_id.empty()) {
          continue;
        }
        w.title = w_val.get_string("title");
        w.window_handle = w_val.get_u64("window_handle", 0);
        w.rel_x = w_val.get_double("rel_x", 0.0);
        w.rel_y = w_val.get_double("rel_y", 0.0);
        w.rel_w = w_val.get_double("rel_w", 0.5);
        w.rel_h = w_val.get_double("rel_h", 0.5);
        w.was_maximized = w_val.get_bool("was_maximized", false);
        snap.windows.push_back(std::move(w));
        if (snap.windows.size() >= kMaxSnapbackWindowsPerDevice) {
          break;
        }
      }
    }
    if (!snap.windows.empty()) {
      loaded[snap.device_id] = std::move(snap);
    }
  }
  snapshots_ = std::move(loaded);
  consecutive_empty_.clear();
  return true;
}

bool WindowSnapbackStore::save() const {
  if (storage_path_.empty()) {
    return false;
  }
  std::error_code ec;
  const std::filesystem::path target =
      deskmate::platform::utf8_to_fs_path(storage_path_);
  if (target.empty()) {
    return false;
  }
  if (target.has_parent_path()) {
    std::filesystem::create_directories(target.parent_path(), ec);
  }

  std::vector<const WindowSnapbackSnapshot*> ordered;
  ordered.reserve(snapshots_.size());
  for (const auto& [id, snap] : snapshots_) {
    (void)id;
    ordered.push_back(&snap);
  }
  std::sort(ordered.begin(), ordered.end(),
            [](const WindowSnapbackSnapshot* a,
               const WindowSnapbackSnapshot* b) {
              return a->device_id < b->device_id;
            });

  std::ostringstream out;
  out << "{\n  \"version\": 1,\n  \"devices\": [\n";
  for (std::size_t i = 0; i < ordered.size(); ++i) {
    const auto& snap = *ordered[i];
    out << "    {\n";
    out << "      \"device_id\": \""
        << json_dom::json_escape(snap.device_id) << "\",\n";
    out << "      \"updated_epoch_s\": " << snap.updated_epoch_s << ",\n";
    out << "      \"windows\": [\n";
    for (std::size_t j = 0; j < snap.windows.size(); ++j) {
      const auto& w = snap.windows[j];
      out << "        {\n";
      out << "          \"app_id\": \""
          << json_dom::json_escape(w.app_id) << "\",\n";
      out << "          \"title\": \""
          << json_dom::json_escape(w.title) << "\",\n";
      out << "          \"window_handle\": \"" << w.window_handle << "\",\n";
      out << "          \"rel_x\": " << w.rel_x << ",\n";
      out << "          \"rel_y\": " << w.rel_y << ",\n";
      out << "          \"rel_w\": " << w.rel_w << ",\n";
      out << "          \"rel_h\": " << w.rel_h << ",\n";
      out << "          \"was_maximized\": "
          << (w.was_maximized ? "true" : "false") << "\n";
      out << "        }" << (j + 1 < snap.windows.size() ? "," : "") << "\n";
    }
    out << "      ]\n";
    out << "    }" << (i + 1 < ordered.size() ? "," : "") << "\n";
  }
  out << "  ]\n}\n";

  const std::string text = out.str();
  const std::filesystem::path tmp_path =
      deskmate::platform::append_fs_suffix(target, ".tmp");
  {
    std::ofstream file(tmp_path, std::ios::binary | std::ios::trunc);
    if (!file.is_open()) {
      return false;
    }
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    file.flush();
    if (!file.good()) {
      file.close();
      std::filesystem::remove(tmp_path, ec);
      return false;
    }
  }
  std::filesystem::rename(tmp_path, target, ec);
  if (ec) {
    // On Windows, std::filesystem::rename may fail if target exists on some
    // CRT/MinGW builds; fall back to remove + rename.
    std::error_code rm_ec;
    std::filesystem::remove(target, rm_ec);
    ec.clear();
    std::filesystem::rename(tmp_path, target, ec);
    if (ec) {
      std::filesystem::remove(tmp_path, rm_ec);
      return false;
    }
  }
  return true;
}

}  // namespace deskmate::windows
