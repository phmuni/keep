// Menus (src/engine/menu.h) and the loading screen (src/engine/loadingScreen.h): options, actions reaching the
// game, the stack of menus and back, Escape in each mode, and the screen shown while a scene loads. The pause menu's
// own tests are in pauseMenuTests.cpp; the Lua side is in tests/lua/menu.lua.

#include "engine/engine.h"
#include "engine/loadingScreen.h"
#include "engine/menu.h"
#include "engine/pauseMenu.h"
#include "engine/playerSettings.h"
#include "foundation/config.h"
#include "gpu/gpu.h"
#include "scripting/scriptSystem.h"
#include "systems/app/inputSystem.h"
#include "systems/scene/saveData.h"
#include "testing.h"
#include "uiHelpers.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControl.h>
#include <SDL3/SDL.h>
#include <algorithm>
#include <filesystem>
#include <memory>
#include <sol/sol.hpp>
#include <string>
#include <utility>
#include <vector>

using namespace testing::ui;

namespace {
const char *kMain = "../tests/fixtures/ui/menu_main.rml";
const char *kPauseDocument = "../tests/fixtures/ui/pause_menu.rml";
const char *kLoading = "../tests/fixtures/ui/loading.rml";
const char *kScene = "../tests/fixtures/loading_scene.json";
const char *kGameScript = "../tests/fixtures/menu_game.lua";

// Whether the document that holds the element is shown (menus below the top one are hidden)
bool documentShown(Engine &engine, const char *id) {
  Rml::Element *found = element(engine, id);
  return found && found->GetOwnerDocument()->IsVisible();
}

MenuOptions named(const char *name) {
  MenuOptions options;
  options.name = name;
  return options;
}
} // namespace

// pause, freeCursor and blockInput each decide on their own, for a menu that is not the pause menu
TEST_CASE(menu_options) {
  Engine *game = &engine;
  game->setToggle(Toggle::CursorLock, true);
  MenuOptions all = named("all");
  Menu *menu = &game->ui().menu(kMain, all); // opens it
  CHECK_EQ(menu->name(), std::string("all"));
  steps.step(2, [game, menu] {
    CHECK(menu->isOpen());
    CHECK_EQ(menu->documentPath(), std::string(kMain));
    CHECK(game->isToggled(Toggle::Paused));
    CHECK(!game->isToggled(Toggle::CursorLock)); // freed for the menu
    CHECK(gameInputBlocked(*game));
    CHECK(documentShown(*game, "main_play"));
    CHECK(game->getSystemManager().getSystem<MenuSystem>().showsCursor());
    menu->close();
  });
  steps.step(2, [game, menu] {
    CHECK(!menu->isOpen());
    CHECK(!game->isToggled(Toggle::Paused));
    CHECK(game->isToggled(Toggle::CursorLock)); // given back as it was
    CHECK(!gameInputBlocked(*game));
    CHECK(!documentShown(*game, "main_play"));
    // None of the three: the game goes on under it
    MenuOptions none = named("all");
    none.pause = false;
    none.freeCursor = false;
    none.blockInput = false;
    game->ui().menu(kMain, none); // the same menu again, with other options
    CHECK(menu->options().pause == false);
  });
  steps.step(2, [game, menu] {
    CHECK(menu->isOpen());
    CHECK(!game->isToggled(Toggle::Paused));
    CHECK(game->isToggled(Toggle::CursorLock));
    CHECK(!gameInputBlocked(*game));
    CHECK(!game->getSystemManager().getSystem<MenuSystem>().showsCursor());
    game->ui().menu(kMain, named("all")); // already open: still one opening
    menu->close();
  });
  steps.step(2, [menu] { CHECK(!menu->isOpen()); });
}

// The game's own options (PlayerSettings::add) in a menu, like the engine's
TEST_CASE(menu_with_the_games_own_options) {
  Engine *game = &engine;
  PlayerOption speed;
  speed.defaultValue = 1.0;
  speed.min = 0.2;
  speed.max = 3.0;
  speed.step = 0.1;
  CHECK(engine.settings().add("cameraSpeed", speed));
  engine.getSystemManager().getSystem<SaveData>().set("engine.settings.difficulty",
                                                      std::string("Hard")); // chosen the last time
  PlayerOption difficulty;
  difficulty.choices = {"Easy", "Normal", "Hard"};
  difficulty.defaultValue = std::string("Normal");
  CHECK(engine.settings().add("difficulty", difficulty));
  CHECK_EQ(engine.settings().label("difficulty"), std::string("Hard"));
  auto heard = std::make_shared<std::vector<std::string>>();
  engine.settings().onChanged([heard](const std::string &name) { heard->push_back(name); });
  engine.ui().menu("../tests/fixtures/ui/own_options.rml", named("own_options"));
  steps.step(3, [game, heard] {
    CHECK_EQ(element(*game, "difficulty")->GetInnerRML(), std::string("Hard"));
    CHECK(heard->empty()); // opening the menu changes nothing
    click(*game, "difficulty");
    auto *slider = dynamic_cast<Rml::ElementFormControl *>(element(*game, "speed"));
    CHECK(slider != nullptr);
    if (slider)
      slider->SetValue("2.5");
  });
  steps.step(3, [game, heard] {
    CHECK_EQ(element(*game, "difficulty")->GetInnerRML(), std::string("Easy"));
    CHECK_NEAR(std::get<double>(game->settings().get("cameraSpeed")), 2.5, 1e-6);
    CHECK_EQ(heard->size(), size_t(2));
    game->setGameName("OtherEngineTestGame"); // no choice saved there: the default, and the game is told
    CHECK_EQ(game->settings().label("difficulty"), std::string("Normal"));
    CHECK_EQ(heard->size(), size_t(3));
    game->settings().onChanged(nullptr);
  });
}

// A document that is not there: a warning, and the menu does not open
TEST_CASE(menu_missing_document) {
  Menu *menu = &engine.ui().menu("ui/no_such_menu.rml");
  steps.step(2, [menu] {
    CHECK(!menu->isOpen());
    CHECK(menu->documentPath().empty());
  });
}

// action('name') reaches the game: Lua's onMenuAction(menu, name), and the C++ callback; the pause menu's too (with the
// name "pause"); onMenuOpened and onMenuClosed with the name
TEST_CASE(menu_actions_and_callbacks) {
  CHECK(engine.scripts().runGameScript(EngineConfig::resolvePath(kGameScript)));
  auto actions = std::make_shared<std::string>();
  auto events = std::make_shared<std::string>();
  engine.ui().onMenuAction(
      [actions](const std::string &menu, const std::string &name) { *actions += menu + ":" + name + ";"; });
  engine.ui().onMenuOpened([events](const std::string &menu) { *events += "+" + menu; });
  engine.ui().onMenuClosed([events](const std::string &menu) { *events += "-" + menu; });
  Menu *menu = &engine.ui().menu(kMain); // named after the file: menu_main
  CHECK_EQ(menu->name(), std::string("menu_main"));
  auto own = std::make_shared<int>(0);
  menu->onAction([own](const std::string &) { ++*own; });

  Engine *game = &engine;
  steps.step(2, [game] {
    CHECK_EQ(gameString(*game, "opened"), std::string("menu_main;"));
    click(*game, "main_play");
  });
  steps.step(2, [game, actions, own] {
    CHECK_EQ(gameString(*game, "action"), std::string("menu_main:play"));
    CHECK_EQ(*actions, std::string("menu_main:play;"));
    CHECK_EQ(*own, 1);
    click(*game, "main_close");
  });
  steps.step(2, [game, events] {
    CHECK_EQ(gameString(*game, "closed"), std::string("menu_main;"));
    CHECK_EQ(*events, std::string("+menu_main-menu_main"));
    // The pause menu: its action reaches the generic callback with the name "pause"
    PauseMenuOptions options;
    options.document = kPauseDocument;
    game->getSystemManager().getSystem<MenuSystem>().pauseMenu().configure(options);
    game->getSystemManager().getSystem<MenuSystem>().pauseMenu().open();
  });
  steps.step(2, [game] { click(*game, "action"); });
  steps.step(2, [game, actions] {
    CHECK_EQ(gameString(*game, "action"), std::string("pause:hello"));
    CHECK_EQ(*actions, std::string("menu_main:play;pause:hello;"));
    game->getSystemManager().getSystem<MenuSystem>().pauseMenu().close();
  });
}

// A menu opened over another takes the input; closing it shows the one below again; the game's state is given back
// in order
TEST_CASE(menu_stack_and_back) {
  Engine *game = &engine;
  game->setToggle(Toggle::CursorLock, true);
  Menu *main = &game->ui().menu(kMain);
  steps.step(2, [game] {
    CHECK(documentShown(*game, "main_play"));
    click(*game, "main_options"); // open('...menu_options.rml')
  });
  steps.step(2, [game, main] {
    Menu *options = game->getSystemManager().getSystem<MenuSystem>().find("menu_options");
    CHECK(options != nullptr);
    CHECK(options && options->isOpen());
    CHECK(main->isOpen());                     // still on the stack...
    CHECK(!documentShown(*game, "main_play")); // ...but out of sight
    CHECK(documentShown(*game, "options_screen"));
    CHECK_EQ(game->getSystemManager().getSystem<MenuSystem>().topName(), std::string("menu_options"));
    CHECK(game->isToggled(Toggle::Paused)); // the one below pauses; the one on top leaves it alone
    click(*game, "options_action");         // no game script here: nothing to call, and no failure
  });
  steps.step(2, [game] {
    click(*game, "options_back"); // back() on the first screen closes it
  });
  steps.step(2, [game, main] {
    Menu *options = game->getSystemManager().getSystem<MenuSystem>().find("menu_options");
    CHECK(options && !options->isOpen());
    CHECK(main->isOpen());
    CHECK(documentShown(*game, "main_play")); // shown again
    CHECK(!documentShown(*game, "options_screen"));
    CHECK_EQ(game->getSystemManager().getSystem<MenuSystem>().topName(), std::string("menu_main"));
    CHECK(game->isToggled(Toggle::Paused));
    CHECK(!game->isToggled(Toggle::CursorLock));
    click(*game, "main_options");
  });
  steps.step(2, [game, main] {
    // Closing the one below closes what is over it, and gives the state back
    main->close();
    Menu *options = game->getSystemManager().getSystem<MenuSystem>().find("menu_options");
    CHECK(options && !options->isOpen());
    CHECK(!main->isOpen());
    CHECK(!game->getSystemManager().getSystem<MenuSystem>().anyOpen());
  });
  steps.step(2, [game] {
    CHECK(!game->isToggled(Toggle::Paused));
    CHECK(game->isToggled(Toggle::CursorLock));
    CHECK(!gameInputBlocked(*game));
  });
}

// Escape goes to the menu on top only, and does what that menu's option says
TEST_CASE(menu_escape_modes) {
  Engine *game = &engine;
  // none: a main menu stays; what is opened over it closes with Escape
  MenuOptions none = named("main");
  none.escape = MenuEscape::None;
  Menu *main = &game->ui().menu(kMain, none);
  steps.step(2, [game] { click(*game, "main_options"); });
  steps.step(2, [] { pressEscape(); });
  steps.step(3, [game, main] {
    Menu *options = game->getSystemManager().getSystem<MenuSystem>().find("menu_options");
    CHECK(options && !options->isOpen()); // Escape closed the menu on top
    CHECK(main->isOpen());
    pressEscape();
  });
  steps.step(3, [game, main] {
    CHECK(main->isOpen()); // escape = none: nothing
    main->close();
    MenuOptions back = named("main");
    back.escape = MenuEscape::Back;
    game->ui().menu(kMain, back);
  });
  steps.step(2, [game] { click(*game, "main_second"); });
  steps.step(2, [game] {
    CHECK(documentShown(*game, "main_back"));
    pressEscape();
  });
  steps.step(3, [game, main] {
    CHECK(main->isOpen());
    CHECK(documentShown(*game, "main_play")); // back: the first screen
    pressEscape();
  });
  steps.step(3, [game, main] {
    CHECK(main->isOpen()); // back never closes on the first screen
    main->close();
    game->ui().menu(kMain, named("main")); // close, the default
  });
  steps.step(2, [] { pressEscape(); });
  steps.step(3, [main] { CHECK(!main->isOpen()); });
}

// Escape with the pause menu enabled does not open it over another menu
TEST_CASE(menu_escape_does_not_open_pause_over_a_menu) {
  Engine *game = &engine;
  PauseMenuOptions options;
  options.document = kPauseDocument;
  game->getSystemManager().getSystem<MenuSystem>().pauseMenu().configure(options);
  MenuOptions none = named("main");
  none.escape = MenuEscape::None;
  game->ui().menu(kMain, none);
  steps.step(2, [] { pressEscape(); });
  steps.step(3, [game] {
    CHECK(!game->getSystemManager().getSystem<MenuSystem>().pauseMenu().isOpen());
    CHECK_EQ(game->getSystemManager().getSystem<MenuSystem>().topName(), std::string("main"));
    game->getSystemManager().getSystem<MenuSystem>().find("main")->close();
    pressEscape();
  });
  steps.step(3, [game] {
    CHECK(game->getSystemManager().getSystem<MenuSystem>().pauseMenu().isOpen());
  }); // and it opens when no menu is
}

// What the screen does as a load goes on, fed the way Engine feeds it every frame. Tests run deterministically, where a
// scene switches in the frame it was asked for and never stays pending, so the load is simulated here (the whole
// sequence in one step, before the engine's own call for that frame, which sees no load).
TEST_CASE(loading_screen_during_a_load) {
  LoadingScreenOptions options;
  options.document = kLoading;
  options.delay = 0.25f;
  options.minimumTime = 0.3f;
  engine.ui().loadingScreen(options);
  Engine *game = &engine;
  LoadingScreen *screen = &engine.getSystemManager().getSystem<LoadingScreen>();
  CHECK(screen->isEnabled());
  CHECK(!screen->isShown());
  CHECK(!documentShown(*game, "loading_percent"));
  auto percent = [game]() {
    game->uiContext()->Update(); // the data model writes its change into the document
    Rml::Element *text = element(*game, "loading_percent");
    return text ? text->GetInnerRML() : std::string("none");
  };
  steps.step(1, [game, screen, percent] {
    screen->update(0.1f, true, 0.0f);
    CHECK(!screen->isShown()); // less than `delay` into the load
    screen->update(0.1f, true, 0.0f);
    CHECK(!screen->isShown());
    screen->update(0.1f, true, 0.25f); // 0.3 seconds: due
    CHECK(screen->isShown());
    CHECK(documentShown(*game, "loading_percent"));
    CHECK_EQ(percent(), std::string("25"));
    screen->update(0.1f, true, 0.6f);
    CHECK_EQ(percent(), std::string("60")); // the progress follows
    screen->update(0.1f, false, 1.0f);      // the scene arrived...
    CHECK(screen->isShown());               // ...but the screen stays for its minimum time (0.2 so far)
    CHECK_EQ(percent(), std::string("100"));
    screen->update(0.1f, false, 1.0f);
    CHECK(!screen->isShown()); // 0.3: closed
    CHECK(!documentShown(*game, "loading_percent"));
    // A load over before `delay` never shows it
    screen->update(0.1f, true, 0.0f);
    screen->update(0.1f, false, 1.0f);
    CHECK(!screen->isShown());
    // stop() ends one in progress (a play session ending)
    screen->update(0.3f, true, 0.5f);
    CHECK(screen->isShown());
    screen->stop();
    CHECK(!screen->isShown());
  });
}

// A load that is over before `delay` never shows it; turned off, it does not show at all
TEST_CASE(loading_screen_delay_and_off) {
  LoadingScreenOptions options;
  options.document = kLoading;
  options.delay = 5.0f;
  engine.ui().loadingScreen(options);
  Engine *game = &engine;
  LoadingScreen *screen = &engine.getSystemManager().getSystem<LoadingScreen>();
  steps.step(1, [game] { game->loadScene(kScene); });
  steps.until([game]() { return !game->isLoadingScene(); }, "the scene to load", 300);
  steps.step(2, [game, screen] {
    CHECK(!screen->isShown()); // done long before 5 seconds
    game->ui().loadingScreen(false);
    CHECK(!screen->isEnabled());
    game->loadScene(kScene);
  });
  steps.until([game]() { return !game->isLoadingScene(); }, "the scene to load again", 300);
  steps.step(2, [screen] { CHECK(!screen->isShown()); });
}

// The first frames of a scene, which make its shadows and pictures, are not shown: the window keeps the picture it had.
// With the loading screen over them they are, for it goes on.
TEST_CASE(first_frames_of_a_scene_are_not_shown) {
  static constexpr int kFirst = 4;
  Engine *game = &engine;
  const auto shown = std::make_shared<std::vector<bool>>(); // of each frame since the scene was asked for
  const auto count = [&steps, shown]() {
    for (int i = 0; i < 12; ++i)
      steps.step(1, [shown]() { shown->push_back(gpu::isPresenting()); });
  };
  steps.step(10, [game]() {
    CHECK(gpu::isPresenting());
    game->loadScene(kScene);
  });
  count();
  steps.step(0, [game, shown]() {
    CHECK_EQ(std::count(shown->begin(), shown->end(), false), kFirst);
    CHECK(std::is_sorted(std::find(shown->begin(), shown->end(), false), shown->end())); // one after the other
    CHECK(shown->back());
    shown->clear();
    LoadingScreenOptions options;
    options.document = kLoading;
    options.delay = 0.0f;
    options.minimumTime = 10.0f;
    game->ui().loadingScreen(options);
    LoadingScreen &screen = game->getSystemManager().getSystem<LoadingScreen>();
    screen.update(0.1f, true, 0.0f); // as while the scene is read, which takes no time in a test
    CHECK(screen.isShown());
    game->loadScene(kScene);
  });
  count();
  steps.step(0, [shown]() { CHECK_EQ(std::count(shown->begin(), shown->end(), false), 0); });
}

// Without a document of the project's, the engine's own
TEST_CASE(loading_screen_of_the_engine) {
  (void)steps;
  engine.ui().loadingScreen();
  LoadingScreen &screen = engine.getSystemManager().getSystem<LoadingScreen>();
  CHECK(screen.isEnabled());
  CHECK_EQ(screen.options().document, std::string("../assets/ui/engine/loading.rml"));

  // The project's, where it has one
  const std::string dir = testing::tempDir("own_loading_screen");
  std::filesystem::create_directories(dir + "/ui");
  std::filesystem::copy_file(EngineConfig::resolveAsset(kLoading), dir + "/ui/loading.rml",
                             std::filesystem::copy_options::overwrite_existing);
  const std::string before = std::exchange(EngineConfig::assetsOverlay(), dir);
  engine.ui().loadingScreen();
  EngineConfig::assetsOverlay() = before;
  CHECK(screen.isEnabled());
  CHECK_EQ(screen.options().document, std::string("ui/loading.rml"));
}

// A loading document that is not there leaves the screen off, with a warning
TEST_CASE(loading_screen_missing_document) {
  LoadingScreenOptions options;
  options.document = "ui/no_such_loading.rml";
  engine.ui().loadingScreen(options);
  CHECK(!engine.getSystemManager().getSystem<LoadingScreen>().isEnabled());
}
