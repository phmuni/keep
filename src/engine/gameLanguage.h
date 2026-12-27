#pragma once
// The game API for its texts in other languages. Lua's `language` table is this class (see scripting/lua), reached from
// C++ as engine.language().
//
// Each file of assets/languages/ is a language (foundation/languageFile.h says what is in one). The texts of the UI's
// documents, and what data models and ui.text put in them, are looked up in the player's language by themselves, and
// change on the spot when it does. text() is for a script that puts a text together.
//
// The language is what the player chose (settings.set("language", "pt-BR"), kept in the save data), else the system's
// when the game has it, else the game's default one (project.json's "language"). A text the language does not have is
// looked up in the default one, and is shown as it is when neither has it.

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

class Engine;

class GameLanguage {
public:
  explicit GameLanguage(Engine &engine);
  ~GameLanguage();
  GameLanguage(const GameLanguage &) = delete;
  GameLanguage &operator=(const GameLanguage &) = delete;

  struct Language {
    std::string id;   // its file's name: "pt-BR"
    std::string name; // "Português (Brasil)"
  };
  // The languages the game has, by id
  const std::vector<Language> &list();
  // The id of the one in use; empty while the texts are shown as they were written
  const std::string &current();
  // Uses another one now, until the game ends or setFolder or setDefault changes the languages there are:
  // settings.set("language", id) is the player's choice, which is kept.
  // Empty shows the texts as they were written. False, with a warning, when there is no such language.
  bool set(const std::string &id);

  // A text in the player's language, with each {name} in it replaced by the value of that name:
  // text("{count} souls lost", {{"count", "120"}})
  std::string text(const std::string &text, const std::map<std::string, std::string> &values = {});

  // Where the languages are, relative to assets/ ("languages" unless the game says otherwise): they are read again, and
  // the player's is chosen among them
  void setFolder(const std::string &folder);
  const std::string &folder() const;
  // The one for a player whose own the game does not have, and for the texts another lacks. The documents' own language
  // needs a file too, with its name alone, for the player to choose it.
  void setDefault(const std::string &id);
  const std::string &defaultLanguage() const;

  // Called when the texts are others: another language, or its file was saved while the game is made. The documents
  // have changed already; this is for what the game put together with text(). (Lua scripts define onLanguageChanged(id)
  // instead.)
  void onChanged(std::function<void(const std::string &)> callback);

private:
  friend class Engine;
  friend class PlayerSettings;

  // What the UI shows for a text; null: the text as it is. Good until the next call here.
  const std::string *find(const std::string &text);
  // Once a frame, before the UI is updated: tells of a change, and looks at the files while the game is made
  void update();
  // The language there would be if the player had not chosen one
  std::string automatic();

  struct Impl;
  std::unique_ptr<Impl> m_impl;
};
