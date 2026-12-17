#pragma once

#include <giraffa/input/events.hxx>
#include <giraffa/raster/canvas.hxx>
#include <giraffa/raster/scene.hxx>
#include <giraffa/wm/animation.hxx>
#include <giraffa/wm/layout.hxx>
#include <giraffa/wm/workspace.hxx>

#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

namespace giraffa::wm {

/// OS-agnostic Window Manager operating over a CompositorScene.
/// Manages workspaces, Floating/Snap/Tiling/Overview layouts, critically-damped
/// spring animations, tactile Live Drag Ghost, Drop Confirmation Pulse, and
/// default Live Widgets for Wayland windows.
class WindowManager {
public:
  explicit WindowManager(
      raster::CompositorScene &scene,
      raster::RectF workarea = raster::RectF{0.0f, 0.0f, 1280.0f, 720.0f},
      std::uint32_t workspace_count = 4);

  [[nodiscard]] raster::CompositorScene &scene() noexcept { return m_Scene; }
  [[nodiscard]] const raster::CompositorScene &scene() const noexcept {
    return m_Scene;
  }
  [[nodiscard]] WorkspaceManager &workspaces() noexcept { return m_Workspaces; }
  [[nodiscard]] const WorkspaceManager &workspaces() const noexcept {
    return m_Workspaces;
  }

  void set_workarea(raster::RectF workarea);
  [[nodiscard]] raster::RectF workarea() const noexcept { return m_Workarea; }
  void set_layout_config(LayoutConfig cfg);
  [[nodiscard]] const LayoutConfig &layout_config() const noexcept {
    return m_LayoutCfg;
  }

  // ---- Window lifecycle hooks ----
  /// Registers an existing window from CompositorScene into WM tracking,
  /// starts its spring open animation, and applies layout/Wayland rules.
  void manage_window(raster::SurfaceId id,
                     std::optional<WorkspaceId> workspace = std::nullopt);

  /// Starts smooth spring close animation; removes window from scene once settled.
  void request_close_window(raster::SurfaceId id);

  /// Immediately unmanages a window already destroyed in CompositorScene.
  void unmanage_window(raster::SurfaceId id);

  /// Attaches standard GiraffaOS Live Widgets (e.g. draggable window snapshot)
  /// to a Wayland client window when it uses Themed decorations.
  void attach_default_wayland_widgets(raster::SurfaceId id);

  // ---- Layout & Workspace policies ----
  void set_workspace_layout(WorkspaceId ws_id, LayoutMode mode);
  void toggle_tiling();
  void toggle_overview();
  [[nodiscard]] bool in_overview() const noexcept { return m_OverviewActive; }

  bool switch_workspace(WorkspaceId ws_id);
  bool move_window_to_workspace(raster::SurfaceId id, WorkspaceId ws_id);
  void cycle_focus(bool forward = true);

  /// Applies current workspace layout (Tiling or Overview) smoothly via springs.
  void relayout_workspace(WorkspaceId ws_id);

  // ---- Effects ----
  /// Spawns an expanding confirmation ring around `target_rect` (e.g. on TransferFinished::Ok).
  void trigger_drop_pulse(raster::RectF target_rect,
                          raster::Color color = raster::Color{34, 197, 94, 255});

  // ---- Input & Simulation Tick ----
  /// Intercepts WM hotkeys, magnetic Snap Preview, Live Drag Ghost velocity tilt,
  /// and forwards remaining input to CompositorScene.
  std::vector<raster::SceneEvent> process_input(const input::InputEvent &event);

  /// Advances all spring animations, drag-at-edge workspace portals, and effects.
  /// Returns true if any animation is still active (requests another frame).
  bool tick(float dt_sec);

  /// Renders the full composited desktop + animated windows + shadows + Snap Preview
  /// + Genera spotlight + tilted Live Drag Ghost + Drop Confirmation Pulses.
  void render_frame(raster::ICanvas2D &canvas);

  // ---- Inspection (useful for UI/debugging/tests) ----
  [[nodiscard]] const WindowVisualState *
  visual_state(raster::SurfaceId id) const noexcept;
  [[nodiscard]] SnapZone active_snap_preview() const noexcept {
    return m_SnapPreviewZone;
  }
  [[nodiscard]] const DragGhostEffect &drag_ghost() const noexcept {
    return m_DragGhost;
  }
  [[nodiscard]] std::size_t active_drop_pulse_count() const noexcept {
    return m_DropPulses.size();
  }
  [[nodiscard]] bool is_animating() const noexcept { return m_Animating; }

private:
  void sync_workspace_interactivity();
  void apply_snap(raster::SurfaceId id, SnapZone zone);
  bool handle_wm_shortcut(const input::KeyInputEvent &key);

  raster::CompositorScene &m_Scene;
  raster::RectF m_Workarea;
  LayoutConfig m_LayoutCfg;
  WorkspaceManager m_Workspaces;

  std::unordered_map<raster::SurfaceId, WindowVisualState> m_Visuals;
  std::unordered_map<raster::SurfaceId, raster::RectF> m_SavedFloatingRects;

  bool m_OverviewActive = false;
  bool m_Animating = false;

  // Magnetic edge snap state while interactively moving a window
  raster::SurfaceId m_TrackedMoveWin = 0;
  SnapZone m_SnapPreviewZone = SnapZone::None;
  raster::RectF m_SnapPreviewRect;
  SpringFloat m_SnapPreviewAlpha{0.0f, 260.0f, 26.0f, 0.01f};

  // Tactile drag ghost & confirmation pulses
  DragGhostEffect m_DragGhost;
  std::vector<DropPulseEffect> m_DropPulses;
  float m_LastPointerX = 0.0f;
  float m_LastPointerY = 0.0f;
};

} // namespace giraffa::wm
