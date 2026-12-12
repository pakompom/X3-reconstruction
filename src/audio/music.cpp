#include "movie/movie_system.hpp"
#include "sound_system.hpp"

namespace x3::audio {

// Linux 0x0809c3f0 | Windows 0x004b7b80
void SoundSystem::clearLocation() {
    if (!state_) {
        return;
    }
    for (int i = 0; i < settings_.channelCount; ++i) {
        auto& channelState = channel(i);
        if (!channelState.priority) {
            continue;
        }
        if (!(settings_.deviceFlags & DeviceFlag::NoEffects)) {
            output_.release(i);
        }
        // ORIGINAL_BEHAVIOR: Clearing a location drops the priority without delivering a story result.
        channelState.priority = 0;
    }
    samples_.clear();
}

// Linux 0x0809cac0 | Windows 0x004b8590
bool SoundSystem::setMusicVolume(std::int16_t volume) {
    if (settings_.deviceFlags & DeviceFlag::NoMusic) {
        return false;
    }
    volumes_.musicVolume = volume;
    movies_.setMusicVolume(volume, (settings_.deviceFlags & DeviceFlag::MovieMusic) != 0);
    return true;
}

// Linux 0x0809cb10, 0x0809cb40 | Windows inlined in 0x004b8810
void SoundSystem::setVoiceVolume(std::int16_t volume) {
    volumes_.voiceVolume = volume;
    movies_.setVoiceVolume(volume);
}

// Linux 0x0809cb50 | Windows inlined in 0x004b8810
bool SoundSystem::setEffectsVolume(std::int16_t volume) {
    // ORIGINAL_BUG: Disabling music also blocks changes to the effects and master volumes.
    if (settings_.deviceFlags & DeviceFlag::NoMusic) {
        return false;
    }
    volumes_.effectsVolume = volume;
    return true;
}

// Linux 0x0809cb80 | Windows 0x004b85c0
bool SoundSystem::setMasterVolume(std::int16_t volume) {
    if (settings_.deviceFlags & DeviceFlag::NoMusic) {
        return false;
    }
    volumes_.masterVolume = volume;
    if (settings_.deviceFlags & DeviceFlag::EffectsEnabled) {
        output_.setMasterVolume(volume);
    }
    setMusicVolume(volumes_.musicVolume);
    return true;
}

// Linux 0x0809ce70 | Windows 0x004b8810
void SoundSystem::setMusicType(int type) {
    settings_.deviceFlags &= ~(DeviceFlag::ModuleMusic | DeviceFlag::CdMusic | DeviceFlag::MovieMusic);
    if (type == 1) {
        settings_.deviceFlags |= DeviceFlag::ModuleMusic;
    }
    if (type == 2) {
        settings_.deviceFlags |= DeviceFlag::CdMusic;
    }
    if (type == 3) {
        settings_.deviceFlags |= DeviceFlag::MovieMusic;
    }
}

// Linux 0x0809cdb0, 0x0809cd50, 0x0809cd80 | Windows 0x004b8750
std::int16_t SoundSystem::privateInfo(std::uint16_t id) const {
    switch (id) {
    case 1201:
        return 0; // No platform sound-memory report in either FL build.
    case 1204:
        return kModuleSlots;
    case 1205:
        return 0; // No module ever receives a playback handle.
    case 1206:
        return static_cast<std::int16_t>(samples_.size());
    default:
        return 0;
    }
}

} // namespace x3::audio
