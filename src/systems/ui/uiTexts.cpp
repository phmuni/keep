#include "systems/ui/uiTexts.h"

#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <vector>

namespace {
std::string decoded(const std::string &text) { return Rml::StringUtilities::DecodeRml(text); }

// Its text comes from a data model, by the {{ }} in it
bool isBound(const Rml::Element &text) { return text.HasAttribute("data-text"); }

// Whether it has elements in it, as RmlUi sees it: a < in {{ }} is a comparison
bool hasElements(const std::string &text) {
  bool inBraces = false;
  for (size_t i = 0; i < text.size(); ++i) {
    if (const std::string two = text.substr(i, 2); two == "{{" || two == "}}")
      inBraces = two == "{{";
    if (text[i] == '<' && !inBraces)
      return true;
  }
  return false;
}
} // namespace

// RmlUi asks for the translation of a text right before it makes the element for it
class UiTexts::Instancer final : public Rml::ElementInstancer {
public:
  explicit Instancer(UiTexts &texts) : m_texts(texts) {}
  Rml::ElementPtr InstanceElement(Rml::Element *parent, const Rml::String &tag, const Rml::XMLAttributes &) override {
    Rml::Element *element = new Rml::ElementText(tag);
    Text made = m_texts.m_last;
    if (parent && parent->GetTagName() == "selectvalue")
      made.source = m_texts.sourceOfChosen(*parent, made.source);
    m_texts.m_made[element] = std::move(made);
    return Rml::ElementPtr(element);
  }
  void ReleaseElement(Rml::Element *element) override {
    m_texts.m_made.erase(element);
    delete element;
  }

private:
  UiTexts &m_texts;
};

UiTexts::UiTexts() : m_instancer(std::make_unique<Instancer>(*this)) {}
UiTexts::~UiTexts() = default;

void UiTexts::registerWith() { Rml::Factory::RegisterElementInstancer("#text", m_instancer.get()); }

UiTexts::Text UiTexts::textFor(const std::string &text) {
  const char *spaces = " \t\r\n";
  const size_t first = text.find_first_not_of(spaces), last = text.find_last_not_of(spaces);
  // With elements in it (a game's ui.text can have them), each text between them is asked for on its own
  if (!m_find || first == std::string::npos || hasElements(text))
    return {text, text};
  const std::string *found = m_find(text);
  if (!found && text.find('&') != std::string::npos) // "Save &amp; quit" is "Save & quit" to who translates it
    found = m_find(decoded(text));
  if (!found)
    return {text, text};
  // A text, and never elements: they could not be told from the document's when the language changes again
  std::string safe;
  for (const char c : *found)
    if (c == '<')
      safe += "&lt;";
    else
      safe += c;
  // Spaced from what is beside it as it was
  Text one{text, text.substr(0, first) + safe + text.substr(last + 1)};
  if (one.shown != text)
    m_sources[decoded(one.shown)] = text;
  return one;
}

std::string UiTexts::sourceOfChosen(Rml::Element &value, const std::string &text) const {
  const std::string shown = decoded(text);
  // The option's own, unless a data model fills it in
  if (auto *select = rmlui_dynamic_cast<Rml::ElementFormControlSelect *>(value.GetParentNode()))
    if (Rml::Element *option = select->GetOption(select->GetSelection()))
      for (int i = 0; i < option->GetNumChildren(); ++i)
        if (const auto made = m_made.find(option->GetChild(i));
            made != m_made.end() && !isBound(*made->first) && decoded(made->second.shown) == shown)
          return made->second.source;
  const auto source = m_sources.find(shown);
  return source == m_sources.end() ? text : source->second;
}

std::string UiTexts::shown(const std::string &text) {
  m_last = textFor(text);
  return m_last.shown;
}

void UiTexts::keep(const std::string &text) { m_last = {text, text}; }

void UiTexts::refresh(Rml::ElementDocument &document) {
  std::vector<Rml::ElementText *> texts;
  const std::function<void(Rml::Element &)> collect = [&](Rml::Element &element) {
    // An input makes its text itself, and holds on to it. Its value is the player's, or an attribute.
    if (element.GetTagName() == "input" || element.GetTagName() == "textarea")
      return;
    // With what is not in the document but made by an element: the options of a <select>
    for (int i = 0; i < element.GetNumChildren(true); ++i) {
      Rml::Element *child = element.GetChild(i);
      if (auto *text = rmlui_dynamic_cast<Rml::ElementText *>(child))
        texts.push_back(text);
      else
        collect(*child);
    }
  };
  collect(document);

  for (Rml::ElementText *text : texts) {
    const auto made = m_made.find(text);
    if (made == m_made.end())
      continue;
    Text &before = made->second;
    const Text now = textFor(before.source);
    if (!isBound(*text) && now.shown.find("{{") == std::string::npos) {
      // Unless something else wrote in it since
      if (now.shown != before.shown && text->GetText() == decoded(before.shown)) {
        before.shown = now.shown;
        text->SetText(decoded(now.shown));
      }
      continue;
    }
    // What a data model fills in is read from the text as the element is made: it is made again, where it was
    Rml::Element *parent = text->GetParentNode();
    Rml::Element *next = text->GetNextSibling();
    const std::string source = before.source;
    const Rml::ElementPtr old = parent->RemoveChild(text);
    const int count = parent->GetNumChildren();
    if (Rml::Factory::InstanceElementText(parent, source) && next && parent->GetNumChildren() > count)
      parent->InsertBefore(parent->RemoveChild(parent->GetChild(count)), next);
  }
}
