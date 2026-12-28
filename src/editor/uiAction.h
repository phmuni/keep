#pragma once
// What a menu's button does when it is clicked, between the text of its data-event-click ("open('ui/options.rml')")
// and the choices the editor's UI window offers. The events are the ones of every menu's data model (engine/menu.h).

#include <string>
#include <string_view>

struct UiAction {
  enum class Kind {
    None,
    Close,         // close(), and resume() of the pause menu
    Back,          // back()
    Quit,          // quit()
    OpenMenu,      // open('ui/options.rml')
    ShowScreen,    // show('options')
    ChangeOption,  // toggle('fullscreen'), step('msaa', 1)
    ResetControls, // resetControls()
    Script,        // action('restart'): onMenuAction(menu, name) in the game script
    Typed          // anything else, which stays as it was written
  };
  Kind kind = Kind::None;
  std::string target; // the file, the screen, the option or the name
  int step = 0;       // of an option: 1 or -1; 0 flips it

  static UiAction read(const std::string &expression);
  // The expression for it; empty for None and Typed. Quotes in the target, which would end it, are left out.
  std::string written() const;
};

// How a document is tied to the game, by the data-model of its body
enum class UiPageModel {
  None, // nothing in it reaches the game
  Menu, // what ui.menu makes for it (the file's name), or the pause menu's
  Own   // another name: one the game makes (ui.model), with events of its own
};
UiPageModel uiModelOf(const std::string &asset, const std::string &dataModel);
// The name ui.menu gives the data model of a document: its file's name without .rml
std::string uiMenuName(const std::string &asset);
// The name for one that is to be a menu: that, or the pause menu's for the file the engine takes as it
std::string uiMenuModel(const std::string &asset);
// The game script's function that hears a menu's action('name')
std::string uiActionScript(const std::string &asset, const std::string &dataModel, const std::string &name);
// "masterVolume": "Master volume"
std::string uiOptionTitle(std::string_view name);
