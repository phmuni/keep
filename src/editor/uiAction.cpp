#include "editor/uiAction.h"

#include "systems/ui/uiSource.h"
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <vector>

namespace {
constexpr const char *kPauseModel = "pause_menu"; // engine/pauseMenu.h

struct Call {
  std::string name;
  std::vector<std::string> arguments; // 'text' without its quotes, or a number
  bool quoted = false;                // the first one is a text
};

// One call and nothing else, with only texts and numbers in it
bool readCall(const std::string &expression, Call &call) {
  std::string text = uiSource::trimmed(expression);
  if (!text.empty() && text.back() == ';')
    text = uiSource::trimmed(text.substr(0, text.size() - 1));
  const size_t open = text.find('(');
  if (open == std::string::npos || text.back() != ')')
    return false;
  call.name = uiSource::trimmed(text.substr(0, open));
  size_t at = open + 1;
  const size_t end = text.size() - 1;
  const auto space = [&] {
    while (at < end && std::isspace(static_cast<unsigned char>(text[at])))
      ++at;
  };
  for (space(); at < end; space()) {
    if (text[at] == '\'') {
      const size_t close = text.find('\'', at + 1);
      if (close == std::string::npos || close >= end || text.substr(at, close - at).find('\\') != std::string::npos)
        return false;
      call.quoted = call.quoted || call.arguments.empty();
      call.arguments.push_back(text.substr(at + 1, close - at - 1));
      at = close + 1;
    } else {
      const size_t stop = std::min(text.find(',', at), end);
      const std::string number = uiSource::trimmed(text.substr(at, stop - at));
      if (number.empty() || number.find_first_not_of("-0123456789.") != std::string::npos)
        return false;
      call.arguments.push_back(number);
      at = stop;
    }
    space();
    if (at == end)
      return true;
    if (text[at++] != ',')
      return false;
    space();
    if (at == end) // a comma with nothing after it
      return false;
  }
  return true;
}
} // namespace

UiAction UiAction::read(const std::string &expression) {
  if (uiSource::trimmed(expression).empty())
    return {};
  const UiAction typed{Kind::Typed, {}, 0};
  Call call;
  if (!readCall(expression, call))
    return typed;
  if (call.arguments.empty()) {
    if (call.name == "close" || call.name == "resume")
      return {Kind::Close, {}, 0};
    if (call.name == "back")
      return {Kind::Back, {}, 0};
    if (call.name == "quit")
      return {Kind::Quit, {}, 0};
    if (call.name == "resetControls")
      return {Kind::ResetControls, {}, 0};
    return typed;
  }
  if (!call.quoted)
    return typed;
  const std::string &target = call.arguments.front();
  if (call.name == "step" && call.arguments.size() == 2 && (call.arguments[1] == "1" || call.arguments[1] == "-1"))
    return {Kind::ChangeOption, target, call.arguments[1] == "1" ? 1 : -1};
  if (call.arguments.size() != 1)
    return typed;
  if (call.name == "open")
    return {Kind::OpenMenu, target, 0};
  if (call.name == "show")
    return {Kind::ShowScreen, target, 0};
  if (call.name == "toggle")
    return {Kind::ChangeOption, target, 0};
  if (call.name == "action")
    return {Kind::Script, target, 0};
  return typed;
}

std::string UiAction::written() const {
  std::string plain = target;
  plain.erase(std::remove_if(plain.begin(), plain.end(), [](char c) { return c == '\'' || c == '\\'; }), plain.end());
  const auto call = [&plain](const char *name) { return std::string(name) + "('" + plain + "')"; };
  switch (kind) {
  case Kind::Close:
    return "close()";
  case Kind::Back:
    return "back()";
  case Kind::Quit:
    return "quit()";
  case Kind::ResetControls:
    return "resetControls()";
  case Kind::OpenMenu:
    return call("open");
  case Kind::ShowScreen:
    return call("show");
  case Kind::ChangeOption:
    return step == 0 ? call("toggle") : "step('" + plain + "', " + (step > 0 ? "1" : "-1") + ")";
  case Kind::Script:
    return call("action");
  case Kind::None:
  case Kind::Typed:
    break;
  }
  return {};
}

std::string uiMenuName(const std::string &asset) { return std::filesystem::u8path(asset).stem().u8string(); }

std::string uiMenuModel(const std::string &asset) {
  const std::string name = uiMenuName(asset);
  return name == "pauseMenu" ? kPauseModel : name;
}

UiPageModel uiModelOf(const std::string &asset, const std::string &dataModel) {
  if (dataModel.empty())
    return UiPageModel::None;
  return dataModel == kPauseModel || dataModel == uiMenuName(asset) ? UiPageModel::Menu : UiPageModel::Own;
}

std::string uiActionScript(const std::string &asset, const std::string &dataModel, const std::string &name) {
  const std::string menu = dataModel == kPauseModel ? "pause" : uiMenuName(asset);
  return "function onMenuAction(menu, name)\n  if menu == \"" + menu + "\" and name == \"" + name +
         "\" then\n    -- what it does\n  end\nend\n";
}

std::string uiOptionTitle(std::string_view name) {
  std::string title;
  for (size_t i = 0; i < name.size(); ++i) {
    const auto c = static_cast<unsigned char>(name[i]);
    if (std::isupper(c) && i > 0) {
      title += ' ';
      title += static_cast<char>(std::tolower(c));
    } else {
      title += static_cast<char>(i == 0 ? std::toupper(c) : c);
    }
  }
  return title;
}
