#ifndef RUNNER_FLUTTER_WINDOW_H_
#define RUNNER_FLUTTER_WINDOW_H_

#include <flutter/dart_project.h>
#include <flutter/flutter_view_controller.h>

#include <array>
#include <cstdint>
#include <memory>

#include "win32_window.h"

// A window that does nothing but host a Flutter view.
class FlutterWindow : public Win32Window {
 public:
  // Creates a new FlutterWindow hosting a Flutter view running |project|.
  explicit FlutterWindow(const flutter::DartProject& project);
  virtual ~FlutterWindow();

 protected:
  // Win32Window:
  bool OnCreate() override;
  void OnDestroy() override;
  LRESULT MessageHandler(HWND window, UINT const message, WPARAM const wparam,
                         LPARAM const lparam) noexcept override;

 private:
  static LRESULT CALLBACK FlutterViewSubclassProc(
      HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam,
      UINT_PTR subclass_id, DWORD_PTR ref_data) noexcept;

  void TrackModifiersOnKeyDown(WPARAM wparam, LPARAM lparam) noexcept;
  void TrackModifiersOnKeyUp(WPARAM wparam, LPARAM lparam) noexcept;
  void ReleaseModifiers(HWND hwnd, bool force_all) noexcept;

  // The project to run.
  flutter::DartProject project_;

  // The Flutter instance hosted by this window.
  std::unique_ptr<flutter::FlutterViewController> flutter_controller_;

  // Native child HWND hosting the Flutter view (FLUTTERVIEW).
  HWND flutter_view_hwnd_ = nullptr;

  // Bitmask of modifier keys (L/R Shift, Ctrl, Alt) currently seen as pressed.
  uint8_t tracked_modifiers_ = 0;

  // Last observed OEM scancodes for tracked modifier keys.
  std::array<UINT, 6> tracked_scancodes_ = {};
};

#endif  // RUNNER_FLUTTER_WINDOW_H_
