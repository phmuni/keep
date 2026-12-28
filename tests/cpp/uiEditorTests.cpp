// The editor's UI window (editor/uiWindow.h) and what it stands on: a document drawn on its own (systems/ui/
// uiPreview.h), boxes dragged on the canvas and what that writes, undo in the editor's history, and a document of the
// running game read again when its files are saved.

#include "editor/editorUISystem.h"
#include "editor/uiAction.h"
#include "editorMouse.h"
#include "editorWidgets.h"
#include "engine/engine.h"
#include "engine/gameUI.h"
#include "engine/menu.h"
#include "engine/playerSettings.h"
#include "foundation/config.h"
#include "foundation/developerTools.h"
#include "systems/app/stateSystem.h"
#include "systems/ui/gameUISystem.h"
#include "systems/ui/uiPreview.h"
#include "testing.h"
#include "texels.h"
#include "uiHelpers.h"
#include <RmlUi/Core.h>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <set>
#include <string>
#include <thread>

namespace fs = std::filesystem;
using testing::mouse::mouseEvent;
using testing::ui::element;

namespace {
const std::string kPage = R"rml(<rml>
<head>
	<link type="text/rcss" href="page.rcss"/>
</head>
<body>
	<div id="box" class="block"><span id="word">Word</span></div>
	<div id="row">
		<button id="one">One</button>
		<button id="two" style="width: 50%;">Two</button>
	</div>
	<div data-if="screen == 'main'" id="main">Main</div>
	<div data-if="screen == 'other'" id="other">Other</div>
</body>
</rml>
)rml";

const std::string kSheet = R"css(body { width: 100%; height: 100%; font-family: Inter; font-size: 16dp; }
div, button { display: block; }
.block { position: absolute; left: 100dp; top: 50dp; width: 200dp; height: 100dp; background-color: #ff0000; }
#row { position: absolute; right: 40dp; bottom: 20dp; width: 400dp; height: 80dp; }
button { height: 30dp; background-color: #00ff00; }
button:hover { background-color: #0000ff; }
)css";

std::string read(const std::string &asset) {
  std::ifstream in(fs::u8path(EngineConfig::resolveAsset(asset)), std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// Written later than whatever is there: two writes can be within the clock of a file system
void write(const std::string &asset, const std::string &text) {
  static int later = 0;
  const fs::path path = fs::u8path(EngineConfig::resolveAsset(asset));
  std::ofstream(path, std::ios::binary) << text;
  fs::last_write_time(path, fs::file_time_type::clock::now() + std::chrono::seconds(++later));
}

std::string replaced(std::string text, const std::string &from, const std::string &to) {
  const size_t at = text.find(from);
  CHECK(at != std::string::npos);
  return at == std::string::npos ? text : text.replace(at, from.size(), to);
}

std::string page(const char *name) {
  const std::string folder = testing::tempDir(name);
  write(folder + "/page.rml", kPage);
  write(folder + "/page.rcss", kSheet);
  return folder + "/page.rml";
}
std::string sheetOf(const std::string &asset) { return asset.substr(0, asset.size() - 3) + "rcss"; }

int withId(const UiDocument &document, const std::string &id) {
  for (int i = 0; i < document.rml().count(); ++i)
    if (document.rml()[i].attribute("id") == id)
      return i;
  testing::context().fail("no element " + id);
  return -1;
}

EditorUISystem &editorOf(Engine &engine) { return engine.getSystemManager().getSystem<EditorUISystem>(); }

// The files are looked at every half a second of real time: in frames that long, as a test has a number of them
void waitForLook(testing::Steps &steps) {
  for (int frame = 0; frame < 12; ++frame)
    steps.step(1, [] { std::this_thread::sleep_for(std::chrono::milliseconds(100)); });
}

void openPage(Engine &engine, testing::Steps &steps, const std::string &asset) {
  engine.setWindowSize(1500, 1000);
  engine.getSystemManager().getSystem<StateSystem>().setToggle(Toggle::ShowUI, true);
  steps.step(2, [&engine, asset] { editorOf(engine).openUi(asset); });
  steps.step(4, [&engine, asset] {
    CHECK(editorOf(engine).uiWindow().shown());
    CHECK_EQ(editorOf(engine).uiWindow().document().asset(), asset);
  });
}

// Presses at a point of the page, goes to another in a few moves, and lets go
void drag(Engine &engine, testing::Steps &steps, glm::vec2 from, glm::vec2 to) {
  const auto at = [&engine](glm::vec2 point) { return editorOf(engine).uiWindow().onScreen(point); };
  steps.step(4, [=] { mouseEvent(at(from), SDL_EVENT_MOUSE_MOTION); });
  steps.step(3, [=] { mouseEvent(at(from), SDL_EVENT_MOUSE_BUTTON_DOWN); });
  if (from != to)
    for (int part = 1; part <= 3; ++part)
      steps.step(2,
                 [=] { mouseEvent(at(glm::mix(from, to, static_cast<float>(part) / 3.0f)), SDL_EVENT_MOUSE_MOTION); });
  steps.step(3, [=] { mouseEvent(at(to), SDL_EVENT_MOUSE_BUTTON_UP); });
  steps.step(3, [] {});
}

// The same text, with numbers up to 2 apart: ImGui's mouse is on whole pixels, and one is more than a unit of a page
// drawn smaller than it is
bool closeTo(const std::string &text, const std::string &expected) {
  const auto digits = [](const std::string &in, size_t &at) {
    int value = 0;
    while (at < in.size() && std::isdigit(static_cast<unsigned char>(in[at])))
      value = value * 10 + (in[at++] - '0');
    return value;
  };
  size_t a = 0, b = 0;
  while (a < text.size() && b < expected.size()) {
    const bool number = std::isdigit(static_cast<unsigned char>(text[a]));
    if (number != (std::isdigit(static_cast<unsigned char>(expected[b])) != 0))
      return false;
    if (number ? std::abs(digits(text, a) - digits(expected, b)) > 2 : text[a++] != expected[b++])
      return false;
  }
  return a == text.size() && b == expected.size();
}

glm::ivec3 texel(gpu::Texture texture, int width, int height, int x, int y) {
  const auto pixels = testing::texelsOf<uint8_t>(texture);
  const size_t at = (static_cast<size_t>(height - 1 - y) * static_cast<size_t>(width) + static_cast<size_t>(x)) * 4;
  return at + 2 < pixels.size() ? glm::ivec3(pixels[at], pixels[at + 1], pixels[at + 2]) : glm::ivec3(-1);
}
} // namespace

// With the sheet as it is in memory, over a color, and the elements by their number in the text
TEST_CASE(ui_preview_draws_what_is_not_saved) {
  const std::string asset = page("ui_preview");
  Engine *game = &engine;
  auto red = std::make_shared<glm::ivec3>(), behind = std::make_shared<glm::ivec3>();
  steps.step(1, [game, asset] {
    UiPreview *preview = game->getSystemManager().getSystem<GameUISystem>().preview();
    CHECK(preview != nullptr);
    if (!preview)
      return;
    const uiSource::Document document(kPage);
    UiPreview::Files files;
    files.url = EngineConfig::resolveAsset(asset);
    files.texts[EngineConfig::resolveAsset(sheetOf(asset))] = replaced(kSheet, "left: 100dp", "left: 300dp");
    preview->setView({640, 360}, 1.0f, {0.0f, 1.0f, 1.0f});
    CHECK(preview->load(document, files));
    CHECK_EQ(preview->problems().size(), size_t(0));
    glm::vec2 low, high;
    const int box = document.first("div");
    CHECK(preview->element(box) && UiPreview::box(*preview->element(box), low, high));
    CHECK_NEAR(low, glm::vec2(300.0f, 50.0f), 0.1f);
    CHECK_NEAR(high, glm::vec2(500.0f, 150.0f), 0.1f);
    CHECK_EQ(preview->at({490.0f, 140.0f}), box);
    CHECK_EQ(preview->at({305.0f, 60.0f}), document.first("span"));
    CHECK_EQ(preview->at({5.0f, 200.0f}), document.first("body"));
    const gpu::Texture texture = preview->draw();
    CHECK(texel(texture, 640, 360, 490, 140) == glm::ivec3(255, 0, 0));
    CHECK(texel(texture, 640, 360, 5, 5) == glm::ivec3(0, 255, 255));
    // Twice the size, the same page
    preview->setView({1280, 720}, 2.0f, {0.0f, 0.0f, 0.0f});
    CHECK(UiPreview::box(*preview->element(box), low, high));
    CHECK_NEAR(low, glm::vec2(600.0f, 100.0f), 0.1f);
    // The game's own documents have neither the text that is not saved nor the preview's
    Rml::ElementDocument *own = game->getSystemManager().getSystem<GameUISystem>().loadDocument(asset);
    CHECK(own != nullptr);
    game->uiContext()->Update();
    CHECK(own && std::abs(own->GetElementById("box")->GetAbsoluteLeft() -
                          100.0f * game->uiContext()->GetDensityIndependentPixelRatio()) < 0.5f);
    // What RmlUi has to say goes to who asked
    files.texts[EngineConfig::resolveAsset(sheetOf(asset))] = kSheet + "p { colour: red; }";
    CHECK(preview->load(document, files));
    CHECK(!preview->problems().empty());
    // On a Windows drive, on any system: nothing to say, and its sheet is found beside it
    UiPreview::Files drive;
    drive.url = "C:/Games/ui/page.rml";
    drive.texts["C:/Games/ui/page.rcss"] = kSheet;
    CHECK(preview->load(document, drive));
    CHECK_EQ(preview->problems().size(), size_t(0));
    CHECK(preview->element(box) && UiPreview::box(*preview->element(box), low, high));
    CHECK_NEAR(low, glm::vec2(200.0f, 100.0f), 0.1f);
    // The lines of a list, with what is in each
    const uiSource::Document list("<rml><head/><body><p data-for=\"a : all\"><b>{{ a.name }}</b></p></body></rml>");
    CHECK(preview->load(list, files));
    CHECK_EQ(preview->elements(list.first("p")).size(), size_t(3));
    CHECK_EQ(preview->elements(list.first("b")).size(), size_t(3));
    preview->clear();
    CHECK(preview->element(box) == nullptr);
  });
}

TEST_CASE(ui_editor_lengths_keep_their_unit) {
  (void)engine;
  CHECK_EQ(UiWindow::lengthened("12dp", 10.0f, 2.0f, 100.0f), std::string("17dp"));
  CHECK_EQ(UiWindow::lengthened("12px", 10.0f, 2.0f, 100.0f), std::string("22px"));
  CHECK_EQ(UiWindow::lengthened("50%", 10.0f, 2.0f, 400.0f), std::string("52.5%"));
  CHECK_EQ(UiWindow::lengthened("auto", 10.0f, 2.0f, 100.0f), std::string("5dp"));
  CHECK_EQ(UiWindow::lengthened("2em", 10.0f, 2.0f, 100.0f), std::string("2em"));
  CHECK_EQ(UiWindow::lengthened("0", -10.0f, 1.0f, 100.0f), std::string("-10dp"));
}

// A box is moved where it is placed from, in the rule that places it, as one undo step; a click in it selects what is
// in it, and a handle resizes it
TEST_CASE(ui_editor_drags_a_box_input) {
  Engine *game = &engine;
  const std::string asset = page("ui_editor_drag");
  openPage(engine, steps, asset);
  const auto document = [game]() -> UiDocument & { return editorOf(*game).uiWindow().document(); };
  const auto sheet = [document, asset] { return document().texts().at(sheetOf(asset)); };

  drag(engine, steps, {250.0f, 130.0f}, {250.0f, 130.0f}); // a click
  steps.step(1, [document, asset] {
    CHECK_EQ(document().selected(), withId(document(), "box"));
    CHECK(!document().dirty());
  });
  drag(engine, steps, {250.0f, 130.0f}, {290.0f, 110.0f});
  steps.step(1, [game, document, sheet, asset] {
    CHECK(closeTo(sheet(), replaced(kSheet, "left: 100dp; top: 50dp", "left: 140dp; top: 30dp")));
    CHECK_EQ(document().texts().at(asset), kPage);
    CHECK_EQ(document().selected(), withId(document(), "box"));
    editorOf(*game).undoOrRedo(*game, false);
    CHECK_EQ(sheet(), kSheet); // all of it is one step
    CHECK(!document().dirty());
    editorOf(*game).undoOrRedo(*game, true);
  });
  // The corner at its bottom right
  drag(engine, steps, {340.0f, 130.0f}, {360.0f, 140.0f});
  steps.step(1, [sheet] {
    CHECK(closeTo(sheet(), replaced(replaced(kSheet, "left: 100dp; top: 50dp", "left: 140dp; top: 30dp"),
                                    "width: 200dp; height: 100dp", "width: 220dp; height: 110dp")));
  });
  // Placed from the right and the bottom: those change
  steps.step(1, [document] { document().select(withId(document(), "row")); });
  drag(engine, steps, {1000.0f, 690.0f}, {990.0f, 660.0f});
  steps.step(1, [document, sheet] {
    CHECK_EQ(document().selected(), withId(document(), "row"));
    const std::string rule = document().rml()[document().selected()].attribute("id");
    const std::string text = sheet().substr(sheet().find("#" + rule));
    CHECK(closeTo(text.substr(0, text.find(';', text.find("height"))),
                  "#row { position: absolute; right: 50dp; bottom: 50dp; width: 400dp; height: 80dp"));
  });
  // A click in what is selected goes on to what is in it, which its place in the row does not let move
  drag(engine, steps, {900.0f, 610.0f}, {900.0f, 610.0f});
  steps.step(1, [document] { CHECK_EQ(document().selected(), withId(document(), "one")); });
  auto before = std::make_shared<unsigned>();
  steps.step(1, [document, before] { *before = document().revision(); });
  drag(engine, steps, {900.0f, 610.0f}, {600.0f, 400.0f});
  steps.step(1, [game, document, before] {
    CHECK_EQ(document().revision(), *before);
    editorOf(*game).closeUi(*game);
    CHECK(!editorOf(*game).uiWindow().shown());
  });
}

TEST_CASE(ui_editor_saves_and_follows_the_files) {
  Engine *game = &engine;
  const std::string asset = page("ui_editor_save");
  openPage(engine, steps, asset);
  const auto document = [game]() -> UiDocument & { return editorOf(*game).uiWindow().document(); };
  steps.step(1, [game, document, asset] {
    CHECK(document().setContent(withId(document(), "word"), "Other"));
    CHECK_EQ(editorOf(*game).unsavedChanges(*game).size(), size_t(1));
    CHECK_EQ(editorOf(*game).unsavedChanges(*game).front(), "UI " + asset);
    CHECK_EQ(read(asset), kPage);
    CHECK(editorOf(*game).uiWindow().save());
    CHECK_EQ(read(asset), replaced(kPage, "Word", "Other"));
    CHECK(editorOf(*game).unsavedChanges(*game).empty());
    document().select(withId(document(), "row"));
    write(sheetOf(asset), kSheet + ".more { left: 0; }\n"); // by another program
  });
  waitForLook(steps);
  steps.until([document] { return document().sheets().at(0).rules.size() == 7; }, "the sheet read again", 120);
  steps.step(1, [document] {
    CHECK(!document().dirty());
    CHECK_EQ(document().selected(), withId(document(), "row"));
    CHECK(document().setContent(withId(document(), "word"), "Mine"));
  });
  steps.step(3, [asset] { write(asset, kPage); });
  waitForLook(steps);
  steps.step(5, [document] { // with an edit here to lose, it is not read by itself
    CHECK_EQ(document().rml().content(withId(document(), "word")), std::string("Mine"));
  });
}

// The rows of the tree, by the mouse: one dropped into another, one taken off the canvas, and an undo of the first
TEST_CASE(ui_editor_tree_moves_and_hides_input) {
  Engine *game = &engine;
  const std::string asset = page("ui_editor_tree");
  openPage(engine, steps, asset);
  const auto document = [game]() -> UiDocument & { return editorOf(*game).uiWindow().document(); };
  // body, box, word, row, one, two, main and other, from the top
  const auto row = [](int number, bool atEnd) {
    const ImGuiWindow *tree = testing::widgets::window("##uiElements");
    if (!tree)
      return glm::vec2(0.0f);
    const float gap = ImGui::GetStyle().ItemSpacing.y, pitch = (tree->ContentSize.y + gap) / 8.0f;
    const float x = atEnd ? tree->WorkRect.Max.x - 8.0f : tree->WorkRect.Min.x + 90.0f;
    return glm::vec2(x, tree->WorkRect.Min.y + pitch * static_cast<float>(number) + (pitch - gap) * 0.5f);
  };
  const auto move = [&steps, row](int number, bool atEnd) {
    steps.step(4, [=] { mouseEvent(row(number, atEnd), SDL_EVENT_MOUSE_MOTION); });
  };
  const auto button = [&steps, row](int number, bool atEnd, Uint32 type) {
    steps.step(3, [=] { mouseEvent(row(number, atEnd), type); });
  };
  move(6, false);
  button(6, false, SDL_EVENT_MOUSE_BUTTON_DOWN);
  move(5, false);
  move(3, false);
  button(3, false, SDL_EVENT_MOUSE_BUTTON_UP);
  steps.step(3, [game, document] {
    const int main = withId(document(), "main");
    CHECK_EQ(document().rml()[main].parent, withId(document(), "row"));
    CHECK_EQ(document().selected(), main);
    editorOf(*game).undoOrRedo(*game, false);
    CHECK_EQ(document().rml()[withId(document(), "main")].parent, document().body());
  });
  move(1, true);
  button(1, true, SDL_EVENT_MOUSE_BUTTON_DOWN);
  button(1, true, SDL_EVENT_MOUSE_BUTTON_UP);
  steps.step(3, [document] {
    CHECK(document().hidden(withId(document(), "box")));
    CHECK(!document().dirty());
  });
}

// No two fields of the element's panel are the same one to ImGui, which would mix up their clicks. It only tells for
// two that are visible, so one section is open at a time, which leaves the titles of the others in view.
TEST_CASE(ui_editor_fields_are_told_apart_input) {
  Engine *game = &engine;
  const std::string asset = page("ui_editor_fields");
  // An attribute called like a property that has no field
  write(asset, replaced(kPage, "<button id=\"one\">", "<button id=\"one\" clip=\"auto\" style=\"clip: auto;\">"));
  openPage(engine, steps, asset);
  static const char *const kPanel = "##uiSide";
  static const std::vector<std::string> kSections = {"Attributes and events", "Place", "Size", "Flex", "Text", "Look",
                                                     "Focus and mouse"};
  steps.step(3, [game] {
    UiDocument &document = editorOf(*game).uiWindow().document();
    document.select(withId(document, "one"));
  });
  auto fields = std::make_shared<std::set<ImGuiID>>();
  for (const std::string &open : kSections) {
    steps.step(3, [open] {
      if (ImGuiWindow *side = testing::widgets::window(kPanel))
        for (const std::string &section : kSections)
          side->StateStorage.SetInt(testing::widgets::id(kPanel, {section}), section == open);
    });
    for (int row = 0; row < 60; ++row) {
      steps.step(1, [row] { // two frames a row: a slow machine gives a test 1200 in all
        if (const ImGuiWindow *side = testing::widgets::window(kPanel))
          mouseEvent({side->InnerRect.Min.x + 40.0f,
                      glm::mix(side->InnerRect.Min.y + 2.0f, side->InnerRect.Max.y - 2.0f, row / 59.0f)},
                     SDL_EVENT_MOUSE_MOTION);
      });
      steps.step(1, [fields] {
        const ImGuiContext &gui = *ImGui::GetCurrentContext();
        if (gui.HoveredIdPreviousFrame)
          fields->insert(gui.HoveredIdPreviousFrame);
        CHECK_EQ(gui.DebugDrawIdConflicts, ImGuiID(0)); // the id under the mouse, when two items had it
      });
    }
  }
  steps.step(1, [fields] { CHECK(fields->size() > 45); }); // it did go over them
}

// Another document over edits not saved: it asks, in Play too, and quitting saves them
TEST_CASE(ui_editor_does_not_lose_edits) {
  Engine *game = &engine;
  const std::string asset = page("ui_editor_keep"), other = page("ui_editor_keep_other");
  openPage(engine, steps, asset);
  const auto document = [game]() -> UiDocument & { return editorOf(*game).uiWindow().document(); };
  steps.step(1, [game, document, other] {
    game->editing().play();
    CHECK(document().setContent(withId(document(), "word"), "Mine"));
    editorOf(*game).openUi(other);
  });
  steps.step(5, [game, document, asset] {
    CHECK_EQ(document().asset(), asset);
    CHECK(document().dirty());
    game->editing().stop();
  });
  steps.step(3, [game, asset] {
    CHECK(editorOf(*game).saveChanges(*game));
    CHECK_EQ(read(asset), replaced(kPage, "Word", "Mine"));
    CHECK(editorOf(*game).unsavedChanges(*game).empty());
  });
}

// A new file, and its widgets: the Add menu's button into it, and a property of the selected element
TEST_CASE(ui_editor_makes_a_new_document) {
  Engine *game = &engine;
  const std::string folder = testing::tempDir("ui_editor_new");
  const std::string asset = UiWindow::createFile(folder);
  CHECK_EQ(asset, folder + "/New UI.rml");
  CHECK_EQ(UiWindow::createFile(folder), folder + "/New UI 2.rml");
  openPage(engine, steps, asset);
  const auto document = [game]() -> UiDocument & { return editorOf(*game).uiWindow().document(); };
  steps.step(1, [game] {
    CHECK(game->getSystemManager().getSystem<GameUISystem>().preview()->problems().empty());
    testing::widgets::press("##uiTree", {"Add"});
  });
  steps.step(3, [] { testing::widgets::press("##Popup_", {"Button"}); });
  steps.step(3, [document] { CHECK_EQ(document().rml()[document().selected()].tag, std::string("button")); });
  steps.step(3, [game, document] {
    UiPreview *preview = game->getSystemManager().getSystem<GameUISystem>().preview();
    Rml::Element *button = preview->element(document().selected());
    CHECK(button != nullptr);
    glm::vec2 low, high;
    CHECK(button && UiPreview::box(*button, low, high) && high.x - low.x > 60.0f && high.y - low.y > 30.0f);
    editorOf(*game).undoOrRedo(*game, false);
    CHECK(!document().dirty());
  });
}

// The page of the running game, saved: its elements are new ones with all the game did to them, and it is still the
// document it was
TEST_CASE(ui_documents_are_read_again_when_saved) {
  Engine *game = &engine;
  const std::string asset = page("ui_reload");
  auto clicks = std::make_shared<int>(0);
  auto *system = &engine.getSystemManager().getSystem<GameUISystem>();
  CHECK(engine.ui().load(asset));
  Rml::ElementDocument *document = element(engine, "box")->GetOwnerDocument();
  engine.ui().text("word", "Said");
  engine.ui().setClass("one", "lit", true);
  engine.ui().style("two", "opacity", "0.5");
  engine.ui().show("other", false);
  engine.ui().attribute("one", "title", "T");
  CHECK(engine.ui().onClick("one", [clicks] { ++*clicks; }));

  // The style alone: the elements stay
  Rml::Element *box = element(engine, "box");
  steps.step(2, [asset] { write(sheetOf(asset), replaced(kSheet, "left: 100dp", "left: 10dp")); });
  const auto left = [game](const char *id) {
    return element(*game, id)->GetAbsoluteLeft() / game->uiContext()->GetDensityIndependentPixelRatio();
  };
  waitForLook(steps);
  steps.until([left] { return std::abs(left("box") - 10.0f) < 0.5f; }, "the new style", 200,
              [game, box, asset] {
                CHECK(element(*game, "box") == box);
                CHECK_EQ(element(*game, "word")->GetInnerRML(), std::string("Said"));
                write(asset, replaced(replaced(kPage, "<button id=\"one\">One</button>",
                                               "<p id=\"new\"/><button id=\"one\">1</button>"),
                                      "<body>", "<body class=\"night\">"));
              });
  waitForLook(steps);
  steps.until([game] { return element(*game, "new") != nullptr; }, "the new element", 200,
              [game, document, clicks] {
                CHECK(element(*game, "box")->GetOwnerDocument() == document);
                CHECK(document->IsClassSet("night"));
                CHECK_EQ(element(*game, "word")->GetInnerRML(), std::string("Said"));
                CHECK_EQ(element(*game, "one")->GetInnerRML(), std::string("1"));
                CHECK(element(*game, "one")->IsClassSet("lit"));
                CHECK_EQ(element(*game, "one")->GetAttribute<Rml::String>("title", ""), std::string("T"));
                CHECK_NEAR(element(*game, "two")->GetProperty("opacity")->Get<float>(), 0.5f, 1e-4f);
                CHECK(!element(*game, "other")->IsVisible());
                game->ui().click("#one");
                CHECK_EQ(*clicks, 1);
              });
  // Saved in the middle of being written: as it was
  steps.step(1, [asset] { write(asset, "<rml><body><div>"); });
  waitForLook(steps);
  steps.step(5, [game, asset] {
    CHECK(element(*game, "new") != nullptr);
    write(asset, kPage);
  });
  waitForLook(steps);
  steps.until([game] { return element(*game, "new") == nullptr; }, "the page again", 200,
              [game, asset, system] {
                CHECK_EQ(element(*game, "word")->GetInnerRML(), std::string("Said"));
                CHECK(game->ui().unload(asset)); // and no longer looked at
                write(asset, replaced(kPage, "Word", "Gone"));
                (void)system;
              });
  waitForLook(steps);
  steps.step(5, [game] { CHECK(element(*game, "box") == nullptr); });
}

// For a player, the files are read once
TEST_CASE(ui_documents_are_not_looked_at_for_players) {
  Engine *game = &engine;
  const std::string asset = page("ui_no_reload");
  Engine::setDeveloperTools(false);
  CHECK(engine.ui().load(asset));
  steps.step(2, [asset] { write(asset, replaced(kPage, "Word", "Other")); });
  waitForLook(steps);
  steps.step(5, [game] {
    Engine::setDeveloperTools(true);
    CHECK_EQ(element(*game, "word")->GetInnerRML(), std::string("Word"));
  });
}

// One sheet of two documents, and a document made with a template, whose frame a new body would take away
TEST_CASE(ui_documents_share_sheets_and_keep_their_template) {
  Engine *game = &engine;
  const std::string asset = page("ui_shared"), folder = asset.substr(0, asset.rfind('/'));
  const std::string second = "<rml><head><link type=\"text/rcss\" href=\"page.rcss\"/>"
                             "<link type=\"text/template\" href=\"frame.rml\"/></head>"
                             "<body template=\"frame\"><p id=\"inside\" class=\"block\">In</p></body></rml>";
  write(folder + "/frame.rml", "<template name=\"frame\" content=\"content\"><head></head><body>"
                               "<div id=\"frame\"/><div id=\"content\"/></body></template>");
  write(folder + "/second.rml", second);
  CHECK(engine.ui().load(asset));
  CHECK(engine.ui().load(folder + "/second.rml"));
  CHECK(element(engine, "frame") != nullptr);
  const auto left = [game](const char *id) {
    return element(*game, id)->GetAbsoluteLeft() / game->uiContext()->GetDensityIndependentPixelRatio();
  };
  steps.step(2, [asset] { write(sheetOf(asset), replaced(kSheet, "left: 100dp", "left: 10dp")); });
  waitForLook(steps);
  steps.until([left] { return std::abs(left("box") - 10.0f) < 0.5f && std::abs(left("inside") - 10.0f) < 0.5f; },
              "the new style in both", 200,
              [folder, second] { write(folder + "/second.rml", replaced(second, ">In<", ">New<")); });
  waitForLook(steps);
  steps.step(5, [game] {
    CHECK(element(*game, "frame") != nullptr);
    CHECK_EQ(element(*game, "inside")->GetInnerRML(), std::string("In"));
  });
}

// An open menu stays open, on the screen it was, and its new elements are of its data model
TEST_CASE(ui_menus_are_read_again_when_saved) {
  Engine *game = &engine;
  const std::string folder = testing::tempDir("ui_reload_menu");
  const std::string asset = folder + "/menu.rml";
  const auto text = [](const std::string &extra) {
    return "<rml><head><style>body { font-family: Inter; } div, button { display: block; }</style></head><body data-model=\"menu\">"
           "<div data-if=\"screen == 'main'\"><button id=\"go\" data-event-click=\"show('more')\">Go</button></div>"
           "<div data-if=\"screen == 'more'\"><p id=\"more\">{{ screen }}</p>" +
           extra + "</div></body></rml>";
  };
  write(asset, text(""));
  Menu *menu = &engine.ui().menu(asset);
  steps.step(2, [game] { game->ui().click("#go"); });
  steps.step(2, [game, asset, text] {
    CHECK(game->ui().isVisible("#more"));
    write(asset, text("<button id=\"home\" data-event-click=\"show('main')\">{{ labels.msaa }}</button>"));
  });
  waitForLook(steps);
  steps.until([game] { return element(*game, "home") != nullptr; }, "the new button", 200);
  steps.step(2, [game, menu] {
    CHECK(menu->isOpen());
    CHECK(game->ui().isVisible("#more") && !game->ui().isVisible("#go"));
    CHECK_EQ(element(*game, "more")->GetInnerRML(), std::string("more"));
    CHECK(!element(*game, "home")->GetInnerRML().empty());
    game->ui().click("#home");
  });
  steps.step(2, [game] { CHECK(game->ui().isVisible("#go")); });
}

// What a button does, read from its data-event-click and written back
TEST_CASE(ui_editor_reads_what_a_button_does) {
  using Kind = UiAction::Kind;
  const auto is = [](const char *text, Kind kind, const std::string &target = "", int step = 0) {
    const UiAction action = UiAction::read(text);
    CHECK(action.kind == kind);
    CHECK_EQ(action.target, target);
    CHECK_EQ(action.step, step);
    if (kind == Kind::None || kind == Kind::Typed)
      return;
    const UiAction again = UiAction::read(action.written());
    CHECK(again.kind == kind && again.target == target && again.step == step);
  };
  is("", Kind::None);
  is("  ", Kind::None);
  is("resume()", Kind::Close);
  is(" close( ) ; ", Kind::Close);
  is("back()", Kind::Back);
  is("quit()", Kind::Quit);
  is("resetControls()", Kind::ResetControls);
  is("open('ui/options.rml')", Kind::OpenMenu, "ui/options.rml");
  is("show( 'a (b), c' )", Kind::ShowScreen, "a (b), c");
  is("toggle('fxaa')", Kind::ChangeOption, "fxaa");
  is("step('msaa', 1)", Kind::ChangeOption, "msaa", 1);
  is("step('msaa',-1)", Kind::ChangeOption, "msaa", -1);
  is("action('')", Kind::Script);
  // Not one of those: they stay as they are
  for (const char *text : {"rebind(control.id)", "action(name)", "action('a'); close()", "action('a' + 'b')",
                           "step('msaa', 2)", "set('msaa', 4)", "open(3)", "quit", "quit(", ")", "(", "show('a',)",
                           "show('a", "show('a\\'b')", "close() + back()", "a = 1", "action('a')('b')"})
    is(text, Kind::Typed);
  CHECK_EQ((UiAction{Kind::Script, "it's", 0}.written()), std::string("action('its')"));

  CHECK(uiModelOf("ui/shop.rml", "") == UiPageModel::None);
  CHECK(uiModelOf("ui/shop.rml", "shop") == UiPageModel::Menu);
  CHECK(uiModelOf("ui/shop.rml", "pause_menu") == UiPageModel::Menu);
  CHECK(uiModelOf("ui/shop.rml", "score") == UiPageModel::Own);
  CHECK_EQ(uiMenuModel("ui/shop.rml"), std::string("shop"));
  CHECK_EQ(uiMenuModel("ui/pauseMenu.rml"), std::string("pause_menu"));
  CHECK(uiActionScript("ui/shop.rml", "shop", "buy").find("menu == \"shop\" and name == \"buy\"") != std::string::npos);
  CHECK(uiActionScript("ui/a.rml", "pause_menu", "buy").find("menu == \"pause\"") != std::string::npos);
}

// What the window writes for a checkbox and a button is what a menu of the game understands
TEST_CASE(ui_editor_options_work_in_a_menu) {
  Engine *game = &engine;
  const std::string folder = testing::tempDir("ui_editor_menu"), asset = folder + "/shop.rml";
  UiAction flip{UiAction::Kind::ChangeOption, "fxaa", 0}, buy{UiAction::Kind::Script, "buy", 0};
  write(asset, "<rml><head><style>body, button { display: block; }</style></head><body data-model=\"" +
                   uiMenuName(asset) + "\"><input id=\"check\" type=\"checkbox\" data-checked=\"settings.fxaa\"/>" +
                   "<button id=\"flip\" data-event-click=\"" + flip.written() + "\">Flip</button>" +
                   "<button id=\"buy\" data-event-click=\"" + buy.written() + "\">Buy</button></body></rml>");
  auto heard = std::make_shared<std::string>();
  auto before = std::make_shared<bool>();
  const auto fxaa = [game] { return std::get<bool>(game->settings().get("fxaa")); };
  steps.step(3, [game, asset, heard, before, fxaa] {
    game->ui().onMenuAction([heard](const std::string &menu, const std::string &name) { *heard = menu + ":" + name; });
    game->ui().menu(asset);
    *before = fxaa();
  });
  const auto click = [&steps, game, asset](const char *id) {
    steps.step(3, [game, id, asset] {
      Rml::Context *context = game->uiContext();
      for (int i = 0; context && i < context->GetNumDocuments(); ++i)
        if (Rml::Element *found = context->GetDocument(i)->GetElementById(id))
          found->Click();
    });
  };
  click("check");
  steps.step(1, [before, fxaa] { CHECK_EQ(fxaa(), !*before); });
  click("flip");
  steps.step(1, [before, fxaa] { CHECK_EQ(fxaa(), *before); });
  click("buy");
  steps.step(1, [heard] { CHECK_EQ(*heard, std::string("shop:buy")); });
}

// A page that is not a menu says so and becomes one; two clicks on a text type in it
TEST_CASE(ui_editor_makes_a_menu_and_types_a_text_input) {
  Engine *game = &engine;
  const std::string asset = page("ui_editor_behavior");
  write(asset, replaced(kPage, "<button id=\"one\">", "<button id=\"one\" data-event-click=\"quit()\">"));
  openPage(engine, steps, asset);
  const auto document = [game]() -> UiDocument & { return editorOf(*game).uiWindow().document(); };
  steps.step(3, [document] { document().select(withId(document(), "one")); });
  steps.step(3, [] { testing::widgets::press("##uiSide", {std::string("Make it a menu")}); });
  steps.step(1, [document] {
    CHECK_EQ(document().rml()[document().body()].attribute("data-model"), std::string("page"));
    CHECK_EQ(document().selected(), withId(document(), "one"));
  });
  const auto at = [game] { return editorOf(*game).uiWindow().onScreen({112.0f, 61.0f}); }; // the word, in the box
  steps.step(4, [at] { mouseEvent(at(), SDL_EVENT_MOUSE_MOTION); });
  for (int press = 0; press < 2; ++press) {
    steps.step(1, [at] { mouseEvent(at(), SDL_EVENT_MOUSE_BUTTON_DOWN); });
    steps.step(1, [at] { mouseEvent(at(), SDL_EVENT_MOUSE_BUTTON_UP); });
  }
  steps.step(4, [] {});
  steps.step(1, [document] {
    const int selected = document().selected();
    CHECK(document().rml().isText(selected));
    CHECK(ImGui::GetIO().WantTextInput);
  });
}

// The lists: an option for a slider, with its range, and what a button does
TEST_CASE(ui_editor_chooses_from_lists) {
  using testing::widgets::Path;
  Engine *game = &engine;
  const std::string asset = page("ui_editor_lists");
  write(asset, replaced(kPage, "<button id=\"one\">",
                        "<input id=\"slider\" type=\"range\" min=\"0\" max=\"5\" value=\"3\"/><button id=\"one\">"));
  openPage(engine, steps, asset);
  const auto document = [game]() -> UiDocument & { return editorOf(*game).uiWindow().document(); };
  const auto choose = [&steps, game, document](const char *id, const char *in, const char *list, const char *item) {
    steps.step(3, [document, id] { document().select(withId(document(), id)); });
    steps.step(3, [in, list] {
      testing::widgets::press("##uiSide", *in ? Path{std::string(in), std::string(list)} : Path{std::string(list)});
    });
    steps.step(3, [game, item] {
      for (const std::string &name : game->settings().names()) // an option is under its name
        if (game->settings().title(name) == item)
          return testing::widgets::press("##Combo_00", {name, std::string(item)});
      testing::widgets::press("##Combo_00", {std::string(item)});
    });
  };
  choose("slider", "option", "Option", "Render scale");
  steps.step(1, [document] { CHECK(document().setAttribute(withId(document(), "slider"), "min", "0.75")); });
  choose("slider", "option", "Option", "Render scale"); // again: what was set by hand stays
  steps.step(1, [document] {
    const int slider = withId(document(), "slider");
    CHECK_EQ(document().rml()[slider].attribute("min"), std::string("0.75"));
    CHECK(document().removeAttribute(slider, "data-value"));
  });
  choose("slider", "option", "Option", "Render scale");
  steps.step(1, [game, document] {
    const uiSource::Element &slider = document().rml()[withId(document(), "slider")];
    const PlayerSettings::Range range = game->settings().range("renderScale");
    CHECK_EQ(slider.attribute("data-value"), std::string("settings.renderScale"));
    CHECK_EQ(std::stod(slider.attribute("min")), range.min);
    CHECK_EQ(std::stod(slider.attribute("max")), range.max);
    CHECK_EQ(std::stod(slider.attribute("step")), range.step);
    CHECK(!slider.find("value"));
  });
  const auto clicks = [document] { return document().rml()[withId(document(), "one")].attribute("data-event-click"); };
  choose("one", "click", "When clicked", "Quit the game");
  steps.step(1, [clicks] { CHECK_EQ(clicks(), std::string("quit()")); });
  choose("one", "click", "When clicked", "Show another screen");
  choose("one", "click", "Screen##shown", "other");
  steps.step(1, [clicks] { CHECK_EQ(clicks(), std::string("show('other')")); });
  choose("one", "click", "When clicked", "Change an option");
  steps.step(1, [game] {
    PlayerOption option;
    option.defaultValue = true;
    CHECK(game->settings().add("subtitles", option));
  });
  choose("one", "click", "Option", "Subtitles"); // one of the game's
  steps.step(1, [clicks] { CHECK_EQ(clicks(), std::string("toggle('subtitles')")); });
  steps.step(3, [] {
    testing::widgets::press("##uiSide", {std::string("click"), std::string("Show its value on the button")});
  });
  steps.step(1, [document] {
    CHECK_EQ(document().rml().content(withId(document(), "one")), std::string("One {{ labels.subtitles }}"));
  });
  choose("one", "click", "When clicked", "Show another screen");
  choose("one", "click", "Screen##shown", "other");
  choose("one", "click", "When clicked", "Something else..."); // to go on by hand from there
  steps.step(1, [clicks] { CHECK_EQ(clicks(), std::string("show('other')")); });
  choose("one", "click", "When clicked", "Nothing");
  steps.step(1, [clicks] { CHECK_EQ(clicks(), std::string()); });
  choose("one", "", "Classes", "block");
  steps.step(1, [document] {
    CHECK_EQ(document().rml()[withId(document(), "one")].attribute("class"), std::string("block"));
  });
  // The screens: of an element of its own, and not of one inside another that is on a screen
  choose("main", "", "On screen", "other");
  steps.step(1, [document] {
    CHECK_EQ(document().rml()[withId(document(), "main")].attribute("data-if"), std::string("screen == 'other'"));
  });
  choose("main", "", "On screen", "every one");
  steps.step(1, [document] {
    const int main = withId(document(), "main"), other = withId(document(), "other");
    CHECK(!document().rml()[main].find("data-if"));
    CHECK(document().move(main, other, 0));
  });
  steps.step(3, [document] { document().select(withId(document(), "main")); });
  steps.step(3, [] { testing::widgets::press("##uiSide", {std::string("On screen")}); });
  steps.step(1, [document] {
    CHECK(!ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel));
    CHECK(!document().rml()[withId(document(), "main")].find("data-if"));
  });
}

// What a person wrote by hand is shown and left as it is
TEST_CASE(ui_editor_leaves_what_is_written_by_hand) {
  Engine *game = &engine;
  const std::string asset = page("ui_editor_by_hand");
  const std::string text = replaced(
      replaced(kPage, "<button id=\"one\">",
               "<input id=\"both\" type=\"checkbox\" data-checked=\"hero.alive\" data-event-click=\"toggle('fxaa')\"/>"
               "<button id=\"one\" data-event-click=\"a = 1; shoot( hero.id )\" data-if=\"hero.alive && x > 2\">"),
      "<body>", "<body data-model=\"score\">");
  write(asset, text);
  openPage(engine, steps, asset);
  const auto document = [game]() -> UiDocument & { return editorOf(*game).uiWindow().document(); };
  for (const char *id : {"one", "both", "row", "word"})
    steps.step(4, [document, id] { document().select(withId(document(), id)); });
  steps.step(1, [document, asset, text] {
    CHECK_EQ(document().texts().at(asset), text);
    CHECK(!document().dirty());
  });
}
