// The game API for cutscenes: see gameCutscene.h.

#include "engine/gameCutscene.h"

#include "components/animationStateMachine.h"
#include "components/animator.h"
#include "components/model.h"
#include "components/transform.h"
#include "engine/cutsceneView.h"
#include "engine/engine.h"
#include "foundation/config.h"
#include "foundation/logger.h"
#include "rendering/resources/mesh.h"
#include "scripting/scriptSystem.h"
#include "systems/app/cameraSystem.h"
#include "systems/app/inputSystem.h"
#include "systems/render/renderSystem.h"
#include "systems/render/resourceSystem.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>
#include <utility>

namespace {
// The press that started the cutscene (opening the door) does not skip it too, nor the one after it of a player who was
// pressing away
constexpr float kNoSkipSeconds = 0.5f;
} // namespace

bool GameCutscene::play(std::string_view path, const CutsceneOptions &options) {
  const std::string name(path);
  std::ifstream file(EngineConfig::resolveAsset(path));
  if (!file) {
    LOG_E("[Cutscene] %s: file not found", name.c_str());
    return false;
  }
  const nlohmann::json data = nlohmann::json::parse(file, nullptr, false);
  if (data.is_discarded()) {
    LOG_E("[Cutscene] %s: it is not valid JSON", name.c_str());
    return false;
  }
  std::string error;
  const std::optional<Cutscene> scene = Cutscene::parse(data, error);
  if (!scene) {
    LOG_E("[Cutscene] %s: %s", name.c_str(), error.c_str());
    return false;
  }
  return play(*scene, options);
}

bool GameCutscene::play(const Cutscene &scene, const CutsceneOptions &options) {
  if (m_replacing) {
    LOG_W("[Cutscene] play: another one was asked for already, and is about to play");
    return false;
  }
  const auto run = std::make_shared<Run>();
  run->scene = scene;
  run->options = options;
  if (std::string error; !run->scene.prepare(error)) {
    LOG_E("[Cutscene] play: it %s", error.c_str());
    return false;
  }
  if (!scene.shots.empty() && m_engine.isToggled(Toggle::FreeCamera))
    LOG_I("[Cutscene] the free camera (Settings) is on: its shots are not shown");
  const auto &actions = m_engine.getSystemManager().getSystem<InputSystem>().controls().actions();
  if (scene.skippable && !scene.skipAction.empty() && actions.find(scene.skipAction) == actions.end())
    LOG_W("[Cutscene] there is no input action \"%s\" to skip it with", scene.skipAction.c_str());
  if (m_run) {
    struct Replacing {
      bool &on;
      explicit Replacing(bool &flag) : on(flag) { on = true; }
      ~Replacing() { on = false; }
    } replacing(m_replacing);
    skip(); // (one that is ending already goes on to its end after this)
  }
  m_backSeconds = 0.0f;
  m_run = run;
  return true;
}

void GameCutscene::skip() {
  if (m_run && !m_run->ending)
    conclude(std::shared_ptr<Run>(m_run));
}

void GameCutscene::stop() {
  m_backSeconds = 0.0f;
  m_last.reset(); // the next one may be in another scene
  m_engine.getSystemManager().getSystem<CameraSystem>().setShownView(std::nullopt);
  if (!m_run)
    return;
  const std::shared_ptr<Run> run = std::exchange(m_run, nullptr);
  run->ending = run->stopped = true;
  for (const Move &move : run->moves)
    m_engine.tween().cancel(move.tween);
  for (const uint32_t sound : run->sounds)
    m_engine.sound().stop(sound);
  clearEffects(*run, 0.0f);
}

float GameCutscene::time() const { return m_run ? std::min(m_run->time, m_run->scene.length) : 0.0f; }
float GameCutscene::length() const { return m_run ? m_run->scene.length : 0.0f; }

void GameCutscene::tick(float seconds, float realSeconds) {
  if (!m_run || m_run->ending || m_engine.time().isPaused())
    return;
  const std::shared_ptr<Run> run = m_run;
  if (run->scene.skippable && run->realTime >= kNoSkipSeconds && wantsSkip(*run)) {
    skip();
    return;
  }
  run->realTime += std::max(realSeconds, 0.0f);
  run->time += std::max(seconds, 0.0f);
  while (run->nextEvent < run->scene.events.size() && run->scene.events[run->nextEvent].at <= run->time) {
    const Cutscene::Event &event = run->scene.events[run->nextEvent++];
    if (event.type == Cutscene::Event::Type::Call)
      arrive(*run, event.at); // it looks where things are
    happen(*run, event, false);
    if (m_run != run || run->ending) // it stopped, skipped or replaced itself
      return;
  }
  if (run->time >= run->scene.length) {
    arrive(*run, run->scene.length);
    finish(run, false);
  }
}

bool GameCutscene::wantsSkip(const Run &run) const {
  const auto &input = m_engine.getSystemManager().getSystem<InputSystem>();
  if (!run.scene.skipAction.empty())
    return input.wasHeldActionPressed(run.scene.skipAction);
  return input.wasRawKeyPressed(SDL_SCANCODE_RETURN) || input.wasRawKeyPressed(SDL_SCANCODE_SPACE) ||
         input.wasHeldGamepadButtonPressed(SDL_GAMEPAD_BUTTON_SOUTH);
}

// Events
// ---------------------------------------------------------------------------------------------------------------

GameEntity GameCutscene::named(Run &run, const std::string &name) {
  const GameEntity entity = m_engine.find(name);
  if (!entity.valid() && run.missing.insert(name).second)
    LOG_W("[Cutscene] there is no entity named \"%s\"", name.c_str());
  return entity;
}

void GameCutscene::happen(Run &run, const Cutscene::Event &event, bool skipped) {
  using Type = Cutscene::Event::Type;
  GameEntity entity;
  if (!event.entity.empty()) {
    entity = named(run, event.entity);
    if (!entity.valid())
      return;
  }
  switch (event.type) {
  case Type::Animation: {
    const GameEntity animated = animatedEntity(m_engine, entity);
    if (!animated.valid()) {
      LOG_W("[Cutscene] \"%s\" has no animated model to play \"%s\"", event.entity.c_str(), event.name.c_str());
      return;
    }
    GameEntity player = animated;
    player.play(event.name, skipped ? 0.0f : event.seconds, event.loop);
    if (event.loop)
      run.clips.erase(player.id());
    else
      run.clips[player.id()] = event.name;
    break;
  }
  case Type::Trigger: {
    GameEntity machine = firstWith(entity, [this](Entity one) { return m_engine.has<AnimationStateMachine>(one); });
    if (machine.valid())
      machine.trigger(event.name);
    else
      LOG_W("[Cutscene] \"%s\" has no state machine to trigger \"%s\"", event.entity.c_str(), event.name.c_str());
    break;
  }
  case Type::Sound: {
    GameSound &sounds = m_engine.sound();
    uint32_t sound = 0;
    if (event.voice)
      sound = entity.valid() ? sounds.playVoiceAt(event.name, entity.position(), event.strength)
                             : sounds.playVoice(event.name, event.strength);
    else
      sound = entity.valid() ? sounds.playAt(event.name, entity.position(), event.strength)
                             : sounds.play(event.name, event.strength);
    if (sound != 0)
      run.sounds.push_back(sound);
    break;
  }
  case Type::Move:
    beginMove(run, entity, event);
    break;
  case Type::Effect: {
    const std::string name = "cutscene:" + event.name; // the game's own of that name is another
    run.effects.insert(name);
    m_engine.graphics().setScreenEffect(name, event.effect, event.seconds);
    break;
  }
  case Type::Shake:
    m_engine.camera().shake(event.strength, event.seconds);
    break;
  case Type::Call:
    call(run, event, skipped);
    break;
  }
}

void GameCutscene::call(Run &run, const Cutscene::Event &event, bool skipped) {
  if (event.entity.empty()) {
    if (run.options.onEvent)
      run.options.onEvent(event.name, event.with, skipped);
    else if (run.missing.insert("call " + event.name).second)
      LOG_W("[Cutscene] the call \"%s\" names no entity, and play was given no onEvent", event.name.c_str());
    return;
  }
  const GameEntity entity = named(run, event.entity);
  if (!m_engine.scripts().callFunction(entity.id(), event.name, event.with, skipped))
    LOG_W("[Cutscene] the script of \"%s\" has no function \"%s\"", event.entity.c_str(), event.name.c_str());
}

void GameCutscene::beginMove(Run &run, GameEntity entity, const Cutscene::Event &event) {
  const std::pair<TweenProperty, const std::optional<glm::vec3> &> parts[] = {{TweenProperty::Position, event.position},
                                                                              {TweenProperty::Rotation, event.rotation},
                                                                              {TweenProperty::Scale, event.scale}};
  for (const auto &[property, target] : parts) {
    if (!target)
      continue;
    // It takes over from the one that was moving the same thing (as the tween does)
    run.moves.erase(std::remove_if(run.moves.begin(), run.moves.end(),
                                   [&, wanted = property](const Move &move) {
                                     return move.entity == entity && move.property == wanted;
                                   }),
                    run.moves.end());
    const auto done = std::make_shared<bool>(false);
    const int tween =
        m_engine.tween().to(entity, property, *target, event.seconds, event.ease, [done] { *done = true; });
    run.moves.push_back({entity, property, *target, tween, done, event.at + event.seconds});
  }
}

void GameCutscene::arrive(Run &run, float until) {
  std::vector<Move> moves;
  moves.swap(run.moves);
  for (Move &move : moves) {
    if (*move.done)
      continue;
    if (move.ends > until) {
      run.moves.push_back(move);
      continue;
    }
    m_engine.tween().cancel(move.tween);
    if (!move.entity.valid())
      continue;
    if (move.property == TweenProperty::Position)
      move.entity.setPosition(move.target);
    else if (move.property == TweenProperty::Rotation)
      move.entity.setRotation(move.target);
    else
      move.entity.setScale(move.target);
  }
}

void GameCutscene::toClipEnd(Entity entity, const std::string &clip) {
  Animator *animator = m_engine.tryGet<Animator>(entity);
  const Model *model = m_engine.tryGet<Model>(entity);
  if (!animator || !model || animator->clip != clip || !animator->playing || animator->loop)
    return; // something else plays by now
  const MeshAnimation *animation =
      m_engine.getSystemManager().getSystem<ResourceSystem>().getMesh(model->meshHandle).getAnimation();
  const int found = animation ? animation->findClip(clip) : -1;
  if (found >= 0)
    animator->time = animation->clips[static_cast<size_t>(found)].duration;
}

// Ending
// ---------------------------------------------------------------------------------------------------------------

void GameCutscene::conclude(const std::shared_ptr<Run> &run) {
  using Type = Cutscene::Event::Type;
  run->ending = true;
  for (const uint32_t sound : run->sounds)
    m_engine.sound().stop(sound);
  constexpr float kAll = std::numeric_limits<float>::infinity();
  arrive(*run, kAll);
  // Of the clips to come only each entity's last is seen
  std::map<std::string, size_t> lastClip;
  const std::vector<Cutscene::Event> &events = run->scene.events;
  for (size_t i = run->nextEvent; i < events.size(); ++i)
    if (events[i].type == Type::Animation && events[i].whenSkipped)
      lastClip[events[i].entity] = i;
  while (run->nextEvent < events.size()) {
    const size_t i = run->nextEvent++;
    const Cutscene::Event &event = events[i];
    if (!event.whenSkipped || event.type == Type::Sound || event.type == Type::Shake || event.type == Type::Effect ||
        (event.type == Type::Animation && lastClip[event.entity] != i))
      continue;
    happen(*run, event, true);
    if (run->stopped) // by what was called
      return;
    arrive(*run, kAll);
  }
  for (const auto &[entity, clip] : run->clips)
    toClipEnd(entity, clip);
  finish(run, true);
}

void GameCutscene::finish(const std::shared_ptr<Run> &run, bool skipped) {
  run->ending = true;
  const float back = skipped ? 0.0f : run->scene.blendOut;
  clearEffects(*run, back);
  if (m_run == run) { // no call of its played another
    m_run = nullptr;
    m_backSeconds = m_showing && m_last ? back : 0.0f;
    m_backTime = 0.0f;
    m_backFrom = m_last.value_or(Camera());
  }
  if (run->options.onEnd)
    run->options.onEnd(skipped);
}

void GameCutscene::clearEffects(Run &run, float seconds) {
  for (const std::string &name : std::exchange(run.effects, {}))
    m_engine.graphics().setScreenEffect(name, ColorGrading(), seconds);
}

// The camera
// -----------------------------------------------------------------------------------------------------------

std::optional<ShotSpace::Anchor> GameCutscene::anchor(Run &run, const std::string &name) {
  if (name.empty())
    return std::nullopt;
  Anchor &one = run.anchors[name];
  if (!m_engine.entity(one.entity).valid())
    one.entity = named(run, name).id();
  if (const std::optional<ShotSpace::Anchor> place = anchorOf(m_engine, m_engine.entity(one.entity)))
    one.place = place;
  return one.place;
}

std::optional<Camera> GameCutscene::shownBy(Run &run, const Camera &game, bool &cut) {
  const std::vector<Cutscene::Shot> &shots = run.scene.shots;
  int on = run.shot;
  while (on + 1 < static_cast<int>(shots.size()) && shots[static_cast<size_t>(on + 1)].at <= run.time)
    ++on;
  if (on < 0)
    return std::nullopt;
  const Cutscene::Shot &shot = shots[static_cast<size_t>(on)];
  const Camera last = m_last.value_or(game);
  if (on != run.shot) {
    run.shot = on;
    run.from = last;
    cut = shot.blend <= 0.0f;
  }
  const float into = run.time - shot.at;
  const ShotSpace space = ShotSpace::of(shot, [&](const std::string &name) { return anchor(run, name); });
  if (!space.holds(shot))
    return last; // nobody to look at: what was seen stays
  Camera view = shotView(shot, into, space, last, game.fov);
  if (into < shot.blend)
    view = blendedView(run.from, view, smoothShare(into / shot.blend));
  return isFiniteView(view) ? view : last; // an entity may be nowhere
}

void GameCutscene::updateView(float seconds) {
  auto &systems = m_engine.getSystemManager();
  auto &cameras = systems.getSystem<CameraSystem>();
  const std::optional<Camera> game = cameras.gameView();
  // The free camera flies around a cutscene as around a game, and the editor that edits sees the scene's camera
  const bool elsewhere =
      m_engine.isToggled(Toggle::FreeCamera) || m_engine.editing().playMode() == EngineEditing::PlayMode::Editing;
  std::optional<Camera> shown;
  bool cut = false;
  const bool wentBack = m_backSeconds > 0.0f && m_backTime >= m_backSeconds;
  if (game && !elsewhere) {
    if (m_run) {
      shown = shownBy(*m_run, *game, cut);
    } else if (m_backTime < m_backSeconds) {
      shown = blendedView(m_backFrom, *game, smoothShare(m_backTime / m_backSeconds));
      m_backTime += std::max(seconds, 0.0f);
    }
    if (shown) { // how far it sees and the shape of the picture are the game's
      shown->aspectRatio = game->aspectRatio;
      shown->viewDistance = game->viewDistance;
      shown->shadowDistance = game->shadowDistance;
    }
  }
  if (wentBack)
    m_backSeconds = 0.0f;
  if (m_showing && !shown && !wentBack)
    cut = true;
  m_last = shown ? shown : game;
  m_showing = shown.has_value();
  cameras.setShownView(std::move(shown));
  if (cut) // the next picture has nothing to do with the last
    systems.getSystem<RenderSystem>().invalidateTemporalHistory();
}
