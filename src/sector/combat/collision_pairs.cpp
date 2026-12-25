#include "game/data.hpp"
#include "game/profile.hpp"
#include "sector/object_subtypes.hpp"
#include "sector/sector_world.hpp"

#include <algorithm>
#include <bit>
#include <unordered_set>

namespace x3::sector {
using types::Bullet;
using namespace engine3d;

namespace {

bool rock(const SectorObject& object) {
    return object.type == MainType::Asteroid || object.type == MainType::Debris;
}

bool stationOrShip(const SectorObject& object) {
    return object.type >= MainType::Dock && object.type <= MainType::Ship;
}

bool boundary(const SectorObject& object) {
    return object.type == MainType::Special && object.subtype == SS_SPECIAL_HUB_EXT;
}

bool outsideBox(const Vec3& a, const Vec3& b, int limit) {
    return wrappingAbs(sub(a.x, b.x)) > limit || wrappingAbs(sub(a.y, b.y)) > limit ||
           wrappingAbs(sub(a.z, b.z)) > limit;
}

// Keep native list order. Separate arrays and constant bit weights let SSE2 and
// NEON test several targets at once. All candidates still get the exact box test.
struct TargetBlock {
    static constexpr unsigned width = 16;
    static constexpr int shift = 8;
    std::int16_t x[width], y[width], z[width], radius[width];

    unsigned candidates(Vec3 p, std::int16_t r) const {
        static constexpr std::uint16_t bits[] = {1,   2,   4,    8,    16,   32,   64,    128,
                                                 256, 512, 1024, 2048, 4096, 8192, 16384, 32768};
        std::uint16_t mask = 0;
        for (unsigned k = 0; k < width; ++k) {
            const auto distance = [](std::int16_t a, int b) {
                return std::int16_t(wrappingAbs(std::int16_t(a - (b >> shift))));
            };
            auto d = std::max({distance(x[k], p.x), distance(y[k], p.y), distance(z[k], p.z)});
            // A wrapped sum means the radius covers the entire coarse range.
            auto limit = std::int16_t(radius[k] + r);
            mask |= d <= limit || limit < 0 ? bits[k] : 0;
        }
        return mask;
    }
};

std::size_t nextCandidate(std::vector<TargetBlock>& blocks, const std::vector<SectorObject*>& group,
                          std::size_t j, const SectorObject& first) {
    constexpr unsigned width = TargetBlock::width;
    constexpr int shift = TargetBlock::shift;
    // Round each radius outward after splitting the ship limit of 3*(r1+r2)+250000.
    // Truncating coordinates modulo 2^16 can only shorten their wrapped distance,
    // including INT_MIN deltas (which become zero). Oversized radii admit every pair.
    auto radius = [&](int r) {
        if (first.type == MainType::Ship) {
            r = add(wrappingProduct(3, r), 125000);
        }
        return std::int16_t(std::min(32767u, (unsigned(r) >> shift) + 1));
    };
    if (blocks.empty()) {
        blocks.resize((group.size() + width - 1) / width);
        for (std::size_t k = 0; k < group.size(); ++k) {
            const auto* target = group[k];
            const auto p = target->instance ? target->instance->position : Vec3{};
            auto& block = blocks[k / width];
            block.x[k % width] = std::int16_t(p.x >> shift);
            block.y[k % width] = std::int16_t(p.y >> shift);
            block.z[k % width] = std::int16_t(p.z >> shift);
            block.radius[k % width] = radius(target->radius);
        }
    }
    const auto p = first.instance->position;
    const auto r = radius(first.radius);
    auto block = j / width;
    auto mask = blocks[block].candidates(p, r) & (~0u << (j % width));
    while (!mask && ++block < blocks.size()) {
        mask = blocks[block].candidates(p, r);
    }
    return mask ? block * width + std::countr_zero(mask) : group.size();
}

bool skipCollisionGroup(MainType type) {
    return type == MainType::Sun || type == MainType::Camera || type == MainType::Nebula ||
           type == MainType::ExplosionBody;
}

bool skipPlanetPair(MainType other) {
    return other == MainType::Bullet || other == MainType::Planet || other == MainType::Missile ||
           other == MainType::Special;
}

// Sector_ContainsObject — Linux 0x0811f690 | Windows 0x00466d90
bool containsObject(const SectorObject& space, const SectorObject* object) {
    return std::ranges::any_of(
        space.children, [&](const auto& list) { return std::ranges::find(list, object) != list.end(); });
}
}

// Linux 0x0811e930 | Windows 0x00466330
bool SectorWorld::ignoreCollision(const SectorObject& a, const SectorObject& b) const {
    if (rock(a) && rock(b)) {
        return true;
    }
    auto docking = [](const SectorObject& owner, const SectorObject& visitor) {
        if (!owner.hasDockingFacilities()) {
            return false;
        }
        if (visitor.type == MainType::Special) {
            return visitor.subtype >= SS_SPECIAL_CONNECT1 && visitor.subtype <= SS_SPECIAL_CONNECT3;
        }
        return visitor.type == MainType::Ship &&
               (visitor.flight.course == ClearHangar || visitor.flight.course == EnterContainer) &&
               visitor.courseTarget == &owner;
    };
    if (docking(a, b) || docking(b, a)) {
        return true;
    }
    if (a.type == MainType::Factory && b.type == MainType::Factory) {
        // ORIGINAL_BUG: Two factories with non-null connection parents skip collision even in different complexes.
        if (a.factoryHub && b.factoryHub) {
            return true;
        }
        const auto* root = a.factoryHub ? &b : &a;
        SectorObject* p = a.factoryHub ? a.factoryHub : b.factoryHub;
        std::unordered_set<const SectorObject*> seen;
        while (p && p->type == MainType::Factory && seen.insert(p).second) {
            if (p == root) {
                return true;
            }
            p = p->factoryHub;
        }
    }
    const auto* missile = a.type == MainType::Missile ? &a : b.type == MainType::Missile ? &b : nullptr;
    if (missile && missile->isFlyingMissile()) {
        const auto* other = missile == &a ? &b : &a;
        if (missile->missileTarget != other) {
            SectorObject* launcher = missile->missileLauncher;
            if (launcher == other) {
                return true;
            }
            if ((other->type == MainType::Ship && !isBigShip(*other, data.objects)) ||
                (other->isFlyingMissile() && other->missileTarget != missile)) {
                if (other->group == missile->group) {
                    return true;
                }
                if (other->type == MainType::Missile) {
                    other = other->missileLauncher;
                }
                if (launcher && other && relation(*launcher, other) >= 0 && relation(*other, launcher) >= 0) {
                    return true;
                }
            }
        }
    }
    if ((a.flags | b.flags) & SectorObject::PlayerObject) {
        if (!((a.flags2 | b.flags2) & 8)) {
            return false;
        }
    } else if ((a.flags2 | b.flags2) & 0x10000000) {
        return true;
    }
    if (a.type == MainType::Ship && b.type == MainType::Ship) {
        return relation(a, &b) >= 0 && relation(b, &a) >= 0 &&
               !((a.flags2 | b.flags2) & SectorObject::SkipCollisionResponse);
    }
    if ((a.type == MainType::Special && (b.flags2 & 0x10000)) ||
        (b.type == MainType::Special && (a.flags2 & 0x10000))) {
        return true;
    }
    // TC ends here (0x0045d4d0). AP added the two filters below at 0x0045ca15.
    if (gameEdition() == GameEdition::TC) {
        return false;
    }
    auto special = [](const SectorObject& object, const SectorObject& other) {
        return object.type == MainType::Special && (object.flags2 & 0x10080) == 0x10080 &&
               !object.tractorSource && !other.tractorSource && (other.flags2 & 0x10);
    };
    return special(a, b) || special(b, a) ||
           (!stationOrShip(a) && !stationOrShip(b) && (a.flags2 & b.flags2 & 0x10));
}

// Linux 0x0811f7b0 | Windows 0x00466de0
void SectorWorld::checkCollisions(SectorObject& space) {
    for (auto& list : space.children) {
        for (auto* object : list) {
            object->flags &= 0xff9fcfff;
            object->flags2 &=
                ~(SectorObject::CollisionCandidateThisFrame | SectorObject::CollisionContactThisFrame |
                  SectorObject::HitByCountedShot | SectorObject::HitByWeaponThisFrame);
            if (object->type == MainType::Ship) {
                object->closeObjectCount = 0;
            }
        }
    }
    const bool restricted = space.spaceFlags & SectorObject::RestrictCollisionParticipants;
    auto eligible = [&](const SectorObject* object, bool continuingScan = false) {
        const unsigned excluded = 0x00200404 | (continuingScan ? 0u : SectorObject::PendingRemoval);
        return object && object->parent == &space && object->instance && !(object->flags & excluded) &&
               !(object->flags2 & 0x20000) &&
               (!restricted || (object->flags2 & SectorObject::RestrictedSectorCollisions));
    };
    // A collision can move its actor to a hangar or append explosion pieces to the space.
    // Revisit the vacated list position when the current object leaves, as the native links do.
    auto visitChildren = [](const auto& list, std::size_t start, const auto& visit) {
        for (std::size_t i = start; i < list.size();) {
            int id = list[i]->id;
            if (!visit(*list[i], i)) {
                break;
            }
            if (i < list.size() && list[i]->id == id) {
                ++i;
            }
        }
    };
    visitChildren(space.children[unsigned(MainType::Bullet)], 0, [&](SectorObject& object, std::size_t) {
        if (!(object.flags & 0x08200404) &&
            (!restricted || (object.flags2 & SectorObject::RestrictedSectorCollisions))) {
            auto& b = std::get<types::Bullet>(data.objects.find(MainType::Bullet, object.subtype)->data);
            if (b.flags & Bullet::Beam) {
                object.flags |= 0x200000;
                if (auto* target = testBulletTree(object)) {
                    collide(object, *target);
                }
            }
        }
        return true;
    });

    // Hits and docking notifications can move either actor or run arbitrary Story code.
    std::array<std::vector<TargetBlock>, 32> bounds;
    auto invalidate = [&] {
        for (auto& targets : bounds) {
            targets.clear();
        }
    };
    auto respond = [&](SectorObject& a, SectorObject& b) {
        invalidate();
        collide(a, b);
    };
    auto bulletPair = [&](SectorObject& bullet, SectorObject& target, SectorObject& first,
                          SectorObject& second) {
        if (bullet.bulletSource == &target) {
            return false;
        }
        bool missile = target.isFlyingMissile();
        if (missile &&
            ((target.flags2 & SectorObject::CountedShot) ? sub(now_, target.missileLaunchTime) <= 2000
                                                         : target.missileLauncher == bullet.bulletSource)) {
            return false;
        }
        int radius = add(bullet.radius, target.radius);
        if (outsideBox(target.instance->position, bullet.instance->position, radius)) {
            return false;
        }
        // Windows TC 0x0045e815, AP 0x0045ddd5, FL 0x00467b52.
        auto delta = target.instance->position - bullet.instance->position;
        if (sectorDistanceSquared(delta) > double(radius) * radius) {
            return false;
        }
        auto& b = std::get<types::Bullet>(data.objects.find(MainType::Bullet, bullet.subtype)->data);
        auto& instance = *bullet.instance;
        auto old = instance.worldRotation;
        if (!(b.flags & Bullet::Continuous)) {
            instance.worldRotation = bullet.bullet.localOrientation;
        }
        int hit = b.flags & (Bullet::Zigzag | Bullet::Area)
                      ? data.graph.testFilteredCollision(instance, *target.instance, bullet.radius,
                                                         missile ? target.radius : 0)
                      : data.graph.checkPairAndStoreContacts(instance, *target.instance, bullet.radius,
                                                             missile ? target.radius : 0);
        if (!hit) {
            instance.worldRotation = old;
            return false;
        }
        if (!(b.flags & Bullet::Continuous)) {
            instance.rotation = bullet.flight.orientation = bullet.bullet.localOrientation;
        }
        bullet.collisionCenter = instance.collisionCenter;
        computeLocalImpactPosition(bullet, target);
        respond(first, second);
        return true;
    };
    bool stopScan = false;
    const int spaceId = space.id;
    auto notify = [&](const SectorObject& a, const SectorObject& b, int event, std::string_view method,
                      std::span<const int> args) {
        const auto* first = &a;
        const auto* second = &b;
        invalidate();
        queueStory(event, method, args);
        // ORIGINAL_BEHAVIOR: A docking, warp or planet notification can move either actor. In that
        // case the game abandons the whole scan, including its normal end-of-frame flag cleanup.
        stopScan = find(spaceId) != &space || !containsObject(space, first) || !containsObject(space, second);
        return !stopScan;
    };
    auto planetPair = [&](SectorObject& planet, SectorObject& target) {
        int bodyRadius = data.models.explosionEffect(planet.instance->bodyId);
        int inner = add(target.radius / 10, bodyRadius > 0 ? bodyRadius : planet.radius);
        // ORIGINAL_BEHAVIOR: Planet positions are in the galaxy scene, at a tenth of primary scene coordinates.
        int d = distance(planet.instance->position, scaleRatio(target.instance->position, 1, 10));
        if (d <= inner) {
            planet.flags2 |= SectorObject::CollisionContactThisFrame;
            target.flags2 |= SectorObject::CollisionContactThisFrame;
            if (!(target.flags2 & SectorObject::SkipCollisionResponse)) {
                respond(planet, target);
            }
        } else if (d <= add(inner, 749999) && target.type != MainType::Bullet) {
            if ((target.flags & SectorObject::PlayerObject) &&
                !notify(planet, target, 150, "NotifyPlanetCollision", {})) {
                return;
            }
            if (frameTime_ <= data.random.X_RandomBounded(200)) {
                return;
            }
            int heat = sub(add(inner, 750000), d) / 5000;
            int damage = engine3d::wrappingProduct(
                             std::max(200, frameTime_),
                             mulDiv(combat.maxHull(target), engine3d::wrappingProduct(heat, heat), 22500)) /
                         1000;
            if (damage <= 0) {
                return;
            }
            if (target.isPlayerControlled() && target.type == MainType::Ship &&
                target.subtype != SS_SH_ASTRON && target.eventObjectId &&
                !notify(planet, target, target.eventObjectId, "MakeDamage", std::array{damage, 0})) {
                return;
            }
            invalidate();
            combat.applyDamage(target, planet, damage, -1);
            if (!target.hull && !(target.flags & SectorObject::PendingRemoval)) {
                if (target.eventObjectId) {
                    notify(planet, target, target.eventObjectId, "KilledBy", std::array{3, planet.id, 0});
                } else {
                    killObject(target, 3, planet.id, 0);
                }
            }
        }
    };
    auto attached = [](const SectorObject& a, const SectorObject& b) {
        return (a.flags2 & SectorObject::AttachedUntilLaunch) && a.creationParent == &b;
    };
    auto process = [&](SectorObject& a, SectorObject& b) {
        if (a.type == MainType::Planet) {
            planetPair(a, b);
            return false;
        }
        if (b.type == MainType::Planet) {
            planetPair(b, a);
            return false;
        }
        if (boundary(a) || boundary(b)) {
            auto& shell = boundary(a) ? a : b;
            auto& ship = boundary(a) ? b : a;
            // S_TestShipRadiusCollision — Linux 0x0811f6d0 | Windows inlined in 0x00466de0
            // ORIGINAL_BEHAVIOR: The Hub exterior collides outside its radius.
            if (ship.type == MainType::Ship &&
                distance(shell.instance->position, ship.instance->position) >= shell.radius) {
                shell.flags2 |= SectorObject::CollisionContactThisFrame;
                ship.flags2 |= SectorObject::CollisionContactThisFrame;
                if (!(ship.flags2 & SectorObject::SkipCollisionResponse)) {
                    respond(shell, ship);
                }
            }
            return false;
        }
        int sum = add(a.radius, b.radius);
        if ((a.type == MainType::Ship || b.type == MainType::Ship) &&
            outsideBox(a.instance->position, b.instance->position, add(wrappingProduct(3, sum), 250000))) {
            return false;
        }
        bool contact = false;
        int d = distance(a.instance->position, b.instance->position);
        if (d <= fixedMul(sum, 66191) && !ignoreCollision(a, b)) {
            a.flags2 |= SectorObject::CollisionCandidateThisFrame;
            b.flags2 |= SectorObject::CollisionCandidateThisFrame;
            if (data.graph.testFilteredCollision(*a.instance, *b.instance, a.isFlyingMissile() ? a.radius : 0,
                                                 b.isFlyingMissile() ? b.radius : 0)) {
                contact = true;
                a.flags2 |= SectorObject::CollisionContactThisFrame;
                b.flags2 |= SectorObject::CollisionContactThisFrame;
                if (!((a.flags2 | b.flags2) & SectorObject::SkipCollisionResponse)) {
                    int ai = a.id;
                    int bi = b.id;
                    respond(a, b);
                    if (!eligible(find(ai)) || !eligible(find(bi))) {
                        return true;
                    }
                }
            }
        }
        auto sendDockingNotice = [&](SectorObject& owner, SectorObject& ship) {
            if (!owner.hasDockingFacilities() || ship.type != MainType::Ship) {
                return false;
            }
            int status = approach(ship, owner, d);
            if (owner.type != MainType::WarpGate) {
                if (status > 0) {
                    owner.flags |= SectorObject::ShipInApproach;
                }
                if (status == 2 && ship.flight.speed <= dockingSpeed(combat, ship, now_) &&
                    ship.eventObjectId && relation(owner, &ship) >= 0) {
                    notify(owner, ship, ship.eventObjectId, "CanLand", std::array{owner.id});
                    return true;
                }
            } else if (owner.subtype != SS_WG_XENON && (owner.subtype < SS_WG_HUB_INACTIVE_NORTH ||
                                                        owner.subtype > SS_WG_HUB_INACTIVE_DOWN)) {
                if (status == 3) {
                    if (ship.eventObjectId) {
                        notify(owner, ship, ship.eventObjectId, "CanWarp", std::array{owner.id});
                    }
                    return true;
                }
                if (status > 0) {
                    owner.flags |= SectorObject::ShipInApproach;
                    if (status == 2 &&
                        ((ship.flags & SectorObject::PlayerObject) || ship.isPlayerControlled())) {
                        owner.flags |= SectorObject::GateDeparture;
                    }
                }
            }
            return false;
        };
        bool landing = a.hasDockingFacilities() && b.type == MainType::Ship ? sendDockingNotice(a, b)
                                                                            : sendDockingNotice(b, a);
        if (landing) {
            return contact;
        }
        if (a.type == MainType::Ship && !(a.flags & 0x800)) {
            updateAvoidance(a, b, d);
        }
        if (b.type == MainType::Ship && !(b.flags & 0x800)) {
            updateAvoidance(b, a, d);
        }
        return contact;
    };
    for (int a = 0; a < 32; ++a) {
        const auto type = MainType(a);
        if (skipCollisionGroup(type)) {
            continue;
        }
        // Asteroids ignore one another and neither docking nor avoidance runs without a ship.
        // Debris can change type while still linked in its original group, so test it per pair.
        const bool skipOwnGroup =
            type == MainType::Bullet || type == MainType::Special || type == MainType::Asteroid;
        invalidate();
        auto& firstGroup = space.children[a];
        visitChildren(firstGroup, 0, [&](SectorObject& first, std::size_t i) {
            if (!eligible(&first)) {
                return true;
            }
            int firstId = first.id;
            for (int b = skipOwnGroup ? a + 1 : a; b < 32; ++b) {
                const auto other = MainType(b);
                if (space.children[b].empty() || skipCollisionGroup(other)) {
                    continue;
                }
                if ((type == MainType::Planet && skipPlanetPair(other)) ||
                    (other == MainType::Planet && skipPlanetPair(type))) {
                    continue;
                }
                const auto& secondGroup = space.children[b];
                // The Hub tests outside its radius. Debris can change type without changing list.
                const bool scan =
                    firstGroup.size() >= 32 &&
                    (type == MainType::Bullet ||
                     (type == MainType::Ship && other != MainType::Special && other != MainType::Debris));
                for (std::size_t j = a == b ? i + 1 : 0; j < secondGroup.size();) {
                    if (scan) {
                        j = nextCandidate(bounds[b], secondGroup, j, first);
                        if (j >= secondGroup.size()) {
                            break;
                        }
                    }
                    auto* second = secondGroup[j];
                    if (!eligible(second) || attached(first, *second) || attached(*second, first)) {
                        ++j;
                        continue;
                    }
                    const int secondId = second->id;
                    const bool pending = first.flags & SectorObject::PendingRemoval;
                    bool contact;
                    if (first.type == MainType::Bullet) {
                        if (!bulletPair(first, *second, first, *second)) {
                            ++j;
                            continue;
                        }
                        contact = true;
                    } else if (second->type == MainType::Bullet) {
                        contact = bulletPair(*second, first, first, *second);
                    } else {
                        contact = process(first, *second);
                    }
                    if (stopScan) {
                        return false;
                    }
                    if (i >= firstGroup.size() || firstGroup[i] != &first || first.id != firstId ||
                        !eligible(&first, pending || contact)) {
                        return true;
                    }
                    // Windows FL 0x0046738f and 0x00467d45 both advance the type,
                    // not the actor. A pending actor can still hit once per later
                    // type in this scan, but cannot start another scan.
                    if (contact && (first.flags & SectorObject::PendingRemoval)) {
                        break;
                    }
                    if (j < secondGroup.size() && secondGroup[j]->id == secondId) {
                        ++j;
                    }
                }
            }
            return true;
        });
        if (stopScan) {
            return;
        }
    }
    for (auto& list : space.children) {
        for (auto* object : list) {
            if (object->instance) {
                object->instance->collisionPartner = nullptr;
            }
            if (!(object->flags & 0x08000404) && !(object->flags2 & 0x20000) &&
                object->type == MainType::Asteroid) {
                object->flags2 &= ~SectorObject::NewDebrisRock;
            }
            if ((object->flags & 0x3000) == 0x3000 && object->flight.course != AvoidCollision &&
                object->eventObjectId && !(object->flags & SectorObject::PendingRemoval)) {
                queueStory(object->eventObjectId, "CollisionWarn", {});
            }
            object->flags &= ~4u;
        }
    }
}
} // namespace x3::sector
