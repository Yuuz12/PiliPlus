#include "flutter_window.h"

#include <commctrl.h>

#include <optional>

#include "flutter/generated_plugin_registrant.h"

namespace {

constexpr UINT_PTR kFlutterViewSubclassId = 1;
constexpr UINT kSyncModifiersMessage = WM_APP + 0x701;

struct ModifierKeyInfo {
  UINT specific_vk;
  UINT generic_vk;
  UINT default_scancode;
  bool is_extended;
};

constexpr std::array<ModifierKeyInfo, 6> kModifierKeys = {{
    {VK_LSHIFT, VK_SHIFT, 0x2A, false},
    {VK_RSHIFT, VK_SHIFT, 0x36, false},
    {VK_LCONTROL, VK_CONTROL, 0x1D, false},
    {VK_RCONTROL, VK_CONTROL, 0x1D, true},
    {VK_LMENU, VK_MENU, 0x38, false},
    {VK_RMENU, VK_MENU, 0x38, true},
}};

int ResolveModifierIndex(WPARAM wparam, LPARAM lparam) noexcept {
  const UINT scancode = static_cast<UINT>((lparam >> 16) & 0xFF);
  const bool is_extended = ((lparam >> 24) & 0x1) != 0;
  switch (wparam) {
    case VK_SHIFT: {
      const UINT mapped = ::MapVirtualKeyW(scancode, MAPVK_VSC_TO_VK_EX);
      if (mapped == VK_RSHIFT || scancode == 0x36) {
        return 1;
      }
      return 0;
    }
    case VK_LSHIFT:
      return 0;
    case VK_RSHIFT:
      return 1;
    case VK_CONTROL:
      return is_extended ? 3 : 2;
    case VK_LCONTROL:
      return 2;
    case VK_RCONTROL:
      return 3;
    case VK_MENU:
      return is_extended ? 5 : 4;
    case VK_LMENU:
      return 4;
    case VK_RMENU:
      return 5;
    default:
      return -1;
  }
}

LPARAM MakeKeyUpLParam(UINT scancode, bool is_extended) noexcept {
  const DWORD bits = 1u |
                     ((scancode & 0xFFu) << 16) |
                     (is_extended ? (1u << 24) : 0u) |
                     (1u << 30) |
                     (1u << 31);
  return static_cast<LPARAM>(static_cast<DWORD_PTR>(bits));
}

}  // namespace

FlutterWindow::FlutterWindow(const flutter::DartProject& project)
    : project_(project) {}

FlutterWindow::~FlutterWindow() {}

bool FlutterWindow::OnCreate() {
  if (!Win32Window::OnCreate()) {
    return false;
  }

  RECT frame = GetClientArea();

  // The size here must match the window dimensions to avoid unnecessary surface
  // creation / destruction in the startup path.
  flutter_controller_ = std::make_unique<flutter::FlutterViewController>(
      frame.right - frame.left, frame.bottom - frame.top, project_);
  // Ensure that basic setup of the controller was successful.
  if (!flutter_controller_->engine() || !flutter_controller_->view()) {
    return false;
  }
  RegisterPlugins(flutter_controller_->engine());

  HWND flutter_view_hwnd = flutter_controller_->view()->GetNativeWindow();
  SetChildContent(flutter_view_hwnd);
  if (::SetWindowSubclass(flutter_view_hwnd, FlutterViewSubclassProc,
                          kFlutterViewSubclassId,
                          reinterpret_cast<DWORD_PTR>(this))) {
    flutter_view_hwnd_ = flutter_view_hwnd;
  }

  // flutter_controller_->engine()->SetNextFrameCallback([&]() {
  //   this->Show();
  // });

  // Flutter can complete the first frame before the "show window" callback is
  // registered. The following call ensures a frame is pending to ensure the
  // window is shown. It is a no-op if the first frame hasn't completed yet.
  flutter_controller_->ForceRedraw();

  return true;
}

void FlutterWindow::OnDestroy() {
  if (flutter_view_hwnd_ != nullptr) {
    ::RemoveWindowSubclass(flutter_view_hwnd_, FlutterViewSubclassProc,
                           kFlutterViewSubclassId);
    flutter_view_hwnd_ = nullptr;
  }
  tracked_modifiers_ = 0;
  tracked_scancodes_.fill(0);

  if (flutter_controller_) {
    flutter_controller_ = nullptr;
  }

  Win32Window::OnDestroy();
}

LRESULT
FlutterWindow::MessageHandler(HWND hwnd, UINT const message,
                              WPARAM const wparam,
                              LPARAM const lparam) noexcept {
  if (message == WM_ACTIVATE && LOWORD(wparam) == WA_INACTIVE &&
      flutter_view_hwnd_ != nullptr && tracked_modifiers_ != 0) {
    ::SendMessageW(flutter_view_hwnd_, kSyncModifiersMessage, 1, 0);
  }

  // Give Flutter, including plugins, an opportunity to handle window messages.
  if (flutter_controller_) {
    std::optional<LRESULT> result =
        flutter_controller_->HandleTopLevelWindowProc(hwnd, message, wparam,
                                                      lparam);
    if (result) {
      return *result;
    }
  }

  switch (message) {
    case WM_FONTCHANGE:
      flutter_controller_->engine()->ReloadSystemFonts();
      break;
  }

  return Win32Window::MessageHandler(hwnd, message, wparam, lparam);
}

// static
LRESULT CALLBACK FlutterWindow::FlutterViewSubclassProc(
    HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam,
    UINT_PTR subclass_id, DWORD_PTR ref_data) noexcept {
  auto* self = reinterpret_cast<FlutterWindow*>(ref_data);
  if (message == WM_NCDESTROY) {
    ::RemoveWindowSubclass(hwnd, FlutterViewSubclassProc, subclass_id);
    if (self != nullptr && self->flutter_view_hwnd_ == hwnd) {
      self->flutter_view_hwnd_ = nullptr;
    }
    return ::DefSubclassProc(hwnd, message, wparam, lparam);
  }

  if (self != nullptr) {
    switch (message) {
      case kSyncModifiersMessage:
        self->ReleaseModifiers(hwnd, wparam != 0);
        return 0;
      case WM_KEYDOWN:
      case WM_SYSKEYDOWN:
        self->TrackModifiersOnKeyDown(wparam, lparam);
        break;
      case WM_KEYUP:
      case WM_SYSKEYUP:
        self->TrackModifiersOnKeyUp(wparam, lparam);
        break;
      case WM_KILLFOCUS:
        self->ReleaseModifiers(hwnd, /*force_all=*/true);
        break;
      case WM_SETFOCUS: {
        const LRESULT result = ::DefSubclassProc(hwnd, message, wparam, lparam);
        self->ReleaseModifiers(hwnd, /*force_all=*/false);
        return result;
      }
      case WM_MOUSEWHEEL:
      case WM_MOUSEHWHEEL:
      case WM_LBUTTONDOWN:
      case WM_RBUTTONDOWN:
      case WM_MBUTTONDOWN:
        self->ReleaseModifiers(hwnd, /*force_all=*/false);
        break;
    }
  }

  return ::DefSubclassProc(hwnd, message, wparam, lparam);
}

void FlutterWindow::TrackModifiersOnKeyDown(WPARAM wparam,
                                            LPARAM lparam) noexcept {
  const int index = ResolveModifierIndex(wparam, lparam);
  if (index >= 0) {
    const size_t i = static_cast<size_t>(index);
    tracked_modifiers_ |= static_cast<uint8_t>(1u << i);
    const UINT scancode = static_cast<UINT>((lparam >> 16) & 0xFF);
    if (scancode != 0) {
      tracked_scancodes_[i] = scancode;
    }
  }
  // Flutter's KeyboardKeyEmbedderHandler may also synchronize currently held
  // modifiers via GetKeyState on any key event (e.g. IME VK_PROCESSKEY or
  // modifier held prior to gaining focus).
  for (size_t i = 0; i < kModifierKeys.size(); ++i) {
    if (::GetKeyState(static_cast<int>(kModifierKeys[i].specific_vk)) < 0) {
      tracked_modifiers_ |= static_cast<uint8_t>(1u << i);
    }
  }
}

void FlutterWindow::TrackModifiersOnKeyUp(WPARAM wparam,
                                          LPARAM lparam) noexcept {
  const int index = ResolveModifierIndex(wparam, lparam);
  if (index >= 0) {
    const size_t i = static_cast<size_t>(index);
    tracked_modifiers_ &= static_cast<uint8_t>(~(1u << i));
    tracked_scancodes_[i] = 0;
  }
  for (size_t i = 0; i < kModifierKeys.size(); ++i) {
    if (static_cast<int>(i) == index) {
      continue;
    }
    if (::GetKeyState(static_cast<int>(kModifierKeys[i].specific_vk)) < 0) {
      tracked_modifiers_ |= static_cast<uint8_t>(1u << i);
    }
  }
}

void FlutterWindow::ReleaseModifiers(HWND hwnd, bool force_all) noexcept {
  if (tracked_modifiers_ == 0) {
    return;
  }
  for (size_t i = 0; i < kModifierKeys.size(); ++i) {
    const uint8_t bit = static_cast<uint8_t>(1u << i);
    if ((tracked_modifiers_ & bit) == 0) {
      continue;
    }
    const auto& info = kModifierKeys[i];
    if (!force_all &&
        ::GetAsyncKeyState(static_cast<int>(info.specific_vk)) < 0) {
      continue;
    }
    tracked_modifiers_ &= static_cast<uint8_t>(~bit);
    UINT scancode = tracked_scancodes_[i];
    tracked_scancodes_[i] = 0;
    if (scancode == 0) {
      scancode = ::MapVirtualKeyW(info.specific_vk, MAPVK_VK_TO_VSC) & 0xFFu;
      if (scancode == 0) {
        scancode = info.default_scancode;
      }
    }
    const LPARAM up_lparam = MakeKeyUpLParam(scancode, info.is_extended);
    ::DefSubclassProc(hwnd, WM_KEYUP, static_cast<WPARAM>(info.generic_vk),
                      up_lparam);
  }
}
