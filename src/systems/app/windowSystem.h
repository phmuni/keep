#pragma once
// The SDL3 window, and the start of the GPU layer in it.

#include "foundation/ecs/systemManager.h"
#include <SDL3/SDL_video.h>
#include <glm/glm.hpp>
#include <optional>
#include <string>
#include <vector>

class Renderer;

class WindowSystem : public BaseSystem {
private:
  SDL_Window *m_window = nullptr;
  bool m_vsync = true;
  float m_displayRate = 0.0f;
  uint64_t m_displayAskedNs = 0; // when the system was last asked for it
  bool m_cursorVisible = true;
  bool m_ready = false; // SDL, the window and the GPU layer all came up
  static inline bool s_highDensity = true;
  static inline bool s_sizeRequested = false;
  static inline bool s_unattended = false;
  static inline bool s_offscreen = false;
  static inline bool s_validation = false;
  static inline bool s_dialogs = true;

public:
  // The engine's icon on a window (and in macOS's Dock); a game with an assets/brand/icon.png of its own gets that one
  static void setIcon(SDL_Window *window);

  // False when there is no window to draw in (no display, no Vulkan 1.3): nothing else can start then
  bool ready() const { return m_ready; }

  // Whether the next window gets a framebuffer at the display's full pixel density (sharp on Retina and Wayland, and
  // the window scaled up on displays with a content scale). Off for deterministic runs, so their pictures do not
  // depend on the screen they ran on. Before the window is created.
  static void setHighDensity(bool enabled) { s_highDensity = enabled; }

  // For runs nobody watches: on macOS the app stays in the background (no Dock icon, no activation), which spares
  // the ~300 ms the first window waits for the system to bring it to the front. Before SDL starts, which is when the
  // window system is created.
  static void setUnattended(bool enabled) { s_unattended = enabled; }

  // No window at all, only what stands for one: frames are drawn and never shown, no display is needed, and the
  // system's window server never hears of the program. For the tests on macOS, whose window server keeps a Mach port of
  // every program that ever connected to it, and is killed, with the whole session, at some 300,000. Before SDL starts.
  static void setOffscreen(bool enabled) { s_offscreen = enabled; }
  static bool isOffscreen() { return s_offscreen; }

  // Whether an error that ends the program opens a window that waits for an answer. Off in the tests, which write it to
  // stderr instead: nobody answers them.
  static void setDialogs(bool enabled) { s_dialogs = enabled; }
  static void showError(const std::string &message, SDL_Window *window);

  // Whether Vulkan's validation layer checks everything the GPU is told, where it is installed (--validation)
  static void setValidation(bool enabled) { s_validation = enabled; }

  // A window that Vulkan can draw in, and starting the GPU layer in one; the launcher opens its own with these. A
  // person is told why when it cannot be.
  static SDL_Window *createWindow(const char *title, int width, int height, SDL_WindowFlags flags);
  static bool startGpu(SDL_Window *window, bool vsync);

  // Where a window sits and how big it is, in window units; what is remembered between runs of a game
  struct Placement {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
  };

  // The game asked for this size, so the default window is not grown on a scaled display (the size is exactly what
  // was asked). Before the window is created.
  static void setSizeRequested(bool requested) { s_sizeRequested = requested; }

  WindowSystem(float screenWidth, float screenHeight);
  bool initialize(float screenWidth, float screenHeight);
  // The renderer takes the size the window has now
  void onResize(Renderer &renderer);
  SDL_Window *getWindow() const;
  void setCursor(bool boolean);
  // Shows or hides the system cursor over the window; no-op when it already is so
  void setCursorVisible(bool visible);
  // No-op when the value is already applied
  void setVSync(bool enabled);
  // How many pictures a second the display the window is on shows, while frames wait for it; 0 without vsync, without
  // a display, or where the system does not tell
  float vsyncRate();
  // The rate of a display said to show `numerator` / `denominator` pictures a second. Windows may leave out the
  // fraction: 143 is a display of 143.98, and frames paced by 143 would have it show one of them twice every second.
  static float displayRate(int numerator, int denominator);
  // Borderless fullscreen at the desktop's size; the window comes back at its old size
  void setFullscreen(bool enabled);
  bool isFullscreen() const;

  // The window's size in window units (the SDL window size, not the framebuffer's pixels)
  glm::ivec2 getWindowSize() const;
  // Resizes the window to that many window units and waits for the system to do it, so getWindowSize answers with it
  // right after. A window that would then reach outside its display is centered; fullscreen keeps it for later.
  // Returns false for a size that is not positive.
  bool setWindowSize(int width, int height);
  // Window sizes worth offering on the display the window is on, smallest first: the common 16:9 sizes that fit its
  // usable bounds (what is left after the taskbar and menu bar), and always the usable bounds themselves
  std::vector<glm::ivec2> getResolutions() const;

  // The window's placement now, or nothing in fullscreen or minimized, where it is not the window's own
  std::optional<Placement> getPlacement() const;
  // Moves and resizes the window to a placement from an earlier run, if it still fits on a display that is connected
  // now; otherwise the window stays as it is, and is centered. Returns whether the placement was used.
  bool restorePlacement(const Placement &placement);
  // The window is created hidden, so it can be put in place before anyone sees it; this shows it
  void show();

  // Framebuffer pixels per window unit (2 on a Retina screen with a high density window, else 1)
  float getPixelDensity() const;
  // The scale at which UI drawn in window units reads as on a normal screen: the display's content scale over the
  // pixel density. 1 where the window units are already points (macOS), 1.5 on a Windows display set to 150 %.
  float getAutoUiScale() const;
};
