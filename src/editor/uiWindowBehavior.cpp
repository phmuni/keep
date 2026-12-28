// The part of the editor's UI window (uiWindow.h) about what an element does in the game, in words and lists: what a
// button's click does, the option a slider changes, the picture of an <img>, the screen of a menu it is on. It writes
// the same attributes a person would, which are also under "Attributes and events".

#include "editor/assetBrowser.h"
#include "editor/editorUISystem.h"
#include "editor/uiAction.h"
#include "editor/uiWindow.h"
#include "engine/playerSettings.h"
#include "foundation/config.h"
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <imgui/imgui_stdlib.h>
#include <set>
#include <utility>

namespace fs = std::filesystem;

namespace {
// Whether a text has {{ labels.<option> }}, and not that of a longer name (ssr, ssrQuality)
bool showsLabel(const std::string &text, const std::string &option) {
  const std::string label = "labels." + option;
  for (size_t at = text.find(label); at != std::string::npos; at = text.find(label, at + 1)) {
    const size_t end = at + label.size();
    if (end == text.size() || (!std::isalnum(static_cast<unsigned char>(text[end])) && text[end] != '_'))
      return true;
  }
  return false;
}

constexpr const char *kClick = "data-event-click";
constexpr ImVec4 kWarning(1.0f, 0.75f, 0.3f, 1.0f);
const std::string kSettings = "settings.";

struct Choice {
  UiAction::Kind kind;
  const char *name, *tip;
};
constexpr Choice kChoices[] = {
    {UiAction::Kind::None, "Nothing", ""},
    {UiAction::Kind::Close, "Close this menu", "Back to the game, or to the menu under this one"},
    {UiAction::Kind::Back, "Go back", "To the screen before; from the first one it closes the menu"},
    {UiAction::Kind::OpenMenu, "Open another menu", "Another file, over this one"},
    {UiAction::Kind::ShowScreen, "Show another screen", "Of this same file"},
    {UiAction::Kind::ChangeOption, "Change an option", "One of the player's: volume, fullscreen, shadows..."},
    {UiAction::Kind::ResetControls, "Reset the controls", "The keys and buttons, back to the game's"},
    {UiAction::Kind::Script, "Run a script", "onMenuAction(menu, name), in the game script"},
    {UiAction::Kind::Quit, "Quit the game", ""},
    {UiAction::Kind::Typed, "Something else...", "Written by hand"},
};

void tip(const char *text) {
  if (*text && ImGui::IsItemHovered())
    ImGui::SetTooltip("%s", text);
}

void warn(const std::string &text) {
  ImGui::PushStyleColor(ImGuiCol_Text, kWarning);
  ImGui::TextWrapped("%s", text.c_str());
  ImGui::PopStyleColor();
}

// The browser's paths are in the system's encoding, and a document is in UTF-8
std::vector<std::string> filesOf(AssetBrowser::Kind kind) {
  std::vector<std::string> files = AssetBrowser::listFiles(kind);
  for (std::string &file : files)
    file = fs::path(file).generic_u8string();
  return files;
}

std::string lower(std::string text) {
  std::transform(text.begin(), text.end(), text.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return text;
}
} // namespace

bool UiWindow::chooseFile(const char *label, std::string &file, const std::function<std::vector<std::string>()> &list) {
  bool chosen = false;
  if (ImGui::BeginCombo(label, file.empty() ? "Choose..." : file.c_str(), ImGuiComboFlags_HeightLarge)) {
    if (ImGui::IsWindowAppearing()) {
      m_files = list();
      m_filter.clear();
      ImGui::SetKeyboardFocusHere();
    }
    ImGui::InputTextWithHint("##filter", "Search", &m_filter);
    const std::string wanted = lower(m_filter);
    for (const std::string &one : m_files)
      if (lower(one).find(wanted) != std::string::npos && ImGui::Selectable(one.c_str(), one == file)) {
        chosen = one != file;
        file = one;
      }
    if (m_files.empty())
      ImGui::TextDisabled("There are none");
    ImGui::EndCombo();
  }
  return chosen;
}

std::vector<std::string> UiWindow::documents() {
  std::vector<std::string> files = filesOf(AssetBrowser::Kind::UI); // the sheets and fonts too
  files.erase(std::remove_if(files.begin(), files.end(),
                             [](const std::string &file) { return fs::u8path(file).extension() != ".rml"; }),
              files.end());
  return files;
}

std::string UiWindow::besideDocument(const std::string &asset) const {
  const std::string from =
      fs::u8path(asset).lexically_relative(fs::u8path(m_document.asset()).parent_path()).generic_u8string();
  return from.empty() ? asset : from;
}

void UiWindow::drawBehavior(PlayerSettings &settings, int element) {
  const uiSource::Element item = m_document.rml()[element]; // a copy: an edit reads the text again
  const std::string type = item.attribute("type");
  bool needsMenu = false;
  if (item.tag == "button" || item.find(kClick)) {
    ImGui::PushID("click"); // a checkbox may have both
    drawClick(settings, element);
    ImGui::PopID();
    // What was typed may be about a model of the game's own
    needsMenu = UiAction::read(m_document.rml()[element].attribute(kClick)).kind != UiAction::Kind::None;
  }
  if (item.tag == "input" && (type == "range" || type == "checkbox")) {
    ImGui::PushID("option");
    drawOption(settings, element, type == "range");
    ImGui::PopID();
    needsMenu = needsMenu || item.find("data-value") || item.find("data-checked");
  }
  if (item.tag == "img") {
    std::string file = item.attribute("src");
    if (chooseFile("Picture", file, [] { return filesOf(AssetBrowser::Kind::Texture); }))
      m_document.setAttribute(element, "src", besideDocument(file));
    if (ImGui::BeginDragDropTarget()) {
      if (const ImGuiPayload *asset = ImGui::AcceptDragDropPayload(AssetBrowser::kPayload)) {
        const std::string dropped = static_cast<const char *>(asset->Data);
        if (AssetBrowser::classify(dropped) == AssetBrowser::Kind::Texture)
          m_document.setAttribute(element, "src", besideDocument(fs::path(dropped).generic_u8string()));
      }
      ImGui::EndDragDropTarget();
    }
    tip("Or drop one here from Assets");
  }
  if (needsMenu)
    drawModelNote(element);
  if (m_document.canMove(element))
    drawScreenField(element);
}

// The data model an element is in: its own, or the nearest around it
std::string UiWindow::modelOf(int element) const {
  for (int at = element; m_document.rml().has(at); at = m_document.rml()[at].parent)
    if (const uiSource::Attribute *model = m_document.rml()[at].find("data-model"))
      return model->value;
  return {};
}

// What the choices above need: a document that is a menu
void UiWindow::drawModelNote(int element) {
  const std::string model = modelOf(element);
  if (uiModelOf(m_document.asset(), model) == UiPageModel::Menu)
    return;
  const std::string name = uiMenuModel(m_document.asset());
  if (uiModelOf(m_document.asset(), model) == UiPageModel::Own) {
    ImGui::TextDisabled("(for the data model \"%s\")", model.c_str());
    tip(("The game makes that one (ui.model), and says what its events do. What is in the list above is for a menu,\n"
         "whose <body> has data-model=\"" +
         name + "\", the name of this file.")
            .c_str());
    return;
  }
  warn("This page is not a menu yet, so this does nothing in the game.");
  if (ImGui::Button("Make it a menu"))
    m_document.setAttribute(m_document.body(), "data-model", name);
  tip(("Writes data-model=\"" + name + "\" in the <body>. The game shows it with " +
       (name == uiMenuName(m_document.asset()) ? "ui.menu(\"" + m_document.asset() + "\")" : "ui.pauseMenu(true)"))
          .c_str());
}

void UiWindow::drawClick(PlayerSettings &settings, int element) {
  using Kind = UiAction::Kind;
  const std::string expression = m_document.rml()[element].attribute(kClick);
  UiAction action = UiAction::read(expression);
  const Kind kind = m_typedClick ? Kind::Typed : action.kind;
  const auto write = [&] {
    if (const std::string text = action.written(); text.empty())
      m_document.removeAttribute(element, kClick);
    else
      m_document.setAttribute(element, kClick, text);
  };
  const Choice &now = *std::find_if(std::begin(kChoices), std::end(kChoices),
                                    [kind](const Choice &choice) { return choice.kind == kind; });
  bool changed = false;
  if (ImGui::BeginCombo("When clicked", now.name, ImGuiComboFlags_HeightLarge)) {
    for (const Choice &choice : kChoices) {
      if (ImGui::Selectable(choice.name, choice.kind == kind) && choice.kind != kind) {
        changed = true;
        m_typedClick = choice.kind == Kind::Typed;
        if (!m_typedClick) {
          action = {choice.kind, {}, 0};
          write();
        }
      }
      tip(choice.tip);
    }
    ImGui::EndCombo();
  }
  if (changed)
    return; // what goes with the new one, from the next frame
  tip(expression.empty() ? "What the button does" : expression.c_str());

  switch (kind) {
  case Kind::OpenMenu: {
    if (chooseFile("Menu", action.target, documents))
      write();
    std::error_code error;
    if (action.target.empty()) {
      warn("Choose the menu it opens");
      break;
    }
    if (!fs::exists(fs::u8path(EngineConfig::resolveAsset(action.target)), error))
      warn("There is no " + action.target);
    else if (ImGui::Button("Edit that menu"))
      m_openNext = action.target;
    break;
  }
  case Kind::ShowScreen: {
    const std::vector<std::string> screens = m_document.screens();
    if (ImGui::BeginCombo("Screen##shown", action.target.empty() ? "Choose..." : action.target.c_str())) {
      for (const std::string &screen : screens)
        if (ImGui::Selectable(screen.c_str(), screen == action.target)) {
          action.target = screen;
          write();
        }
      if (screens.empty())
        ImGui::TextDisabled("None yet: an element's \"On screen\" makes one");
      ImGui::EndCombo();
    }
    if (action.target.empty())
      warn("Choose the screen it shows");
    else if (std::find(screens.begin(), screens.end(), action.target) == screens.end())
      warn("Nothing here is on the screen \"" + action.target + "\"");
    break;
  }
  case Kind::ChangeOption: {
    if (chooseOption(settings, action.target, [](PlayerSettings::Kind) { return true; })) {
      action.step = settings.kind(action.target) == PlayerSettings::Kind::Bool ? 0 : 1;
      write();
    }
    if (action.target.empty())
      warn("Choose the option it changes");
    const uiSource::Document &rml = m_document.rml();
    if (settings.has(action.target) && rml.isText(element) && m_document.canHold(element) &&
        !showsLabel(rml.content(element), action.target)) {
      if (ImGui::Button("Show its value on the button")) {
        const std::string text = rml.content(element);
        m_document.setContent(element, text + (text.empty() ? "" : " ") + "{{ labels." + action.target + " }}");
      }
      tip("Adds it to the text: \"MSAA 4x\", \"75%\", \"On\"");
    }
    if (!settings.has(action.target) || settings.kind(action.target) == PlayerSettings::Kind::Bool)
      break;
    int direction = action.step < 0 ? 1 : 0;
    if (ImGui::Combo("To", &direction, "The next one\0The one before\0")) {
      action.step = direction == 0 ? 1 : -1;
      write();
    }
    break;
  }
  case Kind::Script: {
    if (ImGui::InputTextWithHint("Name", "restart", &action.target))
      write();
    tip("What the script is told, to know which button it was");
    if (action.target.empty()) {
      warn("Give it a name, for the script to know it by");
      break;
    }
    const std::string script = uiActionScript(m_document.asset(), modelOf(element), action.target);
    if (ImGui::Button("Copy the Lua for it")) {
      ImGui::SetClipboardText(script.c_str());
      m_editor.setStatus("Copied: paste it in the game script (or add its \"if\" to the onMenuAction there)");
    }
    tip(script.c_str());
    break;
  }
  case Kind::Typed: {
    std::string text = expression;
    if (ImGui::InputTextWithHint("##click", "action('name')", &text)) {
      m_typedClick = true; // it stays a text while it reads like one of the others
      if (uiSource::trimmed(text).empty())
        m_document.removeAttribute(element, kClick);
      else
        m_document.setAttribute(element, kClick, text);
    }
    break;
  }
  default:
    break;
  }
}

// By groups, the game's own first
bool UiWindow::chooseOption(PlayerSettings &settings, std::string &option,
                            const std::function<bool(PlayerSettings::Kind)> &fits) {
  bool chosen = false;
  const std::string shown = option.empty() ? "Choose..." : settings.has(option) ? settings.title(option) : option;
  if (ImGui::BeginCombo("Option", shown.c_str(), ImGuiComboFlags_HeightLargest)) {
    static const std::vector<std::string> kEngine = {"Sound", "Screen", "Graphics", "Controls", "Language", "Advanced"};
    std::vector<std::string> groups;
    const std::vector<std::string> names = settings.names();
    for (const std::string &name : names)
      if (const std::string group = settings.group(name);
          std::find(kEngine.begin(), kEngine.end(), group) == kEngine.end() &&
          std::find(groups.begin(), groups.end(), group) == groups.end())
        groups.push_back(group);
    groups.insert(groups.end(), kEngine.begin(), kEngine.end());
    for (const std::string &group : groups) {
      bool any = false;
      for (const std::string &name : names) {
        if (settings.group(name) != group || !fits(settings.kind(name)))
          continue;
        if (!std::exchange(any, true))
          ImGui::SeparatorText(group.c_str());
        ImGui::PushID(name.c_str()); // two may have the same title
        if (ImGui::Selectable(settings.title(name).c_str(), name == option)) {
          chosen = name != option; // the same one again changes nothing set by hand
          option = name;
        }
        tip(settings.description(name).c_str());
        ImGui::PopID();
      }
    }
    ImGui::EndCombo();
  } else {
    tip(settings.description(option).c_str());
  }
  if (!option.empty() && !settings.has(option))
    warn("The player has no option \"" + option + "\". The game adds its own with settings.add, in its script.");
  return chosen;
}

// The option a slider or a checkbox shows and changes
void UiWindow::drawOption(PlayerSettings &settings, int element, bool slider) {
  const char *attribute = slider ? "data-value" : "data-checked";
  const std::string value = m_document.rml()[element].attribute(attribute);
  if (!value.empty() && value.compare(0, kSettings.size(), kSettings) != 0) {
    ImGui::TextDisabled("Tied to %s", value.c_str()); // of a model of the game's
    return;
  }
  std::string option = value.empty() ? value : value.substr(kSettings.size());
  if (!chooseOption(settings, option, [slider](PlayerSettings::Kind kind) {
        return kind == (slider ? PlayerSettings::Kind::Number : PlayerSettings::Kind::Bool);
      }))
    return;
  m_document.setAttribute(element, attribute, kSettings + option);
  m_document.removeAttribute(element, slider ? "value" : "checked"); // it has the option's
  if (!slider)
    return;
  const PlayerSettings::Range range = settings.range(option);
  const auto text = [](double number) {
    char digits[32];
    std::snprintf(digits, sizeof(digits), "%.6g", number);
    return std::string(digits);
  };
  m_document.setAttribute(element, "min", text(range.min));
  m_document.setAttribute(element, "max", text(range.max));
  if (range.step > 0.0)
    m_document.setAttribute(element, "step", text(range.step));
}

// The screen of a menu the element is on: its data-if="screen == 'options'"
void UiWindow::drawScreenField(int element) {
  const uiSource::Document &rml = m_document.rml();
  const std::string condition = rml[element].attribute("data-if"), on = m_document.screenOf(element);
  for (int around = rml[element].parent; rml.has(around); around = rml[around].parent)
    if (const std::string screen = m_document.screenOf(around); !screen.empty()) {
      ImGui::TextDisabled("On screen \"%s\", with <%s> around it", screen.c_str(), rml[around].tag.c_str());
      return;
    }
  const auto written = [](const std::string &screen) { return "screen == '" + screen + "'"; };
  if (!condition.empty() && condition != written(on)) // another condition, written by hand
    return;
  const std::vector<std::string> screens = m_document.screens();
  if (screens.empty() && uiModelOf(m_document.asset(), modelOf(element)) != UiPageModel::Menu)
    return;
  const auto put = [&](const std::string &screen) {
    if (m_document.setAttribute(element, "data-if", written(screen))) {
      m_screen = screen;
      m_stale = true;
    }
  };
  if (ImGui::BeginCombo("On screen", on.empty() ? "every one" : on.c_str())) {
    if (ImGui::Selectable("every one", on.empty()) && !on.empty())
      m_document.removeAttribute(element, "data-if");
    bool main = false;
    for (const std::string &screen : screens) {
      main = main || screen == "main";
      if (ImGui::Selectable(screen.c_str(), screen == on))
        put(screen);
    }
    if (!main && ImGui::Selectable("main"))
      put("main");
    ImGui::Separator();
    if (ImGui::InputTextWithHint("##newScreen", "a new one, then Enter", &m_newScreen,
                                 ImGuiInputTextFlags_EnterReturnsTrue)) {
      const std::string name = uiSource::trimmed(m_newScreen);
      if (!name.empty() && name.find_first_of("'\\") == std::string::npos) {
        put(name);
        ImGui::CloseCurrentPopup();
      }
      m_newScreen.clear();
    }
    ImGui::EndCombo();
  }
  tip("A menu can have several screens in one file, and shows one at a time: \"main\" when it opens.\n"
      "A button's \"Show another screen\" goes to one.");
}

std::vector<std::string> UiWindow::knownClasses() const {
  std::set<std::string> found;
  const auto isName = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_'; };
  for (const UiDocument::Sheet &sheet : m_document.sheets())
    for (const uiSource::Rule &rule : sheet.rules)
      for (size_t at = rule.selector.find('.'); at != std::string::npos; at = rule.selector.find('.', at + 1)) {
        size_t end = at + 1;
        while (end < rule.selector.size() && isName(rule.selector[end]))
          ++end;
        if (end > at + 1)
          found.insert(rule.selector.substr(at + 1, end - at - 1));
      }
  return {found.begin(), found.end()};
}

void UiWindow::drawClasses(int element) {
  const std::string now = uiSource::trimmed(m_document.rml()[element].attribute("class"));
  std::string value = m_document.rml()[element].attribute("class");
  const auto write = [&](const std::string &classes) {
    if (uiSource::trimmed(classes).empty())
      m_document.removeAttribute(element, "class");
    else
      m_document.setAttribute(element, "class", classes);
  };
  const float button = ImGui::GetFrameHeight(), gap = ImGui::GetStyle().ItemInnerSpacing.x;
  ImGui::SetNextItemWidth(ImGui::CalcItemWidth() - button - gap);
  if (ImGui::InputText("##classes", &value))
    write(value);
  tip("Names it shares with others, separated by spaces, for the rules about them (.card)");
  ImGui::SameLine(0.0f, gap);
  if (ImGui::BeginCombo("Classes", "", ImGuiComboFlags_NoPreview | ImGuiComboFlags_PopupAlignLeft)) {
    const std::vector<std::string> known = knownClasses();
    for (const std::string &name : known) {
      const std::string spaced = " " + now + " ";
      const size_t at = spaced.find(" " + name + " ");
      if (ImGui::Selectable(name.c_str(), at != std::string::npos, ImGuiSelectableFlags_NoAutoClosePopups))
        write(at == std::string::npos ? uiSource::trimmed(now + " " + name)
                                      : uiSource::trimmed(spaced.substr(0, at) + spaced.substr(at + name.size() + 1)));
    }
    if (known.empty())
      ImGui::TextDisabled("Its style sheets have none");
    ImGui::EndCombo();
  }
  tip("The ones its style sheets have: a click puts it on, another takes it off");
}
