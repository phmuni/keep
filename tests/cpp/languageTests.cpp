// The game's texts in other languages: a language's file (foundation/languageFile.h), and the documents that are
// translated by themselves and change with the language while they are open (engine/gameLanguage.h,
// systems/ui/uiTexts.h). The Lua side is in tests/lua/language.lua.

#include "engine/engine.h"
#include "engine/gameLanguage.h"
#include "engine/playerSettings.h"
#include "engine/project.h"
#include "foundation/languageFile.h"
#include "systems/scene/saveData.h"
#include "systems/ui/letterCase.h"
#include "systems/ui/uiModel.h"
#include "testing.h"
#include "uiHelpers.h"
#include <RmlUi/Core.h>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

using namespace testing::ui;

namespace {
std::string writeFile(const std::string &path, const std::string &text) {
  std::filesystem::create_directories(std::filesystem::path(path).parent_path());
  std::ofstream(path, std::ios::binary) << text;
  return path;
}

const char *const kPortuguese = R"({"name": "Português", "texts": {
  "Resume": "Continuar", "Save & quit": "Salvar & sair", "Two lines of text": "Duas linhas",
  "Score: {{ score }}": "{{ score }} pontos", "On": "Ligado", "Easy": "Fácil", "Hard": "Difícil", "Sword": "Espada",
  "Tag": "<b>não</b>", "Empty": ""}})";
const char *const kFrench = R"({"name": "Français", "texts": {
  "Resume": "Reprendre", "Score: {{ score }}": "Points : {{ score }}", "On": "Activé", "Easy": "Facile"}})";
// What the documents are written in; it has a text the others lack
const char *const kEnglish = R"({"name": "English", "texts": {"menu.back": "Back"}})";

const char *const kPage = R"rml(<rml>
<head><style>body { font-family: Inter; width: 400dp; height: 300dp; } p, button { display: block; }</style></head>
<body data-model="page">
	<button id="resume">Resume</button>
	<p id="quit">Save &amp; quit</p>
	<p id="lines">
		Two lines
		of   text
	</p>
	<p id="score">Score: {{ score }}</p>
	<p id="state">{{ state }}</p>
	<p id="mixed"><span>Resume</span> {{ state }} <span id="last">Resume</span></p>
	<div id="items"><p data-for="item : items">{{ item }}</p></div>
	<p id="tag">Tag</p>
	<p id="empty">Empty</p>
	<p id="key">menu.back</p>
	<p id="other">Not translated</p>
	<p id="script"></p>
	<select id="level"><option value="1" selected>Easy</option><option value="2">Hard</option></select>
</body>
</rml>
)rml";

// The three languages and the page in a folder of its own; the page's path
std::string setUp(Engine &engine, const std::string &name) {
  const std::string dir = testing::tempDir(name);
  writeFile(dir + "/languages/pt-BR.json", kPortuguese);
  writeFile(dir + "/languages/fr.json", kFrench);
  writeFile(dir + "/languages/en.json", kEnglish);
  engine.language().setFolder(dir + "/languages");
  engine.language().setDefault("en");
  return writeFile(dir + "/page.rml", kPage);
}

ModelValue listOf(const std::vector<std::string> &texts) {
  ModelValue list = ModelValue::array();
  for (const std::string &text : texts)
    list.items.push_back(ModelValue::ofString(text));
  return list;
}

std::shared_ptr<UiModel> pageModel(Engine &engine) {
  ModelValue page = ModelValue::record();
  page.keys = {"score", "state", "items"};
  page.items = {ModelValue::ofNumber(3), ModelValue::ofString("On"), listOf({"Sword", "Rope"})};
  return engine.ui().model("page", page);
}

// The text of an element and of what is in it, on one line
void addText(Rml::Element *of, std::string &text) {
  if (const auto *one = rmlui_dynamic_cast<Rml::ElementText *>(of))
    text += one->GetText();
  for (int i = 0; i < of->GetNumChildren(); ++i)
    addText(of->GetChild(i), text);
}
std::string textOf(Engine &engine, const char *id) {
  Rml::Element *found = element(engine, id);
  CHECK(found != nullptr);
  std::string all, line;
  if (found)
    addText(found, all);
  for (const char c : all)
    if (!std::isspace(static_cast<unsigned char>(c)))
      line += c;
    else if (!line.empty() && line.back() != ' ')
      line += ' ';
  while (!line.empty() && line.back() == ' ')
    line.pop_back();
  return line;
}

// What a <select> shows of the option chosen
std::string chosenText(Engine &engine, const char *id = "level") {
  Rml::Element *select = element(engine, id);
  std::string text;
  for (int i = 0; select && i < select->GetNumChildren(true); ++i)
    if (select->GetChild(i)->GetTagName() == "selectvalue")
      addText(select->GetChild(i), text);
  return text;
}
} // namespace

TEST_CASE(language_file_is_read) {
  const std::string dir = testing::tempDir("language_file");
  LanguageFile file;
  std::string error;
  CHECK(file.read(writeFile(dir + "/pt-BR.json", kPortuguese), error));
  CHECK_EQ(file.id, std::string("pt-BR"));
  CHECK_EQ(file.name, std::string("Português"));
  CHECK(file.find("Resume") && *file.find("Resume") == "Continuar");
  CHECK(file.find("\n\t Two  lines\nof text ") != nullptr); // however it is spaced
  CHECK(!file.find("Nothing"));
  CHECK(!file.find("Empty")); // not translated yet
  CHECK(!file.find(""));

  // What is wrong in one text leaves the others
  CHECK(file.read(writeFile(dir + "/xx.json", R"({"name": 3, "fonts": ["a.ttf", 5], "texts": {
    "Number": 5, "Open {{ a }}": "{{ a", "Shut {{ a }}": "a }}", "Good": "Bom"}})"),
                  error));
  CHECK_EQ(file.name, std::string("xx")); // the file's, for want of one
  CHECK_EQ(file.fonts.size(), size_t(1));
  CHECK(file.find("Good") && !file.find("Number") && !file.find("Open {{ a }}") && !file.find("Shut {{ a }}"));

  // One that is wrong altogether says why, and leaves what there was
  for (const char *text : {"[1]", "{\"texts\": []}", "{\"texts\": {", ""}) {
    error.clear();
    CHECK(!file.read(writeFile(dir + "/bad.json", text), error));
    CHECK(!error.empty());
  }
  CHECK(!file.read(dir + "/none.json", error));
  CHECK_EQ(file.id, std::string("xx"));
}

TEST_CASE(language_values_and_the_players_own) {
  CHECK_EQ(LanguageFile::filled("{a} and {b}, {a}", {{"a", "1"}, {"b", "{a}"}}), std::string("1 and {a}, 1"));
  CHECK_EQ(LanguageFile::filled("{none} {a", {{"a", "1"}}), std::string("{none} {a"));
  CHECK_EQ(LanguageFile::filled("{{a}}", {{"a", "1"}}), std::string("{1}"));
  CHECK_EQ(LanguageFile::filled("", {}), std::string());

  const std::vector<std::string> ids{"en", "pt-BR", "pt-PT", "zh-TW"};
  CHECK_EQ(LanguageFile::best(ids, "pt-PT"), 2);
  CHECK_EQ(LanguageFile::best(ids, "pt_br"), 1);
  CHECK_EQ(LanguageFile::best(ids, "pt"), 1);
  CHECK_EQ(LanguageFile::best(ids, "en-GB"), 0);
  CHECK_EQ(LanguageFile::best(ids, "zh-CN"), 3);
  CHECK_EQ(LanguageFile::best(ids, "ja"), -1);
  CHECK_EQ(LanguageFile::best(ids, ""), -1);
  CHECK_EQ(LanguageFile::best({}, "en"), -1);
}

TEST_CASE(language_capitals_have_their_accents) {
  const auto changed = [](const std::string &text, bool upper) {
    std::string out;
    for (char byte : text) {
      letterCase::change(out, byte, upper);
      out += byte;
    }
    return out;
  };
  const std::vector<std::pair<std::string, std::string>> pairs{{"gráficos, opção ü ñ 1", "GRÁFICOS, OPÇÃO Ü Ñ 1"},
                                                               {"łódź žluťoučký ığ", "ŁÓDŹ ŽLUŤOUČKÝ ıĞ"},
                                                               {"ÿ șț œ", "Ÿ ȘȚ Œ"},
                                                               {"άέήίόύώ αβγω", "ΆΈΉΊΌΎΏ ΑΒΓΩ"},
                                                               {"привет ёжик ґ", "ПРИВЕТ ЁЖИК Ґ"},
                                                               {"tiếng việt ơư", "TIẾNG VIỆT ƠƯ"},
                                                               {"日本語 €÷× ß 😀", "日本語 €÷× ß 😀"}};
  for (const auto &[lower, upper] : pairs) {
    CHECK_EQ(changed(lower, true), upper);
    CHECK_EQ(changed(upper, true), upper);
    if (lower.find("ığ") == std::string::npos)
      CHECK_EQ(changed(upper, false), lower);
  }
  CHECK_EQ(changed("ς", true), std::string("Σ"));
  CHECK_EQ(changed("\xA1\xE1\xBA", true), std::string("\xA1\xE1\xBA")); // not UTF-8: left alone
}

// What RmlUi draws of a text in capitals: the engine's copy of its ElementText.cpp is the one in use
TEST_CASE(language_capitals_reach_the_screen) {
  Engine *game = &engine;
  const std::string dir = testing::tempDir("language_capitals");
  CHECK(engine.ui().load(writeFile(dir + "/page.rml", R"rml(<rml><head><style>
    body { font-family: Inter; width: 400dp; height: 300dp; } p { display: block; text-transform: uppercase; }
    </style></head><body><p id="up">Gráficos e opções</p></body></rml>)rml")));
  steps.step(3, [game] {
    auto *text = rmlui_dynamic_cast<Rml::ElementText *>(element(*game, "up")->GetFirstChild());
    CHECK(text && text->GetLines().size() == 1);
    if (text && !text->GetLines().empty())
      CHECK_EQ(text->GetLines()[0].text, std::string("GRÁFICOS E OPÇÕES"));
  });
}

// A document that is open follows the language: static texts, bound ones, lists, the copy a <select> has, and what a
// script put in it. The elements stay, with the focus.
TEST_CASE(language_changes_open_documents) {
  Engine *game = &engine;
  const std::string page = setUp(engine, "language_documents");
  auto model = pageModel(engine);
  CHECK(engine.ui().load(page));
  engine.ui().text("script", "Resume");
  CHECK_EQ(engine.language().current(), std::string("en"));
  CHECK_EQ(engine.language().list().size(), size_t(3));
  steps.step(3, [game] {
    CHECK_EQ(textOf(*game, "resume"), std::string("Resume"));
    CHECK_EQ(textOf(*game, "key"), std::string("Back")); // the default language's
    CHECK_EQ(textOf(*game, "score"), std::string("Score: 3"));
    element(*game, "resume")->Focus();
    CHECK(game->language().set("pt-BR"));
  });
  steps.step(3, [game, model] {
    CHECK_EQ(textOf(*game, "resume"), std::string("Continuar"));
    CHECK_EQ(textOf(*game, "quit"), std::string("Salvar & sair"));
    CHECK_EQ(textOf(*game, "lines"), std::string("Duas linhas"));
    CHECK_EQ(textOf(*game, "score"), std::string("3 pontos"));
    CHECK_EQ(textOf(*game, "state"), std::string("Ligado"));
    CHECK_EQ(textOf(*game, "mixed"), std::string("Continuar Ligado Continuar")); // each where it was
    CHECK_EQ(textOf(*game, "items"), std::string("EspadaRope"));
    CHECK_EQ(textOf(*game, "tag"), std::string("<b>não</b>")); // a text, not elements
    CHECK_EQ(textOf(*game, "empty"), std::string("Empty"));
    CHECK_EQ(textOf(*game, "key"), std::string("Back")); // from the default one, which has it
    CHECK_EQ(textOf(*game, "other"), std::string("Not translated"));
    CHECK_EQ(textOf(*game, "script"), std::string("Continuar"));
    CHECK_EQ(chosenText(*game), std::string("Fácil"));
    CHECK(game->uiContext()->GetFocusElement() == element(*game, "resume"));
    model->set({ModelKey::field("score")}, ModelValue::ofNumber(4));
    model->set({ModelKey::field("items")}, listOf({"Rope", "Sword", "Sword"}));
  });
  steps.step(3, [game] {
    CHECK_EQ(textOf(*game, "score"), std::string("4 pontos"));
    CHECK_EQ(textOf(*game, "items"), std::string("RopeEspadaEspada"));
    CHECK(game->language().set("fr")); // from one translation to another, with texts it lacks
  });
  steps.step(3, [game] {
    CHECK_EQ(textOf(*game, "resume"), std::string("Reprendre"));
    CHECK_EQ(textOf(*game, "quit"), std::string("Save & quit"));
    CHECK_EQ(textOf(*game, "score"), std::string("Points : 4"));
    CHECK_EQ(textOf(*game, "mixed"), std::string("Reprendre Activé Reprendre"));
    CHECK_EQ(textOf(*game, "items"), std::string("RopeSwordSword"));
    CHECK_EQ(chosenText(*game), std::string("Facile"));
    CHECK(game->language().set("")); // as they were written
  });
  steps.step(3, [game] {
    CHECK_EQ(textOf(*game, "resume"), std::string("Resume"));
    CHECK_EQ(textOf(*game, "score"), std::string("Score: 4"));
    CHECK_EQ(textOf(*game, "key"), std::string("menu.back"));
    CHECK_EQ(chosenText(*game), std::string("Easy"));
    CHECK(!game->language().set("de"));
    CHECK_EQ(game->language().current(), std::string());
  });
}

// What RmlUi makes and keeps itself (the texts of an input) is left to it; what only looks like a translation is not
// taken for one; and a choice follows the language, whether the options are the document's or a data model's
TEST_CASE(language_change_beside_inputs_and_choices) {
  Engine *game = &engine;
  setUp(engine, "language_inputs");
  auto model = pageModel(engine);
  const std::string page = writeFile(testing::tempDir("language_inputs_page") + "/page.rml", R"rml(<rml>
<head><style>body { font-family: Inter; width: 400dp; height: 300dp; } p { display: block; } input { width: 90dp; height: 20dp; }</style></head>
<body data-model="page"><p id="label">Score: {{ score }}<input id="typed" type="text" value="mine"/></p><p>{{ state }}<input id="send" type="submit" value="Send"/></p><p>{{ state }}<textarea id="long">Resume</textarea></p>
<p id="name"></p>
<p id="compared">{{ score < 2 ? 'few' : 'On' }}</p>
<select id="level"><option value="1">Easy</option><option value="2" selected>Hard</option></select>
<select id="bound"><option data-for="item : items" data-attr-value="item">{{ item }}</option></select>
</body></rml>)rml");
  CHECK(engine.language().set("pt-BR"));
  CHECK(engine.ui().load(page));
  engine.ui().text("name", "Espada"); // a name, and the translation of "Sword"
  steps.step(4, [game] {
    CHECK_EQ(textOf(*game, "label"), std::string("3 pontos"));
    CHECK_EQ(chosenText(*game), std::string("Difícil"));
    CHECK_EQ(chosenText(*game, "bound"), std::string("Espada"));
    CHECK_EQ(textOf(*game, "compared"), std::string("Ligado"));
    game->language().set("fr");
  });
  steps.step(4, [game] {
    CHECK_EQ(textOf(*game, "label"), std::string("Points : 3"));
    CHECK_EQ(element(*game, "typed")->GetAttribute<Rml::String>("value", ""), std::string("mine"));
    CHECK_EQ(textOf(*game, "name"), std::string("Espada"));
    CHECK_EQ(chosenText(*game), std::string("Hard"));
    CHECK_EQ(chosenText(*game, "bound"), std::string("Sword"));
    game->language().set("pt-BR");
    element(*game, "typed")->SetAttribute("value", "longer than before");
    element(*game, "long")->SetAttribute("value", "Resume");
    element(*game, "send")->SetAttribute("value", "Go");
    element(*game, "level")->SetAttribute("value", "1");
  });
  steps.step(4, [game] {
    CHECK_EQ(textOf(*game, "label"), std::string("3 pontos"));
    CHECK_EQ(chosenText(*game), std::string("Fácil"));
    CHECK_EQ(textOf(*game, "send"), std::string("Go"));
  });
}

// What a script wrote over a translated text is its own, and stays
TEST_CASE(language_leaves_what_a_script_wrote) {
  Engine *game = &engine;
  const std::string page = setUp(engine, "language_written_over");
  pageModel(engine);
  CHECK(engine.language().set("pt-BR"));
  CHECK(engine.ui().load(page));
  steps.step(2, [game] {
    auto *text = rmlui_dynamic_cast<Rml::ElementText *>(element(*game, "resume")->GetFirstChild());
    CHECK(text != nullptr);
    if (text)
      text->SetText("Mine");
    game->language().set("fr");
  });
  steps.step(2, [game] { CHECK_EQ(textOf(*game, "resume"), std::string("Mine")); });
}

TEST_CASE(language_is_told_of_once) {
  Engine *game = &engine;
  setUp(engine, "language_told");
  auto told = std::make_shared<std::string>();
  engine.language().onChanged([told](const std::string &id) { *told += id + ";"; });
  steps.step(2, [game, told] {
    told->clear();
    game->language().set("pt-BR");
    game->language().set("fr");
    game->language().set("pt-BR");
    CHECK_EQ(*told, std::string()); // at the next frame, once
  });
  steps.step(3, [game, told] {
    CHECK_EQ(*told, std::string("pt-BR;"));
    game->language().set("pt-BR"); // the same
  });
  steps.step(3, [game, told] {
    CHECK_EQ(*told, std::string("pt-BR;"));
    // A callback that chooses another is told of that one next
    game->language().onChanged([game, told](const std::string &id) {
      *told += id + ";";
      game->language().set("fr");
    });
    game->language().set("en");
  });
  steps.step(4, [game, told] {
    CHECK_EQ(*told, std::string("pt-BR;en;fr;"));
    game->language().onChanged({});
    CHECK_EQ(game->language().text("Resume"), std::string("Reprendre"));
    CHECK_EQ(game->language().text("Kept {n}", {{"n", "2"}}), std::string("Kept 2"));
  });
}

// The player's choice among the settings: kept, and forgotten by a reset
TEST_CASE(language_is_a_setting) {
  PlayerSettings &settings = engine.settings();
  SaveData &save = engine.save().values();
  CHECK(settings.has("language"));
  CHECK(!settings.enabled("language")); // no languages: nothing to choose
  CHECK(settings.choices("language").empty());
  CHECK(!settings.step("language", 1));

  setUp(engine, "language_setting");
  CHECK(settings.enabled("language"));
  CHECK_EQ(settings.choices("language").size(), size_t(3));
  CHECK_EQ(settings.label("language"), std::string("English"));
  CHECK(settings.set("language", std::string("pt-BR")));
  CHECK_EQ(engine.language().current(), std::string("pt-BR"));
  CHECK_EQ(settings.label("language"), std::string("Português"));
  CHECK_EQ(save.getString("engine.language"), std::string("pt-BR"));
  CHECK(!settings.set("language", std::string("de")));
  CHECK(settings.step("language", 1)); // around: en, fr, pt-BR
  CHECK_EQ(engine.language().current(), std::string("en"));

  // Chosen before: the next run, or another folder that has it, starts with it
  settings.set("language", std::string("fr"));
  setUp(engine, "language_setting_again");
  CHECK_EQ(engine.language().current(), std::string("fr"));
  settings.reset("language");
  CHECK_EQ(engine.language().current(), std::string("en"));
  CHECK(!save.has("engine.language"));

  // One that is gone from the game gives the default
  save.set("engine.language", std::string("de"));
  setUp(engine, "language_setting_gone");
  CHECK_EQ(engine.language().current(), std::string("en"));

  // Without a file for the documents' own, that is a choice too, and is kept as one
  engine.language().setDefault("");
  CHECK_EQ(settings.choices("language").size(), size_t(4));
  CHECK_EQ(settings.label("language"), std::string("Original"));
  settings.set("language", std::string("fr"));
  settings.set("language", std::string(""));
  engine.language().setDefault("pt-BR"); // chosen again among the files: the player's own choice wins
  CHECK_EQ(engine.language().current(), std::string());
}

// While the game is made, a file that is saved is read again; half written, what it said before stays
TEST_CASE(language_files_are_read_again) {
  Engine *game = &engine;
  const std::string page = setUp(engine, "language_reload");
  const std::string file = std::filesystem::path(page).parent_path().string() + "/languages/fr.json";
  pageModel(engine);
  CHECK(engine.language().set("fr"));
  CHECK(engine.ui().load(page));
  steps.step(2, [file] { writeFile(file, R"({"name": "Français", "texts": {"Resume": "Continuer"}})"); });
  steps.until([game] { return textOf(*game, "resume") == "Continuer"; }, "the new text", 600);
  steps.step(1, [game, file] {
    CHECK_EQ(textOf(*game, "score"), std::string("Score: 3"));
    writeFile(file, R"({"name": "Français", "texts": {"Resume": )");
  });
  steps.realTime(1200); // two looks at the files
  steps.step(0, [game, file] {
    CHECK_EQ(textOf(*game, "resume"), std::string("Continuer"));
    CHECK_EQ(game->language().current(), std::string("fr"));
    std::filesystem::remove(file);
  });
  steps.until([game] { return game->language().current() == "en"; }, "the default language", 600);
  steps.step(2, [game, file] {
    CHECK_EQ(textOf(*game, "resume"), std::string("Resume"));
    writeFile(file, kFrench); // it was only away while it was saved
  });
  steps.until([game] { return game->language().current() == "fr"; }, "the language chosen again", 600);
}

// The pause menu's line, with its buttons
TEST_CASE(language_line_of_the_pause_menu) {
  Engine *game = &engine;
  setUp(engine, "language_menu");
  const auto button = [game](const char *selector) { CHECK(game->ui().click(selector)); };
  engine.ui().pauseMenu(true).open();
  steps.step(3, [button] { button("[data-event-click*=options]"); });
  steps.step(3, [game, button] {
    CHECK_EQ(game->settings().label("language"), std::string("English"));
    button("[data-event-click=\"step('language', -1)\"]");
  });
  steps.step(3, [game] {
    CHECK_EQ(game->language().current(), std::string("pt-BR"));
    CHECK_EQ(game->save().values().getString("engine.language"), std::string("pt-BR"));
    CHECK(game->ui().pauseMenu().isOpen());
    CHECK(game->ui().isVisible("[data-event-click=\"step('language', -1)\"]"));
  });
}

TEST_CASE(language_of_a_project) {
  const std::string dir = testing::tempDir("language_project");
  writeFile(dir + "/texts/fr.json", kFrench);
  ProjectFile project;
  std::string error;
  CHECK(project.read(writeFile(dir + "/project.json", R"({"language": "fr", "languages": ")" + dir + R"(/texts"})"),
                     error));
  CHECK_EQ(project.language, std::string("fr"));
  project.configure(engine);
  CHECK_EQ(engine.language().defaultLanguage(), std::string("fr"));
  CHECK_EQ(engine.language().current(), std::string("fr"));
  CHECK_EQ(engine.language().text("Resume"), std::string("Reprendre"));

  ProjectFile plain;
  CHECK(plain.read(writeFile(dir + "/plain/project.json", "{}"), error));
  CHECK_EQ(plain.languages, std::string("languages"));
  CHECK_EQ(plain.language, std::string());
}
