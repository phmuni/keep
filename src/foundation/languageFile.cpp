#include "foundation/languageFile.h"

#include "foundation/logger.h"
#include <algorithm>
#include <cctype>
#include <exception>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>

namespace {
bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

// Without the spaces around it, and one for each run of them inside
std::string onOneLine(std::string_view text) {
  std::string line;
  line.reserve(text.size());
  for (const char c : text) {
    if (!isSpace(c))
      line += c;
    else if (!line.empty() && line.back() != ' ')
      line += ' ';
  }
  if (!line.empty() && line.back() == ' ')
    line.pop_back();
  return line;
}

// Whether each {{ of a text has its }}: a document shows nothing at all for one that does not
bool bracesMatch(std::string_view text) {
  bool open = false;
  for (size_t i = 0; i + 1 < text.size(); ++i) {
    const std::string_view two = text.substr(i, 2);
    if (two != "{{" && two != "}}")
      continue;
    if (open == (two == "{{"))
      return false;
    open = !open;
    ++i;
  }
  return !open;
}

std::string plainTag(const std::string &tag) {
  std::string plain;
  for (const char c : tag)
    plain += c == '_' ? '-' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return plain;
}
} // namespace

bool LanguageFile::read(const std::string &diskPath, std::string &error) {
  const std::filesystem::path path = std::filesystem::u8path(diskPath);
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    error = "it cannot be opened";
    return false;
  }
  try {
    const nlohmann::json json = nlohmann::json::parse(file);
    if (!json.is_object()) {
      error = "it is not a { ... } with \"name\" and \"texts\"";
      return false;
    }
    LanguageFile read;
    read.id = path.stem().u8string();
    read.name = read.id;
    if (const auto given = json.find("name");
        given != json.end() && given->is_string() && !given->get<std::string>().empty())
      read.name = given->get<std::string>();
    if (const auto given = json.find("fonts"); given != json.end() && given->is_array())
      for (const nlohmann::json &font : *given)
        if (font.is_string())
          read.fonts.push_back(font.get<std::string>());
    if (const auto texts = json.find("texts"); texts != json.end()) {
      if (!texts->is_object()) {
        error = "\"texts\" is not a { \"text\": \"its translation\" }";
        return false;
      }
      for (const auto &[text, translation] : texts->items()) {
        const std::string given = translation.is_string() ? translation.get<std::string>() : "";
        if (!translation.is_string())
          LOG_W("[Language] %s: the translation of \"%s\" is not a text; it is left out", diskPath.c_str(),
                text.c_str());
        else if (!bracesMatch(given))
          LOG_W("[Language] %s: a {{ or a }} of the translation of \"%s\" lacks its pair; it is left out",
                diskPath.c_str(), text.c_str());
        else if (!onOneLine(given).empty()) // not translated yet
          read.m_texts[onOneLine(text)] = given;
      }
    }
    *this = std::move(read);
    return true;
  } catch (const std::exception &exception) {
    error = exception.what();
    return false;
  }
}

const std::string *LanguageFile::find(std::string_view text) const {
  if (m_texts.empty())
    return nullptr;
  const auto found = m_texts.find(onOneLine(text));
  return found == m_texts.end() ? nullptr : &found->second;
}

std::string LanguageFile::filled(std::string_view text, const std::map<std::string, std::string> &values) {
  std::string out;
  while (!text.empty()) {
    const size_t open = text.find('{');
    const size_t close = open == std::string_view::npos ? open : text.find('}', open);
    if (close == std::string_view::npos)
      break;
    const auto value = values.find(std::string(text.substr(open + 1, close - open - 1)));
    if (value != values.end()) {
      out += text.substr(0, open);
      out += value->second;
      text.remove_prefix(close + 1);
    } else { // only past the brace: there may be another inside
      out += text.substr(0, open + 1);
      text.remove_prefix(open + 1);
    }
  }
  return out.append(text);
}

int LanguageFile::best(const std::vector<std::string> &ids, const std::string &wanted) {
  const std::string tag = plainTag(wanted), language = tag.substr(0, tag.find('-'));
  if (language.empty())
    return -1;
  int found = -1, rank = 0;
  for (size_t i = 0; i < ids.size(); ++i) {
    const std::string id = plainTag(ids[i]);
    const int fits = id == tag ? 3 : id == language ? 2 : id.substr(0, id.find('-')) == language ? 1 : 0;
    if (fits > rank) {
      rank = fits;
      found = static_cast<int>(i);
    }
  }
  return found;
}
