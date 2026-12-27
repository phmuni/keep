#pragma once
// The texts of the UI's documents in the player's language. RmlUi asks for the translation of each text as it makes the
// element that shows it, and of what a data model puts in one. What it was asked for is remembered for each element, so
// that the language can change while documents are open: their texts change where they are, and the elements around
// them, with their focus and listeners, stay.

#include <RmlUi/Core/ElementInstancer.h>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>

namespace Rml {
class Element;
class ElementDocument;
} // namespace Rml

class UiTexts {
public:
  // What there is for a text, null for nothing
  using Find = std::function<const std::string *(const std::string &)>;

  UiTexts();
  ~UiTexts();

  // After Rml::Initialise. RmlUi uses it until it shuts down.
  void registerWith();
  void setFind(Find find) { m_find = std::move(find); }

  // What Rml::SystemInterface::TranslateString gives for `text`
  std::string shown(const std::string &text);
  // The same for one that is shown as it is
  void keep(const std::string &text);
  // The language changed. forget() first, once for all the documents.
  void forget() { m_sources.clear(); }
  void refresh(Rml::ElementDocument &document);

private:
  class Instancer;
  struct Text {
    std::string source; // as it is in the document or the script gave it
    std::string shown;  // the translation it was made with, before RmlUi decoded it
  };
  // The translation, and what it is of
  Text textFor(const std::string &text);
  // What the text of the option chosen in a <select> is of. RmlUi copies it into the <selectvalue> as it is shown, and
  // this is how the copy follows the language too.
  std::string sourceOfChosen(Rml::Element &value, const std::string &text) const;

  Find m_find;
  std::unique_ptr<Instancer> m_instancer;
  Text m_last; // the one asked for last
  std::unordered_map<Rml::Element *, Text> m_made;
  // What each translation given is of, for the options a data model fills in
  std::unordered_map<std::string, std::string> m_sources;
};
