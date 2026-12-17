#pragma once

#include <giraffa/input/events.hxx>

#include <cstdint>

namespace giraffa::backend {

/// Translates Linux evdev keycodes (KEY_* from <linux/input-event-codes.h>,
/// used by both libinput and Wayland wl_keyboard) into OS-agnostic giraffa::input::KeyCode.
[[nodiscard]] constexpr input::KeyCode
evdev_key_to_keycode(std::uint32_t evdev_code) noexcept {
  switch (evdev_code) {
  case 1:   return input::KeyCode::Escape;
  case 2:   return input::KeyCode::Digit1;
  case 3:   return input::KeyCode::Digit2;
  case 4:   return input::KeyCode::Digit3;
  case 5:   return input::KeyCode::Digit4;
  case 6:   return input::KeyCode::Digit5;
  case 7:   return input::KeyCode::Digit6;
  case 8:   return input::KeyCode::Digit7;
  case 9:   return input::KeyCode::Digit8;
  case 10:  return input::KeyCode::Digit9;
  case 11:  return input::KeyCode::Digit0;
  case 12:  return input::KeyCode::Minus;
  case 13:  return input::KeyCode::Equal;
  case 14:  return input::KeyCode::Backspace;
  case 15:  return input::KeyCode::Tab;
  case 16:  return input::KeyCode::Q;
  case 17:  return input::KeyCode::W;
  case 18:  return input::KeyCode::E;
  case 19:  return input::KeyCode::R;
  case 20:  return input::KeyCode::T;
  case 21:  return input::KeyCode::Y;
  case 22:  return input::KeyCode::U;
  case 23:  return input::KeyCode::I;
  case 24:  return input::KeyCode::O;
  case 25:  return input::KeyCode::P;
  case 26:  return input::KeyCode::LeftBracket;
  case 27:  return input::KeyCode::RightBracket;
  case 28:  return input::KeyCode::Enter;
  case 29:  return input::KeyCode::LeftControl;
  case 30:  return input::KeyCode::A;
  case 31:  return input::KeyCode::S;
  case 32:  return input::KeyCode::D;
  case 33:  return input::KeyCode::F;
  case 34:  return input::KeyCode::G;
  case 35:  return input::KeyCode::H;
  case 36:  return input::KeyCode::J;
  case 37:  return input::KeyCode::K;
  case 38:  return input::KeyCode::L;
  case 39:  return input::KeyCode::Semicolon;
  case 40:  return input::KeyCode::Apostrophe;
  case 41:  return input::KeyCode::Grave;
  case 42:  return input::KeyCode::LeftShift;
  case 43:  return input::KeyCode::Backslash;
  case 44:  return input::KeyCode::Z;
  case 45:  return input::KeyCode::X;
  case 46:  return input::KeyCode::C;
  case 47:  return input::KeyCode::V;
  case 48:  return input::KeyCode::B;
  case 49:  return input::KeyCode::N;
  case 50:  return input::KeyCode::M;
  case 51:  return input::KeyCode::Comma;
  case 52:  return input::KeyCode::Period;
  case 53:  return input::KeyCode::Slash;
  case 54:  return input::KeyCode::RightShift;
  case 56:  return input::KeyCode::LeftAlt;
  case 57:  return input::KeyCode::Space;
  case 58:  return input::KeyCode::CapsLock;
  case 59:  return input::KeyCode::F1;
  case 60:  return input::KeyCode::F2;
  case 61:  return input::KeyCode::F3;
  case 62:  return input::KeyCode::F4;
  case 63:  return input::KeyCode::F5;
  case 64:  return input::KeyCode::F6;
  case 65:  return input::KeyCode::F7;
  case 66:  return input::KeyCode::F8;
  case 67:  return input::KeyCode::F9;
  case 68:  return input::KeyCode::F10;
  case 87:  return input::KeyCode::F11;
  case 88:  return input::KeyCode::F12;
  case 97:  return input::KeyCode::RightControl;
  case 100: return input::KeyCode::RightAlt;
  case 102: return input::KeyCode::Home;
  case 103: return input::KeyCode::Up;
  case 104: return input::KeyCode::PageUp;
  case 105: return input::KeyCode::Left;
  case 106: return input::KeyCode::Right;
  case 107: return input::KeyCode::End;
  case 108: return input::KeyCode::Down;
  case 109: return input::KeyCode::PageDown;
  case 110: return input::KeyCode::Insert;
  case 111: return input::KeyCode::Delete;
  case 125: return input::KeyCode::LeftSuper;
  case 126: return input::KeyCode::RightSuper;
  default:  return input::KeyCode::Unknown;
  }
}

/// Translates Linux evdev mouse button codes (BTN_LEFT=0x110, BTN_RIGHT=0x111, etc.)
/// into Giraffa platform-neutral MouseButton indices.
[[nodiscard]] constexpr std::uint32_t
evdev_button_to_mouse_button(std::uint32_t evdev_btn) noexcept {
  switch (evdev_btn) {
  case 0x110: return static_cast<std::uint32_t>(input::MouseButton::Left);
  case 0x111: return static_cast<std::uint32_t>(input::MouseButton::Right);
  case 0x112: return static_cast<std::uint32_t>(input::MouseButton::Middle);
  case 0x113: return static_cast<std::uint32_t>(input::MouseButton::Back);
  case 0x114: return static_cast<std::uint32_t>(input::MouseButton::Forward);
  default:    return evdev_btn;
  }
}

} // namespace giraffa::backend
