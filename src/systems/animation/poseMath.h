#pragma once
// Matrices and rotations of a skeleton's pose, for what works on it after the clips: inverse kinematics, hands and
// spring bones (animationSystemIK.cpp, animationSystemHands.cpp, animationSystemSprings.cpp).

#include "rendering/resources/skeletonPose.h"
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <vector>

namespace PoseMath {

inline glm::mat4 localMatrix(const NodePose &pose) {
  const glm::quat &q = pose.rotation;
  const float xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
  const float xz = q.x * q.z, xy = q.x * q.y, yz = q.y * q.z;
  const float wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
  glm::mat4 m;
  m[0] = glm::vec4(1.0f - 2.0f * (yy + zz), 2.0f * (xy + wz), 2.0f * (xz - wy), 0.0f) * pose.scale.x;
  m[1] = glm::vec4(2.0f * (xy - wz), 1.0f - 2.0f * (xx + zz), 2.0f * (yz + wx), 0.0f) * pose.scale.y;
  m[2] = glm::vec4(2.0f * (xz + wy), 2.0f * (yz - wx), 1.0f - 2.0f * (xx + yy), 0.0f) * pose.scale.z;
  m[3] = glm::vec4(pose.translation, 1.0f);
  return m;
}

// Every node's matrix in the model's space
inline void computeGlobals(const Skeleton &skeleton, const std::vector<NodePose> &pose,
                           std::vector<glm::mat4> &globals) {
  globals.resize(skeleton.nodes.size());
  for (int node : skeleton.order) {
    const glm::mat4 local = localMatrix(pose[node]);
    const int parent = skeleton.nodes[node].parent;
    globals[node] = parent >= 0 ? SkeletonPose::detail::affineProduct(globals[parent], local) : local;
  }
}

// The rotation of a matrix, with whatever scale it has taken out
inline glm::quat rotationOf(const glm::mat4 &matrix) {
  glm::mat3 basis(matrix);
  for (int c = 0; c < 3; ++c) {
    const float length = glm::length(basis[c]);
    if (length > 1e-8f)
      basis[c] /= length;
  }
  return glm::normalize(glm::quat_cast(basis));
}

inline glm::quat worldRotationOf(const std::vector<glm::mat4> &globals, int node) {
  return node >= 0 ? rotationOf(globals[node]) : glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
}

// Sets a node's local rotation so that its world rotation is `world`, given its parent's
inline void setWorldRotation(std::vector<NodePose> &pose, int node, const glm::quat &world,
                             const glm::quat &parentWorld) {
  pose[node].rotation = glm::normalize(glm::inverse(parentWorld) * world);
}

} // namespace PoseMath
