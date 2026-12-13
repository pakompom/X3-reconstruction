#include "bitmap.hpp"
#include "system/ascii.hpp"
#include "system/settings.hpp"

namespace x3::video {
using system::endsIgnoreCase;

// Stock material maps opened at the end of S_Create3DDevice. Linux 0x08199890 | Windows 0x004f2370
void TextureLoader::loadDefaultTextures() {
    auto open = [this](const char* name) { return X_OpenTexture(name, 0x80040000); };
    white = open("\\NONE_WHITE");
    black = open("\\NONE_BLACK");
    normal = open("\\NONE_NORMAL");
    lowNormal = open("\\NONE_NORMAL_LOW");
    occlusion = open("\\NONE_OCCL_DECAL");
    gray = open("\\NONE_GRAY");
    defaultEnvironment = open("\\NONE_ENVI");
    environment = open("\\ENVI");
}

// Linux 0x080d70a0 | Windows 0x00510e20
BitmapRef TextureLoader::X_LoadTextureWithFallback(std::string_view file, std::uint32_t flags,
                                                   bool suppressFallback, int levels,
                                                   bool materialMap) const {
    if (file.empty()) {
        return {};
    }
    auto jpeg = [&](auto stem) -> BitmapRef {
        if (auto bytes = assets_.readPreferred(stem, "jpg", language_)) {
#ifdef X3_D3D9
            if (imageDevice) {
                return readDeviceImage(*bytes, flags, levels, false, materialMap);
            }
#endif
            auto image = S_ReadJPEG(*bytes, flags, levels);
#ifdef X3_D3D9
            if (image) {
                image->deviceFormat = rgbFormat;
            }
#endif
            return image;
        }
        return {};
    };
    auto tga = [&](auto stem) -> BitmapRef {
        if (auto bytes = assets_.readPreferred(stem, "tga", language_)) {
#ifdef X3_D3D9
            if (imageDevice) {
                return readDeviceImage(*bytes, flags, levels, true, materialMap);
            }
#endif
            auto image = S_ReadTGA(*bytes, flags, levels);
#ifdef X3_D3D9
            if (image) {
                image->deviceFormat = image->opaqueTexture ? rgbFormat : rgbaFormat;
            }
#endif
            return image;
        }
        return {};
    };
    auto dds = [&](auto stem) -> BitmapRef {
#ifdef X3_D3D9
        if (imageDevice) {
            auto bytes = assets_.readPreferred(stem, "pck dds", language_);
            return bytes ? readDeviceDDS(*bytes, flags, levels, materialMap) : nullptr;
        }
#endif
        auto source = assets_.resolvePreferred(stem, "pck dds", language_);
        if (!source) {
            return {};
        }
        const int detail = quality - (deviceSettings ? deviceSettings->cachePressure : 0);
        // Catalogue aliases can reuse a validated DDS header. Give each texture
        // its own bitmap so a later CPU lock only changes that texture.
        std::weak_ptr<Bitmap>* cached = nullptr;
        if (materialMap && source->memberLength) {
            cached = &materialMaps_[{source->physicalFile, source->offset, flags, levels, detail}];
            if (auto ref = cached->lock(); ref && ref->ddsSource) {
                auto image = std::make_shared<Bitmap>();
                image->width = ref->width;
                image->height = ref->height;
                image->setImageHeader(32, ref->planeRowBytes);
                image->flags = ref->flags;
                image->cube = ref->cube;
                image->requestedLevels = ref->requestedLevels;
                image->autoMipmaps = ref->autoMipmaps;
                image->mipFilter = ref->mipFilter;
                image->storageFormat = ref->storageFormat;
                image->ddsSource = ref->ddsSource;
                return image;
            }
        }
        auto input = vfs::AssetInput::open(*source);
        if (auto bytes = input ? input->unpack() : std::nullopt) {
            auto image = S_ReadDDS(*bytes, flags, levels, detail);
            if (image && cached) {
                image->ddsSource =
                    std::make_shared<Bitmap::DdsSource>(std::move(*source), flags, levels, detail);
                *cached = image;
            }
            return image;
        }
        return {};
    };
    const bool isJpeg = endsIgnoreCase(file, ".jpg");
    if (isJpeg || endsIgnoreCase(file, ".tga")) {
        auto image = isJpeg ? jpeg(file) : tga(file);
        if (image || suppressFallback) {
            return image;
        }
        // ORIGINAL_BEHAVIOR: The first extension-aware open receives the complete name.
        // On failure the retry removes the explicit extension and tries DDS first.
        return X_LoadTextureWithFallback(file.substr(0, file.size() - 4), flags, false, levels, materialMap);
    }
    if (file.find("\\Desktop\\") == file.npos) {
        auto sep = file.find_last_of("/\\");
        if (sep != file.npos) {
            if (auto image = dds("dds/" + std::string(file.substr(sep + 1)))) {
                return image;
            }
        }
        if (auto image = dds(file)) {
            return image;
        }
        if (auto image = tga(file)) {
            return image;
        }
        if (auto image = jpeg(file)) {
            return image;
        }
    }
    if (suppressFallback) {
        return {};
    }
    BitmapRef dummy = black;
    if (endsIgnoreCase(file, "diff")) {
        dummy = gray;
    } else if (endsIgnoreCase(file, "bump")) {
        dummy = shaderNormals ? normal : lowNormal;
    } else if (endsIgnoreCase(file, "spec")) {
        dummy = white;
    } else if (endsIgnoreCase(file, "occl")) {
        dummy = occlusion;
    } else if (endsIgnoreCase(file, "envmap") || endsIgnoreCase(file, "envi")) {
        dummy = environment;
    }
    if (report && file.find("Markus.EGOSOFT") == file.npos) {
        report("Unable to load texture '" + std::string(file) + "', using dummy texture");
    }
    if (dummy) {
        dummy->flags |= 0x20000;
    }
    return dummy;
}

// Linux 0x080d74b0 | Windows inlined in P_ViewLoadingScreen at 0x004b3990
BitmapRef TextureLoader::X_OpenTexture(std::string_view name, std::uint32_t flags, int levels) const {
    return X_LoadTextureWithFallback(name, flags, false, levels);
}

} // namespace x3::video
