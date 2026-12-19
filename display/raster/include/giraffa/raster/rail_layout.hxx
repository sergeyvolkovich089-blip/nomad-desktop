#pragma once

#include <giraffa/raster/shell_surface.hxx>

#include <algorithm>
#include <cstddef>
#include <optional>
#include <vector>

namespace giraffa::raster {

/// One line of the side panel's program list.
struct RailRow {
  std::optional<std::size_t> pin;    // index into ShellModel::launchers
  std::optional<std::size_t> window; // index into ShellModel::dock
  bool joined = false; // a tab of the same group as the row above
};

/// Pinned programs keep their place whether or not they run; their windows on
/// the active workspace take that place. Other windows follow in order. A tab
/// group stays together: all tabs in the open panel, the active one otherwise.
[[nodiscard]] inline std::vector<RailRow> rail_rows(const ShellModel &m) {
  std::vector<RailRow> rows;
  std::vector<bool> claimed(m.dock.size(), false);
  auto pin_of = [&](const std::string &app_id) -> std::optional<std::size_t> {
    for (std::size_t p = 0; p < m.launchers.size(); ++p) {
      const auto &l = m.launchers[p];
      if (l.uri.empty() && !l.app_id.empty() && l.app_id == app_id) return p;
    }
    return std::nullopt;
  };
  auto add = [&](std::size_t d) {
    if (claimed[d] || !m.dock[d].on_active_board) return;
    const std::uint64_t g = m.dock[d].group;
    if (g == 0) {
      claimed[d] = true;
      rows.push_back(RailRow{pin_of(m.dock[d].app_id), d, false});
      return;
    }
    bool first = true;
    for (std::size_t k = 0; k < m.dock.size(); ++k) {
      if (m.dock[k].group != g || claimed[k]) continue;
      claimed[k] = true;
      if (m.rail_collapsed && !m.dock[k].active_tab) continue;
      rows.push_back(RailRow{pin_of(m.dock[k].app_id), k, !first});
      first = false;
    }
  };
  for (std::size_t p = 0; p < m.launchers.size(); ++p) {
    const auto &l = m.launchers[p];
    bool any = false;
    if (l.uri.empty() && !l.app_id.empty()) {
      for (std::size_t d = 0; d < m.dock.size(); ++d) {
        if (m.dock[d].on_active_board && m.dock[d].app_id == l.app_id) {
          add(d);
          any = true;
        }
      }
    }
    if (!any) rows.push_back(RailRow{p, std::nullopt, false});
  }
  for (std::size_t d = 0; d < m.dock.size(); ++d) add(d);
  return rows;
}

/// Geometry of the side panel. The painter and the session both use it: the
/// session places live widget surfaces and resolves drops, so the two must
/// agree to the pixel. Widgets hang off the bottom edge, which keeps them
/// still while the program list above them grows and shrinks.
struct RailLayout {
  static constexpr float kBoardH = 36.0f;
  static constexpr float kRowH = 34.0f;
  static constexpr float kRowStride = 38.0f;
  static constexpr float kPad = 10.0f;
  static constexpr float kWidgetHeaderH = 30.0f;
  static constexpr float kWidgetBodyH = 124.0f;
  static constexpr float kWidgetH = kWidgetHeaderH + kWidgetBodyH + 2.0f;
  static constexpr std::size_t kMinRows = 3;
  /// Width of the collapsed panel while the pointer rests on it.
  static constexpr float kPeekW = 210.0f;

  float x = 0.0f;      // left edge
  float top = 40.0f;   // below the top bar; also the bar thickness
  float width = 40.0f;
  float bottom = 0.0f; // screen height
  bool collapsed = true;
  std::size_t boards = 0;
  std::size_t widgets = 0;

  [[nodiscard]] std::size_t boards_per_row() const noexcept {
    return collapsed ? 1
                     : std::max<std::size_t>(1, static_cast<std::size_t>(width / top));
  }
  [[nodiscard]] RectF board_rect(std::size_t i) const noexcept {
    const std::size_t n = boards_per_row();
    return {x + static_cast<float>(i % n) * top,
            top + static_cast<float>(i / n) * kBoardH, top, kBoardH};
  }
  [[nodiscard]] float list_top() const noexcept {
    const std::size_t n = boards_per_row();
    return top + static_cast<float>((boards + n - 1) / n) * kBoardH + 8.0f;
  }
  [[nodiscard]] RectF row_rect(std::size_t i) const noexcept {
    return {x, list_top() + static_cast<float>(i) * kRowStride, width, kRowH};
  }
  /// Focus, Night Light and brightness: one line, or a column when collapsed.
  [[nodiscard]] float system_top() const noexcept {
    return bottom - (collapsed ? 2.0f : 1.0f) * top;
  }
  [[nodiscard]] RectF widget_rect(std::size_t i) const noexcept {
    const float from_bottom = static_cast<float>(widgets - std::min(i, widgets));
    return {x + kPad, system_top() - from_bottom * (kWidgetH + kPad),
            width - 2.0f * kPad, kWidgetH};
  }
  /// Widgets show only in the expanded panel, and never squeeze the program
  /// list below kMinRows.
  [[nodiscard]] bool widget_visible(std::size_t i) const noexcept {
    return !collapsed && i < widgets &&
           widget_rect(i).y >=
               list_top() + static_cast<float>(kMinRows) * kRowStride;
  }
  /// Lower edge of the space the list and the panel sections share.
  [[nodiscard]] float content_bottom() const noexcept {
    for (std::size_t i = 0; i < widgets; ++i) {
      if (widget_visible(i)) return widget_rect(i).y - 8.0f;
    }
    return system_top() - 8.0f;
  }
  [[nodiscard]] std::size_t row_capacity() const noexcept {
    return static_cast<std::size_t>(
        std::max(1.0f, (content_bottom() - list_top()) / kRowStride));
  }
};

} // namespace giraffa::raster
