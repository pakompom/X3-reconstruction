#include "render_visibility.hpp"

#include "engine3d/assets/body_store.hpp"

#include <cmath>

namespace x3::engine3d {

Word renderDistance(Vec3 delta) {
    const double x = delta.x, y = delta.y, z = delta.z;
    return truncateToWord(std::sqrt(x * x + y * y + z * z));
}

std::array<FrustumPlane, 6> extractClipPlanes(const FloatMatrix& matrix) {
    std::array<FrustumPlane, 6> planes;
    const auto& m = matrix.row;
    for (int i = 0; i < 6; ++i) {
        int axis = i / 2;
        float sign = i & 1 ? 1.f : -1.f;
        Float3 n{m[0][3] + sign * m[0][axis], m[1][3] + sign * m[1][axis], m[2][3] + sign * m[2][axis]};
        float w = m[3][3] + sign * m[3][axis];
        const double inverse = 1.0 / std::sqrt(double(n.z) * n.z + double(n.y) * n.y + double(n.x) * n.x);
        planes[i] = {{float(n.x * inverse), float(n.y * inverse), float(n.z * inverse)}, float(w * inverse)};
    }
    return planes;
}

// CheckVisibility. Linux 0x0817b590 | Windows 0x004e9560
bool intersectsFrustum(const SceneInstance& node, const SceneView& view, BodyStore& bodies) {
    constexpr unsigned kFrustumExempt = InstanceFlag::Light | InstanceFlag::SpotLight |
                                        InstanceFlag::BumpMappedLight | InstanceFlag::PointLight |
                                        InstanceFlag::DirectionalLight | InstanceFlag::LensflareSource;
    if ((node.flags2 & InstanceFlag2::ScreenSpace) || (node.flags & kFrustumExempt) ||
        (view.camera.cameraFlags & CameraFlag::WrapStarfield)) {
        return true;
    }
    if (node.bodyId <= 0) {
        return false;
    }
    const auto* body = bodies.load(node.bodyId);
    if (!body || body->meshes.empty()) {
        return false;
    }
    // Keep the integer extents and radius used by CheckVisibility. Round the
    // scene-unit radius to float first so 2200 * 0.01f stays 22 after truncation.
    const Vec3 extent = scale(body->meshes.front().maxExtent, node.size);
    auto scaledExtent = [](Word value, Word factor) {
        return truncateToWord(double(value) * factor * kFixedToFloat);
    };
    const Word wholeRadius =
        renderDistance({scaledExtent(extent.x, node.scale.x), scaledExtent(extent.y, node.scale.y),
                        scaledExtent(extent.z, node.scale.z)});
    const double unit = view.scene.systemScale;
    const Word radius = truncateToWord(float((wholeRadius ? wholeRadius : node.scaledSize) * unit));
    const double x = node.worldPosition.x * unit;
    const double y = node.worldPosition.y * unit;
    const double z = node.worldPosition.z * unit;
    for (const auto& plane : view.clipPlanes) {
        const auto n = plane.normal;
        const double distance = n.z * z + n.x * x + n.y * y + plane.offset + radius;
        if (!(distance >= 0)) {
            return false;
        }
    }
    return true;
}

} // namespace x3::engine3d
