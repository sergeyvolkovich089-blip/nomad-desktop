#pragma once

#include <giraffa/input/events.hxx>

#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace giraffa::input {

/// Abstract OS-agnostic hardware/host input driver interface.
/// Concrete implementations wrap host Wayland seats, Linux libinput, or custom
/// kernel IRQ ring buffers without leaking any OS headers into the compositor.
class IInputSource {
public:
  virtual ~IInputSource() = default;

  /// Drains all currently pending raw input events into `out_events`.
  virtual void poll_events(std::vector<InputEvent> &out_events) = 0;
};

struct KeyTranslation {
  std::uint32_t keysym = 0;
  std::string utf8;
};

/// Abstract OS-agnostic keymap translator (replaces hard xkbcommon dependency).
/// A Linux host can implement this via xkbcommon; a custom OS can use BasicKeymap
/// or load custom layout tables.
class IKeymap {
public:
  virtual ~IKeymap() = default;

  /// Updates modifier state and translates physical KeyCode to logical keysym + UTF-8.
  virtual KeyTranslation translate(KeyCode key, KeyAction action,
                                   std::uint32_t &in_out_modifiers) = 0;
};

/// Pure C++ built-in US-QWERTY keymap (zero OS dependencies).
class BasicKeymap final : public IKeymap {
public:
  KeyTranslation translate(KeyCode key, KeyAction action,
                           std::uint32_t &in_out_modifiers) override;
};

/// Thread-safe input queue with high-frequency pointer-move and scroll coalescing
/// plus software pointer coordinate clamping for relative mouse drivers.
class InputQueue {
public:
  InputQueue(float screen_width = 1920.0f, float screen_height = 1080.0f) noexcept
      : m_ScreenWidth(screen_width), m_ScreenHeight(screen_height) {}

  void set_screen_bounds(float width, float height) noexcept;

  /// Pushes an event (safe to call from an input/IRQ thread).
  /// Relative PointerDeltaEvents are accumulated into clamped absolute PointerMoveEvents.
  /// Consecutive PointerMoveEvents and PointerScrollEvents are coalesced automatically.
  void push(InputEvent event);

  /// Pulls all events from `source` into this queue with coalescing.
  void ingest(IInputSource &source);

  /// Drains coalesced events in order for the compositor frame loop.
  std::vector<InputEvent> drain();

  [[nodiscard]] float pointer_x() const noexcept;
  [[nodiscard]] float pointer_y() const noexcept;
  [[nodiscard]] std::uint32_t modifiers() const noexcept;

private:
  mutable std::mutex m_Mutex;
  std::deque<InputEvent> m_Queue;
  float m_ScreenWidth = 1920.0f;
  float m_ScreenHeight = 1080.0f;
  float m_PointerX = 0.0f;
  float m_PointerY = 0.0f;
  std::uint32_t m_Modifiers = 0;
};

} // namespace giraffa::input
