// Hands that hold on: the other hand of a two-handed weapon (HandGrip) and what a hand is asked to reach for. Each arm
// is bent by a two-bone solver over the animated pose, after the look-at has turned the chest and before a ragdoll or
// the spring bones have their say. What a hand does is decided on the main thread (prepareHands); the arms are posed by
// several threads at once (applyHands).

#include "components/animationStateMachine.h"
#include "components/hidden.h"
#include "components/model.h"
#include "components/parent.h"
#include "components/transform.h"
#include "foundation/logger.h"
#include "rendering/resources/skeletonPose.h"
#include "rendering/resources/skeletonRoles.h"
#include "systems/animation/animationSystem.h"
#include "systems/animation/poseMath.h"
#include "systems/render/resourceSystem.h"
#include "systems/scene/transformSystem.h"

#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>

using namespace PoseMath;

namespace {
// A target farther than the arm is long is reached for with a straight arm; past the first of these, in arm's lengths
// from the shoulder, the hand lets it go little by little, and past the second it is the animation's
constexpr float kReachFades = 1.05f, kReachEnds = 1.5f;
// A point that jumps farther than this between two calls (or a hand that turns by more degrees) is another one to go to
constexpr float kJump = 0.1f, kTurnJump = 15.0f;

bool finite(const glm::vec3 &v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

float smooth(float t) {
  t = glm::clamp(t, 0.0f, 1.0f);
  return t * t * (3.0f - 2.0f * t);
}

float secondsOf(float time) { return std::isfinite(time) ? std::max(time, 0.0f) : 0.0f; }
float weightOf(float weight) { return std::isfinite(weight) ? glm::clamp(weight, 0.0f, 1.0f) : 1.0f; }

glm::quat rotationFrom(const glm::vec3 &degrees) {
  return rotationOf(TransformSystem::calculateModelMatrix(Transform(glm::vec3(0.0f), degrees, glm::vec3(1.0f))));
}

bool descendsFrom(const Skeleton &skeleton, int node, int ancestor) {
  for (; node >= 0; node = skeleton.nodes[node].parent)
    if (node == ancestor)
      return true;
  return false;
}
} // namespace

// ---- The arms of a skeleton ----

void AnimationSystem::findArms(HandsState &state, const MeshAnimation &animation) {
  state.armsFor = &animation;
  const Skeleton &skeleton = animation.skeleton;
  const HumanoidRig humanoid = detectHumanoid(skeleton);
  std::vector<glm::mat4> rest;
  computeGlobals(skeleton, SkeletonPose::rest(skeleton), rest);
  for (int side = 0; side < 2; ++side) {
    Arm &arm = state.hands[side].arm;
    arm = Arm();
    const HumanoidRig::Arm &bones = humanoid.arms[side];
    const int hand = bones.hand >= 0 ? bones.hand : bones.wrist;
    if (bones.upper < 0 || bones.lower < 0 || hand < 0 || !descendsFrom(skeleton, hand, bones.lower) ||
        hand == bones.lower)
      continue;
    // What turns at the wrist: the bone under the forearm that the hand is on, or the hand itself
    int wrist = hand;
    while (skeleton.nodes[wrist].parent != bones.lower)
      wrist = skeleton.nodes[wrist].parent;

    // The palm: where the rig puts what it holds, or amid the fingers' first joints (halfway to a lone tip), or the
    // hand
    glm::vec3 palm(0.0f);
    int slot = -1, fingers = 0;
    for (size_t i = 0; i < skeleton.nodes.size(); ++i) {
      if (skeleton.nodes[i].parent != hand)
        continue;
      if (skeleton.nodes[i].name.find("slot") != std::string::npos)
        slot = static_cast<int>(i);
      palm += glm::vec3(rest[i][3]);
      ++fingers;
    }
    const glm::vec3 joint(rest[hand][3]);
    if (slot >= 0)
      palm = glm::vec3(rest[slot][3]);
    else if (fingers > 0)
      palm = glm::mix(joint, palm / static_cast<float>(fingers), fingers == 1 ? 0.5f : 1.0f);
    else
      palm = joint;

    const glm::vec3 shoulder(rest[bones.upper][3]), elbow(rest[bones.lower][3]);
    arm.upper = bones.upper;
    arm.lower = bones.lower;
    arm.wrist = wrist;
    arm.hand = hand;
    arm.palm = glm::vec3(glm::inverse(rest[hand]) * glm::vec4(palm, 1.0f));
    arm.restTurn = rotationOf(rest[hand]);
    arm.length = glm::length(elbow - shoulder) + glm::length(palm - elbow);
    arm.valid = finite(arm.palm) && std::isfinite(arm.length) && arm.length > 1e-5f;
  }
}

// ---- What each hand holds ----

bool AnimationSystem::placeOnSkeleton(Entity entity, Entity &model, int &node, glm::mat4 &place, bool &hidden) const {
  place = glm::mat4(1.0f);
  hidden = false;
  for (int hops = 0; hops < 64; ++hops) {
    const Parent *parent = m_componentManager.tryGet<Parent>(entity);
    if (!parent)
      return false;
    hidden = hidden || m_componentManager.has<Hidden>(entity);
    place = TransformSystem::calculateModelMatrix(parent->local) * place;
    if (parent->bone.empty()) {
      entity = parent->entity;
      continue;
    }
    const Model *body = m_componentManager.tryGet<Model>(parent->entity);
    if (!body)
      return false;
    model = parent->entity;
    if (parent->cachedNode != -2 && parent->cachedMesh == body->meshHandle && parent->cachedBone == parent->bone) {
      node = parent->cachedNode;
    } else {
      const MeshAnimation *animation = m_resourceSystem.getMesh(body->meshHandle).getAnimation();
      node = animation ? findSkeletonNode(animation->skeleton, parent->bone) : -1;
    }
    return node >= 0;
  }
  return false;
}

void AnimationSystem::findGrips() {
  m_grips.clear();
  m_componentManager.forEachComponent<HandGrip>([&](Entity entity, HandGrip &grip) {
    if (!grip.enabled || !finite(grip.offset) || !finite(grip.rotation))
      return;
    HeldGrip held;
    bool hidden = false;
    if (!placeOnSkeleton(entity, held.model, held.node, held.place, hidden) || hidden)
      return;
    held.entity = entity;
    held.grip = &grip;
    m_grips.push_back(held);
  });
  std::sort(m_grips.begin(), m_grips.end(), [](const HeldGrip &a, const HeldGrip &b) {
    return a.model != b.model ? a.model < b.model : a.entity < b.entity;
  });
}

AnimationSystem::HandsState *AnimationSystem::prepareHands(Entity entity, const MeshAnimation &animation, bool atOnce,
                                                           const AnimationGraph *graph,
                                                           const AnimationStateMachine *machine, int baseState) {
  const auto firstGrip = std::lower_bound(m_grips.begin(), m_grips.end(), entity,
                                          [](const HeldGrip &grip, Entity model) { return grip.model < model; });
  const bool gripped = firstGrip != m_grips.end() && firstGrip->model == entity;
  auto known = m_hands.find(entity);
  if (known == m_hands.end()) {
    if (!gripped)
      return nullptr;
    known = m_hands.try_emplace(entity).first;
  }
  HandsState &state = known->second;
  if (state.armsFor != &animation)
    findArms(state, animation);

  // Whether what the character does now wants its hands free of what it holds
  const auto freed = [&](const HandGrip &grip) {
    if (!m_windows.empty() && !grip.freeWindow.empty() && inWindow(entity, grip.freeWindow))
      return true;
    if (!graph || !graph->freesHands || !machine)
      return false;
    if (baseState >= 0 && !machine->manual && !graph->base.states[baseState].handGrip)
      return true;
    for (size_t i = 0; i < graph->layers.size() && i < machine->layers.size(); ++i) {
      const AnimationStateMachine::LayerState &layer = machine->layers[i];
      const int at = layer.name == graph->layers[i].name ? graph->layers[i].findState(layer.state) : -1;
      if (at >= 0 && layer.presenceTarget > 0.0f && layer.effectiveWeight > 0.0f &&
          !graph->layers[i].states[at].handGrip)
        return true;
    }
    return false;
  };

  for (int side = 0; side < 2; ++side) {
    Hand &hand = state.hands[side];
    if (!hand.arm.valid) {
      if (!state.warned && (hand.asked || gripped)) {
        state.warned = true;
        LOG_W("[Animation] entity %d: no arms found in its skeleton, so its hands reach for nothing", entity);
      }
      continue;
    }
    HandHold hold;
    float time = 0.0f;
    if (hand.asked && hand.target >= 0 && !m_componentManager.has<Transform>(hand.target))
      hand.asked = false; // what it reached for is gone
    if (hand.asked) {
      hold = {HandHold::Kind::Reach, hand.target};
      time = hand.options.time;
      hand.weight = weightOf(hand.options.weight);
      hand.offset = hand.options.offset;
      hand.turned = hand.options.rotation.has_value();
      glm::vec3 rotation = hand.options.rotation.value_or(glm::vec3(0.0f));
      hand.node = -1;
      if (hand.target < 0) {
        hand.place = glm::translate(glm::mat4(1.0f), hand.point);
      } else {
        if (const HandGrip *grip = m_componentManager.tryGet<HandGrip>(hand.target);
            grip && grip->enabled && finite(grip->offset) && finite(grip->rotation)) {
          hand.offset += grip->offset;
          if (!hand.turned && grip->turnHand) {
            hand.turned = true;
            rotation = grip->rotation;
          }
        }
        // Something this character holds is followed in the pose, not where it was in the last frame
        Entity model = -1;
        bool hidden = false;
        if (!placeOnSkeleton(hand.target, model, hand.node, hand.place, hidden) || model != entity ||
            descendsFrom(animation.skeleton, hand.node, hand.arm.upper)) {
          hand.node = -1;
          hand.place = TransformSystem::calculateModelMatrix(m_componentManager.get<Transform>(hand.target));
        }
      }
      if (hand.turned)
        hand.turn = rotationFrom(rotation);
    } else {
      for (auto grip = firstGrip; grip != m_grips.end() && grip->model == entity; ++grip) {
        // The hand that has the weapon cannot come to it
        if (static_cast<int>(grip->grip->hand) != side ||
            descendsFrom(animation.skeleton, grip->node, hand.arm.upper) || freed(*grip->grip))
          continue;
        hold = {HandHold::Kind::Grip, grip->entity};
        time = grip->grip->time;
        hand.weight = weightOf(grip->grip->weight);
        hand.offset = grip->grip->offset;
        hand.turned = grip->grip->turnHand;
        if (hand.turned)
          hand.turn = rotationFrom(grip->grip->rotation);
        hand.node = grip->node;
        hand.place = grip->place;
        break;
      }
    }

    const bool another = hold != hand.hold;
    if (another || hand.jumped) {
      float duration = secondsOf(time);
      if (another && hand.hold.kind == HandHold::Kind::Reach && hold.kind != HandHold::Kind::Reach)
        duration = secondsOf(hand.letGo); // (from one thing to the next it takes what the next one was given)
      else if (another && hold.kind == HandHold::Kind::None)
        duration = hand.duration;
      else if (!another && hand.progress < 1.0f)
        duration = (1.0f - hand.progress) * hand.moveTime; // still on its way: it gets there when it would have
      if (another)
        hand.duration = secondsOf(time);
      if (atOnce && hold.kind != HandHold::Kind::Reach)
        duration = 0.0f;
      // From where the hand is: the animation's arm, as it goes on, or the arm as it was last shown
      if (!hand.changed) {
        hand.fromAnimation = hand.hold.kind == HandHold::Kind::None && hand.progress >= 1.0f;
        hand.from = hand.shown;
      }
      hand.changed = true;
      hand.moveTime = duration;
      hand.progress = duration > 0.0f ? 0.0f : 1.0f;
      hand.hold = hold;
      hand.jumped = false;
    }
  }
  return &state;
}

// ---- The arms, in the pose ----

// The turn of a place, which may be mirrored (a weapon with a negative scale): one axis is taken the other way then
static glm::quat turnOf(glm::mat4 place) {
  if (glm::determinant(glm::mat3(place)) < 0.0f)
    place[0] = -place[0];
  return rotationOf(place);
}

void AnimationSystem::applyHands(const PoseJob &job, std::vector<NodePose> &pose, PoseScratch &scratch) const {
  const Skeleton &skeleton = job.animation->skeleton;
  const Transform *transform = m_componentManager.tryGet<Transform>(job.entity);
  if (!transform)
    return;
  const glm::mat4 worldInverse = glm::inverse(TransformSystem::calculateModelMatrix(*transform));
  std::vector<glm::mat4> &globals = scratch.globals;
  computeGlobals(skeleton, pose, globals);

  // One that holds what the other hand carries goes after it. The right one is the second as it is.
  const Hand &left = job.hands->hands[0], &right = job.hands->hands[1];
  const bool leftLast = left.hold.kind != HandHold::Kind::None && left.node >= 0 && right.arm.valid &&
                        descendsFrom(skeleton, left.node, right.arm.upper);
  // A mirrored character (a negative scale): what it is given in the world is turned the other way in its own space
  const glm::vec3 signs = glm::sign(transform->scale);
  const bool mirrored = signs.x * signs.y * signs.z < 0.0f;
  for (int turn = 0; turn < 2; ++turn) {
    Hand &hand = job.hands->hands[leftLast ? 1 - turn : turn];
    const Arm &arm = hand.arm;
    if (!arm.valid)
      continue;
    const std::array<int, 3> bones = {arm.upper, arm.lower, arm.wrist};
    std::array<glm::quat, 3> animated, target;
    for (size_t i = 0; i < bones.size(); ++i)
      animated[i] = pose[bones[i]].rotation;
    target = animated;

    const glm::vec3 shoulder(globals[arm.upper][3]), elbow(globals[arm.lower][3]), wrist(globals[arm.wrist][3]);
    const glm::vec3 palm(globals[arm.hand] * glm::vec4(arm.palm, 1.0f));
    const glm::quat handWorld = worldRotationOf(globals, arm.hand);
    hand.animatedPalm = palm;
    hand.animatedTurn = handWorld * glm::inverse(arm.restTurn);
    hand.posed = true;
    hand.reached = false;

    if (hand.hold.kind != HandHold::Kind::None) {
      const glm::mat4 place = (hand.node >= 0 ? globals[hand.node] : worldInverse) * hand.place;
      const glm::vec3 to(place * glm::vec4(hand.offset, 1.0f));
      const float far = glm::length(to - shoulder) / arm.length;
      if (finite(to) && far < kReachEnds) {
        // Turned to the grip, it is the wrist that the arm brings to its place; otherwise the palm, with the hand as an
        // extension of the forearm
        glm::vec3 end = palm, endTarget = to;
        glm::quat turnBy(1.0f, 0.0f, 0.0f, 0.0f);
        if (hand.turned) {
          glm::quat toGrip;
          if (mirrored && hand.node < 0) {
            toGrip = turnOf(glm::scale(glm::mat4(1.0f), signs) * place) * hand.turn;
            toGrip = glm::quat(toGrip.w, -signs * glm::vec3(toGrip.x, toGrip.y, toGrip.z));
          } else {
            toGrip = turnOf(place) * hand.turn;
          }
          turnBy = glm::normalize(toGrip * arm.restTurn * glm::inverse(handWorld));
          end = wrist;
          endTarget = to - turnBy * (palm - wrist);
        }
        // The elbow keeps to the side the animation has it on (a straight arm's goes down and back)
        const glm::vec3 line = end - shoulder;
        const glm::vec3 bend =
            (elbow - shoulder) - line * (glm::dot(elbow - shoulder, line) / std::max(glm::dot(line, line), 1e-12f));
        const InverseKinematics::TwoBoneSolution solution = InverseKinematics::solveTwoBone(
            shoulder, elbow, end, endTarget,
            glm::length(bend) > 1e-3f * arm.length ? bend : glm::vec3(0.0f, -0.7f, -0.7f));

        const auto parentOf = [&](int node) { return worldRotationOf(globals, skeleton.nodes[node].parent); };
        const glm::quat lowerTurn = solution.mid * solution.root;
        const glm::quat upperWorld = solution.root * worldRotationOf(globals, arm.upper);
        const glm::quat lowerWorld = lowerTurn * worldRotationOf(globals, arm.lower);
        target[0] = glm::normalize(glm::inverse(parentOf(arm.upper)) * upperWorld);
        target[1] = glm::normalize(glm::inverse(solution.root * parentOf(arm.lower)) * lowerWorld);
        if (hand.turned)
          target[2] = glm::normalize(glm::inverse(lowerTurn * parentOf(arm.wrist)) *
                                     (turnBy * worldRotationOf(globals, arm.wrist)));
        const float weight = hand.weight * (1.0f - smooth((far - kReachFades) / (kReachEnds - kReachFades)));
        if (weight < 1.0f)
          for (size_t i = 0; i < bones.size(); ++i)
            target[i] = glm::slerp(animated[i], target[i], weight);
        // (with less than all of the weight it is as far along as that takes it)
        hand.reached = hand.weight > 0.0f && glm::length(solution.endPosition - endTarget) < 0.01f * arm.length &&
                       far < kReachFades;
      }
    }

    if (hand.progress < 1.0f) {
      if (job.deltaTime > 0.0f)
        hand.progress = std::min(hand.progress + job.deltaTime / hand.moveTime, 1.0f);
      const float along = smooth(hand.progress);
      const std::array<glm::quat, 3> &from = hand.fromAnimation ? animated : hand.from;
      for (size_t i = 0; i < bones.size(); ++i)
        target[i] = glm::slerp(from[i], target[i], along);
    }
    hand.changed = false;
    hand.shown = target;
    if (hand.hold.kind == HandHold::Kind::None && hand.progress >= 1.0f)
      continue; // the animation's
    for (size_t i = 0; i < bones.size(); ++i)
      pose[bones[i]].rotation = target[i];
    if (turn == 0)
      computeGlobals(skeleton, pose, globals); // the other hand may go to what this one carries
  }
}

void AnimationSystem::dropIdleHands() {
  for (auto it = m_hands.begin(); it != m_hands.end();) {
    bool idle = true;
    for (const Hand &hand : it->second.hands)
      idle = idle && !hand.asked && hand.hold.kind == HandHold::Kind::None && hand.progress >= 1.0f && !hand.changed;
    // What was asked of entities that are gone (or no longer animated) goes with them
    it = idle || !m_componentManager.has<Animator>(it->first) ? m_hands.erase(it) : std::next(it);
  }
}

// ---- What the game asks ----

void AnimationSystem::forgetTargets() {
  m_hands.clear();
  m_lookAts.clear();
}

void AnimationSystem::reachPoint(Entity entity, HandSide side, const glm::vec3 &point, const ReachOptions &options) {
  if (!finite(point) || !finite(options.offset) || (options.rotation && !finite(*options.rotation))) {
    LOG_W("[Animation] reachWith: entity %d was given a place that is not a number; ignored", entity);
    return;
  }
  Hand &hand = m_hands[entity].hands[static_cast<int>(side)];
  if (hand.hold.kind == HandHold::Kind::Reach && hand.hold.entity < 0) {
    const glm::quat before = rotationFrom(hand.options.rotation.value_or(glm::vec3(0.0f)));
    const glm::quat now = rotationFrom(options.rotation.value_or(glm::vec3(0.0f)));
    hand.jumped = hand.jumped || glm::length(point + options.offset - hand.point - hand.options.offset) > kJump ||
                  hand.options.rotation.has_value() != options.rotation.has_value() ||
                  InverseKinematics::angleOf(glm::inverse(before) * now) > kTurnJump;
  }
  hand.asked = true;
  hand.letGo = Hand().letGo; // the last stopReach's was for what it let go then
  hand.target = -1;
  hand.point = point;
  hand.options = options;
}

void AnimationSystem::reachEntity(Entity entity, HandSide side, Entity target, const ReachOptions &options) {
  if (!finite(options.offset) || (options.rotation && !finite(*options.rotation))) {
    LOG_W("[Animation] reachWith: entity %d was given a place that is not a number; ignored", entity);
    return;
  }
  if (!m_componentManager.has<Transform>(target))
    return;
  Hand &hand = m_hands[entity].hands[static_cast<int>(side)];
  if (hand.hold.kind == HandHold::Kind::Reach && hand.hold.entity == target)
    hand.jumped = hand.jumped || glm::length(options.offset - hand.options.offset) > kJump ||
                  options.rotation != hand.options.rotation;
  hand.asked = true;
  hand.letGo = Hand().letGo;
  hand.target = target;
  hand.options = options;
}

void AnimationSystem::stopReach(Entity entity, HandSide side, float time) {
  const auto known = m_hands.find(entity);
  if (known == m_hands.end())
    return;
  Hand &hand = known->second.hands[static_cast<int>(side)];
  hand.asked = false;
  hand.jumped = false;
  hand.letGo = time;
}

AnimationSystem::HandInfo AnimationSystem::handInfo(Entity entity, HandSide side) const {
  HandInfo info;
  const auto known = m_hands.find(entity);
  if (known == m_hands.end())
    return info;
  const Hand &hand = known->second.hands[static_cast<int>(side)];
  info.reaching = hand.asked;
  info.holding = hand.hold.kind == HandHold::Kind::Grip ? hand.hold.entity : -1;
  // Sent somewhere else since it was last posed, it is still at the last place
  const bool current = !hand.asked || (hand.hold.kind == HandHold::Kind::Reach && hand.hold.entity == hand.target);
  info.arrived = current && hand.hold.kind != HandHold::Kind::None && !hand.changed && !hand.jumped &&
                 hand.progress >= 1.0f && hand.reached;
  return info;
}

std::optional<glm::vec3> AnimationSystem::palmPosition(Entity entity, HandSide side) const {
  const Model *model = m_componentManager.tryGet<Model>(entity);
  const Transform *transform = m_componentManager.tryGet<Transform>(entity);
  const MeshAnimation *animation = model ? m_resourceSystem.getMesh(model->meshHandle).getAnimation() : nullptr;
  const std::vector<glm::mat4> *globals = animation && transform ? getNodeGlobals(entity) : nullptr;
  if (!globals)
    return std::nullopt;
  HandsState state;
  findArms(state, *animation);
  const Arm &arm = state.hands[static_cast<int>(side)].arm;
  if (!arm.valid || static_cast<size_t>(arm.hand) >= globals->size())
    return std::nullopt;
  return glm::vec3(TransformSystem::calculateModelMatrix(*transform) * (*globals)[arm.hand] *
                   glm::vec4(arm.palm, 1.0f));
}

bool AnimationSystem::fitGrip(Entity entity, HandGrip &grip) const {
  Entity model = -1;
  int node = -1;
  glm::mat4 place;
  bool hidden = false;
  if (!placeOnSkeleton(entity, model, node, place, hidden))
    return false;
  const Model *body = m_componentManager.tryGet<Model>(model);
  const MeshAnimation *animation = body ? m_resourceSystem.getMesh(body->meshHandle).getAnimation() : nullptr;
  const std::vector<glm::mat4> *globals = animation ? getNodeGlobals(model) : nullptr;
  if (!globals || static_cast<size_t>(node) >= globals->size())
    return false;
  HandsState found;
  findArms(found, *animation);
  const Arm &arm = found.hands[static_cast<int>(grip.hand)].arm;
  if (!arm.valid || descendsFrom(animation->skeleton, node, arm.upper))
    return false;
  // Where the animation has the hand: the pose's, unless it is on something already
  glm::vec3 palm((*globals)[arm.hand] * glm::vec4(arm.palm, 1.0f));
  glm::quat turn = worldRotationOf(*globals, arm.hand) * glm::inverse(arm.restTurn);
  const auto known = m_hands.find(model);
  if (known != m_hands.end() && known->second.armsFor == animation) {
    const Hand &hand = known->second.hands[static_cast<int>(grip.hand)];
    if (hand.posed) {
      palm = hand.animatedPalm;
      turn = hand.animatedTurn;
    }
  }
  const glm::mat4 weapon = (*globals)[node] * place;
  const glm::vec3 offset(glm::inverse(weapon) * glm::vec4(palm, 1.0f));
  const glm::vec3 rotation = TransformSystem::eulerDegrees(glm::normalize(glm::inverse(turnOf(weapon)) * turn));
  if (!finite(offset) || !finite(rotation))
    return false;
  grip.offset = offset;
  grip.rotation = rotation;
  return true;
}
