#include "scene_jobs.hpp"

#include "engine3d/assets/table_scenes.hpp"
#include "scene_graph.hpp"
#include "system/ascii.hpp"

#include <algorithm>
#include <cstdlib>
#include <string>

namespace x3::engine3d {
namespace {

using system::startsIgnoreCase;

// Windows follows the current item's next link after CutEvent returns. A script
// can remove earlier entries, compact the list, or destroy its owner entirely.
template <class T, class Visit, class Alive>
bool visitInOrder(const std::vector<T*>& list, const std::size_t& storyCalls, Visit visit, Alive ownerAlive) {
    for (std::size_t i = 0; i < list.size();) {
        auto* current = list[i++];
        if (!current) {
            continue;
        }
        const auto before = storyCalls;
        visit(*current);
        if (before != storyCalls && !ownerAlive()) {
            return false;
        }
        // Even a later camera command can compact holes left by an earlier callback.
        if (i > list.size() || list[i - 1] != current) {
            auto it = std::ranges::find(list, current);
            i = it == list.end() ? i - 1 : std::size_t(it - list.begin()) + 1;
        }
    }
    return true;
}

std::string_view trimLeft(std::string_view text) {
    auto first = text.find_first_not_of(" \t");
    return first == text.npos ? std::string_view{} : text.substr(first);
}

// Linux 0x08082b90, 0x08082c80 | Windows 0x004a29c0, 0x004a2ab0
template <class Match>
SceneInstance* findInTree(const SceneJobs& jobs, SceneInstance& node, const Match& match) {
    if (auto* path = jobs.path(node); path && match(*path)) {
        return &node;
    }
    for (auto* child : node.children) {
        if (auto found = findInTree(jobs, *child, match)) {
            return found;
        }
    }
    return nullptr;
}

// Linux inlined in 0x0808abd0 | Windows inlined in 0x004a9dc0
SceneInstance* constraintTarget(SceneInstance& node, const SceneJobs& jobs, Word serial) {
    const auto& siblings = node.parent                           ? node.parent->children
                           : !node.scene                         ? jobs.detached
                           : (node.flags & InstanceFlag::Camera) ? node.scene->cameras
                                                                 : node.scene->instances.ordered();
    auto here = std::find(siblings.begin(), siblings.end(), &node);
    if (here == siblings.end()) {
        return nullptr;
    }
    auto match = [&](const MotionPath& path) { return path.serial == serial; };
    // Earlier siblings are visited nearest-first, recursively, before the following siblings.
    for (auto it = here; it != siblings.begin();) {
        if (auto hit = findInTree(jobs, **--it, match)) {
            return hit;
        }
    }
    for (auto it = here + 1; it != siblings.end(); ++it) {
        if (auto hit = findInTree(jobs, **it, match)) {
            return hit;
        }
    }
    return nullptr;
}
}

// J3D_ParseSpeechTrackMarkers. Linux 0x0808c470 | Windows 0x004aafc0
std::optional<SpeechInterval> speechInterval(const Cut& cut, Word marker) {
    SpeechInterval interval;
    for (const auto& path : cut.paths) {
        for (const auto& event : path.events) {
            std::string_view text = event.command;
            const bool start = startsIgnoreCase(text, "start ");
            const bool loopStart = startsIgnoreCase(text, "lstart ");
            const bool end = startsIgnoreCase(text, "end ") && !startsIgnoreCase(text, "end speak");
            const bool loopEnd = startsIgnoreCase(text, "lend ");
            if (!start && !loopStart && !end && !loopEnd) {
                continue;
            }
            auto* begin = text.data() + (start ? 6 : loopStart ? 7 : end ? 4 : 5);
            char* after{};
            auto id = std::clamp<long>(std::strtol(begin, &after, 10), INT32_MIN, INT32_MAX);
            if (after == begin || id != marker) {
                continue;
            }
            if (start || loopStart) {
                interval.start = event.time;
            } else {
                interval.end = event.time;
            }
            // ORIGINAL_BEHAVIOR: The last matching marker on any path supplies the loop flag.
            interval.loop = loopStart || loopEnd;
        }
    }
    if (interval.start < 0 || interval.end < 0) {
        return {};
    }
    return interval;
}

const MotionPath* SceneJobs::path(const SceneInstance& node) const {
    auto* cut = node.cutId ? cuts_.findLoadedCut(node.cutId) : nullptr;
    return cut ? cut->path(node.pathIndex) : nullptr;
}

// B3DB_FindInstByPathName. Linux 0x08082c80 | Windows 0x004a2ab0
SceneInstance* SceneJobs::findByPathName(SceneInstance& root, std::string_view name) const {
    return findInTree(*this, root, [&](const MotionPath& candidate) {
        return !candidate.name.empty() && system::equalIgnoreCase(candidate.name, name);
    });
}

// Linux 0x08084660 | Windows 0x004a41f0
Vec3 absolutePosition(const SceneInstance& node) {
    auto p = node.position;
    for (auto* parent = node.parent; parent; parent = parent->parent) {
        p = transformByColumns(p, parent->rotation) + parent->position;
    }
    return p;
}

// Linux 0x08084600 | Windows no separate entry identified
Basis parentRotation(const SceneInstance& node) {
    Basis result{};
    if (node.parent) {
        auto inherited = parentRotation(*node.parent);
        multiply(node.rotation, inherited, result);
    } else {
        // ORIGINAL_BEHAVIOR: The topmost instance's rotation is omitted.
        setIdentity(result);
    }
    return result;
}

// B3D_InstSetInvis. Linux 0x08084490 | Windows 0x004a4180
void setInvisible(SceneInstance& node, bool invisible) {
    auto set = [invisible](SceneInstance& instance) {
        if (invisible) {
            instance.flags |= InstanceFlag::Invisible;
        } else {
            instance.flags &= ~InstanceFlag::Invisible;
        }
    };
    set(node);
    // ORIGINAL_BEHAVIOR: Only the first generation inherits this change.
    for (auto* child : node.children) {
        set(*child);
    }
}

// Linux 0x080846d0 | Windows 0x004a4260
Basis absoluteRotation(const SceneInstance& node) {
    Basis result = node.rotation;
    for (auto* parent = node.parent; parent; parent = parent->parent) {
        multiply(result, parent->rotation, result);
    }
    return result;
}

// Linux 0x08091790 | Windows 0x004af780
void setCutRotation(Cut& cut, const Basis& rotation) {
    cut.rotation = rotation;
    if (!(cut.flags & 1)) {
        cut.flags |= 1;
        cut.position = {};
    }
}

// Linux 0x08089d70 | Windows 0x004a8f20
void transformInstanceByCut(SceneInstance& node, const Cut& cut) {
    if (!(cut.flags & 1)) {
        return;
    }
    node.position = transformByColumns(node.position, cut.rotation) + cut.position;
    multiply(node.rotation, cut.rotation, node.rotation);
    node.velocity = transformByColumns(node.velocity, cut.rotation);
}

// Linux 0x0808c0a0, 0x0808c310 | Windows 0x004aac60, 0x004aae60
bool SceneJobs::start(SceneInstance& node, const Cut& cut, Word index, Word startTime, Word endTime,
                      bool preserveTime) {
    auto* path = cut.path(index);
    if (!path) {
        return false;
    }
    Word elapsed = sub(node.updateClock, node.startClock);
    Word oldTime = node.jobFlags & JobFlag::Reverse
                       ? std::max(node.pathStart, sub(add(node.pathStart, node.pathEnd), elapsed))
                       : std::min(node.pathEnd, elapsed);
    node.cutId = cut.id;
    node.pathIndex = index;
    node.cockpit = path->cockpit;
    node.jobFlags =
        (node.jobFlags & ~(JobFlag::Stopped | JobFlag::Rebased | JobFlag::Reverse)) | JobFlag::Active;
    if (startTime > 0 && endTime >= 0 && startTime > endTime) {
        node.jobFlags |= JobFlag::Reverse;
        node.pathStart = endTime;
        node.pathEnd = startTime;
    } else {
        node.pathStart = startTime;
        node.pathEnd = endTime > 0 ? endTime : lastKeyTime(*path);
    }
    Word time = node.pathStart;
    if (preserveTime) {
        if (node.jobFlags & JobFlag::Reverse) {
            if (oldTime < node.pathStart) {
                node.jobFlags &= ~JobFlag::Reverse;
                node.pathEnd = node.pathStart;
                node.pathStart = time = oldTime;
            } else {
                node.pathEnd = oldTime;
            }
        } else if (oldTime <= node.pathEnd) {
            node.pathStart = time = oldTime;
        } else {
            node.jobFlags |= JobFlag::Reverse;
            node.pathStart = time = node.pathEnd;
            node.pathEnd = oldTime;
        }
    }
    node.startClock = sub(clock, time);
    node.updateClock = clock;
    evaluate(node, cut, *path, time);
    return true;
}

bool SceneJobs::restart(SceneInstance& node, Word startTime, Word endTime, bool preserveTime) {
    auto* cut = cuts_.findLoadedCut(node.cutId);
    return cut && start(node, *cut, node.pathIndex, startTime, endTime, preserveTime);
}

// Linux 0x0808c350, 0x08092390 | Windows J3D_JobAllocB inlined; 0x004b00d0 (reverse path lookup)
bool SceneJobs::startByBody(SceneInstance& node, const Cut& cut, Word body) {
    if (auto index = cut.findPath(body); index >= 0) {
        return start(node, cut, index);
    }
    if (report) {
        report("J3D_JobAllocB: body ID missing in cut");
    }
    return false;
}

// Linux 0x0808abd0 | Windows 0x004a9dc0
void SceneJobs::evaluate(SceneInstance& node, const Cut& cut, const MotionPath& path, Word time) {
    time = std::max<Word>(0, time);
    Word left = sub(node.pathEnd, time);
    if (node.jobFlags & JobFlag::Reverse) {
        time = std::max<Word>(0, add(node.pathStart, left));
    } else if (!(node.jobFlags & JobFlag::IgnoreLastKey) && lastKeyTime(path) < node.pathEnd) {
        left = sub(lastKeyTime(path), time);
    }
    auto sample = sampleTracks(path, time, report);
    if (!path.constraints.empty()) {
        // ORIGINAL_BEHAVIOR: Only the first constraint's path ID is used. Every weight is ignored.
        if (auto* target = constraintTarget(node, *this, path.constraints.front().path)) {
            node.position = target->worldPosition;
        }
    } else {
        if (sample.position) {
            node.position = *sample.position;
        }
        if (sample.velocity) {
            node.velocity = *sample.velocity;
        }
    }
    if (sample.orientation) {
        for (std::size_t row = 0; row < 3; ++row) {
            std::copy_n(sample.orientation->rows[row].begin(), 3, node.rotation.rows[row].begin());
        }
        if (sample.quaternion) {
            auto q = *sample.quaternion;
            node.jobOrientation = {q.w, q.x, q.y, q.z};
            node.jobFlags |= JobFlag::QuaternionOrientation;
        } else if (sample.euler) {
            auto e = *sample.euler;
            node.jobOrientation[0] = e.alpha;
            node.jobOrientation[1] = e.beta;
            node.jobOrientation[2] = e.gamma;
            node.jobFlags &= ~JobFlag::QuaternionOrientation;
        }
    }
    auto& angles = node.jobOrientation;
    if (sample.target) {
        auto d = *sample.target - node.position;
        Angle yaw = atan2FromTable(d.z, sub(0, d.x));
        Word horizontal = add(fixedMul(d.z, cosine(yaw)), fixedMul(sub(0, d.x), sine(yaw)));
        angles[0] = yaw;
        angles[1] = atan2FromTable(horizontal, d.y);
        // ORIGINAL_BUG: Target and roll use the same three words even after a quaternion rotation.
        fromEuler(node.rotation, {angles[0], angles[1], angles[2]});
    }
    if (sample.roll) {
        angles[2] = *sample.roll;
        fromEuler(node.rotation, {angles[0], angles[1], angles[2]});
    }
    if ((node.flags & InstanceFlag::Light) && sample.lightColor) {
        setLightColor(node, *sample.lightColor);
    }
    if (sample.focus) {
        if (node.flags & InstanceFlag::Camera) {
            node.focus = *sample.focus;
        } else if ((node.jobFlags & JobFlag::CameraLink) && node.linkedCamera()) {
            node.linkedCamera()->focus = *sample.focus;
        }
    }
    transformInstanceByCut(node, cut);
    if ((node.jobFlags & JobFlag::CameraLink) && node.linkedCamera()) {
        node.linkedCamera()->position = node.position;
        node.linkedCamera()->rotation = node.rotation;
    }
    if (left <= 0) {
        Word duration = sub(node.pathEnd, node.pathStart);
        if (((node.jobFlags & JobFlag::Loop) || (cut.flags & 4) || (path.flags & 0x100)) && duration > 0) {
            node.startClock = sub(sub(clock, node.pathStart), sub(0, left) % duration);
            node.updateClock = clock;
        } else {
            node.jobFlags |= JobFlag::Stopped;
            if (node.jobFlags & JobFlag::ReplyPending) {
                if (engineReply) {
                    engineReply(node.replyEngine, node.replyCookie, 4);
                }
                node.jobFlags &= ~JobFlag::ReplyPending;
            }
        }
    }
}

// B3D_LightSetColor. Linux 0x08084940 | Windows 0x004a43e0
void SceneJobs::setLightColor(SceneInstance& light, Vec3 color) const {
    light.lightColor = {std::int16_t(color.x), std::int16_t(color.y), std::int16_t(color.z)};
    if (light.deviceLight && updateDeviceLight) {
        updateDeviceLight(light);
    }
}

// Linux 0x0808c3e0 | Windows 0x004aaef0
void SceneJobs::stop(SceneInstance& node) {
    if ((node.jobFlags & (JobFlag::ReplyPending | JobFlag::Stopped)) == JobFlag::ReplyPending) {
        if (engineReply) {
            engineReply(node.replyEngine, node.replyCookie, 5);
        }
        node.jobFlags &= ~JobFlag::ReplyPending;
    }
    node.jobFlags |= JobFlag::Stopped;
}

// Linux 0x0808c450, 0x08097810 | Windows 0x004aaf50 (remaining-time calculation)
Word SceneJobs::remaining(const SceneInstance& node) const {
    auto* cut = JobFlag::running(node.jobFlags) ? cuts_.findLoadedCut(node.cutId) : nullptr;
    if (!cut) {
        return 0;
    }
    Word elapsed = sub(node.updateClock, node.startClock);
    Word remaining = sub(node.pathEnd, elapsed);
    if (node.jobFlags & JobFlag::IgnoreLastKey) {
        return remaining;
    }
    const auto* track = cut->path(node.pathIndex);
    return track ? std::min(remaining, sub(lastKeyTime(*track), elapsed)) : 0;
}

bool SceneJobs::sendEvent(SceneInstance& node, std::string_view name, Word value) {
    const auto id = node.id;
    ++storyCalls_;
    storyCutEvent(node.frameEvent, name, value);
    return graph_.find(id) == &node;
}

// Linux 0x0808c710 | Windows 0x004ab1c0
bool SceneJobs::executeTrackCommand(SceneInstance& node, const MotionPath& path, std::size_t index) {
    const auto& event = path.events[index];
    std::string_view command = event.command;
    if (startsIgnoreCase(command, "camera ")) {
        auto name = trimLeft(command.substr(7));
        // ORIGINAL_BEHAVIOR: Only a space terminates a camera name once its first character is found.
        name = name.substr(0, name.find(' '));
        if (node.scene) {
            for (auto* root : node.scene->instances) {
                if (root->cutId == node.cutId) {
                    root->jobFlags &= ~JobFlag::CameraLink;
                }
            }
        }
        if (node.parent || node.scene) {
            const auto& group = node.parent ? node.parent->children : node.scene->instances.ordered();
            for (auto* root : group) {
                if (auto found = findByPathName(*root, name)) {
                    found->jobFlags |= JobFlag::CameraLink;
                    return true;
                }
            }
        }
        if (report) {
            report("B3DB_FindInstByPathName: camera path missing");
        }
        return true;
    }
    Word value = 0;
    std::string_view name;
    if (startsIgnoreCase(command, "event ")) {
        name = trimLeft(command.substr(6));
        while (!name.empty() && name.back() == ' ') {
            name.remove_suffix(1);
        }
        if (startsIgnoreCase(name, "speak")) {
            for (std::size_t i = index + 1; i < path.events.size(); ++i) {
                auto& later = path.events[i];
                if (startsIgnoreCase(later.command, "endspeak") ||
                    startsIgnoreCase(later.command, "end speak")) {
                    value = sub(later.time, event.time);
                    break;
                }
                // ORIGINAL_BUG: The literal "event speak" is compared over ten characters.
                if (startsIgnoreCase(later.command, "event spea")) {
                    break;
                }
            }
        }
    } else if (startsIgnoreCase(command, "end speak")) {
        name = "endspeak";
    } else {
        // "endspeak" without a space delimits a prior speech interval, but here it is unknown.
        if (!startsIgnoreCase(command, "start ") && !startsIgnoreCase(command, "lstart ") &&
            !startsIgnoreCase(command, "end ") && !startsIgnoreCase(command, "lend ") && report) {
            auto message = std::string("Unknown nodetrack command [") + event.command + "]";
            report(message.c_str());
        }
        return true;
    }
    if (node.frameEvent && storyCutEvent) {
        return sendEvent(node, name, (node.jobFlags & JobFlag::Rebased) ? -1 : value);
    }
    return true;
}

// J3D_RunPathEventsAtFrame. Linux 0x0808c290 | Windows 0x004aadd0
void SceneJobs::runEventsAtFrame(SceneInstance& node, Word time) {
    runEvents(node, time, std::nullopt);
}

bool SceneJobs::runEvents(SceneInstance& node, Word now, std::optional<Word> previous) {
    // Keep this frame's event track even if a callback starts another job.
    // Reacquire it by ID because the callback can also unload the cut.
    const auto cutId = node.cutId;
    const auto index = node.pathIndex;
    auto eventTrack = [&] {
        auto* cut = cuts_.findLoadedCut(cutId);
        return cut ? cut->path(index) : nullptr;
    };
    if (previous && node.frameEvent && storyCutEvent) {
        // Frame callbacks cover [previous, now) before any track commands.
        auto t = std::int64_t{1};
        if (*previous > 1) {
            t += ((std::int64_t(*previous) - 1 + 32) / 33) * 33;
        }
        for (; t < now && node.frameEvent; t += 33) {
            if (!sendEvent(node, "frame", static_cast<Word>(t / 33 + 1))) {
                return false;
            }
        }
    }
    auto* track = eventTrack();
    for (std::size_t i = 0; track && i < track->events.size(); ++i) {
        const auto time = track->events[i].time;
        // Startup runs the exact key. Playback checks the live end time at each key.
        if (previous ? *previous < time && time <= now && time <= node.pathEnd : time == now) {
            if (!executeTrackCommand(node, *track, i)) {
                return false;
            }
            track = eventTrack();
        }
    }
    return true;
}

// Linux 0x0808cd70 | Windows 0x004ab570
void SceneJobs::processFrame(SceneInstance& node) {
    if (!node.children.empty()) {
        const auto id = node.id;
        if (!visitInOrder(
                node.children, storyCalls_, [this](auto& child) { processFrame(child); },
                [&] { return graph_.find(id) == &node; })) {
            return;
        }
    }
    auto* cut = node.cutId && !(node.jobFlags & JobFlag::Stopped) ? cuts_.findLoadedCut(node.cutId) : nullptr;
    if (auto* track = cut ? cut->path(node.pathIndex) : nullptr) {
        Word previous = sub(node.updateClock, node.startClock);
        Word now = sub(clock, node.startClock);
        node.updateClock = clock;
        if (previous < now && !track->events.empty()) {
            const auto cutId = node.cutId;
            if (!runEvents(node, now, previous)) {
                return;
            }
            // J3D_EvaluatePathJob uses the original cut and the current path index.
            cut = cuts_.findLoadedCut(cutId);
            track = cut ? cut->path(node.pathIndex) : nullptr;
        }
        node.jobFlags &= ~JobFlag::Rebased;
        if (track && JobFlag::running(node.jobFlags)) {
            evaluate(node, *cut, *track, now);
        }
    }
    if ((node.jobFlags & JobFlag::CameraLink) && linkedForUpdate.size() < 1024) {
        linkedForUpdate.push_back(&node);
    }
}

// Linux 0x08097880 | Windows 0x004af980
void SceneJobs::stopTake(AnimationTake& take) {
    for (auto* node : take.instances) {
        if (node && JobFlag::running(node->jobFlags)) {
            stop(*node);
        }
    }
    if (take.replyEngine && take.replyCookie) {
        Word engine = take.replyEngine;
        Word cookie = take.replyCookie;
        take.replyCookie = 0;
        take.replyEngine = 0;
        if (engineReply) {
            engineReply(engine, cookie, 1);
        }
    }
    take.state = 1;
}

// Linux 0x0808d050, 0x08091c20, 0x08091b80 | Windows 0x004ab800, 0x004afad0, 0x004afa50
void SceneJobs::update(Word gameClock) {
    clock = gameClock;
    linkedForUpdate.clear();
    auto process = [this](SceneInstance& node) { processFrame(node); };
    auto processScene = [&](JobScene& scene) {
        const auto id = scene.id;
        auto alive = [&] { return graph_.findScene(id) == &scene; };
        if (visitInOrder(scene.instances.ordered(), storyCalls_, process, alive)) {
            visitInOrder(scene.cameras, storyCalls_, process, alive);
        }
    };
    visitInOrder(detached, storyCalls_, process, [] { return true; });
    visitInOrder(scenes, storyCalls_, processScene, [] { return true; });
    for (auto* source : linkedForUpdate) {
        if (auto target = source->linkedCamera()) {
            target->position = source->position;
            target->rotation = source->rotation;
        }
    }
    for (auto* take : takes) {
        if (!take->cutId) {
            continue;
        }
        bool active = false;
        for (auto* node : take->instances) {
            if (node) {
                // ORIGINAL_BEHAVIOR: Stopped paths still accumulate the take's transform every frame.
                node->position = transformByColumns(node->position, take->rotation) + take->position;
                multiply(node->rotation, take->rotation, node->rotation);
                node->velocity = transformByColumns(node->velocity, take->rotation) + take->velocity;
                active |= JobFlag::running(node->jobFlags);
            }
        }
        if (take->state == 2 && !active && !take->instances.empty() && cuts_.findLoadedCut(take->cutId)) {
            stopTake(*take);
        }
    }
}

} // namespace x3::engine3d
