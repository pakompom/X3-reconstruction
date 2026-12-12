#pragma once

#include "renderer.hpp"

namespace x3::engine3d {

Word renderDistance(Vec3 delta);
std::array<FrustumPlane, 6> extractClipPlanes(const FloatMatrix& viewProjection);
bool intersectsFrustum(const SceneInstance& node, const SceneView& view, BodyStore& bodies);

} // namespace x3::engine3d
