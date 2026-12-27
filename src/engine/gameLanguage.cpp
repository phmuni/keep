#include "engine/gameLanguage.h"

#include "engine/engine.h"
#include "foundation/config.h"
#include "foundation/developerTools.h"
#include "foundation/languageFile.h"
#include "foundation/logger.h"
#include "scripting/scriptSystem.h"
#include "systems/scene/saveData.h"
#include "systems/ui/gameUISystem.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <filesystem>
#include <set>
#include <utility>

namespace fs = std::filesystem;

namespace {
constexpr Uint64 kLookEvery = 500; // milliseconds between two looks at the files
constexpr const char *kSaveKey = "engine.language";

using Files = std::vector<std::pair<std::string, long long>>; // each with when it was written

// The language files of a folder, by name. The game's own come before the examples' of the same name.
Files filesIn(const std::string &folder) {
  Files files;
  std::set<std::string> names;
  for (const std::string &place : EngineConfig::resolveFolders(EngineConfig::assetPath(folder))) {
    std::error_code error;
    for (fs::directory_iterator it(fs::u8path(place), error), end; !error && it != end; it.increment(error)) {
      const fs::path &path = it->path();
      if (path.extension() != ".json" || !names.insert(path.filename().u8string()).second)
        continue;
      std::error_code unknown;
      const auto time = fs::last_write_time(path, unknown);
      files.emplace_back(path.u8string(), unknown ? 0 : static_cast<long long>(time.time_since_epoch().count()));
    }
  }
  std::sort(files.begin(), files.end(), [](const auto &a, const auto &b) {
    return fs::u8path(a.first).filename() < fs::u8path(b.first).filename();
  });
  return files;
}
} // namespace

struct GameLanguage::Impl {
  explicit Impl(Engine &e) : engine(e) {}

  Engine &engine;
  std::string folder = "languages";
  std::string defaultId;
  bool ready = false;   // the files were read
  bool started = false; // once
  Files files;
  std::vector<LanguageFile> languages;
  std::vector<Language> list;
  std::string current;
  std::string wanted;   // the one asked for, while its file may be away
  bool changed = false; // not told yet
  Uint64 lookedAt = 0;
  std::set<std::string> fonts; // loaded
  std::function<void(const std::string &)> callback;

  const LanguageFile *find(const std::string &id) const {
    for (const LanguageFile &language : languages)
      if (language.id == id)
        return &language;
    return nullptr;
  }

  void read() {
    ready = true;
    files = filesIn(folder);
    std::vector<LanguageFile> found;
    for (const auto &[path, time] : files) {
      LanguageFile language;
      std::string error;
      if (language.read(path, error)) {
        found.push_back(std::move(language));
        continue;
      }
      LOG_W("[Language] %s cannot be read: %s", path.c_str(), error.c_str());
      // Half written, or a comma too many: what it said before does for now
      if (const LanguageFile *before = find(fs::u8path(path).stem().u8string()))
        found.push_back(*before);
    }
    languages = std::move(found);
    list.clear();
    for (const LanguageFile &language : languages)
      list.push_back({language.id, language.name});
  }

  void use(const std::string &id) {
    current = id;
    changed = true;
    const LanguageFile *language = find(id);
    if (!language)
      return;
    for (const std::string &font : language->fonts)
      if (fonts.insert(font).second)
        engine.ui().loadFont(font, true);
  }

  std::string automatic() {
    std::vector<std::string> ids;
    for (const LanguageFile &language : languages)
      ids.push_back(language.id);
    // The system's, in the order the player has them there. Not in a run that has to be the same anywhere.
    if (!engine.m_deterministic) {
      int count = 0;
      SDL_Locale **locales = SDL_GetPreferredLocales(&count);
      int found = -1;
      for (int i = 0; locales && i < count && found < 0; ++i)
        found = LanguageFile::best(ids, std::string(locales[i]->language) +
                                            (locales[i]->country ? std::string("-") + locales[i]->country : ""));
      SDL_free(locales);
      if (found >= 0)
        return ids[static_cast<size_t>(found)];
    }
    return find(defaultId) ? defaultId : "";
  }

  // The files are read when a language is first asked about: the game says where they are before
  void ensure() {
    if (ready)
      return;
    const bool first = !started;
    started = true;
    read();
    if (languages.empty() && current.empty())
      return;
    SaveData &save = engine.save().values();
    const std::string chosen = save.getString(kSaveKey);
    // Empty is a choice too: the texts as they were written
    wanted = save.has(kSaveKey) && (chosen.empty() || find(chosen)) ? chosen : automatic();
    use(wanted);
    if (first)
      changed = false; // nothing was shown in another
  }

  const std::string *lookUp(const std::string &text) {
    ensure();
    const LanguageFile *language = find(current);
    if (const std::string *found = language ? language->find(text) : nullptr)
      return found;
    const LanguageFile *fallback = current.empty() || current == defaultId ? nullptr : find(defaultId);
    return fallback ? fallback->find(text) : nullptr;
  }
};

GameLanguage::GameLanguage(Engine &engine) : m_impl(std::make_unique<Impl>(engine)) {}
GameLanguage::~GameLanguage() = default;

const std::vector<GameLanguage::Language> &GameLanguage::list() {
  m_impl->ensure();
  return m_impl->list;
}

const std::string &GameLanguage::current() {
  m_impl->ensure();
  return m_impl->current;
}

bool GameLanguage::set(const std::string &id) {
  m_impl->ensure();
  if (!id.empty() && !m_impl->find(id)) {
    LOG_W("[Language] There is no language \"%s\" in %s", id.c_str(), m_impl->folder.c_str());
    return false;
  }
  m_impl->wanted = id;
  if (id != m_impl->current)
    m_impl->use(id);
  return true;
}

std::string GameLanguage::text(const std::string &text, const std::map<std::string, std::string> &values) {
  const std::string *found = m_impl->lookUp(text);
  return LanguageFile::filled(found ? *found : text, values);
}

void GameLanguage::setFolder(const std::string &folder) {
  if (folder == m_impl->folder)
    return;
  m_impl->folder = folder;
  m_impl->ready = false;
}
const std::string &GameLanguage::folder() const { return m_impl->folder; }

void GameLanguage::setDefault(const std::string &id) {
  if (id == m_impl->defaultId)
    return;
  m_impl->defaultId = id;
  m_impl->ready = false;
}
const std::string &GameLanguage::defaultLanguage() const { return m_impl->defaultId; }

void GameLanguage::onChanged(std::function<void(const std::string &)> callback) {
  m_impl->callback = std::move(callback);
}

const std::string *GameLanguage::find(const std::string &text) { return m_impl->lookUp(text); }

std::string GameLanguage::automatic() {
  m_impl->ensure();
  return m_impl->automatic();
}

void GameLanguage::update() {
  Impl &impl = *m_impl;
  impl.ensure();
  if (const Uint64 now = SDL_GetTicks(); DeveloperTools::enabled() && now - impl.lookedAt >= kLookEvery) {
    impl.lookedAt = now;
    if (filesIn(impl.folder) != impl.files) {
      impl.read();
      impl.use(impl.wanted.empty() || impl.find(impl.wanted) ? impl.wanted : impl.automatic());
      LOG_I("[Language] The files in %s were saved: read again", impl.folder.c_str());
    }
  }
  if (!std::exchange(impl.changed, false))
    return;
  impl.engine.getSystemManager().getSystem<GameUISystem>().retranslate();
  const std::string id = impl.current; // the callbacks may choose another
  if (impl.callback)
    impl.callback(id);
  impl.engine.scripts().languageChanged(id);
}
