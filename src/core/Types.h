#pragma once

#include <cstdint>
#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>

namespace rme {

using Vec2 = glm::vec2;
using Vec3 = glm::vec3;
using Vec4 = glm::vec4;
using Quat = glm::quat;
using Mat3 = glm::mat3;
using Mat4 = glm::mat4;

using PieceId = uint32_t;
inline constexpr PieceId kInvalidPiece = 0;
inline constexpr PieceId kRootPieceId = 1;

inline constexpr float kPi = glm::pi<float>();

} // namespace rme
