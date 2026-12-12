#include "sound_commands.hpp"

#include "story/native/native_commands.hpp"

namespace x3::audio {

// Linux 0x0809ce70 | Windows 0x004b8810
story::NativeResult dispatchSoundCommand(SoundSystem& sound, const story::Program& program,
                                         ReplyAddress caller, std::uint16_t command,
                                         std::span<const story::Value> args,
                                         const FindSpatialSource& findSource) {
    auto play = [&](SoundPlayResult playResult) {
        return playResult.immediateReply ? story::nativeReturn(*playResult.immediateReply)
                                         : story::NativeResult{story::NativeAction::Wait};
    };
    int id = story::nativeInteger(args, 0);
    auto shortId = static_cast<std::int16_t>(id);
    switch (command) {
    case story::SFX_LoadSample:
        return story::nativeReturn(sound.loadEffectSample(shortId));
    case story::SFX_PlaySample:
        return play(sound.playSample(caller, id, story::nativeInteger(args, 1), story::nativeInteger(args, 2),
                                     story::nativeInteger(args, 3), story::nativeInteger(args, 4),
                                     static_cast<std::int16_t>(story::nativeInteger(args, 5))));
    case story::SFX_PlaySound:
        return play(sound.playSound(caller, id, story::nativeInteger(args, 1, -1)));
    case story::SFX_PlaySound3D: {
        auto source = findSource ? findSource(story::nativeInteger(args, 1)) : std::nullopt;
        return source ? play(sound.playSound3D(caller, id, &*source)) : story::nativeReturn(0);
    }

    // SFX_LoadMOD. TC 0x0049c300, AP 0x0049bc10, FL 0x004b8170.
    // ORIGINAL_BUG: Retail reports a slot but never assigns a handle, so slot 1 stays free.
    // ORIGINAL_DEVIATION: Skip the filename copy that retail leaks on slot reuse.
    case story::SFX_LoadMOD: {
        if (args.empty() || !story::stringValue(program, args.front()) ||
            (sound.deviceFlags() & DeviceFlag::NoMusic)) {
            return story::nativeReturn(0);
        }
        const int slot = caller.engine ? 1 : static_cast<std::int16_t>(caller.call);
        return story::nativeReturn(slot > 0 && slot <= SoundSystem::kModuleSlots ? slot : 0);
    }
    case story::SFX_PlayMOD:
    case story::SFX_FreeMOD:
    case story::SFX_SetMODAttributes:
    case story::SFX_ReadMODAttributes:
        return story::nativeReturn(0);
    case story::SFX_StopMOD:
        return story::nativeReturn(!(sound.deviceFlags() & DeviceFlag::NoMusic));
    case story::SFX_SetFXVolume:
        return story::nativeReturn(sound.setEffectsVolume(shortId));
    case story::SFX_SetMODVolume:
        return story::nativeReturn(sound.setMusicVolume(shortId));
    case story::SFX_StopSample:
        return story::nativeReturn(sound.stopSample(id));
    case story::SFX_FindSample:
        return story::nativeReturn(sound.playing(id));
    case story::SFX_FreeSample:
        return story::nativeReturn(sound.freeSample(id));
    case story::SFX_SetMasterVolume:
        return story::nativeReturn(sound.setMasterVolume(shortId));
    case story::SFX_GetMasterVolume:
        // ORIGINAL_DEVIATION: Under NoMusic, retail reports zero to Story. Return the master setting.
        return story::nativeReturn(sound.volumes().masterVolume);
    case story::SFX_GetSampleDuration:
        return story::nativeReturn(sound.duration(id));
    case story::SFX_SetChannelInfo:
        return story::nativeReturn(0); // SFX_SetChannelInfo has no implementation in FL.
    case story::SFX_ExportPrivateInfo:
        return story::nativeReturn(sound.privateInfo(static_cast<std::uint16_t>(id)));
    case story::SFX_SetPanningState:
        sound.reversePanning = shortId;
        return story::nativeReturn(1);
    case story::SFX_GetPanningState:
        return story::nativeReturn(sound.reversePanning);
    case story::SFX_GetMODVolume:
        return story::nativeReturn(sound.volumes().musicVolume);
    case story::SFX_GetFXVolume:
        return story::nativeReturn(sound.volumes().effectsVolume);
    case story::SFX_GetVoiceVolume:
        return story::nativeReturn(static_cast<std::int16_t>(sound.volumes().voiceVolume));
    case story::SFX_GetFlags:
        return story::nativeReturn(static_cast<std::int32_t>(sound.scriptFlags));
    case story::SFX_SetFlags:
        sound.scriptFlags = id;
        return story::nativeReturn(0);
    case story::SFX_GetLanguage:
        return story::nativeReturn(sound.language);
    case story::SFX_SetLanguage:
        sound.language = shortId;
        return story::nativeReturn(0);
    case story::SFX_GetVoiceLanguage:
        return story::nativeReturn(id == 7 || id == 33 || id == 44 || id == 49 ? id : 0);
    case story::SFX_SetVoiceVolume:
        sound.setVoiceVolume(shortId);
        return story::nativeReturn(0);
    case story::SFX_SetMusicType:
        sound.setMusicType(id);
        return story::nativeReturn(0);
    case story::SFX_SetEAXRoom:
        sound.setRoom(id, story::nativeInteger(args, 1));
        return story::nativeReturn(0);
    default:
        return story::nativeReturn(0);
    }
}

} // namespace x3::audio
