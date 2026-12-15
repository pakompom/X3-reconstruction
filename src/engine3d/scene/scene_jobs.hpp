#pragma once

#include "device_lights.hpp"
#include "engine3d/assets/cut_scene.hpp"
#include "scene_flags.hpp"
#include "system/game_string.hpp"
#include "system/record_allocator.hpp"

#include <functional>
#include <memory>
#include <span>
#include <unordered_map>

namespace x3::engine3d {

struct InstanceTexture {
    Word definition{};
    Word activeTexture{};
    Basis uv;
    Vec3 start{};
    Vec3 end{};
    Vec3 pivot{};

    Word duration{};
    Word period{};
    Word startTime{};
    Word lastUpdate{};
    Word frameStartOffset{};
    Word frameStopTime{};
    Word activeMovie{};
    Word frameIndex{};
    std::uint32_t flags{};

    InstanceTexture() {
        setIdentity(uv);
    }
};

struct JobScene;
class SceneGraph;
class TableScenes;

enum class CameraViewport { Released, Allocated, Updated };

struct SceneInstance {
    Word id{};
    Word bodyId{-1};
    Word size{};
    Word scaledSize{};
    Word totalSize{-1};
    Vec3 worldPosition{};
    Word bodyPartIndex{};
    Vec3 scale{kFixedOne, kFixedOne, kFixedOne};
    Basis worldRotation;
    std::uint32_t flags2{};

    system::GameString<0> name;
    Word field08{};
    Word field180{};
    Word alphaOverride{};
    Word qualityModifier{};
    Word collisionMesh{};
    Word soundId{-1};
    Word soundChannel{-1};
    std::uint32_t soundFlags{};
    std::uint32_t cameraFlags{};
    std::uint32_t sceneSlot{};
    Vec3 cameraPosition{};
    Vec3 soundVelocity{};

    Word soundPriority{};
    Word soundVolume{};
    Word appliedSoundVolume{};
    Word soundReferenceDistanceOffset{};

    Vec4 colorModifier{0, kFixedOne, kFixedOne, kFixedOne};
    std::array<Word, 4> viewport{0, kFixedOne, 0, kFixedOne}; // Y min/max, X min/max
    Word lightRange{};
    Word shadowRange{};
    Word priority{};
    Word aspectX{};
    Word aspectY{};
    Word accumulatedRoll{};
    Vec3 lightAttenuation{};

    std::uint16_t cutFlags{};
    std::int16_t cutIndex{};
    Euler motionAngles{};
    Word speechMarker{};

    Vec3 backgroundColor{};
    Vec3 previousPosition{};
    Vec3 forwardVelocity{};
    Basis previousRotation{};
    Basis dustRotation{};
    Vec3 dustScale{};
    Word previousFrameTime{};

    Word fogColor{};
    Word fogStart{};
    Word fogEnd{};
    Word lensflareType{};
    Word lensflareAttenuation{};
    Word skin{};
    Word renderPass{};
    Word detailLevel{};
    Word detailThreshold{};

    std::vector<InstanceTexture> textures;

    JobScene* scene{};
    SceneInstance* parent{};
    // The animation pass visits children and tests the job on every instance.
    std::vector<SceneInstance*> children;
    Word cutId{};
    std::uint32_t jobFlags{};
    Word pathIndex{};
    Word cockpit{};
    Word frameEvent{};
    Word replyEngine{};
    Word replyCookie{};

    Word startClock{};
    Word updateClock{};
    Word pathStart{};
    Word pathEnd{};
    std::uint32_t flags{};

    Vec3 position{};
    Vec3 velocity{};
    Vec3 lightColor{};
    Word focus{};
    Word overrideEffect{};
    Word causticId{};
    Word fadeValue{};
    InstanceTexture causticAnimation;
    Basis rotation;

    // Native storage is shared between (alpha,beta,gamma) and (w,x,y,z).
    std::array<Word, 4> jobOrientation{};
    Vec3 jobVector1f0{};
    Vec3 jobVector200{};
    std::array<Word, 8> jobFields210{};

    Vec3 collisionCenter{};
    SceneInstance* collisionPartner{};

    system::RecordPtr<DeviceLight, 6, 108> deviceLight;
    CameraViewport deviceViewport{};

    SceneInstance() {
        setIdentity(rotation);
        setIdentity(worldRotation);
    }

    SceneInstance* linkedCamera() const {
        return linkedCamera_;
    }

    void setLinkedCamera(SceneInstance* target) {
        linkedCamera_ = reference(target);
    }

    SceneInstance* environmentSource() const {
        return environmentSource_;
    }

    void setEnvironmentSource(SceneInstance* target) {
        environmentSource_ = reference(target);
    }

    const auto& bones() const {
        return bones_;
    }

    void addBone(SceneInstance* bone) {
        bones_.push_back(reference(bone));
    }

    Basis& billboardOrientation(SceneInstance& node) {
        node.mayBeReferenced_ = true;
        return billboardOrientations_[node.id];
    }

private:
    friend class SceneGraph;

    // Only targets of cross-instance links need a graph scan on destruction.
    // Keep the flag set after unlinking since several instances may share a target.
    bool mayBeReferenced_{};
    SceneInstance* linkedCamera_{};
    SceneInstance* environmentSource_{};
    std::vector<SceneInstance*> bones_;
    std::unordered_map<Word, Basis> billboardOrientations_;

    static SceneInstance* reference(SceneInstance* target) {
        if (target) {
            target->mayBeReferenced_ = true;
        }
        return target;
    }
};

template <class Visitor> void visitInstanceTree(SceneInstance& root, const Visitor& visit) {
    visit(root);
    for (auto* child : root.children) {
        visitInstanceTree(*child, visit);
    }
}

class SceneBuffers;
struct SceneParticles;

// Effects and projectiles expire in bursts. Leave holes on removal and pack
// the survivors in list order once, right before the next traversal.
class SceneRoots {
public:
    void push_back(SceneInstance* node);
    void unlink(SceneInstance& node);

    template <class Sort> void reorder(Sort sort) {
        ordered();
        if (sort(std::span(nodes_))) {
            reindex();
        }
    }

    const std::vector<SceneInstance*>& ordered() const {
        if (dirty_) {
            reindex();
        }
        return nodes_;
    }

    auto begin() const {
        return ordered().begin();
    }

    auto end() const {
        return ordered().end();
    }

    bool empty() const {
        return first_ == nodes_.size();
    }

    SceneInstance* front() const {
        return nodes_[first_];
    }

private:
    void reindex() const;
    mutable std::vector<SceneInstance*> nodes_;
    mutable std::size_t first_{};
    mutable std::size_t dirty_{};
};

struct JobScene {
    std::string name;
    SceneRoots instances;
    std::vector<SceneInstance*> cameras;
    std::shared_ptr<SceneBuffers> buffers;
    std::shared_ptr<SceneParticles> particles;
    Word id{};
    std::uint32_t flags{};
    float systemScale{0.01f};
    Vec3 ambientColor{32, 32, 64};
};

struct AnimationTake {
    Word id{};
    JobScene* scene{};
    SceneInstance* camera{};
    Word cutId{};
    using InstanceArray = std::vector<SceneInstance*, system::RecordAllocator<SceneInstance*, 4, 4>>;
    InstanceArray instances;

    void releaseInstanceArray() {
        InstanceArray{}.swap(instances);
    }

    Vec3 position{};
    Vec3 velocity{};
    Basis rotation{};
    Word field70{};
    Word state{};
    Word replyEngine{};
    Word replyCookie{};

    AnimationTake() {
        setIdentity(rotation);
    }
};

struct SpeechInterval {
    Word start{-1};
    Word end{-1};
    bool loop{};
};

std::optional<SpeechInterval> speechInterval(const Cut& cut, Word marker);

struct SceneJobs {
    SceneJobs(const SceneGraph& graph, const TableScenes& cuts) : graph_(graph), cuts_(cuts) {}

    Word clock{};
    std::vector<SceneInstance*> detached;
    std::vector<JobScene*> scenes;
    std::vector<AnimationTake*> takes; // Original take hash-table iteration order.
    std::vector<SceneInstance*> linkedForUpdate;
    std::function<void(Word frameEvent, std::string_view name, Word value)> storyCutEvent;
    std::function<void(Word engine, Word cookie, Word result)> engineReply;
    std::function<void(SceneInstance&)> updateDeviceLight{updateLightParameters};
    Diagnostic report{};

    const MotionPath* path(const SceneInstance& instance) const;
    SceneInstance* findByPathName(SceneInstance& root, std::string_view name) const;
    bool start(SceneInstance& instance, const Cut& cut, Word pathIndex, Word startTime = 0, Word endTime = 0,
               bool preserveTime = false);
    bool restart(SceneInstance& instance, Word startTime = 0, Word endTime = 0, bool preserveTime = false);
    bool startByBody(SceneInstance& instance, const Cut& cut, Word body);
    void stop(SceneInstance& instance);
    void setLightColor(SceneInstance& light, Vec3 color) const;
    Word remaining(const SceneInstance& instance) const;
    Word remaining(const AnimationTake& take) const;
    void update(Word gameClock);
    void stopTake(AnimationTake& take);
    void runEventsAtFrame(SceneInstance& instance, Word time);

private:
    const SceneGraph& graph_;
    const TableScenes& cuts_;
    std::size_t storyCalls_{};
    void evaluate(SceneInstance& instance, const Cut& cut, const MotionPath& path, Word time);
    void processFrame(SceneInstance& root);
    bool sendEvent(SceneInstance& instance, std::string_view name, Word value);
    bool runEvents(SceneInstance& instance, Word time, std::optional<Word> previous);
    bool executeTrackCommand(SceneInstance& instance, const MotionPath& path, std::size_t index);
};

void setInvisible(SceneInstance& node, bool invisible);
Vec3 absolutePosition(const SceneInstance& node);
Basis parentRotation(const SceneInstance& node);
Basis absoluteRotation(const SceneInstance& node);
void transformInstanceByCut(SceneInstance& node, const Cut& cut);
void setCutRotation(Cut& cut, const Basis& rotation);

} // namespace x3::engine3d
