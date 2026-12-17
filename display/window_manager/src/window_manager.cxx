#include <giraffa/wm/window_manager.hxx>

#include <algorithm>
#include <cmath>
#include <utility>

namespace giraffa::wm {

WindowManager::WindowManager(raster::CompositorScene &scene,
                             raster::RectF workarea,
                             std::uint32_t workspace_count)
    : m_Scene(scene), m_Workarea(workarea), m_Workspaces(workspace_count) {}

void WindowManager::set_workarea(raster::RectF workarea) {
  m_Workarea = workarea;
  if (auto *ws = m_Workspaces.active()) {
    relayout_workspace(ws->id);
  }
}

void WindowManager::set_layout_config(LayoutConfig cfg) {
  m_LayoutCfg = cfg;
  if (auto *ws = m_Workspaces.active()) {
    relayout_workspace(ws->id);
  }
}

void WindowManager::attach_default_wayland_widgets(raster::SurfaceId id) {
  auto *w = m_Scene.find_window(id);
  if (w == nullptr || w->origin != raster::ClientOrigin::Wayland ||
      w->decoration != protocol::DecorationMode::Themed ||
      !w->titlebar_widgets.empty()) {
    return;
  }

  objects::LiveWidget snap_widget;
  snap_widget.widget_id = "wm-wl-snapshot";
  snap_widget.slot = 0;
  snap_widget.label = "Snap";
  snap_widget.tooltip = "Drag window snapshot as PNG";
  snap_widget.presentation = objects::LivePresentation{
      .object_type = "image/png",
      .object_uri = "window://" + std::to_string(id) + "/snapshot",
      .label = w->title.empty() ? "Window Snapshot" : (w->title + " Snapshot"),
      .preview_uri = {},
      .offered_types = {"image/png"},
      .metadata = {},
      .stale = false,
  };

  m_Scene.set_window_titlebar_widgets(id, {std::move(snap_widget)});
}

void WindowManager::manage_window(raster::SurfaceId id,
                                  std::optional<WorkspaceId> workspace) {
  auto *w = m_Scene.find_window(id);
  if (w == nullptr || w->role == protocol::SurfaceRole::Desktop) {
    return;
  }

  attach_default_wayland_widgets(id);
  m_Workspaces.add_window(id, workspace);

  WindowVisualState vis;
  vis.rect = SpringRect(w->geometry);
  vis.opacity.snap(0.0f);
  vis.opacity.set_target(1.0f);
  vis.scale.snap(0.94f);
  vis.scale.set_target(1.0f);
  vis.elevation.snap(6.0f);
  vis.elevation.set_target(w->focused ? 16.0f : 8.0f);
  m_Visuals[id] = vis;
  m_SavedFloatingRects[id] = w->geometry;
  m_Animating = true;

  if (auto ws_id = m_Workspaces.workspace_of(id)) {
    relayout_workspace(*ws_id);
  }
  sync_workspace_interactivity();
}

void WindowManager::sync_workspace_interactivity() {
  const WorkspaceId active_ws = m_Workspaces.active_id();
  for (const auto wid : m_Scene.z_order()) {
    auto *w = m_Scene.find_window(wid);
    if (w == nullptr || w->role == protocol::SurfaceRole::Desktop) {
      continue;
    }
    const auto ws_opt = m_Workspaces.workspace_of(wid);
    auto vit = m_Visuals.find(wid);
    const bool closing = (vit != m_Visuals.end() && vit->second.closing);
    w->interactive = !closing && (!ws_opt.has_value() || *ws_opt == active_ws);
  }
}

void WindowManager::request_close_window(raster::SurfaceId id) {
  auto it = m_Visuals.find(id);
  if (it == m_Visuals.end()) {
    unmanage_window(id);
    m_Scene.destroy_window(id);
    return;
  }
  it->second.closing = true;
  it->second.opacity.set_target(0.0f);
  it->second.scale.set_target(0.92f);
  it->second.elevation.set_target(0.0f);
  sync_workspace_interactivity();
  m_Animating = true;
}

void WindowManager::unmanage_window(raster::SurfaceId id) {
  const auto ws_opt = m_Workspaces.workspace_of(id);
  m_Workspaces.remove_window(id);
  m_Visuals.erase(id);
  m_SavedFloatingRects.erase(id);
  if (ws_opt.has_value()) {
    relayout_workspace(*ws_opt);
  }
}

void WindowManager::set_workspace_layout(WorkspaceId ws_id, LayoutMode mode) {
  auto *ws = m_Workspaces.find(ws_id);
  if (ws == nullptr) {
    return;
  }
  if (ws->layout_mode == LayoutMode::Floating && mode != LayoutMode::Floating) {
    for (const auto wid : ws->windows) {
      if (const auto *w = m_Scene.find_window(wid)) {
        m_SavedFloatingRects[wid] = w->geometry;
      }
    }
  }
  ws->layout_mode = mode;
  relayout_workspace(ws_id);
}

void WindowManager::toggle_tiling() {
  auto *ws = m_Workspaces.active();
  if (ws == nullptr) {
    return;
  }
  m_OverviewActive = false;
  const LayoutMode next = (ws->layout_mode == LayoutMode::TilingMasterStack)
                              ? LayoutMode::Floating
                              : LayoutMode::TilingMasterStack;
  set_workspace_layout(ws->id, next);
}

void WindowManager::toggle_overview() {
  m_OverviewActive = !m_OverviewActive;
  if (auto *ws = m_Workspaces.active()) {
    relayout_workspace(ws->id);
  }
}

bool WindowManager::switch_workspace(WorkspaceId ws_id) {
  if (!m_Workspaces.switch_to(ws_id)) {
    return false;
  }
  m_Animating = true;
  sync_workspace_interactivity();
  relayout_workspace(ws_id);
  return true;
}

bool WindowManager::move_window_to_workspace(raster::SurfaceId id,
                                             WorkspaceId ws_id) {
  const auto old_ws = m_Workspaces.workspace_of(id);
  if (!m_Workspaces.move_window(id, ws_id)) {
    return false;
  }
  sync_workspace_interactivity();
  if (old_ws.has_value()) {
    relayout_workspace(*old_ws);
  }
  relayout_workspace(ws_id);
  m_Animating = true;
  return true;
}

void WindowManager::cycle_focus(bool forward) {
  auto *ws = m_Workspaces.active();
  if (ws == nullptr || ws->windows.empty()) {
    return;
  }
  const auto cur = m_Scene.focused_window();
  std::size_t idx = 0;
  for (std::size_t i = 0; i < ws->windows.size(); ++i) {
    if (ws->windows[i] == cur) {
      idx = i;
      break;
    }
  }
  const std::size_t next =
      forward ? ((idx + 1) % ws->windows.size())
              : ((idx + ws->windows.size() - 1) % ws->windows.size());
  const auto next_id = ws->windows[next];
  m_Scene.raise_window(next_id);
  m_Scene.set_window_focused(next_id);
}

void WindowManager::relayout_workspace(WorkspaceId ws_id) {
  auto *ws = m_Workspaces.find(ws_id);
  if (ws == nullptr) {
    return;
  }

  std::vector<raster::SurfaceId> live_wins;
  live_wins.reserve(ws->windows.size());
  for (const auto wid : ws->windows) {
    auto vit = m_Visuals.find(wid);
    if (m_Scene.find_window(wid) != nullptr &&
        (vit == m_Visuals.end() || !vit->second.closing)) {
      live_wins.push_back(wid);
    }
  }

  if (live_wins.empty()) {
    return;
  }

  if (m_OverviewActive && ws_id == m_Workspaces.active_id()) {
    const auto rects =
        compute_overview_layout(live_wins.size(), m_Workarea, m_LayoutCfg);
    for (std::size_t i = 0; i < live_wins.size(); ++i) {
      auto &vis = m_Visuals[live_wins[i]];
      vis.rect.set_target(rects[i]);
      vis.scale.set_target(1.0f);
      vis.opacity.set_target(1.0f);
    }
    m_Animating = true;
    return;
  }

  if (ws->layout_mode == LayoutMode::TilingMasterStack) {
    const auto rects =
        compute_master_stack_layout(live_wins.size(), m_Workarea, m_LayoutCfg);
    for (std::size_t i = 0; i < live_wins.size(); ++i) {
      const auto wid = live_wins[i];
      m_Scene.set_window_maximized(wid, false);
      m_Scene.set_window_geometry(wid, rects[i]);
      m_Visuals[wid].rect.set_target(rects[i]);
    }
    m_Animating = true;
    return;
  }

  // Floating mode: restore saved or current window geometry as spring target
  for (const auto wid : live_wins) {
    if (auto *w = m_Scene.find_window(wid)) {
      if (auto sit = m_SavedFloatingRects.find(wid);
          sit != m_SavedFloatingRects.end() && !w->maximized) {
        m_Scene.set_window_geometry(wid, sit->second);
      }
      m_Visuals[wid].rect.set_target(w->geometry);
    }
  }
  m_Animating = true;
}

void WindowManager::apply_snap(raster::SurfaceId id, SnapZone zone) {
  auto *w = m_Scene.find_window(id);
  if (w == nullptr || zone == SnapZone::None) {
    return;
  }
  const raster::RectF target = compute_snap_rect(zone, m_Workarea, m_LayoutCfg);
  if (target.empty()) {
    return;
  }
  m_Scene.set_window_maximized(id, zone == SnapZone::Maximize);
  m_Scene.set_window_geometry(id, target);
  if (auto it = m_Visuals.find(id); it != m_Visuals.end()) {
    it->second.rect.set_target(target);
  }
  if (zone != SnapZone::Maximize) {
    m_SavedFloatingRects[id] = target;
  }
  m_Animating = true;
}

void WindowManager::trigger_drop_pulse(raster::RectF target_rect,
                                       raster::Color color) {
  if (target_rect.empty()) {
    return;
  }
  m_DropPulses.push_back(DropPulseEffect{target_rect, color, 0.0f, 0.45f});
  m_Animating = true;
}

bool WindowManager::handle_wm_shortcut(const input::KeyInputEvent &key) {
  if (key.action != input::KeyAction::Pressed) {
    return false;
  }

  const bool alt = (key.modifiers & input::ModAlt) != 0;
  const bool super = (key.modifiers & input::ModSuper) != 0;

  if (alt && key.key == input::KeyCode::Tab) {
    cycle_focus((key.modifiers & input::ModShift) == 0);
    return true;
  }
  if (super && key.key == input::KeyCode::O) {
    toggle_overview();
    return true;
  }
  if (super && key.key == input::KeyCode::T) {
    toggle_tiling();
    return true;
  }
  if (super && key.key >= input::KeyCode::Digit1 &&
      key.key <= input::KeyCode::Digit4) {
    const WorkspaceId ws_id = static_cast<WorkspaceId>(
        static_cast<std::uint16_t>(key.key) -
        static_cast<std::uint16_t>(input::KeyCode::Digit1));
    (void)switch_workspace(ws_id);
    return true;
  }
  return false;
}

std::vector<raster::SceneEvent>
WindowManager::process_input(const input::InputEvent &event) {
  if (const auto *key = std::get_if<input::KeyInputEvent>(&event)) {
    if (handle_wm_shortcut(*key)) {
      return {};
    }
  }

  // Track pointer velocity for Drag Ghost tilt
  float ptr_dx = 0.0f;
  if (const auto *pm = std::get_if<input::PointerMoveEvent>(&event)) {
    ptr_dx = pm->x - m_LastPointerX;
    m_LastPointerX = pm->x;
    m_LastPointerY = pm->y;
  } else if (const auto *pb = std::get_if<input::PointerButtonEvent>(&event)) {
    m_LastPointerX = pb->x;
    m_LastPointerY = pb->y;
  }

  const auto prev_moving = m_Scene.moving_window();
  auto scene_events = m_Scene.process_input(event);
  const auto cur_moving = m_Scene.moving_window();

  // ---- Interactive Window Move Lift & Magnetic Edge Snap ----
  if (cur_moving.has_value()) {
    m_TrackedMoveWin = *cur_moving;
    if (auto *w = m_Scene.find_window(*cur_moving)) {
      auto &vis = m_Visuals[*cur_moving];
      vis.lifted = true;
      vis.scale.set_target(1.015f);
      vis.elevation.set_target(26.0f);
      // Track live drag smoothly (direct target following)
      vis.rect.snap(w->geometry);
    }

    const SnapZone zone =
        detect_snap_zone(m_LastPointerX, m_LastPointerY, m_Workarea, m_LayoutCfg);
    m_SnapPreviewZone = zone;
    if (zone != SnapZone::None) {
      m_SnapPreviewRect = compute_snap_rect(zone, m_Workarea, m_LayoutCfg);
      m_SnapPreviewAlpha.set_target(1.0f);
    } else {
      m_SnapPreviewAlpha.set_target(0.0f);
    }
    m_Animating = true;
  } else if (prev_moving.has_value() && !cur_moving.has_value()) {
    // Window move just ended: drop lift & commit active snap zone if any!
    const auto moved_id = *prev_moving;
    if (auto it = m_Visuals.find(moved_id); it != m_Visuals.end()) {
      it->second.lifted = false;
      it->second.scale.set_target(1.0f);
      it->second.elevation.set_target(16.0f);
    }
    if (m_LastPointerX > m_Workarea.x + m_Workarea.width + 4.0f) {
      // Dropped outside workarea onto right ┐-panel -> Responsive Window morphs into a live widget!
      scene_events.emplace_back(raster::SceneWindowAction{
          moved_id, raster::WindowChromeAction::MorphToWidget});
    } else if (m_SnapPreviewZone != SnapZone::None) {
      apply_snap(moved_id, m_SnapPreviewZone);
    } else if (const auto *w = m_Scene.find_window(moved_id)) {
      m_SavedFloatingRects[moved_id] = w->geometry;
      m_Visuals[moved_id].rect.set_target(w->geometry);
    }
    m_TrackedMoveWin = 0;
    m_SnapPreviewZone = SnapZone::None;
    m_SnapPreviewAlpha.set_target(0.0f);
    m_Animating = true;
  }

  // ---- Handle WM chrome button & app-handle actions ----
  std::vector<raster::SceneEvent> extra_events;
  for (const auto &ev : scene_events) {
    if (const auto *act = std::get_if<raster::SceneWindowAction>(&ev)) {
      if (act->action == raster::WindowChromeAction::Close) {
        request_close_window(act->surface_id);
      } else if (act->action == raster::WindowChromeAction::ToggleMaximize) {
        if (auto *w = m_Scene.find_window(act->surface_id)) {
          if (!w->maximized) {
            m_SavedFloatingRects[w->id] = w->geometry;
            m_Scene.set_window_maximized(w->id, true);
            m_Scene.set_window_geometry(w->id, m_Workarea);
          } else {
            m_Scene.set_window_maximized(w->id, false);
            if (auto sit = m_SavedFloatingRects.find(w->id);
                sit != m_SavedFloatingRects.end()) {
              m_Scene.set_window_geometry(w->id, sit->second);
            }
          }
          if (auto vit = m_Visuals.find(w->id); vit != m_Visuals.end()) {
            vit->second.rect.set_target(w->geometry);
          }
          const auto cr = w->content_rect_local();
          extra_events.emplace_back(raster::SceneWindowConfigured{
              w->id,
              static_cast<std::uint32_t>(std::max(1.0f, std::round(cr.width))),
              static_cast<std::uint32_t>(std::max(1.0f, std::round(cr.height))),
              w->scale_factor, w->focused, w->maximized});
          m_Animating = true;
        }
      }
    }
  }
  for (auto &ex : extra_events) {
    scene_events.push_back(std::move(ex));
  }

  // ---- Sync visual rect on interactive resize & handle Drop Pulses ----
  for (const auto &ev : scene_events) {
    if (const auto *cfg = std::get_if<raster::SceneWindowConfigured>(&ev)) {
      if (const auto *w = m_Scene.find_window(cfg->surface_id)) {
        if (auto it = m_Visuals.find(w->id); it != m_Visuals.end()) {
          it->second.rect.snap(w->geometry);
        }
        m_SavedFloatingRects[w->id] = w->geometry;
      }
    } else if (const auto *drop = std::get_if<raster::ScenePresentationDrop>(&ev)) {
      if (const auto *target_win = m_Scene.find_window(drop->target_surface_id)) {
        const auto cr = target_win->content_rect_screen();
        trigger_drop_pulse(raster::RectF{cr.x + drop->local_x - 40.0f,
                                         cr.y + drop->local_y - 30.0f, 80.0f,
                                         60.0f});
      }
    }
  }

  // ---- Tactile Live Drag Ghost update ----
  if (const auto &drag = m_Scene.active_drag(); drag.has_value()) {
    m_DragGhost.active = true;
    m_DragGhost.x = drag->pointer_x;
    m_DragGhost.y = drag->pointer_y;
    m_DragGhost.label =
        drag->object.label.empty() ? drag->object.object_uri : drag->object.label;
    m_DragGhost.object_type = drag->object.object_type;
    m_DragGhost.opacity.set_target(0.95f);
    // Tilt gently proportional to horizontal pointer velocity (clamped to +/- 14 deg)
    const float target_tilt = std::clamp(ptr_dx * 0.012f, -0.24f, 0.24f);
    m_DragGhost.tilt_rad.set_target(target_tilt);
    m_Animating = true;
  } else if (m_DragGhost.active) {
    m_DragGhost.active = false;
    m_DragGhost.opacity.set_target(0.0f);
    m_DragGhost.tilt_rad.set_target(0.0f);
    m_Workspaces.reset_drag_edge_portal();
    m_Animating = true;
  }

  return scene_events;
}

bool WindowManager::tick(float dt_sec) {
  bool active = false;

  // 1) Workspace slide & drag-at-edge workspace portal
  if (m_Workspaces.step_slide(dt_sec)) {
    active = true;
  }
  if (m_Scene.is_dragging()) {
    if (m_Workspaces.update_drag_edge_portal(m_LastPointerX, m_Workarea,
                                             dt_sec)) {
      sync_workspace_interactivity();
      active = true;
    }
  }

  // 2) Per-window spring animations + focus elevation + deferred close cleanup
  std::vector<raster::SurfaceId> finished_closing;
  for (auto &[id, vis] : m_Visuals) {
    if (!vis.closing && !vis.lifted) {
      if (const auto *w = m_Scene.find_window(id)) {
        vis.elevation.set_target(w->focused ? 16.0f : 7.0f);
        vis.opacity.set_target(w->focused ? 1.0f : 0.94f);
      }
    }
    if (vis.step(dt_sec)) {
      active = true;
    }
    if (vis.closing && vis.opacity.settled()) {
      finished_closing.push_back(id);
    }
  }

  for (const auto id : finished_closing) {
    unmanage_window(id);
    m_Scene.destroy_window(id);
  }

  // 3) Snap preview fade
  if (m_SnapPreviewAlpha.step(dt_sec)) {
    active = true;
  }

  // 4) Drag ghost tilt decay & opacity
  if (m_DragGhost.active) {
    // Relax tilt back towards 0 when cursor slows down
    m_DragGhost.tilt_rad.set_target(m_DragGhost.tilt_rad.target * 0.85f);
  }
  if (m_DragGhost.tilt_rad.step(dt_sec)) {
    active = true;
  }
  if (m_DragGhost.opacity.step(dt_sec)) {
    active = true;
  }

  // 5) Drop confirmation pulse rings
  for (auto &p : m_DropPulses) {
    p.elapsed += std::max(0.0f, dt_sec);
    if (!p.finished()) {
      active = true;
    }
  }
  m_DropPulses.erase(
      std::remove_if(m_DropPulses.begin(), m_DropPulses.end(),
                     [](const DropPulseEffect &p) { return p.finished(); }),
      m_DropPulses.end());

  m_Animating = active;
  return active;
}

void WindowManager::render_frame(raster::ICanvas2D &canvas) {
  // 1) Render stationary Desktop surfaces first
  for (const auto id : m_Scene.z_order()) {
    const auto *w = m_Scene.find_window(id);
    if (w != nullptr && w->role == protocol::SurfaceRole::Desktop) {
      m_Scene.paint_window(id, canvas);
    }
  }

  // 2) Magnetic Snap Preview glow (rendered behind the dragged window)
  if (m_SnapPreviewAlpha.value > 0.01f && !m_SnapPreviewRect.empty()) {
    const auto alpha =
        static_cast<std::uint8_t>(std::clamp(m_SnapPreviewAlpha.value, 0.0f, 1.0f) * 60.0f);
    const auto border_a =
        static_cast<std::uint8_t>(std::clamp(m_SnapPreviewAlpha.value, 0.0f, 1.0f) * 210.0f);
    canvas.fill_rect(m_SnapPreviewRect, raster::Radii{10, 10, 10, 10},
                     raster::Color{56, 189, 248, alpha});
    raster::Borders b;
    b.top = raster::BorderEdge{2.0f, raster::BorderStyle::Solid,
                               raster::Color{56, 189, 248, border_a}};
    b.right = b.top;
    b.bottom = b.top;
    b.left = b.top;
    b.radius = raster::Radii{10, 10, 10, 10};
    canvas.draw_borders(m_SnapPreviewRect, b);
  }

  // 3) Render visible workspace windows with spring transforms, shadows & opacity
  for (const auto id : m_Scene.z_order()) {
    const auto *w = m_Scene.find_window(id);
    if (w == nullptr || !w->visible ||
        w->role == protocol::SurfaceRole::Desktop) {
      continue;
    }

    float ws_dx = 0.0f;
    if (const auto ws_id = m_Workspaces.workspace_of(id)) {
      if (!m_Workspaces.is_workspace_visible(*ws_id)) {
        continue;
      }
      ws_dx = m_Workspaces.workspace_offset_x(*ws_id, m_Workarea.width);
    }

    raster::RectF vrect = w->geometry;
    float opacity = 1.0f;
    float scale = 1.0f;
    float elevation = 10.0f;
    if (auto it = m_Visuals.find(id); it != m_Visuals.end()) {
      vrect = it->second.rect.current();
      opacity = std::clamp(it->second.opacity.value, 0.0f, 1.0f);
      scale = std::max(0.05f, it->second.scale.value);
      elevation = std::max(0.0f, it->second.elevation.value);
    }

    if (opacity <= 0.005f || w->geometry.empty()) {
      continue;
    }

    const float sx = (vrect.width / std::max(1.0f, w->geometry.width)) * scale;
    const float sy = (vrect.height / std::max(1.0f, w->geometry.height)) * scale;
    const float cx = vrect.x + vrect.width * 0.5f + ws_dx;
    const float cy = vrect.y + vrect.height * 0.5f;
    const float orig_cx = w->geometry.x + w->geometry.width * 0.5f;
    const float orig_cy = w->geometry.y + w->geometry.height * 0.5f;

    canvas.save();
    canvas.multiply_opacity(opacity);

    // Dynamic elevation drop shadow behind window
    if (elevation > 0.5f && !w->maximized) {
      raster::BoxShadow sh;
      sh.box = raster::RectF{cx - (w->geometry.width * sx) * 0.5f,
                             cy - (w->geometry.height * sy) * 0.5f,
                             w->geometry.width * sx, w->geometry.height * sy};
      sh.radius = raster::Radii{10, 10, 10, 10};
      sh.offset_y = elevation * 0.4f;
      sh.blur = elevation * 1.5f;
      sh.color = raster::Color{0, 0, 0, static_cast<std::uint8_t>(110 * opacity)};
      canvas.draw_box_shadow(sh);
    }

    // Center-pivoted scale + workspace slide transform
    canvas.concat_transform(raster::Transform2D{
        sx, 0.0f, 0.0f, sy, cx - orig_cx * sx, cy - orig_cy * sy});
    m_Scene.paint_window(id, canvas);
    canvas.restore();
  }

  // 4) Genera Spotlight / Highlight overlay
  if (const auto &hl = m_Scene.current_highlight();
      hl.has_value() && !hl->screen_rect.empty()) {
    if (!hl->is_drop_target) {
      // Subtle spotlight scrim when in Genera pick mode
      canvas.fill_rect(m_Workarea, {}, raster::Color{2, 6, 23, 55});
    }
    const raster::Color accent = hl->is_drop_target
                                     ? raster::Color{34, 197, 94, 255}
                                     : raster::Color{56, 189, 248, 255};
    canvas.fill_rect(hl->screen_rect, raster::Radii{6, 6, 6, 6},
                     raster::Color{accent.r, accent.g, accent.b, 48});
    raster::Borders b;
    b.top = raster::BorderEdge{2.0f, raster::BorderStyle::Solid, accent};
    b.right = b.top;
    b.bottom = b.top;
    b.left = b.top;
    b.radius = raster::Radii{6, 6, 6, 6};
    canvas.draw_borders(hl->screen_rect, b);
  }

  // 5) Tactile tilted Live Drag Ghost pill
  if (m_DragGhost.opacity.value > 0.02f) {
    const float gx = m_DragGhost.x + 14.0f;
    const float gy = m_DragGhost.y + 14.0f;
    const float c = std::cos(m_DragGhost.tilt_rad.value);
    const float s = std::sin(m_DragGhost.tilt_rad.value);

    canvas.save();
    canvas.multiply_opacity(std::clamp(m_DragGhost.opacity.value, 0.0f, 1.0f));
    canvas.concat_transform(raster::Transform2D{c, s, -s, c, gx, gy});

    const raster::RectF pill{0.0f, 0.0f, 150.0f, 32.0f};
    raster::BoxShadow gsh;
    gsh.box = pill;
    gsh.radius = raster::Radii{8, 8, 8, 8};
    gsh.offset_y = 6.0f;
    gsh.blur = 14.0f;
    gsh.color = raster::Color{0, 0, 0, 140};
    canvas.draw_box_shadow(gsh);

    canvas.fill_rect(pill, raster::Radii{8, 8, 8, 8},
                     raster::Color{30, 41, 59, 235});
    raster::Borders pb;
    pb.top = raster::BorderEdge{1.5f, raster::BorderStyle::Solid,
                                raster::Color{56, 189, 248, 255}};
    pb.right = pb.top;
    pb.bottom = pb.top;
    pb.left = pb.top;
    pb.radius = raster::Radii{8, 8, 8, 8};
    canvas.draw_borders(pill, pb);

    raster::TextDrawParams tp;
    tp.font_size = 12.0f;
    tp.bounds = raster::RectF{10.0f, 6.0f, 130.0f, 20.0f};
    tp.baseline_y = 20.0f;
    tp.color = raster::Color{248, 250, 252, 255};
    tp.text = m_DragGhost.label;
    canvas.draw_text(tp);
    canvas.restore();
  }

  // 6) Expanding green Drop Confirmation Pulse rings
  for (const auto &pulse : m_DropPulses) {
    const float t = pulse.progress();
    const float expand = t * 18.0f;
    const auto alpha =
        static_cast<std::uint8_t>(std::max(0.0f, (1.0f - t) * 220.0f));
    const raster::RectF r{pulse.target_rect.x - expand,
                          pulse.target_rect.y - expand,
                          pulse.target_rect.width + expand * 2.0f,
                          pulse.target_rect.height + expand * 2.0f};
    raster::Borders b;
    b.top = raster::BorderEdge{
        2.5f * (1.0f - t * 0.5f), raster::BorderStyle::Solid,
        raster::Color{pulse.color.r, pulse.color.g, pulse.color.b, alpha}};
    b.right = b.top;
    b.bottom = b.top;
    b.left = b.top;
    b.radius = raster::Radii{10.0f + expand * 0.5f, 10.0f + expand * 0.5f,
                             10.0f + expand * 0.5f, 10.0f + expand * 0.5f};
    canvas.draw_borders(r, b);
  }
}

const WindowVisualState *
WindowManager::visual_state(raster::SurfaceId id) const noexcept {
  auto it = m_Visuals.find(id);
  return it != m_Visuals.end() ? &it->second : nullptr;
}

} // namespace giraffa::wm
