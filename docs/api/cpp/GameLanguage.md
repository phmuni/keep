<!-- Written by tools/generate_api_docs.py from src/engine/gameLanguage.h: edit the comments there, not this file. -->

# GameLanguage

Declared in `engine/gameLanguage.h`.

The game API for its texts in other languages. Lua's `language` table is this class (see scripting/lua), reached from C++ as engine.language().

Each file of assets/languages/ is a language (foundation/languageFile.h says what is in one). The texts of the UI's documents, and what data models and ui.text put in them, are looked up in the player's language by themselves, and change on the spot when it does. text() is for a script that puts a text together.

The language is what the player chose (settings.set("language", "pt-BR"), kept in the save data), else the system's when the game has it, else the game's default one (project.json's "language"). A text the language does not have is looked up in the default one, and is shown as it is when neither has it.

### `Language`

```cpp
struct Language {
  std::string id;   // its file's name: "pt-BR"
  std::string name; // "Português (Brasil)"
};
```

### `list`

The languages the game has, by id

```cpp
const std::vector<Language> &list();
```

### `current`

The id of the one in use; empty while the texts are shown as they were written

```cpp
const std::string &current();
```

### `set`

Uses another one now, until the game ends or setFolder or setDefault changes the languages there are: settings.set("language", id) is the player's choice, which is kept. Empty shows the texts as they were written. False, with a warning, when there is no such language.

```cpp
bool set(const std::string &id);
```

### `text`

A text in the player's language, with each {name} in it replaced by the value of that name: text("{count} souls lost", {{"count", "120"}})

```cpp
std::string text(const std::string &text, const std::map<std::string, std::string> &values = {});
```

### `setFolder`, `folder`

Where the languages are, relative to assets/ ("languages" unless the game says otherwise): they are read again, and the player's is chosen among them

```cpp
void setFolder(const std::string &folder);
const std::string &folder() const;
```

### `setDefault`, `defaultLanguage`

The one for a player whose own the game does not have, and for the texts another lacks. The documents' own language needs a file too, with its name alone, for the player to choose it.

```cpp
void setDefault(const std::string &id);
const std::string &defaultLanguage() const;
```

### `onChanged`

Called when the texts are others: another language, or its file was saved while the game is made. The documents have changed already; this is for what the game put together with text(). (Lua scripts define onLanguageChanged(id) instead.)

```cpp
void onChanged(std::function<void(const std::string &)> callback);
```
