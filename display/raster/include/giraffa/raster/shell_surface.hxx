#pragma once

#include <giraffa/config/session_config.hxx>
#include <giraffa/raster/font_engine.hxx>
#include <giraffa/raster/surface_content.hxx>

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace giraffa::raster {

/// Resolved native colors for the session shell. Comes from `ThemeTokens`
/// (theme.conf) — themes only supply tokens, geometry and drawing are native.
struct ShellStyle {
  Color shell_bg, canvas_bg, card_bg, surface_low_bg;
  Color fg, muted_fg, border, accent;
  Color max_bg, max_fg, close_bg, close_fg;
  float inner_radius = 24.0f;
  float header_height = 30.0f;

  [[nodiscard]] static ShellStyle from_tokens(const config::ThemeTokens &t);
};

/// Parses "#RRGGBB" / "#RRGGBBAA" / "#RGB"; returns `fallback` on failure.
[[nodiscard]] Color parse_hex_color(std::string_view s, Color fallback = {});

struct ShellBoard {
  std::string id;
  std::string name;
  bool locked = false;
  bool active = false;
  Color accent;
};

struct ShellInfoCard {
  std::string title;
  std::string kind;
  std::string detail;
};

struct ShellDockItem {
  std::uint64_t surface_id = 0;
  std::string title;
};

enum class RailCardKind : std::uint8_t { Morphed, Info, Shelf, Transformer };

struct RailCard {
  RailCardKind kind = RailCardKind::Info;
  std::string id;       // click / drop target id ("popout-7", "shelf-drop"...)
  std::string title;
  std::string badge;
  std::string mini_tag; // text of the 32px miniature
  std::vector<std::string> lines;
  std::vector<std::string> chips;
  std::string hint;     // empty-state hint of drop cards
  // Live Presentation (drop targets):
  std::string obj_type, obj_ref, obj_label;
  std::vector<std::string> accepts;
};

/// Header merged into the top branch of the `┐` panel while a window is maximized.
struct MergedHeader {
  bool active = false;
  std::string title;
  Color primary_bg, primary_fg, slash_bg, secondary_bg, secondary_fg;
};

/// Immutable description of the whole shell, built by the session on any change.
struct ShellModel {
  ShellStyle style;
  std::string theme_name;
  std::string status_text;
  std::string stage_header;
  float top_height = 34.0f;
  float rail_width = 236.0f;
  bool rail_collapsed = false;
  std::vector<ShellBoard> boards;
  std::vector<ShellInfoCard> info_cards;
  std::vector<ShellDockItem> dock;
  std::vector<RailCard> rail;
  MergedHeader merged;
};

/// Native (non-HTML) renderer + hit-tester for the monolithic `┐` session shell.
/// All drawing goes straight to ICanvas2D; the model is swapped atomically from
/// any thread, painting/input happen on the compositor thread.
class ShellSurfaceContent final : public ISurfaceContent {
public:
  explicit ShellSurfaceContent(FontEngine &fonts);

  void set_model(std::shared_ptr<const ShellModel> model);

  [[nodiscard]] ContentKind kind() const noexcept override {
    return ContentKind::Native;
  }

  void set_viewport(std::uint32_t w, std::uint32_t h, float scale) override;
  void set_locale(const i18n::LocaleId &) override {}
  void set_theme_css(std::string_view) override {}
  void update_presentation_state(std::string_view, bool,
                                 std::string_view) override {}
  [[nodiscard]] std::shared_ptr<const objects::PresentationSnapshot>
  presentation_snapshot() override;

  void paint(ICanvas2D &canvas, RectF dst, Radii clip_radius = {}) override;

  std::vector<SemanticUiEvent> on_pointer_move(float x, float y,
                                               std::uint32_t mods) override;
  std::vector<SemanticUiEvent> on_pointer_button(std::uint32_t button,
                                                 bool pressed, float x, float y,
                                                 std::uint32_t mods) override;
  std::vector<SemanticUiEvent> on_pointer_leave() override;

private:
  struct Hit {
    RectF rect;
    std::string id;
  };
  struct Painter;

  [[nodiscard]] const Hit *hit_at(float x, float y) const;

  FontEngine &m_Fonts;
  mutable std::mutex m_ModelMutex;
  std::shared_ptr<const ShellModel> m_Model;
  float m_W = 1280.0f, m_H = 720.0f;

  std::vector<Hit> m_Hits; // rebuilt on every paint (topmost last)
  std::shared_ptr<objects::PresentationSnapshot> m_Snapshot;
  std::uint64_t m_SnapGen = 0;
  std::string m_Hover;
  std::string m_Pressed;
};

} // namespace giraffa::raster
