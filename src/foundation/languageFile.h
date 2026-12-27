#pragma once
// The texts of a game in one language, read from a file of its assets/languages/. A text is found by itself, as the
// game's documents and scripts have it, so a game needs nothing special to be translated later:
//
//   languages/pt-BR.json
//   {
//     "name": "Português (Brasil)",            what the player reads in the options
//     "fonts": ["fonts/NotoSansJP.ttf"],       optional: for letters the game's own fonts lack
//     "texts": { "Resume": "Continuar", "Score: {{ score }}": "Pontos: {{ score }}" }
//   }
//
// The file's name is the language's tag ("pt-BR", "ja"), which is what the system calls the player's own.

#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

struct LanguageFile {
  std::string id;
  std::string name;
  std::vector<std::string> fonts; // relative to assets/

  // False, with the reason, when it is not one. A translation that is not a text, or has a {{ without
  // its }}, is left out with a warning.
  bool read(const std::string &diskPath, std::string &error);

  // What it has for a text; null when it has none, or an empty one (not translated yet). How the text is spaced and
  // broken in lines does not matter.
  const std::string *find(std::string_view text) const;

  // A text with each {name} of `values` replaced; one that is not there stays as it is
  static std::string filled(std::string_view text, const std::map<std::string, std::string> &values);
  // Which of `ids` is `wanted`, whatever its case and "_" for "-": that one, else the language without its region, else
  // the first of another region ("pt-PT" finds "pt-BR"). -1 for none.
  static int best(const std::vector<std::string> &ids, const std::string &wanted);

private:
  std::unordered_map<std::string, std::string> m_texts; // by the text on one line
};
